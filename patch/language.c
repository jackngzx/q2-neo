/* Languages (docs/internals.md#languages). Q2 Neo ships built-in translations under /release/lang
 * as <code>.tsv files: a first line "# " and the language's own name, then one line per text,
 * three tab-separated fields: its key, the English it was written for, and the translation (\n,
 * \t and \\ escaped). Settings -> System -> Language (stock's page, its rows replaced) lists
 * English and every bundled table; a pick writes LANG under [Q2POD] in /mnt/data/config.ini and
 * restarts. Stock's keys and asset tr_text reach it through locale_info_tr (ringnav_locale_tr);
 * Q2 Neo's own English reaches it through tr(), its key the English itself. A line counts only
 * for the English it was written for, with matching printf conversions and non-empty text: any
 * relabelled row, changed sentence, or missing key falls back to English. */
#include "navigation.h"

#define LANG_DIR PEQ_ROOT "/release/lang" /* bundled tables, <code>.tsv */
#define LANG_BYTES (1u << 20)             /* a table's most */
#define LANG_PICKS 48                     /* max tables listed on Language page */

extern const char *stock_locale_tr_trampoline(void *, const char *);
extern int stock_language_trampoline(widget_t *, void *), ringnav_reboot(void);
static int active(char *code, char *path, unsigned n);

typedef struct {
    const char *key, *en, *text;
} lang_line_t;
static struct {
    int loaded;
    unsigned n;
    char *raw;
    lang_line_t *line;
    int picks; /* the page's tables: code and native display name */
    char code[LANG_PICKS][12], name[LANG_PICKS][48];
    int zh; /* the language in use is Chinese: its code starts "zh" */
} lg;

/* s's \n, \t and \\ undone in place; any other backslash stays. */
static void unescape(char *s) {
    char *o = s;
    for (; *s; ++s)
        if (*s == '\\' && (s[1] == 'n' || s[1] == 't' || s[1] == '\\'))
            ++s, *o++ = *s == 'n' ? '\n' : *s == 't' ? '\t' : '\\';
        else
            *o++ = *s;
    *o = 0;
}

static int in(const char *set, char c) {
    for (; *set; ++set)
        if (*set == c) return 1;
    return 0;
}
static const char *num(const char *e) {
    while (*e >= '0' && *e <= '9') ++e;
    return e;
}
/* Past a positional "n$" (n above 0) at e, else e. */
static const char *pos(const char *e) {
    const char *z = e, *p;
    while (*z == '0') ++z;
    p = num(z);
    return *p == '$' && p > z ? p + 1 : e;
}

/* The next printf conversion in s, as tools/langpack.py's conversions(): the spec glibc reads, "%",
 * a positional "n$", flags, width, precision, length, then a conversion's letter. "%%" (and "%5%")
 * and a spec with an unknown letter are none, unless a '*' or "n$" in it takes an argument. A spec
 * the string's end cuts short (glibc fails the whole call) is one conversion, *n 0, equal to any
 * other such end. Where it starts, its length in *n; 0 past the last. */
static const char *conversion(const char *s, unsigned *n) {
    for (; *s; ++s) {
        if (*s != '%') continue;
        const char *e = pos(s + 1), *p;
        while (*e && in("-+ #0'I", *e)) ++e;
        e = *e == '*' ? pos(e + 1) : num(e);
        if (*e == '.') ++e, e = *e == '*' ? pos(e + 1) : num(e);
        if ((*e == 'h' || *e == 'l') && e[1] == *e)
            e += 2;
        else if (*e && in("hlLqjzZt", *e))
            ++e;
        if (!*e) { /* cut short: glibc fails the whole call; one conversion of its own kind */
            *n = 0;
            return s;
        }
        for (p = s; p < e && *p != '*' && *p != '$'; ++p) {}
        /* a '*' or an "n$" takes its argument whatever follows; the letter, none to take, only when
         * known */
        if (p < e || (*e != '%' && in("diouxXeEfFgGaAcspnCSm", *e))) {
            *n = (unsigned)(e + 1 - s);
            return s;
        }
        s = e;
    }
    return 0;
}

/* Whether a and b hold the same conversions in the same order: a %s where a %d was crashes. */
static int same_conversions(const char *a, const char *b) {
    unsigned m = 0, n = 0;
    for (;;) {
        a = conversion(a, &m), b = conversion(b, &n);
        if (!a || !b) return a == b;
        if (m != n || memcmp(a, b, m)) return 0;
        if (!m) return 1; /* the ends, the last of each */
        a += m, b += n;
    }
}

static int by_key(const lang_line_t *a, const lang_line_t *b) {
    int c = strcmp(a->key, b->key);
    return c ? c : strcmp(a->en, b->en);
}
static int by_key_sort(const void *a, const void *b) { return by_key(a, b); }

