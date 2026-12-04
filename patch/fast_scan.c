/* Diff-based (incremental) and single-pass library scanner (fast_scan.c).
 *
 * Normal Update Library runs keep songtable intact, walk /mnt/mmc once (collecting library_scope
 * markers in the same pass), compare each audio/CUE/ISO file's (size, mtime, ns) against a compact
 * sorted manifest (/mnt/data/q2-scan-manifest), skip unchanged files completely, delete removed
 * rows via the songtable_fileurl index, refresh modified files in place (preserving id and
 * time_create), and insert only newly added files (or dirty CUE/ISO folders) through stock's own
 * tools_insert_song_to_db (0x5da07c) / tools_scan_folder_list (0x5d6520).
 *
 * When no manifest exists yet, songtable is empty, or the user triggers Full Library Scan, runs a
 * fast single-pass full rebuild (no O(D^2) parent directory re-reads and no per-file usleep) and
 * saves the baseline manifest for all subsequent updates. */
#include "navigation.h"

#define MANIFEST_FILE PEQ_ROOT "/mnt/data/q2-scan-manifest"
#define MANIFEST_MAGIC "Q2SCN1\0" /* 8 bytes with trailing NUL */
#define MANIFEST_MAX_ENTRIES 150000u
#define MANIFEST_MAX_BYTES (8u + MANIFEST_MAX_ENTRIES * sizeof(scan_rec_t))
#define DB_PATH PEQ_ROOT "/mnt/data/database.db"
#define STOCK_DB_PATH "/mnt/data/database.db"
#define SCAN_PATH_MAX 1020u /* matches stock toolsLoadAllFile's sltiu 0x3fc */
#define SCAN_DEPTH_MAX 64u

enum {
    SCAN_REC_AUDIO = 0,
    SCAN_REC_CUE_DIGEST = 1,
    SCAN_REC_SKIP = 2,
};

typedef struct {
    unsigned long long key; /* FNV-1a 64 of full path (or "<dir>/\x01cue" for CUE/ISO digest) */
    unsigned size;          /* low 32 bits of stx_size (or CUE digest word 0) */
    unsigned mtime;         /* stx_mtime.tv_sec (or CUE digest word 1) */
    unsigned ns;            /* stx_mtime.tv_nsec (or CUE digest word 2) */
    unsigned flags;         /* SCAN_REC_AUDIO, SCAN_REC_CUE_DIGEST, or SCAN_REC_SKIP */
} scan_rec_t;

typedef struct {
    unsigned long long key;
    char *url;
    unsigned count; /* number of songtable rows with this fileurl */
    unsigned char is_cue;
    unsigned char seen;
    unsigned char drop;
} db_file_t;

typedef struct {
    char *dir;
    char *name;
    char *path;
    unsigned rec_idx; /* index into ctx->new_recs (for modified files) */
} pending_file_t;

typedef struct {
    char **items;
    unsigned n, cap;
} str_vec_t;

typedef struct {
    int full;
    int failed;
    int manifest_overflow;
    int need_fileurl_idx;
    const char *root;
    unsigned walk_errors;
    unsigned confirmed_del;
    char probe_file[SCAN_PATH_MAX + 16]; /* last non-empty walked file for card-alive check */
    /* Old manifest (sorted by key). */
    char *old_blob;
    const scan_rec_t *old_recs;
    unsigned old_n;
    /* New manifest accumulator. */
    scan_rec_t *new_recs;
    unsigned new_n, new_cap;
    /* Existing DB snapshot (diff mode only, sorted by key + url). */
    db_file_t *db;
    unsigned db_n, db_cap;
    /* Queued diff work. */
    pending_file_t *added;
    unsigned added_n, added_cap;
    pending_file_t *modified;
    unsigned modified_n, modified_cap;
    str_vec_t dirty_cue_dirs;
} scan_ctx_t;

static volatile int force_full_flag __attribute__((section(".scratch")));

static int music_num_get(void) { return *(volatile int *)SCAN_MUSIC_NUM; }
static void music_num_set(int n) { *(volatile int *)SCAN_MUSIC_NUM = n; }
static void music_num_add(int delta) { *(volatile int *)SCAN_MUSIC_NUM += delta; }
static void *scan_deque_get(void) { return *(void *volatile *)SCAN_DEQUE; }

void fast_scan_force_full(int on) {
    __atomic_store_n(&force_full_flag, on ? 1 : 0, __ATOMIC_RELEASE);
}

static unsigned long long scan_fnv64(const char *s) {
    unsigned long long h = 0xcbf29ce484222325ull;
    while (s && *s) h = (h ^ (unsigned char)*s++) * 0x100000001b3ull;
    return h;
}

static unsigned long long cue_dir_key(const char *dir) {
    unsigned long long h = scan_fnv64(dir);
    h = (h ^ (unsigned char)'/') * 0x100000001b3ull;
    h = (h ^ 1u) * 0x100000001b3ull;
    h = (h ^ (unsigned char)'c') * 0x100000001b3ull;
    h = (h ^ (unsigned char)'u') * 0x100000001b3ull;
    h = (h ^ (unsigned char)'e') * 0x100000001b3ull;
    return h;
}

static int str_vec_push(str_vec_t *v, const char *s) {
    if (v->n == v->cap) {
        unsigned cap = v->cap ? v->cap * 2 : 16;
        char **more = realloc(v->items, cap * sizeof *more);
        if (!more) return 0;
        v->items = more;
        v->cap = cap;
    }
    char *copy = strdup(s);
    if (!copy) return 0;
    v->items[v->n++] = copy;
    return 1;
}

