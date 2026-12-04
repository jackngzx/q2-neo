/* Tidal cache (docs/internals.md#tidal-cache): each stream stock's Tidal thread plays is also
 * downloaded to the card, and a track already there plays from the card instead. */
#include "peq.h"

/* The file's extension from the URL's path, without the query: ".flac", ".mp4"; 0 without one. */
const char *tidal_ext(const char *url, char *out, unsigned n) {
    const char *q = strstr(url, "?"), *end = q ? q : url + strlen(url), *dot = end;
    while (dot > url && *dot != '.' && *dot != '/') --dot;
    if (*dot != '.' || end - dot >= (int)n || end - dot < 2) return 0;
    memcpy(out, dot, end - dot);
    out[end - dot] = 0;
    return out;
}

/* The cached file's name: "<key> <artist> - <title><ext>", the label left out when empty or cut to
 * fit n at a whole UTF-8 character, FAT's reserved characters as '_'. tidal_play finds it again by
 * key and ext, so the label only names it for Tidal Downloads and Now Playing. */
char *tidal_name(char *out, unsigned n, const char *key, const char *artist, const char *title,
                 const char *ext) {
    unsigned k = strlen(key), e = strlen(ext), i = 0;
    char label[512] = "";
    if (k + e >= n) return 0;
    if (title && *title)
        snprintf(label, sizeof label, artist && *artist ? " %s - %s" : " %s%s",
                 artist && *artist ? artist : "", title);
    for (; label[i] && k + i + e + 1 < n; ++i)
        out[k + i] =
            (unsigned char)label[i] < 32 || strrchr("/\\:*?\"<>|", label[i]) ? '_' : label[i];
    while (i && ((unsigned char)label[i] & 0xc0) == 0x80) --i; /* cut before a split character */
    /* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the ext memcpy copies its NUL */
    memcpy(out, key, k);
    memcpy(out + k + i, ext, e + 1);
    return out;
}

#ifndef PEQ_HOST
#include "offsets.inc"
#include "stock.h"
#include "playback.h"

extern int stock_tidal_trampoline(const char *url);

#define TIDAL_STOP_MS 3000 /* stopped this long, the player was stopped, not between tracks */
/* tag()'s remux, killed after this (ff_reap): it copies a whole song on the card (a 24-bit album
 * track, 100 MB and more) on the download thread. ponytail: a guess, 5 minutes; FF_WAIT_MS is a
 * picture's. */
#define TIDAL_TAG_MS 300000
#define TIDAL_FFMPEG "/usr/bin/ffmpeg"
#define TIDAL_COVER "/tmp/.tidal_cover.jpg" /* the running download's cover, the worker's alone */
#define TIDAL_TAG 200                       /* a tag's bytes, with "artist=" and its NUL */

static struct {
    unsigned lock[16]; /* a zeroed pthread mutex, 24 bytes on MIPS glibc */
    int busy, job;     /* a download thread runs; tidal_play's job waits in id, url and path */
    volatile unsigned gen, want,
        job_gen;      /* tidal_play's count; the download's and the job's, from it */
    unsigned cleared; /* tidal_clear's count, under lock */
    unsigned long thread;
    char id[48], url[2048], path[296];
    /* the job's "title=", "artist=" and "album=" tags and cover file */
    char tags[3][TIDAL_TAG], cover[128];
    /* Download All (tidal_all): a copy of the queue's Tidal songs, 0 when none runs; the song it
     * has reached, those on the card, its seconds with nothing saved; its count to tell, plus 1,
     * of how many. asked: the id stock's stream thread fetches for it, not to play; tried: that
     * song has had its answer; misses: songs in a row that weren't saved. */
    void *all;
    unsigned at, saved, idle, polled, told, of;
    int job_all; /* the waiting job is Download All's */
    /* fav: the playing song's heart; starting: stock is asking for a song to play; dropped: one
     * was asked for after asked */
    unsigned char tried, misses, fav, starting, dropped;
    char asked[48];
    /* the oldest st_mtime of Download All's songs, saved or passed; 0 before; full: trim kept the
     * run's own songs */
    unsigned since;
    unsigned char full;
} td __attribute__((section(".scratch")));
static volatile int td_tag_pid __attribute__((section(".scratch")));

/* mcl_tidalStartPlayer's only caller, the stream-URL thread (0x487b28), keeps its own copy of the
 * song id it fetched in $s2 from 0x48721c until it frees it after the call, so a skip that has
 * already rewritten tidalsongid can't file one track's stream under another's id. $s4 is its first
 * reply's file. For a song Download All asked for (tidal_play returns 1) the thread goes on at its
 * id's free (TIDAL_ALL_RET), past its own ending for a song started: a paused start's pause,
 * transposition, which arms Now Playing's tick, and its flag's clear. One stub, a statement a line:
 * test/peq.py's host build leaves out the lines that start so. */
