/* Scrobble upload (docs/internals.md#scrobbling): the card's .scrobbler.log goes to ListenBrainz
 * and Last.fm, with the accounts in /mnt/mmc/.scrobble.ini, on one pthread through demo's libcurl.
 * A batch leaves the log only once every configured service took it. */
#include "peq.h"
#ifndef PEQ_HOST
#include "stock.h"
#endif

#define LOG_FILE PEQ_ROOT "/mnt/mmc/.scrobbler.log"
#define INI_FILE PEQ_ROOT "/mnt/mmc/.scrobble.ini"
/* supplied by the firmware, no card setup; netupdate.c, radio.c and onlinematch.c verify by it too
 * (tls_easy): ISRG, GTS Root R4, DigiCert G2 and github.com's roots */
#define CA_FILE PEQ_ROOT "/etc/scrobble-ca.pem"
#define BATCH 50 /* Last.fm's limit; ListenBrainz takes 100 */
/* Rockbox's lastfm_scrobbler on this card: tags from its 2168-byte id3 buffer, a title from the
 * file name, the numbers */
#define LINE_BYTES 2560
#define BODY_MAX (384 << 10) /* 50 lines of LINE_BYTES, URL-encoded, and the names */
#define LOG_HEAD (1 << 20)   /* a window of the log: its whole lines; the rest waits for the next */
#define LB_URL "https://api.listenbrainz.org/1/submit-listens"
#define FM_URL "https://ws.audioscrobbler.com/2.0/"

enum { LB_TOKEN, FM_USER, FM_PASS, FM_KEY, FM_SECRET, FM_SK, CONFIG_N };
typedef struct {
    char *p;
    unsigned n, cap; /* n == cap: overflowed */
} buf_t;
typedef struct {
    char s[1024];
    unsigned n;
} reply_t;
typedef struct {
    char *artist, *album, *title, *length, *time;
} entry_t;
typedef struct {
    char name[16];
    const char *value;
} param_t;

static struct {
    unsigned lock[16]; /* a zeroed pthread mutex, 24 bytes on MIPS glibc */
    unsigned long thread;
    volatile int running, done, ok, sent;
    char cfg[CONFIG_N][256];
} up __attribute__((section(".scratch")));
static volatile int up_cancel __attribute__((section(".scratch")));

static const char header[] = "#AUDIOSCROBBLER/1.1\n#TZ/UTC\n#CLIENT/Q2 Pod\n";

/* Bit 0 ListenBrainz, bit 1 Last.fm: its API pair with a session key (SESSION_KEY, which
 * tools/lastfm_key.py puts in the password's place) or with the user and password that fetch one
 * at each upload. toolsReadConfig leaves the value alone for a missing file. */
static int read_config(char c[][256]) {
    static const char *const keys[] = { "TOKEN",   "USER",       "PASSWORD",
                                        "API_KEY", "API_SECRET", "SESSION_KEY" };
    for (int i = 0; i < CONFIG_N; i++) {
        c[i][0] = 0;
        toolsReadConfig(INI_FILE, i ? "LASTFM" : "LISTENBRAINZ", keys[i], c[i], "");
    }
    return (c[LB_TOKEN][0] != 0) |
           (c[FM_KEY][0] && c[FM_SECRET][0] && (c[FM_SK][0] || (c[FM_USER][0] && c[FM_PASS][0])))
               << 1;
}

/* The Library also offers linking with just the API pair, before an upload is possible. */
int scrobble_ready(int *linkable) {
    char c[CONFIG_N][256];
    int ready = read_config(c);
    if (linkable) *linkable = c[FM_KEY][0] && c[FM_SECRET][0];
    return ready;
}

/* [SCROBBLE] key's number, 0 when missing. PERCENT: the share of a song heard that logs a listen
 * (navigation.c's resume_poll). */
int scrobble_value(const char *key) {
    char v[256] = "";
    toolsReadConfig(INI_FILE, "SCROBBLE", key, v, "");
    return atoi(v);
}

/* [SCROBBLE] key=1, off unless 1. ALBUM_ARTIST: listens log the album artist in place of the
 * artist, for tags whose artist carries "feat." guests. AUTO: uploads start by themselves
 * (scrobble_ui.c's scrobble_auto). */