static void str_vec_free(str_vec_t *v) {
    for (unsigned i = 0; i < v->n; ++i) free(v->items[i]);
    free(v->items);
    v->items = 0;
    v->n = v->cap = 0;
}

static int str_cmp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static int pending_push(pending_file_t **arr, unsigned *n, unsigned *cap, const char *dir,
                        const char *name, const char *path, unsigned rec_idx) {
    if (*n == *cap) {
        unsigned next = *cap ? *cap * 2 : 32;
        pending_file_t *more = realloc(*arr, next * sizeof *more);
        if (!more) return 0;
        *arr = more;
        *cap = next;
    }
    char *d = strdup(dir), *f = strdup(name), *p = strdup(path);
    if (!d || !f || !p) {
        free(d);
        free(f);
        free(p);
        return 0;
    }
    (*arr)[(*n)++] = (pending_file_t){ d, f, p, rec_idx };
    return 1;
}

static void pending_free(pending_file_t *arr, unsigned n) {
    for (unsigned i = 0; i < n; ++i) {
        free(arr[i].dir);
        free(arr[i].name);
        free(arr[i].path);
    }
    free(arr);
}

static int manifest_push(scan_ctx_t *ctx, scan_rec_t rec) {
    if (ctx->manifest_overflow) return 1;
    if (ctx->new_n >= MANIFEST_MAX_ENTRIES) {
        ctx->manifest_overflow = 1;
        return 1;
    }
    if (ctx->new_n == ctx->new_cap) {
        unsigned cap = ctx->new_cap ? ctx->new_cap * 2 : 1024;
        if (cap > MANIFEST_MAX_ENTRIES) cap = MANIFEST_MAX_ENTRIES;
        scan_rec_t *more = realloc(ctx->new_recs, cap * sizeof *more);
        if (!more) {
            ctx->manifest_overflow = 1;
            return 1;
        }
        ctx->new_recs = more;
        ctx->new_cap = cap;
    }
    ctx->new_recs[ctx->new_n++] = rec;
    return 1;
}

static int rec_cmp(const void *a, const void *b) {
    const scan_rec_t *x = a, *y = b;
    if (x->key != y->key) return (x->key > y->key) - (x->key < y->key);
    return (x->flags > y->flags) - (x->flags < y->flags);
}

static const scan_rec_t *manifest_find(const scan_rec_t *tab, unsigned n, unsigned long long key) {
    unsigned lo = 0, hi = n;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (tab[mid].key < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < n && tab[lo].key == key ? tab + lo : 0;
}

static int manifest_load(scan_ctx_t *ctx) {
    unsigned size = 0;
    char *blob = read_all(MANIFEST_FILE, MANIFEST_MAX_BYTES, &size);
    if (!blob) return 0;
    const scan_rec_t *tab = (const scan_rec_t *)(blob + 8);
    unsigned n = size >= 8 ? (size - 8) / sizeof(scan_rec_t) : 0;
    int ok = size >= 8 && !memcmp(blob, MANIFEST_MAGIC, 8) && (size - 8) % sizeof(scan_rec_t) == 0;
    for (unsigned i = 1; ok && i < n; ++i) ok = tab[i - 1].key < tab[i].key;
    if (!ok) {
        free(blob);
        return 0;
    }
    ctx->old_blob = blob;
    ctx->old_recs = tab;
    ctx->old_n = n;
    return 1;
}

static void manifest_save(scan_rec_t *recs, unsigned n) {
    unsigned kept = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (recs[i].flags != SCAN_REC_SKIP) recs[kept++] = recs[i];
    }
    n = kept;
    if (n > 1) qsort(recs, n, sizeof *recs, rec_cmp);
    unsigned out_n = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (!out_n || recs[out_n - 1].key != recs[i].key) recs[out_n++] = recs[i];
    }
    void *f = fopen(MANIFEST_FILE ".tmp", "wb");
    if (!f) return;
    int ok = fwrite(MANIFEST_MAGIC, 8, 1, f) == 1 &&
             (!out_n || fwrite(recs, sizeof(scan_rec_t), out_n, f) == out_n);
    if (ok && (fflush(f) || fsync(fileno(f)))) ok = 0;
    if (fclose(f)) ok = 0;
    if (!ok || rename(MANIFEST_FILE ".tmp", MANIFEST_FILE)) unlink(MANIFEST_FILE ".tmp");
}

/* Host tests run against PEQ_ROOT + path while DB and manifest always store logical /mnt/mmc paths.
 */
static const char *os_path(const char *logical, char buf[SCAN_PATH_MAX + 128]) {
    if (sizeof(PEQ_ROOT) <= 1) return logical;
    int n = tk_snprintf(buf, SCAN_PATH_MAX + 128, "%s%s", PEQ_ROOT, logical);
    return n > 0 && (unsigned)n < SCAN_PATH_MAX + 128 ? buf : logical;
}

static int scan_stat_file(const char *logical, unsigned stamp[3]) {
    char buf[SCAN_PATH_MAX + 128];
    unsigned sx[64]; /* struct statx: stx_mode half at byte 28, stx_size 40, stx_mtime 112 */
    if (ringnav_statx(-100, os_path(logical, buf), 0, 0x241 /* TYPE, MTIME, SIZE */, sx)) return -1;
    if ((sx[7] & 0170000) != 0100000) return 0;
    stamp[0] = sx[10], stamp[1] = sx[28], stamp[2] = sx[30];
    return 1;
}