__asm__(".globl tidal_start\n.set push\n.set noreorder\ntidal_start:\n");
__asm__("addiu $sp, $sp, -24\nsw $ra, 20($sp)\nmove $a1, $s2\njal tidal_play\nmove $a2, $s4\n");
__asm__("lw $ra, 20($sp)\nbeqz $v0, 1f\naddiu $sp, $sp, 24\n");
__asm__("lw $gp, 0x20($sp)\nli $ra, " STR(TIDAL_ALL_RET) "\n");
__asm__("1: jr $ra\nnop\n.set pop\n");

/* path is one of Download All's songs, saved or passed: trim keeps every file as new as the oldest
 */
static void run_song_locked(const char *path) {
    unsigned st[36];
    if (!__xstat(3, path, st) && (!td.since || st[16] < td.since)) td.since = st[16];
}
static void run_song(const char *path) {
    unsigned st[36];
    if (__xstat(3, path, st)) return;
    pthread_mutex_lock(td.lock);
    if (!td.since || st[16] < td.since) td.since = st[16];
    pthread_mutex_unlock(td.lock);
}

/* Deletes the oldest finished downloads until the rest fit Streaming's Configuration cap
 * (stream_cache, 2 GB unless changed). stat is o32's: st_size word 12, st_mtime word 16. ponytail:
 * a directory pass per deletion, fine for a few hundred files. Download All's own songs, saved or
 * passed so far (none older than td.since, the oldest of them: a FAT mtime against FAT mtimes),
 * never go: the run ends instead (td.full). ponytail: every file saved since the run's oldest song
 * is kept, the list's or not, before the press or during it, so a run can stop full while other
 * songs could have made room; a song further down the list already on the card but older than that
 * can go for the run's own downloads, and is saved again when the run reaches it; and each press
 * over a full cache goes one more song over the cap, which the next played song's trim takes back.
 */
typedef struct {
    char *path;
    unsigned size;
    long mtime;
} trim_item_t;

static int trim_cmp(const void *a, const void *b) {
    long ma = ((const trim_item_t *)a)->mtime, mb = ((const trim_item_t *)b)->mtime;
    return ma < mb ? -1 : ma > mb ? 1 : 0;
}

static void trim(void) {
    unsigned long long cap = (unsigned long long)(512u << stream_cache(0)) << 20;
    unsigned long long total = 0;
    trim_item_t *items = 0;
    unsigned n = 0, cap_n = 0;
    int oom = 0;
    char path[300];
    unsigned st[36];
    void *d = opendir(TIDAL_DIR);
    for (struct dirent *e; d && (e = readdir(d));) {
        if (e->d_name[0] == '.' || strstr(e->d_name, ".tmp")) continue;
        tk_snprintf(path, sizeof path, TIDAL_DIR "/%s", e->d_name);
        if (__xstat(3, path, st)) continue;
        total += st[12];
        if (n == cap_n) {
            unsigned next = cap_n ? cap_n * 2 : 64;
            trim_item_t *p = realloc(items, next * sizeof *items);
            if (!p) {
                oom = 1;
                break;
            }
            items = p;
            cap_n = next;
        }
        char *dup = strdup(path);
        if (!dup) {
            oom = 1;
            break;
        }
        items[n++] = (trim_item_t){ dup, st[12], (long)st[16] };
    }
    if (d) closedir(d);
    if (!oom && total > cap) {
        if (n > 1) qsort(items, n, sizeof *items, trim_cmp);
        pthread_mutex_lock(td.lock);
        int all_on = td.all != 0;
        unsigned since = td.since;
        pthread_mutex_unlock(td.lock);
        for (unsigned i = 0; total > cap && i < n; ++i) {
            if (all_on && since && (unsigned)items[i].mtime >= since) {
                pthread_mutex_lock(td.lock);
                td.full = 1;
                pthread_mutex_unlock(td.lock);
                break;
            }
            if (unlink(items[i].path))
                break; /* a read-only card must not trap the download worker */
            total = total > items[i].size ? total - items[i].size : 0;
        }
    }
    for (unsigned i = 0; i < n; ++i) free(items[i].path);
    free(items);
}

/* Stops the transfer once another track starts (tidal_play counts each) or the player has stayed
 * stopped for TIDAL_STOP_MS: a skip drops the copy within a second, a Stop within a few, as
 * radio.c's fetch_progress. ponytail: Stop is inferred from stock's play status, not signalled, so
 * a stream that sits stopped longer than that before it plays drops its copy too. Hook stock's stop
 * if that bites. */