int scrobble_flag(const char *key) { return scrobble_value(key) == 1; }

/* The UI thread's listen; the upload's rewrite holds the same lock. 0 when the card didn't take
 * it whole: the log is cut back to what it was (or removed, if this was its start), so no torn
 * line joins the next listen. Cut after the close, which may still write the buffer's rest. */
int scrobble_append(const char *line, unsigned n) {
    pthread_mutex_lock(up.lock);
    int fresh = access(LOG_FILE, 0) != 0;
    void *f = fopen(LOG_FILE, "ab");
    long at = f && !fseek(f, 0, 2) ? ftell(f) : -1;
    int ok = at >= 0 && (!fresh || fwrite(header, sizeof header - 1, 1, f) == 1) &&
             fwrite(line, n, 1, f) == 1;
    if (f && fclose(f)) ok = 0;
    if (!ok && fresh)
        unlink(LOG_FILE); /* a headerless log would stay so */
    else if (!ok && at >= 0 && (f = fopen(LOG_FILE, "r+b"))) {
        /* ponytail: a failed cut leaves the torn line, which the next listen joins */
        if (ftruncate(fileno(f), at)) {}
        fclose(f);
    }
    pthread_mutex_unlock(up.lock);
    return ok;
}

/* path's bytes in a calloc'd buffer of *size + 1 (NUL-terminated), or 0 and *size 0 when it can't
 * be opened or read or holds over max bytes. Shared with navigation.c. */
void *read_all(const char *path, unsigned max, unsigned *size) {
    void *f = fopen(path, "rb");
    char *p = 0;
    long n = f && !fseek(f, 0, 2) ? ftell(f) : -1;
    if (n >= 0 && (unsigned long)n <= max && !fseek(f, 0, 0) && (p = calloc(1, (unsigned)n + 1)) &&
        fread(p, 1, (unsigned)n, f) != (unsigned)n) {
        free(p);
        p = 0;
    }
    if (f) fclose(f);
    *size = p ? (unsigned)n : 0;
    return p;
}

/* path's bytes from offset, at most max, NUL-terminated (a file longer than max is no failure).
 * Sets *err to 1 on open/seek/alloc/read errors (distinguished from clean EOF). */
static char *read_head_at(const char *path, unsigned offset, unsigned max, unsigned *size,
                          int *err) {
    *size = 0;
    if (err) *err = 0;
    void *f = fopen(path, "rb");
    if (!f) {
        if (err && !access(path, 0)) *err = 1;
        return 0;
    }
    long n = !fseek(f, 0, 2) ? ftell(f) : -1;
    if (n < 0) {
        fclose(f);
        if (err) *err = 1;
        return 0;
    }
    if ((unsigned long)n <= offset) {
        fclose(f);
        return 0;
    }
    unsigned long left = (unsigned long)n - offset;
    unsigned want = left > max ? max : (unsigned)left;
    char *p = !fseek(f, (long)offset, 0) ? calloc(1, want + 1) : 0;
    if (!p) {
        fclose(f);
        if (err) *err = 1;
        return 0;
    }
    unsigned got = (unsigned)fread(p, 1, want, f);
    if (got < want && ferror(f)) {
        free(p);
        fclose(f);
        if (err) *err = 1;
        return 0;
    }
    *size = got;
    fclose(f);
    return p;
}

/* mode 0 raw, 1 URL-encoded, 2 a JSON string's contents (control bytes become spaces). */
static void put(buf_t *b, const char *s, int mode) {
    static const char hex[] = "0123456789ABCDEF";
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        char e[3] = { (char)c };
        unsigned k = 1;
        if (mode == 1 && !((c | 32) >= 'a' && (c | 32) <= 'z') && !(c >= '0' && c <= '9') &&
            c != '-' && c != '_' && c != '.' && c != '~')
            e[0] = '%', e[1] = hex[c >> 4], e[2] = hex[c & 15], k = 3;
        else if (mode == 2 && (c == '"' || c == '\\'))
            e[0] = '\\', e[1] = (char)c, k = 2;
        else if (mode == 2 && c < 32)
            e[0] = ' ';
        if (b->n + k >= b->cap) {
            b->n = b->cap;
            return;
        }
        for (unsigned i = 0; i < k; i++) b->p[b->n++] = e[i];
        b->p[b->n] = 0;
    }
}

