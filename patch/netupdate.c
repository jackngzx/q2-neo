/* Network Update (docs/internals.md#network-update): System Update's second row fetches the latest
 * Q2 Neo release from GitHub to the card's update.tar, then hands over to stock's TF card update.
 */
#include "peq.h"

/* Parse major.minor.patch numerically; 1 on exact match. */
static int parse_semver(const char *s, unsigned out[3]) {
    if (!s || !*s) return 0;
    for (int i = 0; i < 3; ++i) {
        unsigned v = 0, digits = 0;
        for (; *s >= '0' && *s <= '9'; ++s, ++digits) {
            if (v > 429496728u) return 0;
            v = v * 10u + (unsigned)(*s - '0');
        }
        if (!digits) return 0;
        out[i] = v;
        if (i < 2) {
            if (*s != '.') return 0;
            ++s;
        }
    }
    return *s == 0;
}

/* Numeric semver comparison (handles multi-digit components like 1.10.0 > 1.2.0); falls back to
 * strcmp for non-semver tags. */
int netupdate_ver_cmp(const char *a, const char *b) {
    unsigned va[3], vb[3];
    if (!parse_semver(a, va) || !parse_semver(b, vb)) return strcmp(a, b);
    for (int i = 0; i < 3; ++i)
        if (va[i] != vb[i]) return va[i] < vb[i] ? -1 : 1;
    return 0;
}

/* The tag in a releases/latest redirect, ".../releases/tag/1.3.4": what follows the last '/'. */
const char *netupdate_tag(const char *location) {
    const char *slash = location ? strrchr(location, '/') : 0;
    return slash && strstr(location, "/releases/tag/") && slash[1] ? slash + 1 : 0;
}

/* The value after key in json, past its colon; 0 if none. */
static const char *json_at(const char *json, const char *key) {
    const char *p = json ? strstr(json, key) : 0;
    if (!p) return 0;
    for (p += strlen(key); *p == ' ' || *p == ':'; ++p) {}
    return p;
}

/* The JSON string at p into out: none with escapes, which GitHub's tags, names and URLs lack. */
static int json_string(const char *p, char *out, unsigned n) {
    unsigned i = 0;
    if (!p || *p++ != '"') return 0;
    for (; p[i] && p[i] != '"' && p[i] != '\\' && i + 1 < n; ++i) out[i] = p[i];
    out[i] = 0;
    return i && p[i] == '"';
}

/* GitHub's release JSON: the asset called name, its size and its SHA-256 as 64 hex digits in sha
 * (65 bytes), from the asset's own "size" and "digest": "sha256:…", GitHub's record of the bytes
 * uploaded. 0 when any is missing or not before the asset's last key, so never the next asset's:
 * a release without digests (uploads before June 2025 have none) is not installed. */
int netupdate_asset(const char *json, const char *name, unsigned *size, char *sha) {
    char s[128] = "";
    for (const char *p = json_at(json, "\"assets\""); (p = json_at(p, "\"name\""));) {
        if (!json_string(p, s, sizeof s) || strcmp(s, name)) continue;
        const char *end = strstr(p, "\"browser_download_url\""), *z = json_at(p, "\"size\""),
                   *d = json_at(p, "\"digest\"");
        if (!end || !z || z > end || !d || d > end || !json_string(d, s, sizeof s)) return 0;
        /* NOLINTNEXTLINE(clang-analyzer-unix.cstring.UninitializedRead): strlen(s) is 71 */
        if (strlen(s) != 71 || memcmp(s, "sha256:", 7)) return 0;
        for (int i = 7; i < 71; ++i)
            if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
        unsigned val = 0, digits = 0;
        for (const char *q = z; *q >= '0' && *q <= '9'; ++q, ++digits) {
            if (val > 429496728u) return 0;
            val = val * 10u + (unsigned)(*q - '0');
        }
        if (!digits || !val) return 0;
        memcpy(sha, s + 7, 65);
        *size = val;
        return 1;
    }
    return 0;
}

#ifndef PEQ_HOST
#include "offsets.inc"
#include "stock.h"

/* path's SHA-256 as 64 hex digits in hex (65 bytes) and its bytes in *size, read back in SHA_CHUNK
 * pieces; 0 when it can't be read whole or *cancel becomes nonzero. */