static int progress(void *stopped_at, long long a, long long b, long long c, long long d) {
    unsigned *at = stopped_at,
             now = (unsigned)now_ms(); /* low 32 bits: the difference below wraps safely */
    if (at[1]) return !td.all;   /* Download All's: nothing played stops it, only its own end */
    if (mclGetPlayStatus() != 1) /* 1 stopped */
        *at = 0;
    else if (!*at)
        *at = now | 1; /* 0 is not stopped */
    return td.gen != td.want || (*at && (int)(now - *at) >= TIDAL_STOP_MS);
}

/* path on the card, synced (a folder: the names in it); 0 when it can't be opened or synced. */
static int synced(const char *path) {
    void *f = fopen(path, "r");
    int ok = f && !fsync(fileno(f));
    if (f) fclose(f);
    return ok;
}

/* tmp remuxed by stock ffmpeg with the queue row's tags and, into a FLAC, its cover: Tidal's files
 * carry none, so played from the card (Tidal Downloads) a copy showed Unknown Artist and no art.
 * The remux is synced before it replaces tmp, as tmp was. On any failure, a sync too, tmp stays as
 * downloaded. ponytail: no cover in an .m4a, as ffmpeg 4.2's mp4 muxer writes none; the remux
 * rewrites the whole file once more on the card. */
static void tag(const char *tmp, char (*tags)[TIDAL_TAG], int pic) {
    char out[sizeof td.path + 12];
    int flac = strstr(tmp, ".flac.tmp") != 0;
    tk_snprintf(out, sizeof out, "%s.tag.tmp", tmp);
    int pid = fork();
    if (pid < 0) return;
    if (!pid) {
        child_oom_first();
        if (pic && flac)
            execl(TIDAL_FFMPEG, TIDAL_FFMPEG, "-nostdin", "-v", "quiet", "-i", tmp, "-i",
                  TIDAL_COVER, "-map", "0:a", "-map", "1:v", "-disposition:v", "attached_pic", "-c",
                  "copy", "-metadata", tags[0], "-metadata", tags[1], "-metadata", tags[2], "-f",
                  "flac", "-y", out, (char *)0);
        else
            execl(TIDAL_FFMPEG, TIDAL_FFMPEG, "-nostdin", "-v", "quiet", "-i", tmp, "-map", "0:a",
                  "-c", "copy", "-metadata", tags[0], "-metadata", tags[1], "-metadata", tags[2],
                  "-f", flac ? "flac" : "ipod", "-y", out, (char *)0);
        child_exit(127);
    }
    pthread_mutex_lock(td.lock);
    td_tag_pid = pid;
    pthread_mutex_unlock(td.lock);
    unsigned left = TIDAL_TAG_MS; /* a hung remux is killed: a failure, as any */
    int reaped = ff_reap(pid, &left);
    pthread_mutex_lock(td.lock);
    td_tag_pid = 0;
    pthread_mutex_unlock(td.lock);
    if (!reaped && file_size(out) > 0 && synced(out) && !rename(out, tmp)) return;
    if (!access(out, 0)) unlink(out);
}