/* A line's time: 1 to 10 digits (a 32-bit time_t's), not all zero. The field goes raw into the
 * ListenBrainz JSON and Last.fm's form, so a damaged one (a byte of junk after the digits, which
 * atoi alone passed) would spoil the whole batch; such a line is skipped with the other junk. */
static int epoch(const char *s) {
    int nonzero = 0, n = 0;
    for (; *s; ++s, ++n) {
        if (*s < '0' || *s > '9') return 0;
        nonzero |= *s != '0';
    }
    return nonzero && n <= 10;
}

/* One Rockbox line: artist, album, title, track, length, rating, time, MusicBrainz ID. Only
 * listened (L) lines with an artist, a title and a time of digits (epoch) are scrobbled. The three
 * names are made UTF-8 first (utf8_mend): ListenBrainz refuses a body that isn't (400, so the batch
 * stayed and stopped every upload after it), and Last.fm's signature must cover what is sent. A tag
 * stock cut inside a character (it keeps 255 bytes) loses that character's bytes. */
static int parse(char *line, entry_t *e) {
    char *f[8] = { line };
    int n = 1;
    if (strlen(line) > LINE_BYTES) return 0; /* would overrun BODY_MAX, and block every upload */
    for (char *s = line; *s && n < 8; s++)
        if (*s == '\t') *s = 0, f[n++] = s + 1;
    e->artist = f[0], e->album = f[1], e->title = f[2], e->length = f[4], e->time = f[6];
    if (n < 7) return 0;
    utf8_mend(f[0]), utf8_mend(f[1]), utf8_mend(f[2]);
    return *f[0] && *f[2] && f[5][0] == 'L' && epoch(f[6]);
}

static unsigned got(const char *data, unsigned size, unsigned n, void *ctx) {
    reply_t *r = ctx;
    for (unsigned i = 0; i < size * n && r->n < sizeof r->s - 1; i++) r->s[r->n++] = data[i];
    r->s[r->n] = 0;
    return size * n;
}

/* A libcurl handle for url, verified against CA_FILE without date checks (tls_untimed), with no
 * signals (off the UI thread) and these timeouts in seconds; timeout_s 0 sets none. 0 when curl
 * can't make one. */
void *tls_easy(const char *url, long connect_s, long timeout_s) {
    void *c = curl_easy_init();
    if (!c) return 0;
    curl_easy_setopt(c, 10002, url);                   /* CURLOPT_URL */
    curl_easy_setopt(c, 99, 1L);                       /* NOSIGNAL */
    curl_easy_setopt(c, 78, connect_s);                /* CONNECTTIMEOUT */
    if (timeout_s) curl_easy_setopt(c, 13, timeout_s); /* TIMEOUT */
    curl_easy_setopt(c, 10065, CA_FILE);               /* CAINFO */
    curl_easy_setopt(c, 64, 1L);                       /* SSL_VERIFYPEER */
    curl_easy_setopt(c, 81, 2L);                       /* SSL_VERIFYHOST */
    curl_easy_setopt(c, 20108, tls_untimed);           /* SSL_CTX_FUNCTION: no date checks */
    return c;
}

/* POST body; the HTTP status, 0 when no reply. Credentials are sent only over verified TLS;
 * the firmware's CA bundle supplies roots missing from the stock image. When keep is non-NULL, the
 * easy handle is reused across batches to keep TCP/TLS sessions warm. */
static long post(const char *url, const char *body, const char *auth, reply_t *r, void **keep) {
    void *c = keep && *keep ? *keep : tls_easy(url, 15, 60), *h = 0;
    long code = 0;
    if (!c) return 0;
    if (keep) *keep = c;
    if (auth) {
        void *h1 = curl_slist_append(0, auth);
        h = h1 ? curl_slist_append(h1, "Content-Type: application/json") : 0;
        if (!h) {
            if (h1) curl_slist_free_all(h1);
            if (!keep) curl_easy_cleanup(c);
            return 0;
        }
    }
    r->n = 0;
    r->s[0] = 0;
    curl_easy_setopt(c, 10002, url);                                  /* URL */
    curl_easy_setopt(c, 10015, body);                                 /* POSTFIELDS */
    curl_easy_setopt(c, 10023, h);                                    /* HTTPHEADER (0 clears) */
    curl_easy_setopt(c, 20011, got);                                  /* WRITEFUNCTION */
    curl_easy_setopt(c, 10001, r);                                    /* WRITEDATA */
    if (!curl_easy_perform(c)) curl_easy_getinfo(c, 0x200002, &code); /* RESPONSE_CODE */
    if (keep)
        curl_easy_setopt(c, 10023, (void *)0); /* clear before freeing header list */
    else
        curl_easy_cleanup(c);
    curl_slist_free_all(h);
    return code;
}