#define SHA_CHUNK (1u << 14)
static int sha256_file(const char *path, char *hex, unsigned *size, const volatile int *cancel) {
    unsigned char *buf = calloc(1, SHA_CHUNK), digest[32] = { 0 };
    void *ctx = calloc(1, 128),
         *f = buf && ctx ? fopen(path, "rb") : 0; /* stock's sha256_t, 0x68 bytes */
    unsigned n = SHA_CHUNK, total = 0;
    if (f) tk_sha256_init(ctx);
    while (f && n == SHA_CHUNK && !(cancel && *cancel)) {
        total += n = fread(buf, 1, SHA_CHUNK, f);
        tk_sha256_hash(ctx, buf, n);
    }
    int ok = f && !(cancel && *cancel) && !ferror(f);
    if (f) fclose(f), tk_sha256_done(ctx, digest);
    free(buf);
    free(ctx);
    for (int i = 0; i < 64; ++i) hex[i] = "0123456789abcdef"[digest[i / 2] >> (i & 1 ? 0 : 4) & 15];
    hex[64] = 0;
    *size = total;
    return ok;
}
int netupdate_sha256(const char *path, char *hex, unsigned *size) {
    return sha256_file(path, hex, size, 0);
}

#define NU_REPO                                                                                    \
    "https://github.com/" Q2POD_REPO "/releases/latest" /* tools/build.py --update-repo */
#define NU_API "https://api.github.com/repos/" Q2POD_REPO "/releases/tags/"
#define NU_GET "https://github.com/" Q2POD_REPO "/releases/download/"
#define NU_ASSET "update.tar"
#define CARD PEQ_ROOT "/mnt/mmc"
#define NU_FILE "/mnt/mmc/update.tar"
#define NU_JSON "/tmp/q2-update.json"
#define NU_BATTERY 16 /* percent: under it, off a charger, stock's updater refuses to flash */
#define NU_TRIES 3    /* tries in a row that add nothing to the part, before a press gives up */
#define SH_RESERVE (64ull << 20) /* left free on the card beyond a download or what it unpacks */

enum { SH_OK, SH_SPACE, SH_CARD };

enum {
    NU_IDLE,
    NU_RUNNING,
    NU_DONE,
    NU_LATEST,
    NU_NET,
    NU_MISSING,
    NU_CARD,
    NU_CANCELLED,
    NU_BUSY,
    NU_SPACE,
    NU_BAD
};

static struct {
    unsigned long thread;
    volatile int state, cancel, percent; /* cancel, percent: progress()'s pair */
    volatile int stage; /* for the label: 1 the tar is coming, 2 it is read back, 3 between tries */
    volatile int base;  /* the percentage the part held when this try began */
    unsigned need;      /* NU_SPACE's MB */
    widget_t *label;    /* the row's label while System Update is open, for the percentage */
} nu __attribute__((section(".scratch")));

extern int stock_fwupdate_trampoline(widget_t *win, void *ctx);

/* The notice (netupdate_poll): with Wi-Fi on, now and then the latest release's tag, kept when it
 * is newer than this build; Home tells of it once a release and System Update's row names it. */
#define NU_TOLD "/mnt/data/q2-update.told" /* the tag Home last told of */
#define NU_POLL_MS 2000u
#define NU_EVERY_MS (24u * 60 * 60 * 1000) /* between checks that reached GitHub */
#define NU_AGAIN_MS (60u * 60 * 1000)      /* after one that didn't */

static struct {
    unsigned at, polled; /* time_now_ms of the last check and the last poll; 0 none */
    volatile int busy;   /* the check's thread runs: tag is its */
    int ok, read;        /* the last check reached GitHub; told is NU_TOLD's */
    char tag[16], told[16];
} nc __attribute__((section(".scratch")));

/* curl's WRITEFUNCTION into a FILE; tidal.c's too */
unsigned curl_save(const void *data, unsigned size, unsigned n, void *file) {
    return fwrite(data, size, n, file) * size;
}

/* xfer: a cancel flag followed by a percentage (nu.cancel, nu.percent). */
static int progress(void *xfer, long long total, long long now, long long c, long long d) {
    volatile int *x = xfer;
    if (total >= 1024)
        x[1] = (unsigned)(now >> 10) * 100 / (unsigned)(total >> 10); /* KB: 32-bit math */
    return x[0];
}

/* One transfer: the latest tag (url without asset, headers only, no redirect) or the asset to file,
 * from its byte `from` on (HTTP Range) when the file holds those before it. With xfer, curl's
 * progress calls read its cancel, a header-only request's too, so a press ends one that hangs
 * (connecting, or waiting for an answer) at once rather than at its timeout. curl's own code. With
 * keep (header-only requests alone: a download's options would stay set), the handle is *keep's,
 * made there if none, and stays there for the caller to clean up, so the next request goes on its
 * connection, or resumes its TLS session on a new one. */
