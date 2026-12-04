/* RockWheel-inspired Enhanced Artists List & Artist "All Songs" 2x2 Collage:
 * - Single SQLite GROUP BY artist query (cached by library_gen + artist_type) yielding
 *   album_count, song_count, and up to 4 cover keys per artist.
 * - Formats "N albums · M songs" (singularized) on Artists rows alongside representative cover.
 * - Draws 2x2 album cover collages directly from cached .coverflow/<key>.jpg thumbnails. */
#include "navigation.h"

#define ARTISTS_CAP 4096

typedef struct {
    unsigned hash;    /* FNV-1a of lowercased artist name */
    unsigned albums;  /* distinct album count */
    unsigned songs;   /* song count */
    unsigned keys[4]; /* up to 4 cover keys (tags_key) for thumbnail / 2x2 collage */
    unsigned char nkeys;
} artist_stat_t;

static struct {
    int loaded;
    unsigned gen;
    int atype;
    unsigned n;
    artist_stat_t *rows;
    unsigned col_gen;
    unsigned col_at;
    unsigned col_keys[4];
    int col_nkeys;
    unsigned col_valid[4];
    int col_nv;
} au __attribute__((section(".scratch")));

/* Format "N albums · M songs" with proper singularization ("1 album · 1 song"). */
int artists_meta_format(char *out, unsigned cap, int albums, int songs) {
    if (!out || cap < 16 || albums < 0 || songs < 0) return 0;
    char ap[24], sp[24];
    tk_snprintf(ap, sizeof ap, albums == 1 ? tr("%d album") : tr("%d albums"), albums);
    tk_snprintf(sp, sizeof sp, songs == 1 ? tr("%d song") : tr("%d songs"), songs);
    tk_snprintf(out, cap, "%s \xc2\xb7 %s", ap, sp);
    return 1;
}

static unsigned artist_hash(const char *s) {
    unsigned h = FNV_SEED;
    if (!s) return h;
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
        h = (h ^ c) * 16777619u;
    }
    return h;
}

static int artist_find(unsigned h) {
    unsigned lo = 0, hi = au.n;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (au.rows[mid].hash < h)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < au.n && au.rows[lo].hash == h ? (int)lo : -1;
}

static int artist_stat_cmp(const void *a, const void *b) {
    unsigned ha = ((const artist_stat_t *)a)->hash;
    unsigned hb = ((const artist_stat_t *)b)->hash;
    return ha < hb ? -1 : ha > hb ? 1 : 0;
}

static int stat_row_cb(void *ctx, int n, char **v, char **col) {
    if (n < 4 || !v[0] || !*v[0] || au.n >= ARTISTS_CAP) return 0;
    unsigned h = artist_hash(v[0]);
    unsigned albs = v[1] ? (unsigned)atoi(v[1]) : 0;
    unsigned sngs = v[2] ? (unsigned)atoi(v[2]) : 0;
    unsigned k = v[3] && *v[3] ? tags_key(v[0], v[3]) : 0;
    artist_stat_t *p = (au.n & 63) ? au.rows : realloc(au.rows, (au.n + 64) * sizeof *au.rows);
    if (!p) return 1;
    au.rows = p;
    au.rows[au.n++] = (artist_stat_t){ h, albs, sngs, { k, 0, 0, 0 }, (unsigned char)(k != 0) };
    return 0;
}

/* Populate cached per-artist stats once per (library_gen, artist_type). */
void artists_ui_refresh(void) {
    int atype = I(artist_type, 0) == 1;
    unsigned gen = __atomic_load_n(&library_gen, __ATOMIC_ACQUIRE);
    if (au.loaded && au.gen == gen && au.atype == atype) return;
    free(au.rows);
    au.rows = 0;
    au.n = 0;
    au.loaded = 1;
    au.gen = gen;
    au.atype = atype;
    au.col_nkeys = -1;
    const char *col = atype ? "albumsonger" : "songer";
    char sql[256];
    tk_snprintf(sql, sizeof sql,
                "select %s,count(distinct album),count(*),min(album) from songtable "
                "where ifnull(%s,'')!='' group by %s",
                col, col, col);
    toolsQueryDbTable("/mnt/data/database.db", sql, stat_row_cb, 0);
    if (au.n > 1) {
        qsort(au.rows, au.n, sizeof *au.rows, artist_stat_cmp);
        unsigned out = 0;
        for (unsigned i = 1; i < au.n; ++i) {
            if (au.rows[i].hash == au.rows[out].hash) {
                au.rows[out].albums += au.rows[i].albums;
                au.rows[out].songs += au.rows[i].songs;
                for (unsigned j = 0; j < au.rows[i].nkeys && au.rows[out].nkeys < 4; ++j)
                    au.rows[out].keys[au.rows[out].nkeys++] = au.rows[i].keys[j];
            } else {
                au.rows[++out] = au.rows[i];
            }
        }
        au.n = out + 1;
    }
}

/* Look up cached stats for artist. Returns 1 when found. */
int artists_ui_lookup(const char *artist, unsigned *albums, unsigned *songs, unsigned keys[4],
                      int *nkeys) {
    if (!artist || !*artist) return 0;
    artists_ui_refresh();
    int idx = artist_find(artist_hash(artist));
    if (idx < 0) return 0;
    if (albums) *albums = au.rows[idx].albums;
    if (songs) *songs = au.rows[idx].songs;
    if (keys) {
        for (int i = 0; i < 4; ++i) keys[i] = au.rows[idx].keys[i];
    }
    if (nkeys) *nkeys = au.rows[idx].nkeys;
    return 1;
}