static int listenbrainz(const entry_t *e, int n, buf_t *b, reply_t *r, void **keep) {
    char auth[300];
    b->n = 0;
    put(b, "{\"listen_type\":\"import\",\"payload\":[", 0);
    for (int i = 0; i < n; i++) {
        put(b, i ? ",{\"listened_at\":" : "{\"listened_at\":", 0);
        put(b, e[i].time, 0);
        put(b, ",\"track_metadata\":{\"artist_name\":\"", 0);
        put(b, e[i].artist, 2);
        put(b, "\",\"track_name\":\"", 0);
        put(b, e[i].title, 2);
        if (*e[i].album) {
            put(b, "\",\"release_name\":\"", 0);
            put(b, e[i].album, 2);
        }
        put(b, "\",\"additional_info\":{\"submission_client\":\"Q2 Pod\"}}}", 0);
    }
    put(b, "]}", 0);
    tk_snprintf(auth, sizeof auth, "Authorization: Token %s", up.cfg[LB_TOKEN]);
    return b->n < b->cap && post(LB_URL, b->p, auth, r, keep) == 200;
}

static void add(param_t *p, int *n, const char *name, int i, const char *value) {
    if (!value || !*value) return;
    tk_snprintf(p[*n].name, sizeof p->name, i < 0 ? "%s" : "%s[%d]", name, i);
    p[(*n)++].value = value;
}

static int by_name(const void *a, const void *b) {
    return strcmp(((const param_t *)a)->name, ((const param_t *)b)->name);
}

/* A signed Last.fm call: api_sig is the MD5 of the sorted names and values, then the secret. */
static long signed_post(param_t *p, int n, buf_t *b, reply_t *r, const char *key,
                        const char *secret, void **keep) {
    unsigned ctx[32];
    unsigned char d[16];
    char sig[33];
    add(p, &n, "api_key", -1, key);
    qsort(p, (unsigned)n, sizeof *p, by_name);
    MD5_Init(ctx);
    b->n = 0;
    for (int i = 0; i < n; i++) {
        MD5_Update(ctx, p[i].name, strlen(p[i].name));
        MD5_Update(ctx, p[i].value, strlen(p[i].value));
        put(b, p[i].name, 1);
        put(b, "=", 0);
        put(b, p[i].value, 1);
        put(b, "&", 0);
    }
    MD5_Update(ctx, secret, strlen(secret));
    MD5_Final(d, ctx);
    for (int i = 0; i < 16; i++) tk_snprintf(sig + 2 * i, 3, "%02x", d[i]);
    put(b, "api_sig=", 0);
    put(b, sig, 0);
    put(b, "&format=json", 0);
    return b->n < b->cap ? post(FM_URL, b->p, 0, r, keep) : 0;
}

static int lastfm(param_t *p, int n, buf_t *b, reply_t *r, void **keep) {
    /* A refusal is {"message":...,"error":9}. Only the key counts: track.scrobble's reply echoes
     * each listen's names, and a name is JSON-escaped (a quote is \"), so none reads as "error":.
     * ponytail: rests on Last.fm's compact JSON (no space before the colon); parse the reply if
     * that changes. */
    return signed_post(p, n, b, r, up.cfg[FM_KEY], up.cfg[FM_SECRET], keep) == 200 &&
           !strstr(r->s, "\"error\":");
}

/* The link worker uses its own credentials while an upload can be running. Last.fm sends the
 * reason for a refused token in the response body, including on HTTP 403. */