static int fetch_on(void **keep, const char *url, void *file, char *tag, unsigned n, long *code,
                    volatile int *xfer, long from) {
    void *c = keep && *keep ? *keep : tls_easy(url, 15, file ? 0 : 30); /* header-only: 30 s */
    int err = 1;
    char *location = 0;
    if (!c) return 1;
    curl_easy_setopt(c, 10002, url);     /* URL: a kept handle has the last one */
    curl_easy_setopt(c, 10018, "Q2Neo"); /* USERAGENT */
    /* xfer is nu's, static, so the callback's pointer is good for every call */
    if (xfer) {
        curl_easy_setopt(c, 20219, progress); /* XFERINFOFUNCTION */
        curl_easy_setopt(c, 10057, xfer);     /* XFERINFODATA */
        curl_easy_setopt(c, 43, 0L);          /* NOPROGRESS off, for it */
    }
    if (file) {
        curl_easy_setopt(c, 52, 1L);           /* FOLLOWLOCATION: to the asset host */
        curl_easy_setopt(c, 20011, curl_save); /* WRITEFUNCTION */
        curl_easy_setopt(c, 10001, file);      /* WRITEDATA */
        curl_easy_setopt(c, 19, 1024L);        /* LOW_SPEED_LIMIT: a stalled transfer ends */
        curl_easy_setopt(c, 20, 30L);          /* LOW_SPEED_TIME */
        if (from) { /* RESUME_FROM: curl fails a reply that isn't the range */
            curl_easy_setopt(c, 21, from);
            curl_easy_setopt(
                c, 45, 1L); /* FAILONERROR: a 403/429/5xx keeps the part, not its error page */
        }
    } else {
        curl_easy_setopt(c, 44, 1L); /* NOBODY */
    }
    /* curl itself fails a body shorter than its Content-Length (PARTIAL_FILE). */
    err = curl_easy_perform(c);
    if (!err) err = curl_easy_getinfo(c, 0x200002, code);            /* RESPONSE_CODE */
    if (!err && tag && !curl_easy_getinfo(c, 0x10001f, &location)) { /* REDIRECT_URL */
        const char *t = netupdate_tag(location);
        tk_snprintf(tag, n, "%s", t ? t : "");
    }
    if (keep)
        *keep = c;
    else
        curl_easy_cleanup(c);
    return err;
}

/* url's body (1 MB at most) through the file tmp, NUL-terminated; 0 unless a whole 200. */
static char *get_by(const char *url, long *code, const char *tmp, volatile int *xfer) {
    unsigned n = 0;
    void *f = fopen(tmp, "wb");
    int err = !f || fetch_on(0, url, f, 0, 0, code, xfer, 0);
    err = (f && fclose(f)) || err;
    char *body = err || *code != 200 ? 0 : read_all(tmp, 1u << 20, &n);
    unlink(tmp);
    /* NOLINTNEXTLINE(clang-analyzer-security.ArrayBound): percent follows cancel in nu */
    xfer[1] = 0;
    return body;
}

/* SH_OK when the card has bytes and SH_RESERVE free; else SH_SPACE and *need the MB short. */
static int room(unsigned long long bytes, unsigned *need) {
    unsigned fs[32] = { 0 }; /* statfs, MIPS o32: f_bsize word 1, f_bavail word 7 */
    if (statfs(CARD, fs)) return SH_CARD;
    unsigned long long have = (unsigned long long)fs[7] * fs[1], want = bytes + SH_RESERVE;
    if (have >= want) return SH_OK;
    *need = (unsigned)((want - have + (1u << 20) - 1) >> 20);
    return SH_SPACE;
}

/* A press's work, to the state it ends in. The old update.tar stays until the new one is whole:
 * only a part of the release's size and SHA-256, as the card gives it back, is renamed over it. */