static int scan_is_dir(const char *logical) {
    char buf[SCAN_PATH_MAX + 128];
    unsigned sx[64];
    return !ringnav_statx(-100, os_path(logical, buf), 0, 1 /* STATX_TYPE */, sx) &&
           (sx[7] & 0170000) == 0040000;
}

static int scan_stat_errno(const char *logical) {
    char buf[SCAN_PATH_MAX + 128];
    unsigned sx[64];
    return ringnav_statx(-100, os_path(logical, buf), 0, 1 /* STATX_TYPE */, sx);
}

static void record_probe_file(scan_ctx_t *ctx, const char *path, unsigned size) {
    if (size > 0) tk_snprintf(ctx->probe_file, sizeof ctx->probe_file, "%s", path);
}

/* Exact stock excluded folder list + hidden dot folders (ringnav_scan_dir). */
static int is_excluded_dir(const char *parent, const char *name) {
    if (!name || !*name || name[0] == '.') return 1;
    if (!strcmp(name, "lost+found") || !strcmp(name, "System Volume Information") ||
        !strcmp(name, "RECYCLER") || !strcmp(name, "$RECYCLE.BIN") ||
        !strcmp(name, "lockscreenimage"))
        return 1;
    if (!strcmp(name, "data") &&
        (!strcmp(parent, "/mnt/mmc/Android") || !strcmp(parent, "/mnt/usb/Android")))
        return 1;
    return 0;
}

static int has_ext(const char *name, const char *ext) {
    const char *dot = strrchr(name, '.');
    return dot && !strcasecmp(dot, ext);
}

static int is_cue_or_iso(const char *name) {
    return has_ext(name, ".cue") || has_ext(name, ".iso");
}

/* Matches stock tools_scan_folder_list's audio extension table + .m4b (ringnav_audio_extension). */
static int is_audio_file(const char *name) {
    static const char *const exts[] = {
        ".mp3", ".wav", ".wma", ".ape", ".flac", ".aiff", ".aif", ".m4a",  ".m4b",
        ".aac", ".dff", ".dsf", ".ogg", ".dts",  ".mp2",  ".ac3", ".opus", ".tak",
    };
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    for (unsigned i = 0; i < sizeof exts / sizeof *exts; ++i) {
        if (!strcasecmp(dot, exts[i])) return 1;
    }
    return 0;
}

/* DB snapshot helpers. */
static int db_cmp(const void *a, const void *b) {
    const db_file_t *x = a, *y = b;
    if (x->key != y->key) return (x->key > y->key) - (x->key < y->key);
    return strcmp(x->url, y->url);
}