int scrobble_auth(const char *key, const char *secret, const char *token, char *json,
                  unsigned cap) {
    char body[1024];
    buf_t b = { body, 0, sizeof body };
    reply_t r = { 0 };
    param_t p[3];
    int n = 0;
    add(p, &n, "method", -1, *token ? "auth.getSession" : "auth.getToken");
    add(p, &n, "token", -1, token);
    long status = signed_post(p, n, &b, &r, key, secret, 0);
    tk_snprintf(json, cap, "%s", r.s);
    return status == 200;
}

/* auth.getMobileSession: the session key for the batches, once per upload, when the file has
 * none: the one call that carries the password. */
static int session(char *sk, buf_t *b, reply_t *r, void **keep) {
    param_t p[5];
    int n = 0;
    add(p, &n, "method", -1, "auth.getMobileSession");
    add(p, &n, "username", -1, up.cfg[FM_USER]);
    add(p, &n, "password", -1, up.cfg[FM_PASS]);
    const char *k = lastfm(p, n, b, r, keep) ? strstr(r->s, "\"key\":\"") : 0;
    unsigned i = 0;
    for (; k && k[7 + i] && k[7 + i] != '"' && i < 63; i++) sk[i] = k[7 + i];
    sk[i] = 0;
    return i > 0;
}

static int scrobble_lastfm(const entry_t *e, int n, const char *sk, buf_t *b, reply_t *r,
                           void **keep) {
    param_t p[4 + 5 * BATCH];
    int m = 0;
    add(p, &m, "method", -1, "track.scrobble");
    add(p, &m, "sk", -1, sk);
    for (int i = 0; i < n; i++) {
        add(p, &m, "artist", i, e[i].artist);
        add(p, &m, "track", i, e[i].title);
        add(p, &m, "album", i, e[i].album);
        add(p, &m, "timestamp", i, e[i].time);
        if (epoch(e[i].length)) add(p, &m, "duration", i, e[i].length);
    }
    return lastfm(p, m, b, r, keep);
}

/* Moves the first done bytes' scrobbles to .sent and keeps the rest under the header. The log is
 * only appended to meanwhile, so those bytes are the ones uploaded. The new log is written first,
 * so a full card fails before .sent gains anything; .sent is synced before the rename drops them.
 * Streamed in 4 KiB chunks so large backlogs use constant memory and one rewrite. */
static int retire(unsigned done) {
    pthread_mutex_lock(up.lock);
    char chunk[4096];
    void *in = fopen(LOG_FILE, "rb");
    long total = in && !fseek(in, 0, 2) ? ftell(in) : -1;
    void *f =
        in && total >= (long)done && !fseek(in, (long)done, 0) ? fopen(LOG_FILE ".tmp", "wb") : 0;
    int ok = f != 0;
    if (f) {
        ok = fwrite(header, sizeof header - 1, 1, f) == 1;
        for (unsigned k; ok && (k = (unsigned)fread(chunk, 1, sizeof chunk, in));)
            ok = fwrite(chunk, k, 1, f) == 1;
        if (ferror(in) || fflush(f) || fsync(fileno(f))) ok = 0;
        if (fclose(f)) ok = 0;
    }
    void *sent = ok && !fseek(in, 0, 0) ? fopen(LOG_FILE ".sent", "ab") : 0;
    if (ok && !sent) ok = 0;
    unsigned rem = done;
    int at_bol = 1, skip = 0;
    while (ok && rem) {
        unsigned want = rem < sizeof chunk ? rem : (unsigned)sizeof chunk;
        unsigned nread = (unsigned)fread(chunk, 1, want, in);
        if (!nread || ferror(in)) {
            ok = 0;
            break;
        }
        rem -= nread;
        unsigned i = 0;
        while (ok && i < nread) {
            if (at_bol) {
                skip = chunk[i] == '#';
                at_bol = 0;
            }
            unsigned j = i;
            while (j < nread && chunk[j] != '\n') ++j;
            int has_nl = j < nread;
            if (has_nl) ++j;
            if (!skip && j > i && fwrite(chunk + i, j - i, 1, sent) != 1) ok = 0;
            if (has_nl) at_bol = 1;
            i = j;
        }
    }
    if (sent) {
        if (fflush(sent) || fsync(fileno(sent))) ok = 0;
        if (fclose(sent)) ok = 0;
    }
    if (in) fclose(in);
    if (ok) {
        ok = !rename(LOG_FILE ".tmp", LOG_FILE);
        if (ok) {
            void *lg = fopen(LOG_FILE, "rb"); /* FAT directory size + cluster flush */
            if (lg) fsync(fileno(lg)), fclose(lg);
            void *dir = fopen(PEQ_ROOT "/mnt/mmc", "r");
            if (dir) fsync(fileno(dir)), fclose(dir);
        }
    }
    if (!ok) unlink(LOG_FILE ".tmp"); /* a full card gets its room back */
    pthread_mutex_unlock(up.lock);
    return ok;
}