static int update(void) {
    char tag[64] = "", url[256], want[65], got[65];
    unsigned size = 0, n = 0;
    long code = 0;
    if (fetch_on(0, NU_REPO, 0, tag, sizeof tag, &code, &nu.cancel, 0) || code != 302 || !*tag)
        return nu.cancel ? NU_CANCELLED : NU_NET; /* a cancel ends this request itself */
    /* Numeric semver ordering: nothing older than this build, which stock's updater would flash.
     * Q2POD_TAG is empty in --dev builds, which take any tag. */
    if (*Q2POD_TAG && netupdate_ver_cmp(tag, Q2POD_TAG) <= 0) return NU_LATEST;
    if (nu.cancel) return NU_CANCELLED; /* pressed while checking, or the page was left */
    /* That tag's release, for what GitHub recorded of its update.tar; then the tar by the same tag,
     * so a release published meanwhile can't pair one's bytes with the other's digest. */
    if (snprintf(url, sizeof url, NU_API "%s", tag) >= (int)sizeof url) return NU_NET;
    char *json = get_by(url, &code, NU_JSON, &nu.cancel);
    int found = json != 0, listed = netupdate_asset(json, NU_ASSET, &size, want);
    free(json);
    if (nu.cancel) return NU_CANCELLED;
    if (!found) /* 60 unauthenticated API requests an hour */
        return code == 403 || code == 429 ? NU_BUSY : code == 404 ? NU_MISSING : NU_NET;
    if (!listed) return NU_MISSING;
    /* Room for the tar and for stock's unpacking of it beside it. ponytail: an old update.tar the
     * new one replaces isn't counted as room. */
    long held = file_size(NU_FILE ".part"); /* its bytes are already out of the free room */
    unsigned long long left = 2ull * size - (held < 0 || (unsigned long)held > size ? 0 : held);
    int r = card_mounted() ? room(left, &nu.need) : SH_CARD;
    if (r) return r == SH_SPACE ? NU_SPACE : NU_CARD;
    if (snprintf(url, sizeof url, NU_GET "%s/" NU_ASSET, tag) >= (int)sizeof url) return NU_NET;
    /* The tar, each try carrying on from what the part holds: a try before it in this press, or
     * what a lost connection, a power cut or leaving the page left on the card. A part already
     * whole is only read back. Whatever a part holds (an older release's start, a card's stale
     * blocks), the read-back alone decides. ponytail: a part of another release costs the rest of
     * this one's download before it is found damaged and deleted. */
    int state = NU_RUNNING, tries = 0;
    while (state == NU_RUNNING) {
        long have = file_size(NU_FILE ".part");
        if (have < 0 || (unsigned long)have > size) have = 0; /* none, or not this release's */
        if ((unsigned long)have == size) break;
        void *f = fopen(NU_FILE ".part", have ? "ab" : "wb");
        if (!f) return NU_CARD;
        nu.base = (int)((unsigned)(have >> 10) * 100 / ((size >> 10) + 1)); /* KB: 32-bit math */
        nu.percent = 0, nu.stage = 1;
        int err = fetch_on(0, url, f, 0, 0, &code, &nu.cancel, have), bad = ferror(f);
        bad =
            fflush(f) || fsync(fileno(f)) || bad; /* a part cut short too: it is carried on from */
        bad = fclose(f) || bad;
        if (nu.cancel)
            state = NU_CANCELLED;
        else if (bad)
            state = NU_CARD;
        else if (!err && code == (have ? 206 : 200))
            break;
        else if (!err && !have && code == 404)
            state = NU_MISSING;
        else {
            /* A reply that wasn't the range asked for (curl's RANGE_ERROR, or no 206) left the
             * part unusable: the next try starts it again. */
            if (!err || err == 33) unlink(NU_FILE ".part");
            tries = file_size(NU_FILE ".part") > have ? 0 : tries + 1;
            nu.stage = 3;
            for (int i = 0; tries < NU_TRIES && i < 50 && !nu.cancel; ++i) usleep(100000); /* 5 s */
            if (tries == NU_TRIES || nu.cancel) state = nu.cancel ? NU_CANCELLED : NU_NET;
        }
    }
    if (state == NU_RUNNING) {
        nu.stage = 2;
        state = !sha256_file(NU_FILE ".part", got, &n, &nu.cancel) ? NU_CARD
                : n != size || strcmp(got, want)                   ? NU_BAD
                                                                   : NU_DONE;
    }
    /* Read once, after the close and the check: a press while the card took the last bytes (the
     * fsync of the whole part, seconds on a slow card, the label at 100%) or gave them back is a
     * cancel too, not "Can't write". */
    if (nu.cancel) state = NU_CANCELLED;
    if (state == NU_DONE) {
        if (rename(NU_FILE ".part", NU_FILE)) {
            state = NU_CARD;
        } else {
            void *tar = fopen(NU_FILE, "rb"); /* FAT directory size + cluster flush */
            if (tar) fsync(fileno(tar)), fclose(tar);
            void *dir =
                fopen("/mnt/mmc", "r"); /* the rename's directory entry, before stock flashes */
            if (dir) fsync(fileno(dir)), fclose(dir);
        }
    }
    /* Kept for the next press to carry on from: what the network left, and what leaving the page
     * did (nu.cancel 2). A press's own cancel, a card error and a damaged part delete it. */
    if (state != NU_DONE && state != NU_NET && nu.cancel != 2) unlink(NU_FILE ".part");
    return state;
}