/* Downloads tidal_play's job, then the job a track started meanwhile left, until none waits. */
static void *download(void *unused) {
    char url[sizeof td.url], path[sizeof td.path], tmp[sizeof td.path + 4], tags[3][TIDAL_TAG],
        cover[sizeof td.cover];
    for (;;) {
        pthread_mutex_lock(td.lock);
        /* a later track's start drops it, unless it is Download All's */
        int all = td.job_all, job = td.job && (all || td.job_gen == td.gen);
        unsigned cleared = td.cleared;
        td.busy = job, td.job = 0;
        if (job)
            memcpy(url, td.url, sizeof url), memcpy(path, td.path, sizeof path),
                td.want = td.job_gen;
        if (job) memcpy(tags, td.tags, sizeof tags), memcpy(cover, td.cover, sizeof cover);
        pthread_mutex_unlock(td.lock);
        if (!job) return 0;
        /* now, while it's there: stock removes a page's covers as another opens */
        int pic = *cover == '/' && thumb(cover, TIDAL_COVER, 640, 640);
        tk_snprintf(tmp, sizeof tmp, "%s.tmp", path);
        unsigned stopped_at[2] = { 0, (unsigned)all };
        long code = 0;
        int ok = 0;
        void *f = fopen(tmp, "wb"), *c = f ? curl_easy_init() : 0;
        if (c) {
            curl_easy_setopt(c, 10002, url);        /* CURLOPT_URL */
            curl_easy_setopt(c, 20011, curl_save);  /* WRITEFUNCTION */
            curl_easy_setopt(c, 10001, f);          /* WRITEDATA */
            curl_easy_setopt(c, 99, 1L);            /* NOSIGNAL: off the UI thread */
            curl_easy_setopt(c, 52, 1L);            /* FOLLOWLOCATION */
            curl_easy_setopt(c, 78, 15L);           /* CONNECTTIMEOUT */
            curl_easy_setopt(c, 19, 1024L);         /* LOW_SPEED_LIMIT: a stalled transfer ends, */
            curl_easy_setopt(c, 20, 30L);           /* LOW_SPEED_TIME   so busy always clears */
            curl_easy_setopt(c, 20219, progress);   /* XFERINFOFUNCTION */
            curl_easy_setopt(c, 10057, stopped_at); /* XFERINFODATA */
            curl_easy_setopt(c, 43, 0L);            /* NOPROGRESS off, for it */
            /* Tidal's CDN roots are not in the firmware's bundle; hciplayer streams the same URL
             * unverified (ffmpeg's tls_verify=0), so the copy is trusted exactly as the stream is.
             */
            curl_easy_setopt(c, 64, 0L); /* SSL_VERIFYPEER */
            curl_easy_setopt(c, 81, 0L); /* SSL_VERIFYHOST */
            ok = !curl_easy_perform(c) && !curl_easy_getinfo(c, 0x200002, &code) &&
                 code == 200; /* RESPONSE_CODE */
            curl_easy_cleanup(c);
        }
        if (f) {
            ok = ok && !fflush(f) && !fsync(fileno(f)) && !ferror(f);
            ok = !fclose(f) && ok;
        }
        if (ok) {
            pthread_mutex_lock(td.lock);
            int alive = cleared == td.cleared && (all ? td.all != 0 : td.gen == td.want);
            pthread_mutex_unlock(td.lock);
            if (!alive) ok = 0;
        }
        if (ok && tags[0][6]) tag(tmp, tags, pic); /* a title past "title=": a queue row named it */
        pthread_mutex_lock(td.lock); /* a Clear All or cancel since the job began drops it */
        int alive = cleared == td.cleared && (all ? td.all != 0 : td.gen == td.want);
        ok = ok && alive && !rename(tmp, path);
        if (ok && all && td.all) run_song_locked(path);
        pthread_mutex_unlock(td.lock);
        /* The rename onto the card: FAT gives the new name its size and first cluster only when the
         * file is written back, so the folder's sync alone would leave it there at 0 bytes. Neither
         * result changes what is kept: the data was synced before the rename. */
        if (ok)
            synced(TIDAL_DIR), synced(path), trim();
        else
            unlink(tmp);
    }
}

/* key's cached file with ext in path (n bytes): "<key><ext>", or named as tidal_name names it.
 * ext "": with either extension, a .tmp aside (tidal_poll, which knows none yet). */
static int cached(const char *key, const char *ext, char *path, unsigned n) {
    unsigned k = strlen(key), e = strlen(ext), found = 0;
    void *d = opendir(TIDAL_DIR);
    for (struct dirent *f; d && !found && (f = readdir(d));) {
        unsigned len = strlen(f->d_name);
        found = len >= k + e && !memcmp(f->d_name, key, k) &&
                (f->d_name[k] == ' ' || len == k + e || (!e && f->d_name[k] == '.')) &&
                !strcmp(f->d_name + len - e, ext) && (e || !strstr(f->d_name, ".tmp")) &&
                sizeof TIDAL_DIR + len < n;
        if (found) tk_snprintf(path, n, TIDAL_DIR "/%s", f->d_name);
    }
    if (d) closedir(d);
    return found;
}

/* Download All's songs go, under td.lock on the UI thread: its transfer ends (progress), and a
 * song it still has with stock's thread (td.asked) comes back to no job. */
static void all_drop(void) {
    if (td.all) deque_destroy(td.all);
    td.all = 0;
}

/* Tidal Downloads' Clear All Downloads: every file in TIDAL_DIR, finished copies and .tmp ones;
 * .cache-size (a dot file, as trim and cached skip them) stays. There is no index: the list is the
 * folder. Under td.lock, with cleared counted: a download running or queued now renames nothing
 * into place after (download() checks cleared under the lock), and its .tmp is gone. A play after
 * caches as ever. Download All ends with it, untold. ponytail: on the UI thread, holding the lock,
 * a moment for a full 8 GB cache. */
void tidal_clear(void) {
    char path[300];
    pthread_mutex_lock(td.lock);
    ++td.cleared, td.job = 0, ++td.gen; /* gen: the running transfer stops (progress) */
    all_drop();
    void *d = opendir(TIDAL_DIR);
    for (struct dirent *e; d && (e = readdir(d));)
        if (e->d_name[0] != '.')
            tk_snprintf(path, sizeof path, TIDAL_DIR "/%s", e->d_name), unlink(path);
    if (d) closedir(d);
    pthread_mutex_unlock(td.lock);
}