static void *worker(void *unused) {
    reply_t r;
    entry_t e[BATCH];
    char sk_buf[64] = "";
    const char *sk =
        up.cfg[FM_SK][0] ? up.cfg[FM_SK] : sk_buf; /* the file's key, else session()'s */
    unsigned size, total_done = 0;
    int lb = !!up.cfg[LB_TOKEN][0], fm = !!up.cfg[FM_KEY][0], sent = 0;
    buf_t b = { calloc(1, BODY_MAX), 0, BODY_MAX };
    int ok = b.p != 0;
    void *curl = 0;
    /* A window at a time, advancing total_done across LOG_HEAD windows and rewriting the log once
     * at the end (O(B) card writes instead of O(B^2) per-window rewrites). */
    for (int more = 1; ok && more && !up_cancel;) {
        unsigned done = 0;
        int rerr = 0;
        pthread_mutex_lock(up.lock);
        char *log = read_head_at(LOG_FILE, total_done, LOG_HEAD, &size, &rerr);
        pthread_mutex_unlock(up.lock);
        if (rerr) ok = 0;
        for (unsigned at = 0; ok && log && !up_cancel;) {
            int n = 0;
            while (n < BATCH && at < size) { /* complete lines only */
                unsigned j = at;
                while (j < size && log[j] != '\n') j++;
                if (j == size) break;
                log[j] = 0;
                if (log[at] != '#' && parse(log + at, &e[n])) n++;
                at = j + 1;
            }
            /* a cut line waits; in a full window, one longer than any real line is junk */
            if (!n) {
                done = size == LOG_HEAD && size - at > LINE_BYTES ? size : at;
                break;
            }
            ok = (!fm || *sk || session(sk_buf, &b, &r, &curl)) &&
                 (!lb || listenbrainz(e, n, &b, &r, &curl)) &&
                 (!fm || scrobble_lastfm(e, n, sk, &b, &r, &curl));
            if (ok) done = at, sent += n;
        }
        free(log);
        total_done += done;
        more = size == LOG_HEAD && done;
    }
    if (curl) curl_easy_cleanup(curl);
    if (total_done && !retire(total_done)) ok = 0;
    free(b.p);
    up.sent = sent;
    up.ok = ok;
    up.done = 1;
    return 0;
}

/* 1 started, 0 already running, -1 no thread, -2 awaiting Last.fm approval. */
int scrobble_start(void) {
    if (up.running) return 0;
    int on = read_config(up.cfg);
    /* A configured API pair awaiting approval keeps the backlog for both services. */
    if (!(on & 2) && up.cfg[FM_KEY][0] && up.cfg[FM_SECRET][0]) return -2;
    if (!on) return -1;
    if (!(on & 2)) up.cfg[FM_KEY][0] = 0; /* an incomplete Last.fm is off */
    up.done = 0;
    up_cancel = 0;
    if (pthread_create(&up.thread, 0, worker, 0)) return -1;
    up.running = 1;
    return 1;
}

/* USB storage takes the card (navigation.c ringnav_usbmode): stop any active upload and join its
 * worker thread before stock unmounts /mnt/mmc. */
void scrobble_stop(void) {
    if (!up.running) return;
    up_cancel = 1;
    pthread_join(up.thread, 0);
    up.running = 0;
}

/* Smart Wi-Fi (smart_wifi.c smart_needed): an upload in progress, the user's or the automatic one,
 * keeps the radio on. */
int scrobble_busy(void) { return up.running; }

/* 0 while running or idle; when it ends, 1 or -1 (a batch failed) once, with the scrobbles sent. */
int scrobble_poll(int *sent) {
    if (!up.running || !up.done) return 0;
    pthread_join(up.thread, 0);
    up.running = 0;
    *sent = up.sent;
    return up.ok ? 1 : -1;
}