static void *worker(void *unused) {
    nu.state = update();
    return 0;
}

static void show(const char *text) {
    if (nu.label) widget_set_text_utf8(nu.label, text);
}

/* The row at rest: the newer release a check found, else its own name. */
static void named(void) {
    char s[96];
    if (!nc.busy && *nc.tag)
        tk_snprintf(s, sizeof s, tr("Update to %s"), nc.tag), show(s);
    else if (nu.label)
        widget_set_tr_text(nu.label, "update_online");
}

static int wait_done(const void *unused) {
    static const char *const said[] = {
        [NU_LATEST] = N_("Latest firmware installed"),
        [NU_NET] = N_("Can't reach GitHub"),
        [NU_MISSING] = N_("No update for this build"),
        [NU_CARD] = N_("Can't write to the card"),
        [NU_CANCELLED] = N_("Download cancelled"),
        [NU_BUSY] = N_("GitHub is busy, try later"),
        [NU_BAD] = N_("The download was damaged, try again"),
    };
    char s[112];
    if (nu.state == NU_RUNNING) {
        reset_poweroptions_timer(1, 1, 0); /* standby, auto power-off; not the screen's */
        int percent = nu.base + nu.percent * (100 - nu.base) / 100; /* of the whole tar */
        tk_snprintf(s, sizeof s, tr("Downloading %d%%"), percent);
        show(nu.cancel             ? tr("Cancelling…")
             : nu.stage == 3       ? tr("Reconnecting…")
             : nu.stage == 2       ? tr("Verifying…")
             : nu.stage && percent ? s
                                   : tr("Checking…"));
        return 8; /* RET_REPEAT */
    }
    if (nu.state == NU_IDLE) return 0; /* already stopped & joined by netupdate_stop() */
    pthread_join(nu.thread, 0);
    int state = nu.state;
    nu.state = NU_IDLE;
    if (state == NU_LATEST && !nc.busy) *nc.tag = 0; /* a press's answer is the newer */
    named();
    if (state == NU_SPACE)
        tk_snprintf(s, sizeof s, tr("Needs %u MB more space"), nu.need), toast(s);
    else if (state != NU_DONE)
        toast(tr(said[state]));
    else if (nu.label)
        fwupdate_tf(); /* stock's TF card update: its battery check and confirm */
    else
        toast(tr("Update downloaded: use TF card update"));
    return 0;
}

/* A second press cancels: the transfer ends at its next progress call. */
static int online_click(void *ctx, event_t *event) {
    if (nu.state == NU_RUNNING) {
        nu.cancel = 1;
        show(tr("Cancelling…"));
        /* NOLINTNEXTLINE(bugprone-branch-clone): empty, as need_link's below: each says why */
    } else if (nu.state != NU_IDLE) {
        /* ended, not yet joined by wait_done */
    } else if (I(g_power_capacity, 0) < NU_BATTERY && !g_usbdet_value) {
        /* before the download, as stock's updater after it */
        toast(tr("Charge the battery first"));
    } else if (!need_link(online_click, ctx)) {
        /* held for Smart Wi-Fi's link (a press while it waits takes its place), or none */
    } else {
        nu.cancel = nu.percent = nu.stage = nu.base = 0;
        nu.state = NU_RUNNING;
        if (pthread_create(&nu.thread, 0, worker, 0)) {
            nu.state = NU_IDLE;
            toast(tr("Can't start the download"));
        } else {
            show(tr("Checking…"));
            timer_add(wait_done, (void *)0, 500);
        }
    }
    return 0;
}

/* Leaving the page cancels: the card may be unmounted or shared over USB next. As 2, unless a press
 * cancelled already: the part, closed by then, stays for the next press to carry on from. */
static int label_gone(void *ctx, event_t *event) {
    if (nu.label == ctx) nu.label = 0, nu.cancel = nu.cancel ? nu.cancel : 2;
    return 0;
}

extern void pod_rows(widget_t *win, const char *view_name, int first, int n,
                     const char *const *icons);