/* The player started on url, unless the song is Download All's, which is only saved; whether it
 * is. */
static int started(const char *url, int all) {
    if (!all) stock_tidal_trampoline(url);
    return all;
}

/* The stream thread's answer for the song id: url, or "" for none, as the build has it call here
 * even then (TIDAL_NO_URL). Returns 1 for a song Download All asked for (tidal_poll), which
 * tidal_start keeps from the thread's ending; reply is the thread's first reply's file. */
int tidal_play(const char *url, const char *id, const char *reply) {
    char ext[8], key[64], name[256], path[sizeof td.path];
    pthread_mutex_lock(td.lock);
    /* all: the song tidal_poll asked for. mine: and no song to play was asked for since
     * (ringnav_tidal_track's dropped), and it is still the song Download All has reached. An ask
     * dropped before the thread took it is over at the thread's next answer, this one. */
    int all = id && *td.asked && !strcmp(id, td.asked), mine = all && !td.dropped, start = 0;
    if (all || td.dropped) *td.asked = 0, td.dropped = 0;
    /* The thread's favourites check (tidalCheckIsUserFavorites, 0x4873f4) was of this song: the
     * heart is the playing one's again. Its reply file and its flag, which the ending passed over
     * would have seen to, go here; a song to play asked for since keeps the flag it set. */
    if (all) isFav_playing = td.fav, unlink(reply);
    if (mine) tidalfurlstart = 0;
    mine = mine && td.all && td.at < (unsigned)deque_size(td.all) &&
           !strcmp(id, P(deque_at(td.all, td.at), REC_TIDAL_ID));
    if (mine && (!url || !*url)) td.tried = 1;
    pthread_mutex_unlock(td.lock);
    /* no URL: nothing to start, as stock, which made no call; or Download All's no longer */
    if (!url || !*url || all != mine) return all;
    if (!all) {
        headset_manual();
        /* another track: cancels the download of the one before */
        pthread_mutex_lock(td.lock);
        if (!id || strcmp(id, td.id)) ++td.gen;
        pthread_mutex_unlock(td.lock);
    }
    int level = I(tidalStreamingLevelNow, 0);
    if (!id || !*id || strstr(id, "/") || strlen(id) > 40 || !tidal_ext(url, ext, sizeof ext)) {
        if (all) {
            pthread_mutex_lock(td.lock);
            td.tried = 1;
            pthread_mutex_unlock(td.lock);
        }
        return started(url, all);
    }
    /* AAC comes in an .mp4, which stock's file lists skip: kept as .m4a, so Tidal Downloads lists
     * it. */
    if (!strcmp(ext, ".mp4")) memcpy(ext, ".m4a", 5);
    /* Keyed by quality too, so a higher Streaming quality never gets a lower one's copy. */
    tk_snprintf(key, sizeof key, "%s-%d", id, level);
    if (cached(key, ext, path, sizeof path)) return started(path, all);
    /* One download at a time: while a skipped track's is still ending, this one waits as the job
     * its loop takes next; while this track's own runs (a re-fetch of its URL), nothing changes.
     * Download All's song waits for no other: tidal_poll asks for it again once none runs. */
    pthread_mutex_lock(td.lock);
    void *q = all ? td.all : P(mcl_pdeqplaylist, 0);
    if ((all ? q && !td.busy : !td.busy || td.want != td.gen) && strlen(url) < sizeof td.url &&
        (mkdir(TIDAL_DIR, 0755), card_space(TIDAL_DIR))) {
        /* The queue record this id came from (as get_tidal_trackurl finds it), or Download All's
         * copy of it, names the file. ponytail: read off the UI thread, as stock's URL thread reads
         * it; copied at once. */
        const char *title = 0, *artist = 0, *album = 0, *cover = 0;
        for (unsigned i = 0, n = q ? deque_size(q) : 0; i < n && !title; ++i) {
            void *r = deque_at(q, i);
            if (r && P(r, REC_TIDAL_ID) && !strcmp(P(r, REC_TIDAL_ID), id))
                title = P(r, REC_TITLE) ? P(r, REC_TITLE) : "", artist = P(r, REC_ARTIST),
                album = P(r, REC_ALBUM), cover = P(r, REC_COVER);
        }
        /* The download writes it as .tmp and the remux as .tmp.tag.tmp beside it, so all three fit
         * the 255 a name on the card may have (FAT's and exFAT's limit). ponytail: a copy an older
         * version saved untagged under a longer name (no room for the remux's) is still found by
         * its <id>-<quality> prefix and stays untagged, and a .tmp it left at a power-off under a
         * longer name is no longer overwritten (the new name differs; trim skips .tmp names), both
         * until Clear All Downloads. */
        tidal_name(name, sizeof name - (sizeof ".tmp.tag.tmp" - 1), key, artist, title, ext);
        tk_snprintf(td.tags[0], TIDAL_TAG, "title=%s", title ? title : "");
        tk_snprintf(td.tags[1], TIDAL_TAG, "artist=%s", artist ? artist : "");
        tk_snprintf(td.tags[2], TIDAL_TAG, "album=%s", album ? album : "");
        tk_snprintf(td.cover, sizeof td.cover, "%s", cover ? cover : "");
        tk_snprintf(td.id, sizeof td.id, "%s", id);
        tk_snprintf(td.url, sizeof td.url, "%s", url);
        tk_snprintf(td.path, sizeof td.path, TIDAL_DIR "/%s", name);
        td.job_gen = td.gen, td.job = 1, td.job_all = all;
        if (all) td.tried = 1; /* with busy: tidal_poll reads tried first */
        start = !td.busy, td.busy = 1;
    }
    pthread_mutex_unlock(td.lock);
    if (start && pthread_create(&td.thread, 0, download, 0)) {
        pthread_mutex_lock(td.lock);
        td.busy = td.job = 0;
        pthread_mutex_unlock(td.lock);
    } else if (start)
        pthread_detach(td.thread);
    return started(url, all);
}