static db_file_t *db_find(scan_ctx_t *ctx, const char *url, unsigned long long key) {
    unsigned lo = 0, hi = ctx->db_n;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (ctx->db[mid].key < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    while (lo < ctx->db_n && ctx->db[lo].key == key) {
        if (!strcmp(ctx->db[lo].url, url)) return ctx->db + lo;
        ++lo;
    }
    return 0;
}

static int db_snapshot_cb(void *arg, int cols, char **vals, char **names) {
    (void)names;
    scan_ctx_t *ctx = arg;
    if (cols < 3 || !vals[0]) return 0;
    if (ctx->db_n == ctx->db_cap) {
        unsigned cap = ctx->db_cap ? ctx->db_cap * 2 : 1024;
        db_file_t *more = realloc(ctx->db, cap * sizeof *more);
        if (!more) {
            ctx->failed = 1;
            return 1;
        }
        ctx->db = more;
        ctx->db_cap = cap;
    }
    char *url = strdup(vals[0]);
    if (!url) {
        ctx->failed = 1;
        return 1;
    }
    unsigned count = vals[2] ? (unsigned)atoi(vals[2]) : 1u;
    ctx->db[ctx->db_n++] = (db_file_t){
        .key = scan_fnv64(url),
        .url = url,
        .count = count ? count : 1u,
        .is_cue = (unsigned char)(vals[1] && atoi(vals[1]) != 0),
        .seen = 0,
        .drop = 0,
    };
    return 0;
}

static int db_count_cb(void *arg, int cols, char **vals, char **names) {
    (void)names;
    if (cols >= 1 && vals[0]) *(int *)arg = atoi(vals[0]);
    return 0;
}

static void *open_local_db(void) {
    void *db = 0;
    if (sqlite3_open(DB_PATH, &db) || !db) {
        if (db) sqlite3_close(db);
        return 0;
    }
    sqlite3_exec(db, "PRAGMA busy_timeout=500", 0, 0, 0);
    return db;
}

static void db_free(scan_ctx_t *ctx) {
    for (unsigned i = 0; i < ctx->db_n; ++i) free(ctx->db[i].url);
    free(ctx->db);
    ctx->db = 0;
    ctx->db_n = ctx->db_cap = 0;
}

/* Returns 1 when diff snapshot is ready, 0 when songtable is empty or rebuilt without
 * songtable_album (safe full-scan fallback), or -1 on SQLite/OOM error (abort safely). */
static int load_db_snapshot(scan_ctx_t *ctx) {
    void *db = open_local_db();
    if (!db) return -1;
    int has_album = 0, has_fileurl = 0;
    if (sqlite3_exec(db,
                     "select count(*) from sqlite_master where type='index' and "
                     "name='songtable_album'",
                     db_count_cb, &has_album, 0) != 0 ||
        sqlite3_exec(db,
                     "select count(*) from sqlite_master where type='index' and "
                     "name='songtable_fileurl'",
                     db_count_cb, &has_fileurl, 0) != 0) {
        sqlite3_close(db);
        return -1;
    }
    if (!has_album) {
        sqlite3_close(db);
        return 0;
    }
    ctx->need_fileurl_idx = !has_fileurl;
    int rc = sqlite3_exec(
        db,
        "select fileurl, max(time != 0 or time_end != 0), count(*) from songtable group by fileurl",
        db_snapshot_cb, ctx, 0);
    sqlite3_close(db);
    if (rc || ctx->failed) return -1;
    if (!ctx->db_n) return 0;
    if (ctx->db_n > 1) qsort(ctx->db, ctx->db_n, sizeof *ctx->db, db_cmp);
    return 1;
}

static int query_total_songs(void) {
    void *db = open_local_db();
    if (!db) return -1;
    int total = -1;
    sqlite3_exec(db, "select count(*) from songtable", db_count_cb, &total, 0);
    sqlite3_close(db);
    return total;
}

/* Delegate one directory (non-recursive) to stock's tools_scan_folder_list +
 * tools_insert_song_to_db. */
static void scan_stock_folder(scan_ctx_t *ctx, const char *dir) {
    toolsSetScanFolderPath(dir);
    tools_scan_folder_list(dir);
    void *dq = scan_deque_get();
    if (!dq) return;
    unsigned n = deque_size(dq);
    for (unsigned i = 0; i < n && !toolsGetUserStop(); ++i) {
        void *r = deque_at(dq, i);
        if (!r || I(r, REC_TYPE) != 8) continue;
        const char *path = P(r, REC_PATH);
        if (!path || strlen(path) >= SCAN_PATH_MAX) continue;
        int before = music_num_get();
        int rc = tools_insert_song_to_db(r, "songtable");
        if (rc != 1 || music_num_get() == before) ctx->failed = 1;
    }
}

/* Mark every DB entry directly inside `dir` for deletion (prior to single-folder CUE/ISO rescan).
 */
static void mark_dir_rows_drop(scan_ctx_t *ctx, const char *dir) {
    unsigned dlen = strlen(dir);
    for (unsigned i = 0; i < ctx->db_n; ++i) {
        const char *u = ctx->db[i].url;
        if (!strncmp(u, dir, dlen) && u[dlen] == '/' && strrchr(u, '/') == u + dlen)
            ctx->db[i].drop = 1;
    }
}

static void mix_digest(unsigned d[3], const char *name, const unsigned stamp[3]) {
    unsigned h = fnv(d[0] ^ 0x811c9dc5u, (const unsigned char *)name);
    d[0] = (h ^ stamp[0]) * 16777619u;
    d[1] = ((d[1] ^ stamp[1]) * 16777619u) ^ (d[0] >> 13);
    d[2] = ((d[2] ^ stamp[2]) * 16777619u) ^ (d[1] >> 7);
}

typedef struct {
    char *dir;
    unsigned depth;
} walk_item_t;

static void walk_dir(scan_ctx_t *ctx, const char *root, unsigned depth) {
    if (depth > SCAN_DEPTH_MAX || toolsGetUserStop() || ctx->failed) return;
    char *first = strdup(root);
    if (!first) {
        ctx->failed = 1;
        return;
    }
    walk_item_t *stack = calloc(32, sizeof *stack);
    if (!stack) {
        free(first);
        ctx->failed = 1;
        return;
    }
    unsigned sp = 0, cap = 32;
    stack[sp].dir = first;
    stack[sp].depth = depth;
    ++sp;

    char fsbuf[SCAN_PATH_MAX + 128];
    char full[SCAN_PATH_MAX + 16];

    while (sp > 0 && !toolsGetUserStop() && !ctx->failed) {
        walk_item_t cur = stack[--sp];
        const char *dir = cur.dir;
        if (cur.depth > SCAN_DEPTH_MAX) {
            free(cur.dir);
            continue;
        }
        unsigned dlen = strlen(dir);
        if (dlen + 2 >= SCAN_PATH_MAX) {
            free(cur.dir);
            continue;
        }

        toolsSetScanFolderPath(dir);
        library_scope_visit(dir);

        void *dp = opendir(os_path(dir, fsbuf));
        if (!dp) {
            ++ctx->walk_errors;
            free(cur.dir);
            continue;
        }

        str_vec_t subdirs = { 0 }, audio = { 0 }, cue_iso = { 0 };

        for (struct dirent *e; !toolsGetUserStop() && !ctx->failed && (e = readdir(dp));) {
            const char *name = e->d_name;
            if (!name[0] || name[0] == '.')
                continue; /* skip ., .., hidden dirs and macOS ._ files */
            unsigned nlen = strlen(name);
            if (dlen + 1 + nlen >= SCAN_PATH_MAX) continue;
            tk_snprintf(full, sizeof full, "%s/%s", dir, name);

            int is_dir = e->d_type == 4 || (e->d_type == 0 && scan_is_dir(full));
            if (is_dir) {
                if (!is_excluded_dir(dir, name) && !str_vec_push(&subdirs, full)) ctx->failed = 1;
                continue;
            }
            if (e->d_type && e->d_type != 8) continue;
            if (is_cue_or_iso(name)) {
                if (!str_vec_push(&cue_iso, name)) ctx->failed = 1;
            } else if (is_audio_file(name)) {
                if (!str_vec_push(&audio, name)) ctx->failed = 1;
            }
        }
        closedir(dp);

        if (toolsGetUserStop() || ctx->failed) goto next_dir;

        /* Compute CUE/ISO folder digest when any .cue or .iso file is present. */
        unsigned digest[3] = { 0x243f6a88u, 0x85a308d3u, 0x13198a2eu };
        int has_cue_iso = cue_iso.n > 0;
        int cue_dirty = 0;
        if (has_cue_iso) {
            if (cue_iso.n > 1) qsort(cue_iso.items, cue_iso.n, sizeof *cue_iso.items, str_cmp);
            for (unsigned i = 0; i < cue_iso.n && !toolsGetUserStop(); ++i) {
                tk_snprintf(full, sizeof full, "%s/%s", dir, cue_iso.items[i]);
                unsigned stamp[3];
                int sr = scan_stat_file(full, stamp);
                if (sr <= 0) {
                    if (sr < 0) ++ctx->walk_errors;
                    continue;
                }
                record_probe_file(ctx, full, stamp[0]);
                mix_digest(digest, cue_iso.items[i], stamp);
                if (!ctx->full && has_ext(cue_iso.items[i], ".iso")) {
                    db_file_t *db = db_find(ctx, full, scan_fnv64(full));
                    if (db)
                        db->seen = 1;
                    else
                        cue_dirty = 1;
                }
            }
            scan_rec_t crec = { cue_dir_key(dir), digest[0], digest[1], digest[2],
                                SCAN_REC_CUE_DIGEST };
            manifest_push(ctx, crec);
        }

        if (ctx->full) {
            /* Record manifest entries for all audio files in this directory, then let stock
             * parse/insert. */
            for (unsigned i = 0; i < audio.n && !toolsGetUserStop(); ++i) {
                tk_snprintf(full, sizeof full, "%s/%s", dir, audio.items[i]);
                unsigned stamp[3];
                int sr = scan_stat_file(full, stamp);
                if (sr <= 0) {
                    if (sr < 0) ++ctx->walk_errors;
                    continue;
                }
                record_probe_file(ctx, full, stamp[0]);
                scan_rec_t rec = { scan_fnv64(full), stamp[0], stamp[1], stamp[2], SCAN_REC_AUDIO };
                manifest_push(ctx, rec);
            }
            if ((audio.n > 0 || has_cue_iso) && !toolsGetUserStop() && !ctx->failed)
                scan_stock_folder(ctx, dir);
        } else {
            const scan_rec_t *old_cue = manifest_find(ctx->old_recs, ctx->old_n, cue_dir_key(dir));
            if (has_cue_iso) {
                if (!old_cue || old_cue->flags != SCAN_REC_CUE_DIGEST ||
                    old_cue->size != digest[0] || old_cue->mtime != digest[1] ||
                    old_cue->ns != digest[2])
                    cue_dirty = 1;
            } else if (old_cue && old_cue->flags == SCAN_REC_CUE_DIGEST) {
                cue_dirty = 1;
            }

            unsigned dir_unchanged_rows = 0;
            unsigned saved_added = ctx->added_n, saved_mod = ctx->modified_n;
            if (has_cue_iso && !cue_dirty) {
                for (unsigned i = 0; i < cue_iso.n; ++i) {
                    if (!has_ext(cue_iso.items[i], ".iso")) continue;
                    tk_snprintf(full, sizeof full, "%s/%s", dir, cue_iso.items[i]);
                    db_file_t *db = db_find(ctx, full, scan_fnv64(full));
                    if (db) dir_unchanged_rows += db->count;
                }
            }

            for (unsigned i = 0; i < audio.n && !toolsGetUserStop() && !ctx->failed; ++i) {
                tk_snprintf(full, sizeof full, "%s/%s", dir, audio.items[i]);
                unsigned stamp[3];
                int sr = scan_stat_file(full, stamp);
                if (sr <= 0) {
                    if (sr < 0) ++ctx->walk_errors;
                    continue;
                }
                record_probe_file(ctx, full, stamp[0]);
                unsigned long long key = scan_fnv64(full);
                unsigned rec_idx = ctx->new_n;
                scan_rec_t rec = { key, stamp[0], stamp[1], stamp[2], SCAN_REC_AUDIO };
                if (!manifest_push(ctx, rec)) break;

                db_file_t *db = db_find(ctx, full, key);
                const scan_rec_t *old = manifest_find(ctx->old_recs, ctx->old_n, key);
                int unchanged = old && old->flags == SCAN_REC_AUDIO && old->size == stamp[0] &&
                                old->mtime == stamp[1] && old->ns == stamp[2];

                if (!has_cue_iso && db && db->is_cue) {
                    /* A .cue was deleted leaving the audio image behind with stale CUE rows. */
                    cue_dirty = 1;
                    db->seen = 1;
                    continue;
                }

                if (has_cue_iso || cue_dirty) {
                    if (db) {
                        db->seen = 1;
                        if (!unchanged)
                            cue_dirty = 1;
                        else
                            dir_unchanged_rows += db->count;
                    } else {
                        cue_dirty = 1;
                    }
                    continue;
                }

                if (!db) {
                    if (!pending_push(&ctx->added, &ctx->added_n, &ctx->added_cap, dir,
                                      audio.items[i], full, rec_idx))
                        ctx->failed = 1;
                } else {
                    db->seen = 1;
                    if (unchanged) {
                        dir_unchanged_rows += db->count;
                    } else if (!pending_push(&ctx->modified, &ctx->modified_n, &ctx->modified_cap,
                                             dir, audio.items[i], full, rec_idx)) {
                        ctx->failed = 1;
                    }
                }
            }

            if (cue_dirty) {
                /* Roll back any per-file entries queued from this folder before cue_dirty flipped.
                 */
                for (unsigned i = saved_added; i < ctx->added_n; ++i) {
                    free(ctx->added[i].dir);
                    free(ctx->added[i].name);
                    free(ctx->added[i].path);
                }
                ctx->added_n = saved_added;
                for (unsigned i = saved_mod; i < ctx->modified_n; ++i) {
                    free(ctx->modified[i].dir);
                    free(ctx->modified[i].name);
                    free(ctx->modified[i].path);
                }
                ctx->modified_n = saved_mod;
                mark_dir_rows_drop(ctx, dir);
                if ((audio.n > 0 || has_cue_iso) && !str_vec_push(&ctx->dirty_cue_dirs, dir))
                    ctx->failed = 1;
            } else if (dir_unchanged_rows) {
                music_num_add((int)dir_unchanged_rows);
            }
        }

    next_dir:
        str_vec_free(&audio);
        str_vec_free(&cue_iso);
        if (!toolsGetUserStop() && !ctx->failed && cur.depth < SCAN_DEPTH_MAX && subdirs.n) {
            if (sp + subdirs.n > cap) {
                unsigned ncap = cap;
                while (ncap < sp + subdirs.n) ncap *= 2;
                walk_item_t *ns = realloc(stack, ncap * sizeof *ns);
                if (!ns) {
                    ctx->failed = 1;
                } else {
                    stack = ns;
                    cap = ncap;
                }
            }
            if (!ctx->failed) {
                for (unsigned i = subdirs.n; i > 0; --i) {
                    stack[sp].dir = subdirs.items[i - 1];
                    stack[sp].depth = cur.depth + 1;
                    subdirs.items[i - 1] = 0;
                    ++sp;
                }
            }
        }
        str_vec_free(&subdirs);
        free(cur.dir);
    }

    for (unsigned i = 0; i < sp; ++i) free(stack[i].dir);
    free(stack);
}

/* Confirm the card still answers before deleting rows or committing a new manifest. Reads 4 KB
 * past the page cache (O_DIRECT) from the last walked non-empty file through an open dirfd on
 * root, so a card pulled, unmounted or swapped mid-scan fails this check. */
static int card_alive(const scan_ctx_t *ctx) {
    if (!ctx->root) return 0;
    char fsbuf[SCAN_PATH_MAX + 128];
    int dfd = open(os_path(ctx->root, fsbuf), 0x80000); /* O_RDONLY | O_CLOEXEC */
    if (dfd < 0) return 0;
    int ok = 1;
    unsigned rlen = strlen(ctx->root);
    if (ctx->probe_file[0] && !strncmp(ctx->probe_file, ctx->root, rlen) &&
        ctx->probe_file[rlen] == '/') {
        char path[SCAN_PATH_MAX + 64];
        char *buf = calloc(2, 4096);
        ok = 0;
        if (buf) {
            tk_snprintf(path, sizeof path, "/proc/self/fd/%d%s", dfd, ctx->probe_file + rlen);
            int fd = open(path, 0x88000);         /* O_RDONLY | O_DIRECT | O_CLOEXEC */
            if (fd < 0) fd = open(path, 0x80000); /* filesystem without O_DIRECT */
            if (fd >= 0) {
                void *aligned = (void *)(((unsigned long)buf + 4095ul) & ~4095ul);
                ok = read(fd, aligned, 4096) > 0;
                close(fd);
            }
            free(buf);
        }
    }
    close(dfd);
    return ok;
}

/* Only delete unseen DB rows whose file actually answers ENOENT or ENOTDIR. Rows inside a folder
 * whose opendir() failed (or whose statx returns a transient I/O error) are kept intact. */
static void verify_deletes(scan_ctx_t *ctx) {
    ctx->confirmed_del = 0;
    for (unsigned i = 0; i < ctx->db_n && !toolsGetUserStop(); ++i) {
        if (ctx->db[i].drop) {
            ++ctx->confirmed_del;
            continue;
        }
        if (ctx->db[i].seen) continue;
        int err = scan_stat_errno(ctx->db[i].url);
        if (err == 2 /* ENOENT */ || err == 20 /* ENOTDIR */) {
            ctx->db[i].drop = 1;
            ++ctx->confirmed_del;
        } else {
            ++ctx->walk_errors;
        }
    }
}

static void drop_indexes(void *db, int include_fileurl) {
    if (!include_fileurl) {
        sqlite3_exec(db,
                     "drop index if exists songtable_album;"
                     "drop index if exists songtable_filename;"
                     "drop index if exists songtable_time_create",
                     0, 0, 0);
    } else {
        sqlite3_exec(db, "drop index if exists songtable_fileurl", 0, 0, 0);
    }
}

static int apply_deletes_and_updates(scan_ctx_t *ctx, int bulk) {
    int need_del = ctx->confirmed_del > 0;
    int need_ins = ctx->added_n > 0 || ctx->dirty_cue_dirs.n > 0;
    if (!need_del && !ctx->modified_n && !(bulk && need_ins)) {
        db_free(ctx);
        return 1;
    }

    void *db = open_local_db();
    if (!db) {
        db_free(ctx);
        return 0;
    }

    if (bulk && !toolsGetUserStop()) drop_indexes(db, 0);
    if (ctx->need_fileurl_idx && (need_del || ctx->modified_n) && !toolsGetUserStop()) {
        sqlite3_exec(db, "create index if not exists songtable_fileurl on songtable(fileurl)", 0, 0,
                     0);
    }

    int ok = 1;
    if (need_del && !toolsGetUserStop()) {
        if (sqlite3_exec(db, "begin immediate", 0, 0, 0) == 0) {
            static const char head[] = "delete from songtable where fileurl in (";
            char sql[4096];
            unsigned n = 0, queued = 0;
            for (unsigned i = 0; i < ctx->db_n && ok && !toolsGetUserStop(); ++i) {
                if (!ctx->db[i].drop) continue;
                const char *url = ctx->db[i].url;
                unsigned est = 4;
                for (const char *c = url; *c; ++c) est += 1u + (*c == '\'');
                if (queued && (n + est + 2 >= sizeof sql || queued >= 64)) {
                    sql[n++] = ')';
                    sql[n] = 0;
                    if (sqlite3_exec(db, sql, 0, 0, 0) != 0) ok = 0;
                    n = 0;
                    queued = 0;
                }
                if (!ok) break;
                unsigned saved_n = n;
                if (!queued) {
                    memcpy(sql, head, sizeof head - 1);
                    n = sizeof head - 1;
                } else {
                    sql[n++] = ',';
                }
                if (!scan_quote(sql, sizeof sql - 2, &n, url)) {
                    n = saved_n;
                    sql[n] = 0;
                    ok = 0;
                    break;
                }
                ++queued;
            }
            if (ok && queued && !toolsGetUserStop()) {
                sql[n++] = ')';
                sql[n] = 0;
                if (sqlite3_exec(db, sql, 0, 0, 0) != 0) ok = 0;
            }
            if (ok && !toolsGetUserStop())
                ok = sqlite3_exec(db, "commit", 0, 0, 0) == 0;
            else
                sqlite3_exec(db, "rollback", 0, 0, 0);
        } else {
            ok = 0;
        }
    }

    /* Release the DB URL snapshot before TagLib probes and SQLite inserts to minimize peak RAM. */
    db_free(ctx);

    if (ok && ctx->modified_n && !toolsGetUserStop()) {
        if (sqlite3_exec(db, "begin immediate", 0, 0, 0) != 0) {
            ok = 0;
        } else {
            unsigned batch = 0;
            for (unsigned i = 0; i < ctx->modified_n && ok && !toolsGetUserStop(); ++i) {
                toolsSetScanFolderPath(ctx->modified[i].dir);
                if (!tags_refresh_file(db, ctx->modified[i].path, ctx->modified[i].name)) {
                    unsigned idx = ctx->modified[i].rec_idx;
                    if (!ctx->manifest_overflow && idx < ctx->new_n)
                        ctx->new_recs[idx].flags = SCAN_REC_SKIP;
                }
                music_num_add(1);
                if (++batch >= 100) {
                    if (sqlite3_exec(db, "commit", 0, 0, 0) != 0) {
                        sqlite3_exec(db, "rollback", 0, 0, 0);
                        ok = 0;
                        break;
                    }
                    batch = 0;
                    if (i + 1 < ctx->modified_n && !toolsGetUserStop() &&
                        sqlite3_exec(db, "begin immediate", 0, 0, 0) != 0) {
                        ok = 0;
                        break;
                    }
                }
            }
            if (ok && batch > 0) {
                if (toolsGetUserStop()) {
                    sqlite3_exec(db, "rollback", 0, 0, 0);
                } else if (sqlite3_exec(db, "commit", 0, 0, 0) != 0) {
                    sqlite3_exec(db, "rollback", 0, 0, 0);
                    ok = 0;
                }
            }
        }
    }

    /* Drop songtable_fileurl right before bulk inserts so stock inserts into a bare table;
     * library_scan() (coverflow.c) rebuilds all four indexes once at the end. */
    if (ok && bulk && need_ins && !toolsGetUserStop()) drop_indexes(db, 1);

    sqlite3_close(db);
    return ok;
}

static void apply_inserts(scan_ctx_t *ctx) {
    if ((!ctx->added_n && !ctx->dirty_cue_dirs.n) || toolsGetUserStop()) return;
    if (toolsInitDatabase(STOCK_DB_PATH, "songtable", 0, 0) != 1) {
        ctx->failed = 1;
        return;
    }
    for (unsigned i = 0; i < ctx->added_n && !toolsGetUserStop(); ++i) {
        const pending_file_t *a = ctx->added + i;
        toolsSetScanFolderPath(a->dir);
        unsigned row[0x60 / 4];
        memset(row, 0, sizeof row);
        P(row, REC_NAME) = a->name;
        P(row, REC_PATH) = a->path;
        I(row, REC_TYPE) = 8;
        I(row, 0x50) = toolsGetFileCreateTime(a->path);
        int before = music_num_get();
        int rc = tools_insert_song_to_db(row, "songtable");
        if (rc != 1 || music_num_get() == before) ctx->failed = 1;
    }
    for (unsigned i = 0; i < ctx->dirty_cue_dirs.n && !toolsGetUserStop(); ++i)
        scan_stock_folder(ctx, ctx->dirty_cue_dirs.items[i]);
    toolsDatabaseCommit();
}

static void ctx_free(scan_ctx_t *ctx) {
    free(ctx->old_blob);
    free(ctx->new_recs);
    db_free(ctx);
    pending_free(ctx->added, ctx->added_n);
    pending_free(ctx->modified, ctx->modified_n);
    str_vec_free(&ctx->dirty_cue_dirs);
}

/* Entry called from coverflow_scan_all (under library_gen guard).
 * Falls back transparently to stock when root is NULL/unreadable (e.g., host mocks and
 * ScanLockMachine). Returns -1 on internal failure so library_scan() skips post-scan hooks. */
int fast_scan_all(int (*stock)(void *, void *), void *a, void *b) {
    int forced = __atomic_exchange_n(&force_full_flag, 0, __ATOMIC_ACQ_REL);
    const char *root = (const char *)a;
    if (!root || !*root) {
        library_scope_scan();
        return stock(a, b);
    }
    char fsbuf[SCAN_PATH_MAX + 128];
    void *probe = opendir(os_path(root, fsbuf));
    if (!probe) {
        library_scope_scan();
        return stock(a, b);
    }
    closedir(probe);

    scan_ctx_t ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.root = root;

    int drop_req = b != 0;
    int can_diff = 0;
    if (!forced && drop_req && manifest_load(&ctx)) {
        int snap = load_db_snapshot(&ctx);
        if (snap < 0) {
            ctx_free(&ctx);
            return -1; /* SQLite busy / OOM: abort safely without touching songtable */
        }
        can_diff = snap > 0;
        if (!can_diff) {
            free(ctx.old_blob);
            ctx.old_blob = 0;
            ctx.old_recs = 0;
            ctx.old_n = 0;
            db_free(&ctx);
        }
    }
    ctx.full = !can_diff;

    toolsClearDbCount();
    library_scope_begin();

    if (ctx.full) {
        if (drop_req)
            unlink(MANIFEST_FILE); /* never let a stale manifest outlive a dropped table */
        if (toolsInitDatabase(STOCK_DB_PATH, "songtable", drop_req ? 1 : 0, 0) != 1) {
            library_scope_abort();
            ctx_free(&ctx);
            return -1;
        }
        walk_dir(&ctx, root, 0);
        toolsDatabaseCommit();
        if (!toolsGetUserStop() && !ctx.failed && !card_alive(&ctx)) ctx.failed = 1;
    } else {
        walk_dir(&ctx, root, 0);
        /* Old manifest blob is no longer needed once walk_dir() has classified all files. */
        free(ctx.old_blob);
        ctx.old_blob = 0;
        ctx.old_recs = 0;
        ctx.old_n = 0;
        if (!toolsGetUserStop() && !ctx.failed) {
            /* An empty walk over a non-empty library looks identical to an unmounted card. */
            if (!ctx.new_n && ctx.db_n) {
                ctx.failed = 1;
            } else {
                verify_deletes(&ctx);
                if (!card_alive(&ctx)) ctx.failed = 1;
            }
        }
        if (!toolsGetUserStop() && !ctx.failed) {
            unsigned moved =
                ctx.confirmed_del + ctx.modified_n + ctx.added_n + ctx.dirty_cue_dirs.n;
            int bulk = moved > 500u + ctx.db_n / 64u;
            if (!apply_deletes_and_updates(&ctx, bulk)) ctx.failed = 1;
            if (!ctx.failed) apply_inserts(&ctx);
        }
    }

    int failed = ctx.failed;
    if (!toolsGetUserStop() && !failed) {
        library_scope_end();
        int save_ok = !ctx.walk_errors && !ctx.manifest_overflow;
        scan_rec_t *recs = ctx.new_recs;
        unsigned rec_n = ctx.new_n;
        ctx.new_recs = 0;
        ctx.new_n = ctx.new_cap = 0;
        ctx_free(&ctx); /* release diff queues before writing manifest */
        if (save_ok) manifest_save(recs, rec_n);
        free(recs);
        int total = query_total_songs();
        if (total >= 0) music_num_set(total);
    } else {
        library_scope_abort();
        ctx_free(&ctx);
    }
    return failed ? -1 : 1;
}

/* Update Library page (updatemusic_page_init, 0x542514): relabel stock's Scan music now row to
 * "Quick Library Scan" and append a 4th row "Full Library Scan" below Scan specified folders that
 * sets force_full_flag and triggers stock's own scan click. */
extern int stock_updatemusic_init_trampoline(widget_t *win, void *ctx);

static int full_rescan_click(void *ctx, event_t *event) {
    (void)event;
    widget_t *btn = ctx;
    if (!btn) return 0;
    fast_scan_force_full(1);
    widget_dispatch_simple_event(btn, EVT_CLICK);
    if (!navigator_window_is_exist("updatemusic_dialog") && !library_scanning())
        fast_scan_force_full(0);
    return 0;
}

int ringnav_updatemusic_page(widget_t *win, void *ctx) {
    int r = stock_updatemusic_init_trampoline(win, ctx);
    widget_t *view = win ? widget_lookup(win, "scroll_view", 1) : 0;
    widget_t *now_btn = win ? widget_lookup(win, "button_1", 1) : 0;
    if (!view || !now_btn) return r;
    widget_t *now_label = widget_lookup_by_type(now_btn, "hscroll_label", 0);
    if (now_label) {
        widget_set_tr_text(now_label, "");
        widget_set_text_utf8(now_label, tr("Quick Library Scan"));
    }
    widget_t *label = list_row_core(view, 0, full_rescan_click, now_btn, 266, 1);
    widget_set_text_utf8(label, tr("Full Library Scan"));
    return r;
}