/* systemset_fwupdate_page_init: stock's two rows (0x4c8660), each button named by its index, which
 * stock's click (0x4c84cc) reads with atoi: 0 TF card update, 1 Shanling's server. Renamed "2", the
 * second does nothing in stock's click and ours runs. */
int ringnav_fwupdate(widget_t *win, void *ctx) {
    static const char *const icons[] = { 0 };
    int result = stock_fwupdate_trampoline(win, ctx);
    widget_t *view = win ? widget_lookup(win, "scroll_view_fwupdate", 1) : (void *)0;
    widget_t *button = view && widget_count_children(view) == 2
                           ? widget_get_child(widget_get_child(view, 1), 0)
                           : 0;
    if (button) {
        widget_set_name(button, "2");
        widget_on(button, EVT_CLICK, online_click, 0);
        nu.label = widget_get_child(button, 0);
        widget_on(nu.label, EVT_DESTROY, label_gone, nu.label);
        if (nu.state == NU_RUNNING)
            show(tr("Downloading…"));
        else if (!nc.busy && *nc.tag)
            named(); /* else stock's name, as it built the row */
        pod_rows(win, "scroll_view_fwupdate", POD_REMIND_DAILY, 1, icons);
    }
    return result;
}

static void *nc_worker(void *unused) {
    char tag[64] = "";
    long code = 0;
    int ok = !fetch_on(0, NU_REPO, 0, tag, sizeof tag, &code, 0, 0) && code == 302 && *tag;
    if (ok)
        tk_snprintf(nc.tag, sizeof nc.tag, "%s", netupdate_ver_cmp(tag, Q2POD_TAG) > 0 ? tag : "");
    nc.ok = ok;
    nc.busy = 0;
    return 0;
}

/* power_poll: a release newer than this build told without a press. Only while Wi-Fi is on anyway
 * (Smart Wi-Fi's radio isn't woken for it), Network Update's header-only request for the latest tag
 * (no API request), a day apart, an hour after one that failed. Once a release, on Home with the
 * screen on; the tag is recorded first, so a toast missed isn't shown again. --dev builds have no
 * tag to compare and check nothing. System Update's Update Notifications Off checks nothing either,
 * and takes back a tag found: its row stops reading "Update to X". */
void netupdate_poll(void) {
    unsigned now = time_now_ms();
    unsigned long tid;
    char s[224];
    if (!*Q2POD_TAG) return;
    if (!pod_value(POD_REMIND_DAILY)) { /* not while a check thread owns the tag, as named() */
        if (!nc.busy) *nc.tag = 0, nc.at = 0; /* back On: check at once */
        return;
    }
    if (nc.busy || (nc.polled && now - nc.polled < NU_POLL_MS)) return;
    nc.polled = now | !now;
    widget_t *top = window_manager_get_top_window(window_manager());
    if (*nc.tag && g_backlight_status && top &&
        !tk_strcmp(widget_get_prop_str(top, "name", ""), "home_page")) {
        if (!nc.read) nc.read = 1, BLOB_IO(NU_TOLD, nc.told, 0);
        if (strncmp(nc.told, nc.tag, sizeof nc.tag)) {
            memcpy(nc.told, nc.tag, sizeof nc.told);
            BLOB_IO(NU_TOLD, nc.told, 1);
            tk_snprintf(s, sizeof s, tr("Q2 Neo %s is out: System Update → Network update"),
                        nc.tag);
            toast(s);
            return;
        }
    }
    if ((nc.at && now - nc.at < (nc.ok ? NU_EVERY_MS : NU_AGAIN_MS)) || nu.state == NU_RUNNING ||
        get_wifisignal() <= 0)
        return;
    nc.at = now | !now, nc.busy = 1;
    if (pthread_create(&tid, 0, nc_worker, 0))
        nc.busy = 0;
    else
        pthread_detach(tid);
}

/* USB storage takes the card (navigation.c ringnav_usbmode): cancel any active download (keeping
 * .part for resume) and join its thread before stock unmounts /mnt/mmc. */
void netupdate_stop(void) {
    if (nu.state == NU_IDLE) return;
    if (!nu.cancel) nu.cancel = 2;
    pthread_join(nu.thread, 0);
    nu.state = NU_IDLE;
}

/* Smart Wi-Fi (smart_wifi.c smart_needed): Network Update's download keeps the radio on. */
int netupdate_busy(void) { return nu.state == NU_RUNNING; }
#endif