/* Stock's stream thread (docs/internals.md#tidal-cache) and Baidu's both polled a flag every 10 ms
 * from power-on. Now each parks on a semaphore with no timer: only get_tidal_trackurl sets Tidal's
 * flag, and ringnav_tidal_track posts once it has, so the thread wakes per track asked for and
 * parks again after it. A post never gets lost (it counts), so one made mid-fetch only adds a pass.
 * Baidu's is never posted, so it parks for good. A zeroed sem_t is a semaphore at 0. */
static unsigned stream_gate[8], baidu_gate[8];

int ringnav_tidal_poll(unsigned us) { return sem_wait(stream_gate); }
int ringnav_baidu_poll(unsigned us) { return sem_wait(baidu_gate); }

/* Tidal track lists (docs/internals.md#tidal-track-lists): stock's playlist, album and
 * favourite-tracks threads each fetch one page of stTidalTracks (total, limit 50, offset, deque)
 * into /tmp/tidal_<thread>, which the page parses once the done flag is 2; the build drops their
 * done store, so each runs here once per page, parsed here, until the list is whole. The page then
 * parses an empty reply, so the last page isn't added twice. A page that adds nothing (a failed
 * request) or an offset moved under it (the page opened again, which resets it) ends the run; a
 * failed first page is left for the page's own parse, as stock. ponytail: TIDAL_MAX_TRACKS caps a
 * list at 40 requests, the wait before it shows; raise it if long lists load quickly enough. */
#define TIDAL_MAX_TRACKS 2000
extern int stock_tidalplaylist_trampoline(void *id);
extern int stock_tidalalbum_trampoline(void *id);
extern int stock_tidalfavs_trampoline(void *offset);

static void tidal_pages(int (*page)(void *), int (*parse)(const char *), void *arg, int offset,
                        int by_offset) {
    int *t = (int *)stTidalTracks;
    char path[32];
    snprintf(path, sizeof path, "/tmp/tidal_%u", (unsigned)pthread_self());
    unsigned first = P(t, 12) ? deque_size(P(t, 12)) : 0;
    for (unsigned had = first;;) {
        unlink(path); /* a failed request must not leave the last page to parse again */
        page(by_offset ? (void *)(long)offset : arg);
        unsigned n = parse(path) > 0 && P(t, 12) ? deque_size(P(t, 12)) : 0;
        if (n <= had && had == first) return;
        if (n <= had || t[1] <= 0 || offset + t[1] >= t[0] || n >= TIDAL_MAX_TRACKS ||
            t[2] != offset) {
            void *f = fopen(path, "w");
            if (f) fputs("{\"items\":[]}", f), fclose(f);
            return;
        }
        had = n, t[2] = offset += t[1];
    }
}

int ringnav_tidal_playlist(void *id) {
    tidal_pages(stock_tidalplaylist_trampoline, parseTidalPlaylistDetailJson, id,
                I(stTidalTracks, 8), 0);
    tidal_albuminfo_thread_run = 2;
    return 0;
}
int ringnav_tidal_album(void *id) {
    tidal_pages(stock_tidalalbum_trampoline, parseTidalAlbumDetailJson, id, I(stTidalTracks, 8), 0);
    tidal_albuminfo_thread_run = 2;
    return 0;
}
/* My Collection's Tracks: stock pages these on a touch scroll to the list's end, which the wheel
 * evidently doesn't reach (inferred from #101, not traced); after the whole list stTidalTracks'
 * offset is the last page's, so that check finds no more. */