/* The translation of key written for en, or 0. */
static const char *find(const char *key, const char *en) {
    lang_line_t want = { key, en, 0 };
    unsigned lo = 0, hi = lg.n;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        int c = by_key(&lg.line[mid], &want);
        if (!c) return lg.line[mid].text;
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return 0;
}

/* Read the active table once on the first text asked for (the UI thread's, as stock builds Home).
 * A line without three fields, a key or a text, or with other conversions than its English, is
 * skipped. ponytail: the whole file stays in RAM, LANG_BYTES at most. */
static void lang_load(void) {
    unsigned n = 0, lines = 1, m = 0;
    char code[256], path[96];
    lg.loaded = 1;
    char *raw = active(code, path, sizeof path) ? read_all(path, LANG_BYTES, &n) : 0;
    if (!raw) return;
    for (unsigned i = 0; i < n; ++i) lines += raw[i] == '\n';
    lang_line_t *line = calloc(lines, sizeof *line);
    for (char *p = raw, *end = raw + n; line && p < end;) {
        char *e = p, *f[3] = { p, 0, 0 };
        while (e < end && *e != '\n') ++e;
        *e = 0;
        if (e > p && e[-1] == '\r') e[-1] = 0;
        int k = 1;
        for (char *c = p; *c; ++c)
            if (*c == '\t') {
                *c = 0;
                if (k == 3) break;
                f[k++] = c + 1;
            }
        if (k == 3 && *p != '#') {
            for (int i = 0; i < 3; ++i) unescape(f[i]);
            if (*f[0] && *f[2] && same_conversions(f[1], f[2]))
                line[m++] = (lang_line_t){ f[0], f[1], f[2] };
        }
        p = e + 1;
    }
    if (!m) {
        free(line), free(raw);
        return;
    }
    qsort(line, m, sizeof *line, by_key_sort);
    lg.raw = raw, lg.line = line, lg.n = m;
    lg.zh = code[0] == 'z' && code[1] == 'h';
}

/* Whether the language in use is Chinese, as lang_load last read it: a flag alone, safe off the UI
 * thread, 0 before the first text is asked for. */
int language_zh(void) { return lg.zh; }

/* Q2 Neo's own English, translated: the same pointer when the language has no line for it. */
const char *tr(const char *en) {
    if (!lg.loaded) lang_load();
    const char *t = en && lg.n ? find(en, en) : 0;
    return t ? t : en;
}

/* locale_info_tr: stock's text for key (its en_US table's, or key itself when the table has
 * none, as an asset's English tr_text), then the active table's line for that key and English. */
const char *ringnav_locale_tr(void *info, const char *key) {
    const char *en = stock_locale_tr_trampoline(info, key);
    if (!lg.loaded) lang_load();
    const char *t = key && en && lg.n ? find(key, en) : 0;
    return t ? t : en;
}

/* Stock's T9 keyboard as it loads (ringnav_ui_load), built afresh at each open. With a Chinese
 * pack it starts on stock's pinyin page, by the two calls stock's own key to it makes (0x5f0a38,
 * 0x5f0ac8: the page, then its lang), and the capitals' case key leads there, so one key takes
 * lower, upper and pinyin in turn; the pinyin page's own key goes back to lower. A search or
 * free text starts there: a text box (input_type 0, as stock reads it at 0x69f77c). A sign-in
 * keeps the letters: a password box (kbwifipass_dialog and searchbox_dialog name kb_default_t9
 * for theirs), Wi-Fi's editwifi_dialog, whose one text box takes a network's name or its
 * password, and fields marked _ringnav_letters.
 * ponytail: stock's engine has Simplified pinyin alone (0x6b1060: zh_cn or en_us), so a
 * Traditional pack gets Simplified candidates and Japanese or Korean have no method; another
 * needs an engine of its own. */
void language_keyboard(widget_t *kb) {
    if (tk_strcmp(widget_get_prop_str(kb, "name", ""), "kb_default_t9")) return;
    input_method_t *im = input_method();
    widget_t *box = im ? P(im, IM_WIDGET) : (void *)0; /* set before it loads (0x69f734) */
    if (!box || widget_get_prop_int(box, "input_type", -1) ||
        widget_get_prop_int(box, "_ringnav_letters", 0) ||
        !tk_strcmp(widget_get_prop_str(window_of(box), "name", ""), "editwifi_dialog"))
        return;
    if (!lg.loaded) lang_load();
    widget_t *panel = lg.zh ? widget_lookup(kb, "panel", 1) : 0,
             *upper = panel ? widget_lookup(kb, "upper", 1) : 0,
             *key = upper ? widget_lookup(upper, "page:lower", 1) : 0; /* case key: shift's after */
    if (!key) return;
    widget_set_name(key, "page:chinese");
    widget_set_text_utf8(key, "中");
    pages_set_active_by_name(panel, "chinese");
    input_method_set_lang(im, "zh_cn");
}