/* Draw a crisp 2x2 cover collage at (x, y, side x side) from up to 4 cached .coverflow keys. */
void artists_collage_paint(widget_t *w, canvas_t *canvas, int x, int y, int side,
                           const unsigned keys[4], int nkeys) {
    if (!w || !canvas || !P(canvas, CANVAS_LCD) || side < 16) return;
    int half = side / 2;
    int nk = keys ? (nkeys > 4 ? 4 : (nkeys < 0 ? 0 : nkeys)) : 0;
    unsigned gen = __atomic_load_n(&library_gen, __ATOMIC_ACQUIRE);
    int hit = au.col_nkeys == nk && au.col_gen == gen;
    for (int i = 0; hit && i < nk; ++i)
        if (au.col_keys[i] != keys[i]) hit = 0;
    unsigned now = (unsigned)time_now_ms();
    if (!hit || (au.col_nv < nk && now - au.col_at >= 2000u)) {
        int nv = 0;
        char path[256];
        for (int i = 0; i < nk; ++i) {
            au.col_keys[i] = keys[i];
            if (!keys[i]) continue;
            tk_snprintf(path, sizeof path, PEQ_ROOT "/mnt/mmc/.coverflow/%08x.jpg", keys[i]);
            if (file_size(path) > 0) au.col_valid[nv++] = keys[i];
        }
        au.col_gen = gen;
        au.col_at = now;
        au.col_nkeys = nk;
        au.col_nv = nv;
    }
    int nv = au.col_nv;
    const unsigned *valid = au.col_valid;
    char url[264];
    if (!nv) {
        unsigned bitmap[64] = { 0 };
        if (!widget_load_image(w, "default_album_big", bitmap) && bitmap[0] && bitmap[1]) {
            rect_t src = { 0, 0, (int)bitmap[0], (int)bitmap[1] };
            rect_t dst = { x, y, side, side };
            canvas_draw_image(canvas, bitmap, &src, &dst);
        }
        return;
    }
    if (nv == 1) {
        tk_snprintf(url, sizeof url, "file://" PEQ_ROOT "/mnt/mmc/.coverflow/%08x.jpg", valid[0]);
        unsigned bitmap[64] = { 0 };
        if (!widget_load_image(w, url, bitmap) && bitmap[0] && bitmap[1]) {
            rect_t src = { 0, 0, (int)bitmap[0], (int)bitmap[1] };
            rect_t dst = { x, y, side, side };
            canvas_draw_image(canvas, bitmap, &src, &dst);
        }
        return;
    }
    for (int q = 0; q < 4; ++q) {
        unsigned k = valid[q % nv];
        tk_snprintf(url, sizeof url, "file://" PEQ_ROOT "/mnt/mmc/.coverflow/%08x.jpg", k);
        unsigned bitmap[64] = { 0 };
        if (widget_load_image(w, url, bitmap) || !bitmap[0] || !bitmap[1]) continue;
        rect_t src = { 0, 0, (int)bitmap[0], (int)bitmap[1] };
        rect_t dst = { x + (q & 1) * half, y + (q >> 1) * half, half, half };
        canvas_draw_image(canvas, bitmap, &src, &dst);
    }
}

/* Neo Artists rows (0xf004) are clean 36 px single-line artist names only. */
void artists_ui_paint_row(widget_t *w, canvas_t *canvas) {
    (void)w;
    (void)canvas;
}

typedef struct {
    const char *artist;
    int album_artist;
} all_qctx_t;

static int artist_all_query(void *ctx) {
    all_qctx_t *q = ctx;
    return q->album_artist ? getMusicByAlbumArtist(q->artist) : getMusicBySonger(q->artist);
}

/* Open "All Songs" detail view for the currently open artist (with 2x2 cover collage header). */
int artists_all_songs_open(const char *artist) {
    if (!artist || !*artist) return 0;
    void *tracks = song_list();
    if (!tracks) return 0;
    all_qctx_t qctx = { artist, I(artist_type, 0) == 1 };
    staged_into(tracks, artist_all_query, &qctx);
    library_sort_apply(tracks, SORT_CTX_SONGS);
    if (!deque_size(tracks)) {
        deque_destroy(tracks);
        return 0;
    }
    unsigned keys[4] = { 0 };
    int nk = 0;
    artists_ui_lookup(artist, 0, 0, keys, &nk);
    /* Also collect distinct album cover keys directly from tracks if lookup had < 4. */
    for (unsigned i = 0; nk < 4 && i < deque_size(tracks); ++i) {
        void *t = deque_at(tracks, i);
        unsigned k = tags_key(P(t, REC_ARTIST), P(t, REC_ALBUM));
        int dup = 0;
        for (int j = 0; j < nk; ++j)
            if (keys[j] == k) dup = 1;
        if (!dup) keys[nk++] = k;
    }
    if (!album_detail_open_artist_all(artist, tracks, keys, nk)) {
        deque_destroy(tracks);
        return 0;
    }
    return 1;
}