int ringnav_tidal_favs(void *offset) {
    tidal_pages(stock_tidalfavs_trampoline, parseTidalColTracksJson, 0, (int)(long)offset, 1);
    tidal_collection_thread_run = 2;
    return 0;
}

extern int stock_tidaltrack_trampoline(void *a, void *b, void *c, void *d);
/* get_tidal_trackurl: any Tidal track asked for (a queue restored at power-on, a pick in Now
 * Playing) wakes the stream thread, after stock has set its flag (0x484018). */
int ringnav_tidal_track(void *a, void *b, void *c, void *d) {
    /* A song to play comes before one Download All asked for: the fetch in flight's answer
     * tidal_play passes over (dropped), its flag is cleared, which stock raises again for its own
     * song (0x484018) and offline leaves down, so the thread doesn't fetch that song again, and
     * tidal_poll asks for nothing while stock sets up its own (starting), then for that song
     * again. ponytail: stock's curl_stop_httpget (0x506168) only sets a flag httpRequest never
     * reads, so the song to play waits for the fetch in flight, at most httpRequest's 7 s
     * timeout a request. */
    pthread_mutex_lock(td.lock);
    td.dropped = *td.asked != 0, td.starting = 1;
    if (*td.asked) tidalfurlstart = 0;
    pthread_mutex_unlock(td.lock);
    int ret = stock_tidaltrack_trampoline(a, b, c, d);
    pthread_mutex_lock(td.lock);
    td.starting = 0;
    pthread_mutex_unlock(td.lock);
    sem_post(stream_gate);
    return ret;
}

/* Download All (docs/internals.md#tidal-download-all) ends, on the UI thread: its count is told
 * once the screen is on (tidal_poll). */
static void all_end(void) {
    pthread_mutex_lock(td.lock);
    td.told = td.saved + 1, td.of = deque_size(td.all);
    td.full = td.full && td.at < td.of; /* a run that reached its last song wasn't stopped */
    all_drop();
    pthread_mutex_unlock(td.lock);
}

/* Stop Streaming Services (navigation.c sc_click). */
void tidal_all_stop(void) {
    if (td.all) all_end();
}

/* USB Storage takes the card (navigation.c ringnav_usbmode): every transfer ends, Download All's
 * first (so no answer queues it a job meanwhile), its count told later, then a played song's (gen,
 * progress), and its .tmp goes before stock's umount. ponytail: a download still in its ffmpeg tag
 * remux 3 s after USB Storage starts writes as USB takes the card: the remux, then its renames and
 * trim; kill the child if that bites. */
void tidal_card_away(void) {
    tidal_all_stop();
    pthread_mutex_lock(td.lock);
    ++td.gen, td.job = 0;
    int pid = td_tag_pid;
    pthread_mutex_unlock(td.lock);
    if (pid > 0) chapter_kill(pid, 9);
    for (unsigned start = time_now_ms();;) {
        pthread_mutex_lock(td.lock);
        int busy = td.busy;
        pid = td_tag_pid;
        pthread_mutex_unlock(td.lock);
        if (!busy || time_now_ms() - start >= 3000) break;
        if (pid > 0) chapter_kill(pid, 9);
        sleep_ms(50);
    }
}

/* Tidal Downloads' first row (library_lists.c): its caption in out. A press starts Download All on
 * the Tidal songs of the queue playing (0xf1, as get_tidal_trackurl's; a card app's ids are
 * "app:"), kept as a copy, so another queue played meanwhile changes nothing; or ends it. */
void tidal_all(int press, char *out, unsigned size) {
    void *q = I(MCL_TYPE, 0) == 0xf1 ? P(mcl_pdeqplaylist, 0) : 0;
    if (press && td.all)
        all_end();
    else if (press) {
        void *all = song_list();
        for (unsigned i = 0, n = q ? deque_size(q) : 0; i < n; ++i) {
            void *r = deque_at(q, i);
            const char *id = P(r, REC_TIDAL_ID);
            if (id && *id && strlen(id) < sizeof td.asked && !tk_str_start_with(id, "app:"))
                _deque_push_back(all, r);
        }
        pthread_mutex_lock(td.lock);
        if (deque_size(all))
            td.all = all, td.at = td.saved = td.idle = td.told = td.since = 0,
            td.tried = td.misses = td.full = 0;
        pthread_mutex_unlock(td.lock);
        if (!td.all) deque_destroy(all), toast(tr("Play a Tidal album or playlist first"));
        /* The folder, as tidal_play makes it before its card_space: tidal_poll's statfs of a
         * missing one fails, which reads as a full card and ends the run at once. */
        else
            mkdir(TIDAL_DIR, 0755);
    }
    unsigned n = td.all ? deque_size(td.all) : 0;
    if (n)
        tk_snprintf(out, size, tr("Downloading %u of %u. Press to stop"), td.at < n ? td.at + 1 : n,
                    n);
    else
        tk_snprintf(out, size, "%s", tr("Download Playing Songs"));
}