/* How many of s's first characters make a code: letters and '_', 2 to 11 of them; 0 for fewer
 * or more. */
static unsigned code_len(const char *s) {
    unsigned k = 0;
    while ((s[k] >= 'a' && s[k] <= 'z') || (s[k] >= 'A' && s[k] <= 'Z') || s[k] == '_') ++k;
    return k >= 2 && k <= 11 ? k : 0;
}

/* A table name's code, a code and ".tsv". */
static int table_code(const char *name, char *code) {
    unsigned k = code_len(name);
    if (!k || strcmp(name + k, ".tsv")) return 0;
    memcpy(code, name, k), code[k] = 0;
    return 1;
}

/* The language in use: LANG under Q2POD names it (code holds 256, stock's config line) and its
 * bundled table, /release/lang/<code>.tsv, into path, is there. A config.ini replaced (Reset) or
 * emptied, or an unknown code, is English: 0, code "". */
static int active(char *code, char *path, unsigned n) {
    toolsReadConfig("/mnt/data/config.ini", "Q2POD", "LANG", code, "");
    code[255] = 0;
    if (*code && code_len(code) == strlen(code)) {
        tk_snprintf(path, n, LANG_DIR "/%s.tsv", code);
        if (!access(path, 0)) return 1;
    }
    *code = 0;
    return 0;
}

/* Scan bundled tables in LANG_DIR into lg's picks (sorted by code), reading each table's native
 * display name from its first "# " line (falling back to the code). Returns 1 when any table is
 * present. */
int language_offered(void) {
    lg.picks = 0;
    void *t = opendir(LANG_DIR);
    for (struct dirent *f; t && (f = readdir(t)) && lg.picks < LANG_PICKS;) {
        int i = lg.picks, dup = 0;
        if (!table_code(f->d_name, lg.code[i])) continue;
        for (int j = 0; j < i; ++j) dup |= !strcmp(lg.code[j], lg.code[i]);
        if (dup) continue;
        char path[96], head[sizeof lg.name[i] + 2] = "";
        tk_snprintf(path, sizeof path, LANG_DIR "/%s", f->d_name);
        void *h = fopen(path, "rb");
        if (!h) continue;
        head[fread(head, 1, sizeof head - 1, h)] = 0;
        fclose(h);
        for (char *c = head; *c; ++c)
            if (*c == '\n' || *c == '\r') *c = 0;
        tk_snprintf(lg.name[i], sizeof lg.name[i], "%s",
                    !strncmp(head, "# ", 2) && head[2] ? head + 2 : lg.code[i]);
        lg.picks++;
    }
    if (t) closedir(t);
    for (int i = 1; i < lg.picks; ++i) {
        char tc[12], tn[48];
        memcpy(tc, lg.code[i], sizeof tc);
        memcpy(tn, lg.name[i], sizeof tn);
        int j = i - 1;
        while (j >= 0 && strcmp(lg.code[j], tc) > 0) {
            memcpy(lg.code[j + 1], lg.code[j], sizeof tc);
            memcpy(lg.name[j + 1], lg.name[j], sizeof tn);
            --j;
        }
        memcpy(lg.code[j + 1], tc, sizeof tc);
        memcpy(lg.name[j + 1], tn, sizeof tn);
    }
    return lg.picks > 0;
}

/* A pick: write LANG under [Q2POD] in config.ini and restart. */
static int lang_pick(void *ctx, event_t *event) {
    (void)event;
    int i = (int)(long)ctx; /* -1 English */
    char was[256], path[96];
    active(was, path, sizeof path);
    if (i >= lg.picks || !strcmp(was, i < 0 ? "" : lg.code[i])) return 0;
    if (!restart_asked()) return 0;
    toolsWriteConfig("/mnt/data/config.ini", "Q2POD", "LANG", i < 0 ? "" : lg.code[i]);
    ringnav_reboot();
    return 0;
}

/* systemset_language_page_init: stock's list of its own tables gives way to English and the
 * bundled tables, the one in use ticked. */
int ringnav_language(widget_t *win, void *ctx) {
    int result = stock_language_trampoline(win, ctx);
    widget_t *view = win ? widget_lookup(win, "scroll_view_language", 1) : (void *)0;
    if (!view) return result;
    char was[256], path[96];
    active(was, path, sizeof path);
    language_offered();
    widget_destroy_children(view);
    for (int i = -1; i < lg.picks; ++i)
        widget_set_text_utf8(list_row(view,
                                      !strcmp(was, i < 0 ? "" : lg.code[i]) ? "select" : "unselect",
                                      lang_pick, (void *)(long)i),
                             i < 0 ? "English" : lg.name[i]);
    return result;
}