/* ringnav_sleep, every UI loop pass, paced to a second while Download All runs or has its count to
 * tell. It holds off standby and auto power-off (not the screen's), and while no download runs it
 * passes the songs already on the card at the Streaming quality (stock's thread caps it at 3, as
 * here) and those that had their answer and weren't saved, then has stock's stream thread fetch
 * the next one's URL as it does a song's to play: the id in tidalsongid under stock's mutex, its
 * flag, the thread woken. tidal_play takes the answer. It ends after the last song, three in a
 * row not saved (Wi-Fi or the sign-in gone), TIDAL_ALL_IDLE seconds with nothing saved or asked,
 * a full card, or Tidal Cache full of its own songs (td.full). ponytail: a directory pass for each
 * song passed, on the UI thread, at most 8 a second. */
#define TIDAL_ALL_IDLE 120
void tidal_poll(void) {
    if (!td.all && !td.told) return;
    unsigned now = (unsigned)time_now_ms();
    if (now - td.polled < 1000) return;
    td.polled = now;
    if (!td.all) {
        char s[160]; /* a sentence in any language */
        if (!g_backlight_status) return;
        /* td.full: the run's next song would have deleted one of its own (trim) */
        const char *fmt;
        if (td.full)
            fmt = td.of == 1 ? tr("Tidal Cache full: %u of %u song saved")
                             : tr("Tidal Cache full: %u of %u songs saved");
        else
            fmt = td.of == 1 ? tr("Downloaded %u of %u song") : tr("Downloaded %u of %u songs");
        tk_snprintf(s, sizeof s, fmt, td.told - 1, td.of);
        td.told = 0;
        toast(s);
        return;
    }
    reset_poweroptions_timer(1, 1, 0);
    pthread_mutex_lock(td.lock);
    int tried = td.tried, busy = td.busy; /* together: tidal_play sets both under td.lock */
    pthread_mutex_unlock(td.lock);
    if (busy) {
        td.idle = 0;
        return;
    }
    char key[64], path[300];
    unsigned n = deque_size(td.all), was = td.at;
    int level = I(tidalStreamingLevelNext, 0);
    const char *id = 0;
    for (unsigned steps = 0; !*td.asked && td.at < n && td.misses < 3;) {
        if (steps++ == 8) { /* the rest the next second: the UI thread never waits on many passes */
            id = 0;
            break;
        }
        id = P(deque_at(td.all, td.at), REC_TIDAL_ID);
        tk_snprintf(key, sizeof key, "%s-%d", id, level > 3 ? 3 : level);
        /* passed is the run's own too: trim keeps it (trim runs only after a whole transfer) */
        if (cached(key, "", path, sizeof path))
            run_song(path), ++td.saved, td.misses = 0;
        else if (tried)
            ++td.misses;
        else
            break;
        ++td.at, td.tried = tried = 0, td.idle = 0;
    }
    if (td.at >= n || td.misses >= 3 || (td.full && id) || ++td.idle > TIDAL_ALL_IDLE ||
        !card_space(TIDAL_DIR))
        all_end();
    if (!td.all || td.at != was) tidal_all_show();
    if (!td.all || *td.asked || !id) return;
    pthread_mutex_lock(td.lock);
    if (!td.busy && !td.starting && !tidalfurlstart && networkGetConnectStatus() > 0) {
        pthread_mutex_lock((void *)tidalmutex);
        tk_snprintf((char *)tidalsongid, 0x400, "%s", id);
        pthread_mutex_unlock((void *)tidalmutex);
        tk_snprintf(td.asked, sizeof td.asked, "%s", id);
        td.fav = isFav_playing;
        tidalfurlstart = 1;
        sem_post(stream_gate);
    }
    pthread_mutex_unlock(td.lock);
}

/* Smart Wi-Fi (smart_wifi.c smart_needed): a download in progress, or Download All between two,
 * keeps the radio on. */
int tidal_busy(void) {
    pthread_mutex_lock(td.lock);
    int b = td.busy || td.all;
    pthread_mutex_unlock(td.lock);
    return b;
}
#endif
