/* Romaji / Korean romanization search matcher (patch/rotary_search.c, patch/library_lists.c):
 * lets ASCII search queries match Japanese (Hiragana, Katakana, Kanji) and Korean (Hangul)
 * artist, album, and song names.
 *
 * - Korean Hangul syllables (U+AC00..D7A3) decompose mathematically into Revised Romanization
 *   (with natural g/k, d/t, b/p, r/l initial consonant alternatives so "kim", "park", "bangtan",
 *   "seoul", "aiyu" all match).
 * - Japanese Hiragana (U+3040..309F) and Katakana (U+30A0..30FF) convert via deterministic
 *   Hepburn rules (digraphs, sokuon doubling, chōonpu, ha/wa, he/e, wo/o particles).
 * - Japanese Kanji (U+4E00..9FFF) readings load lazily once from /release/lang/kanji.bin (Q2KJ
 *   binary table, ~39 KB, binary-searched in O(log N)).
 * - Both queries and romanized outputs fold through romanize_fold() so Hepburn/Kunrei spelling
 *   (shi/si, chi/ti, tsu/tu, fu/hu, ji/zi, sha/sya, etc.) and long vowels (ou/oo/oh -> o,
 *   uu -> u) match interchangeably regardless of spacing. */
#include "navigation.h"

#define KANJI_BIN PEQ_ROOT "/release/lang/kanji.bin"
#define KANJI_MAX_BYTES (128u << 10)
#define RM_MAX_TOKS 64
#define RM_MAX_ALTS 4
#define RM_ALT_LEN 24
#define RM_BUDGET 256

static struct {
    int tried;
    unsigned char *buf;
    unsigned len;
    unsigned count;
    unsigned pool_off;
} kj;

static unsigned rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }

/* Load /release/lang/kanji.bin once on first Kanji lookup. */
static void kj_load(void) {
    kj.tried = 1;
    unsigned n = 0;
    unsigned char *b = (unsigned char *)read_all(KANJI_BIN, KANJI_MAX_BYTES, &n);
    if (!b) return;
    if (n < 8 || memcmp(b, "Q2KJ", 4) || rd16(b + 6) != 0) {
        free(b);
        return;
    }
    unsigned count = rd16(b + 4);
    unsigned pool = 8u + 4u * count;
    if (pool >= n || b[n - 1] != 0) {
        free(b);
        return;
    }
    kj.buf = b, kj.len = n, kj.count = count, kj.pool_off = pool;
}

/* Look up '/'-separated folded ASCII readings for BMP kanji cp, or NULL. */
static const char *kj_lookup(unsigned cp) {
    if (!kj.tried) kj_load();
    if (!kj.buf || !kj.count || cp < 0x4e00 || cp > 0x9fff) return (void *)0;
    unsigned lo = 0, hi = kj.count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        unsigned k = rd16(kj.buf + 8u + 4u * mid);
        if (k == cp) {
            unsigned off = rd16(kj.buf + 10u + 4u * mid);
            if (kj.pool_off + off >= kj.len) return (void *)0;
            return (const char *)(kj.buf + kj.pool_off + off);
        }
        if (k < cp)
            lo = mid + 1;
        else
            hi = mid;
    }
    return (void *)0;
}

/* Decode one UTF-8 codepoint from *pp and advance *pp; returns 0 at NUL. */
static unsigned utf8_next(const char **pp) {
    const unsigned char *s = (const unsigned char *)*pp;
    unsigned c = *s;
    if (!c) return 0;
    if (c < 0x80) {
        *pp = (const char *)(s + 1);
        return c;
    }
    if ((c & 0xe0) == 0xc0 && (s[1] & 0xc0) == 0x80) {
        *pp = (const char *)(s + 2);
        return ((c & 0x1f) << 6) | (s[1] & 0x3f);
    }
    if ((c & 0xf0) == 0xe0 && (s[1] & 0xc0) == 0x80 && (s[2] & 0xc0) == 0x80) {
        *pp = (const char *)(s + 3);
        return ((c & 0x0f) << 12) | ((s[1] & 0x3f) << 6) | (s[2] & 0x3f);
    }
    if ((c & 0xf8) == 0xf0 && (s[1] & 0xc0) == 0x80 && (s[2] & 0xc0) == 0x80 &&
        (s[3] & 0xc0) == 0x80) {
        *pp = (const char *)(s + 4);
        return ((c & 0x07) << 18) | ((s[1] & 0x3f) << 12) | ((s[2] & 0x3f) << 6) | (s[3] & 0x3f);
    }
    *pp = (const char *)(s + 1);
    return 0xfffd;
}

static unsigned utf8_peek(const char *p) {
    const char *t = p;
    return utf8_next(&t);
}

/* Canonical romaji fold matching tools/kanji_table.py romaji_fold() (keeping ASCII digits too). */
unsigned romanize_fold(char *out, unsigned cap, const char *in) {
    if (!out || !cap) return 0;
    out[0] = 0;
    if (!in) return 0;
    char tmp[128];
    unsigned n = 0;
    for (const char *p = in; *p && n + 1 < sizeof tmp; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c >= 'A' && c <= 'Z') c += 32;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) tmp[n++] = (char)c;
    }
    tmp[n] = 0;
    /* Pass 1: Hepburn/Kunrei digraph & consonant normalization */
    char mid[128];
    unsigned m = 0;
    for (unsigned i = 0; i < n && m + 4 < sizeof mid;) {
        if (i + 2 < n && (!memcmp(tmp + i, "tch", 3) || !memcmp(tmp + i, "cch", 3))) {
            mid[m++] = 't', i += 1; /* leaves "ch" for chi->ti, cha/chu/cho->tya/tyu/tyo */
        } else if (i + 2 < n && !memcmp(tmp + i, "shi", 3)) {
            mid[m++] = 's', mid[m++] = 'i', i += 3;
        } else if (i + 2 < n && !memcmp(tmp + i, "chi", 3)) {
            mid[m++] = 't', mid[m++] = 'i', i += 3;
        } else if (i + 2 < n && !memcmp(tmp + i, "tsu", 3)) {
            mid[m++] = 't', mid[m++] = 'u', i += 3;
        } else if (i + 2 < n && tmp[i] == 's' && tmp[i + 1] == 'h' &&
                   (tmp[i + 2] == 'a' || tmp[i + 2] == 'u' || tmp[i + 2] == 'o')) {
            mid[m++] = 's', mid[m++] = 'y', mid[m++] = tmp[i + 2], i += 3;
        } else if (i + 2 < n && tmp[i] == 'c' && tmp[i + 1] == 'h' &&
                   (tmp[i + 2] == 'a' || tmp[i + 2] == 'u' || tmp[i + 2] == 'o')) {
            mid[m++] = 't', mid[m++] = 'y', mid[m++] = tmp[i + 2], i += 3;
        } else if (i + 1 < n && tmp[i] == 'j' &&
                   (tmp[i + 1] == 'a' || tmp[i + 1] == 'u' || tmp[i + 1] == 'o')) {
            mid[m++] = 'z', mid[m++] = 'y', mid[m++] = tmp[i + 1], i += 2;
        } else if (i + 1 < n && !memcmp(tmp + i, "fu", 2)) {
            mid[m++] = 'h', mid[m++] = 'u', i += 2;
        } else if (i + 1 < n && (!memcmp(tmp + i, "ji", 2) || !memcmp(tmp + i, "di", 2))) {
            mid[m++] = 'z', mid[m++] = 'i', i += 2;
        } else if (i + 1 < n && !memcmp(tmp + i, "du", 2)) {
            mid[m++] = 'z', mid[m++] = 'u', i += 2;
        } else {
            mid[m++] = tmp[i++];
        }
    }
    mid[m] = 0;
    /* Pass 2: long-vowel collapse (ou/oo/oh -> o, uu -> u, aa -> a, ii -> i, ee -> e) */
    unsigned o = 0;
    for (unsigned i = 0; i < m && o + 1 < cap; ++i) {
        char c = mid[i];
        if (o > 0) {
            char prev = out[o - 1];
            if (prev == 'o' && (c == 'u' || c == 'o' || c == 'h')) continue;
            if ((prev == 'a' || prev == 'i' || prev == 'u' || prev == 'e') && c == prev) continue;
        }
        out[o++] = c;
    }
    out[o] = 0;
    return o;
}

/* 1 iff query is pure ASCII with >= 2 folded chars (and at least one letter), suitable for
 * romaji / romanized Hangul matching. */
int romanize_ascii_query(const char *q) {
    if (!q || !*q) return 0;
    int letters = 0;
    for (const unsigned char *p = (const unsigned char *)q; *p; ++p) {
        if (*p >= 0x80) return 0;
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) ++letters;
    }
    if (letters < 1) return 0;
    char folded[96];
    return romanize_fold(folded, sizeof folded, q) >= 2;
}

/* Fast check: 1 iff s contains Japanese Kana/Kanji or Korean Hangul. */
int romanize_has_cjk(const char *s) {
    if (!s) return 0;
    while (*s) {
        unsigned cp = utf8_next(&s);
        if ((cp >= 0x3040 && cp <= 0x30ff) || (cp >= 0x4e00 && cp <= 0x9fff) ||
            (cp >= 0xac00 && cp <= 0xd7a3) || (cp >= 0x3131 && cp <= 0x3163))
            return 1;
    }
    return 0;
}

/* Hiragana U+3041..U+3094 -> Hepburn romaji (Katakana U+30A1..U+30F4 shifts by -0x60). */
static const char *kana_base(unsigned cp) {
    static const char *const tbl[] = {
        /* 3041 */ "a",
        "a",
        "i",
        "i",
        "u",
        "u",
        "e",
        "e",
        "o",
        "o",
        /* 304b */ "ka",
        "ga",
        "ki",
        "gi",
        "ku",
        "gu",
        "ke",
        "ge",
        "ko",
        "go",
        /* 3055 */ "sa",
        "za",
        "shi",
        "ji",
        "su",
        "zu",
        "se",
        "ze",
        "so",
        "zo",
        /* 305f */ "ta",
        "da",
        "chi",
        "ji",
        "",
        "tsu",
        "zu",
        "te",
        "de",
        "to",
        "do",
        /* 306a */ "na",
        "ni",
        "nu",
        "ne",
        "no",
        /* 306f */ "ha",
        "ba",
        "pa",
        "hi",
        "bi",
        "pi",
        "fu",
        "bu",
        "pu",
        "he",
        "be",
        "pe",
        "ho",
        "bo",
        "po",
        /* 307e */ "ma",
        "mi",
        "mu",
        "me",
        "mo",
        /* 3083 */ "ya",
        "ya",
        "yu",
        "yu",
        "yo",
        "yo",
        /* 3089 */ "ra",
        "ri",
        "ru",
        "re",
        "ro",
        /* 308e */ "wa",
        "wa",
        "wi",
        "we",
        "wo",
        "n",
        "vu",
    };
    if (cp < 0x3041 || cp > 0x3094) return (void *)0;
    return tbl[cp - 0x3041];
}

/* Combine base kana + small modifier (ゃ/ゅ/ょ/ぁ/ぃ/ぅ/ぇ/ぉ) into out; returns 1 if combined. */
static int kana_digraph(unsigned a, unsigned b, char *out, unsigned cap) {
    const char *v = (void *)0;
    if (b == 0x3083)
        v = "ya";
    else if (b == 0x3085)
        v = "yu";
    else if (b == 0x3087)
        v = "yo";
    if (v) {
        const char *p = (void *)0;
        switch (a) {
        case 0x304d:
            p = "k";
            break;
        case 0x304e:
            p = "g";
            break;
        case 0x3057:
            p = "s";
            break;
        case 0x3058:
            p = "z";
            break;
        case 0x3061:
            p = "t";
            break;
        case 0x3062:
            p = "z";
            break;
        case 0x306b:
            p = "n";
            break;
        case 0x3072:
            p = "h";
            break;
        case 0x3073:
            p = "b";
            break;
        case 0x3074:
            p = "p";
            break;
        case 0x307f:
            p = "m";
            break;
        case 0x308a:
            p = "r";
            break;
        default:
            break;
        }
        if (p) {
            tk_snprintf(out, cap, "%s%s", p, v);
            return 1;
        }
    }
    const char *sv = (void *)0;
    if (b == 0x3041)
        sv = "a";
    else if (b == 0x3043)
        sv = "i";
    else if (b == 0x3045)
        sv = "u";
    else if (b == 0x3047)
        sv = "e";
    else if (b == 0x3049)
        sv = "o";
    if (sv) {
        const char *p = (void *)0;
        if (a == 0x3075)
            p = "f"; /* ふぁ/ふぃ/ふぇ/ふぉ */
        else if (a == 0x3094)
            p = "v"; /* ヴァ/ヴィ/ヴェ/ヴォ */
        else if (a == 0x3066 && (b == 0x3043 || b == 0x3045))
            p = "t"; /* ティ/トゥ */
        else if (a == 0x3067 && (b == 0x3043 || b == 0x3045))
            p = "d"; /* ディ/ドゥ */
        else if (a == 0x3046 && (b == 0x3043 || b == 0x3047 || b == 0x3049))
            p = "w"; /* ウィ/ウェ/ウォ */
        else if (a == 0x3064 && b == 0x3041)
            p = "ts"; /* ツァ */
        if (p) {
            tk_snprintf(out, cap, "%s%s", p, sv);
            return 1;
        }
    }
    return 0;
}

typedef struct {
    unsigned char n;
    unsigned char splittable; /* 1 for single-alt linear runs where matches can start mid-token */
    char alt[RM_MAX_ALTS][RM_ALT_LEN];
} rm_tok_t;

static void push_run(rm_tok_t *toks, unsigned *ntoks, char *run, unsigned *rlen) {
    if (!*rlen) return;
    run[*rlen] = 0;
    char folded[128];
    unsigned flen = romanize_fold(folded, sizeof folded, run);
    *rlen = 0;
    /* Split long linear runs into RM_ALT_LEN - 1 chunks so nothing truncates. */
    for (unsigned pos = 0; pos < flen && *ntoks < RM_MAX_TOKS;) {
        unsigned take = flen - pos;
        if (take >= RM_ALT_LEN) take = RM_ALT_LEN - 1;
        rm_tok_t *t = &toks[(*ntoks)++];
        t->n = 1;
        t->splittable = 1;
        memcpy(t->alt[0], folded + pos, take);
        t->alt[0][take] = 0;
        pos += take;
    }
}

static void append_run(char *run, unsigned *rlen, unsigned rcap, const char *s) {
    for (; *s && *rlen + 1 < rcap; ++s) run[(*rlen)++] = *s;
}

static unsigned norm_kana(unsigned cp) {
    if (cp >= 0x30a1 && cp <= 0x30f4) return cp - 0x60;
    return cp;
}

/* Tokenize text into folded romaji/romanized tokens (linear runs + branching Kanji/Hangul tokens).
 */
static unsigned tokenize(const char *text, rm_tok_t *toks) {
    static const char *const h_ini[19] = { "g",  "kk", "n", "d",  "tt", "r", "m", "b", "pp", "s",
                                           "ss", "",   "j", "jj", "ch", "k", "t", "p", "h" };
    static const char *const h_alt[19] = { "k", 0, 0, "t", 0, "l", 0, "p", 0, 0,
                                           0,   0, 0, 0,   0, 0,   0, 0,   0 };
    static const char *const h_med[21] = { "a",  "ae", "ya", "yae", "eo", "e",  "yeo",
                                           "ye", "o",  "wa", "wae", "oe", "yo", "u",
                                           "wo", "we", "wi", "yu",  "eu", "ui", "i" };
    static const char *const h_fin[28] = { "",  "k",  "k", "k", "n", "n", "n", "t", "l", "k",
                                           "m", "l",  "l", "l", "l", "l", "m", "p", "p", "t",
                                           "t", "ng", "t", "t", "k", "t", "p", "t" };

    unsigned ntoks = 0, rlen = 0;
    char run[128];
    int geminate = 0;

    while (*text && ntoks < RM_MAX_TOKS) {
        unsigned cp = utf8_next(&text);
        /* ASCII letters/digits */
        if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9')) {
            geminate = 0;
            if (rlen + 1 < sizeof run) run[rlen++] = (char)cp;
            continue;
        }
        /* Japanese chōonpu (ー): long vowels are already folded */
        if (cp == 0x30fc) {
            geminate = 0;
            continue;
        }
        /* Kanji iteration mark 々: repeat previous token */
        if (cp == 0x3005) {
            geminate = 0;
            push_run(toks, &ntoks, run, &rlen);
            if (ntoks > 0 && ntoks < RM_MAX_TOKS) {
                toks[ntoks] = toks[ntoks - 1];
                ntoks++;
            }
            continue;
        }
        /* Hiragana / Katakana */
        unsigned k = norm_kana(cp);
        if (k >= 0x3041 && k <= 0x3094) {
            if (k == 0x3063) { /* っ / ッ */
                geminate = 1;
                continue;
            }
            /* Particle alternatives for Hiragana は (ha/wa), へ (he/e), を (wo/o) */
            if (!geminate && (cp == 0x306f || cp == 0x3078 || cp == 0x3092)) {
                push_run(toks, &ntoks, run, &rlen);
                if (ntoks < RM_MAX_TOKS) {
                    rm_tok_t *t = &toks[ntoks++];
                    t->n = 2;
                    t->splittable = 0;
                    if (cp == 0x306f) {
                        tk_snprintf(t->alt[0], RM_ALT_LEN, "ha");
                        tk_snprintf(t->alt[1], RM_ALT_LEN, "wa");
                    } else if (cp == 0x3078) {
                        tk_snprintf(t->alt[0], RM_ALT_LEN, "he");
                        tk_snprintf(t->alt[1], RM_ALT_LEN, "e");
                    } else {
                        tk_snprintf(t->alt[0], RM_ALT_LEN, "wo");
                        tk_snprintf(t->alt[1], RM_ALT_LEN, "o");
                    }
                }
                continue;
            }
            char syl[8] = "";
            unsigned next_k = norm_kana(utf8_peek(text));
            if (next_k >= 0x3041 && next_k <= 0x3087 && kana_digraph(k, next_k, syl, sizeof syl)) {
                utf8_next(&text);
            } else {
                const char *b = kana_base(k);
                if (b) tk_snprintf(syl, sizeof syl, "%s", b);
            }
            if (syl[0]) {
                if (geminate) {
                    char first = syl[0];
                    if (first != 'a' && first != 'e' && first != 'i' && first != 'o' &&
                        first != 'u' && rlen + 1 < sizeof run)
                        run[rlen++] = first;
                    geminate = 0;
                }
                append_run(run, &rlen, sizeof run, syl);
            } else {
                geminate = 0;
            }
            continue;
        }
        geminate = 0;
        /* Korean Hangul precomposed syllable (U+AC00..U+D7A3) */
        if (cp >= 0xac00 && cp <= 0xd7a3) {
            unsigned s = cp - 0xac00;
            unsigned ini = s / 588u, med = (s % 588u) / 28u, fin = s % 28u;
            char primary[16];
            tk_snprintf(primary, sizeof primary, "%s%s%s", h_ini[ini], h_med[med], h_fin[fin]);
            if (h_alt[ini]) {
                push_run(toks, &ntoks, run, &rlen);
                if (ntoks < RM_MAX_TOKS) {
                    rm_tok_t *t = &toks[ntoks++];
                    t->n = 0;
                    t->splittable = 0;
                    if (romanize_fold(t->alt[t->n], RM_ALT_LEN, primary)) t->n++;
                    char altbuf[16];
                    tk_snprintf(altbuf, sizeof altbuf, "%s%s%s", h_alt[ini], h_med[med],
                                h_fin[fin]);
                    if (t->n < RM_MAX_ALTS && romanize_fold(t->alt[t->n], RM_ALT_LEN, altbuf) &&
                        strcmp(t->alt[0], t->alt[t->n]))
                        t->n++;
                    if (!t->n) ntoks--;
                }
            } else {
                append_run(run, &rlen, sizeof run, primary);
            }
            continue;
        }
        /* Japanese Kanji (U+4E00..U+9FFF) */
        if (cp >= 0x4e00 && cp <= 0x9fff) {
            push_run(toks, &ntoks, run, &rlen);
            const char *readings = kj_lookup(cp);
            if (readings && ntoks < RM_MAX_TOKS) {
                rm_tok_t *t = &toks[ntoks++];
                t->n = 0;
                t->splittable = 0;
                const char *p = readings;
                while (*p && t->n < RM_MAX_ALTS) {
                    unsigned klen = 0;
                    while (p[klen] && p[klen] != '/') ++klen;
                    if (klen > 0) {
                        unsigned take = klen < RM_ALT_LEN - 1 ? klen : RM_ALT_LEN - 1;
                        memcpy(t->alt[t->n], p, take);
                        t->alt[t->n][take] = 0;
                        t->n++;
                    }
                    p += klen;
                    if (*p == '/') ++p;
                }
                if (!t->n) ntoks--;
            }
            continue;
        }
    }
    push_run(toks, &ntoks, run, &rlen);
    return ntoks;
}

static int collapsed_vowel(char prev, char cur) {
    if (prev == 'o' && (cur == 'u' || cur == 'o' || cur == 'h')) return 1;
    return (prev == 'a' || prev == 'i' || prev == 'u' || prev == 'e') && cur == prev;
}

/* Bounded recursive matcher: checks if q[qpos..qlen) matches starting at toks[idx] + off. */
static int match_from(const rm_tok_t *toks, unsigned ntoks, unsigned idx, unsigned off,
                      const char *q, unsigned qlen, unsigned qpos, int *budget) {
    if (qpos >= qlen) return 1;
    if (idx >= ntoks || *budget <= 0) return 0;
    --(*budget);
    const rm_tok_t *t = &toks[idx];
    for (unsigned a = 0; a < t->n; ++a) {
        if (off > 0 && a > 0) break;
        const char *s = t->alt[a];
        unsigned slen = strlen(s);
        if (off >= slen) continue;
        s += off;
        slen -= off;
        /* Try matching directly, and if qpos > 0 and s[0] is a long-vowel continuation of
         * q[qpos - 1] (e.g. 藤 "huzi" + 井 "i" -> "huzi"), also try skipping that folded vowel. */
        for (unsigned skip = 0; skip < 2; ++skip) {
            if (skip) {
                if (off > 0 || qpos == 0 || !collapsed_vowel(q[qpos - 1], s[0])) break;
                ++s, --slen;
                if (!slen) {
                    if (match_from(toks, ntoks, idx + 1, 0, q, qlen, qpos, budget)) return 1;
                    break;
                }
            }
            unsigned rem = qlen - qpos;
            unsigned take = slen < rem ? slen : rem;
            if (!memcmp(s, q + qpos, take)) {
                if (qpos + take >= qlen) return 1;
                if (match_from(toks, ntoks, idx + 1, 0, q, qlen, qpos + take, budget)) return 1;
            }
        }
    }
    return 0;
}

/* Match ASCII query against Japanese/Korean text: returns 2 on prefix match, 1 on substring match,
 * 0 on no match. */
int romanize_match(const char *text, const char *query) {
    if (!text || !*text || !query || !*query || !romanize_has_cjk(text)) return 0;
    char q[96];
    unsigned qlen = romanize_fold(q, sizeof q, query);
    if (qlen < 2) return 0;
    rm_tok_t toks[RM_MAX_TOKS];
    unsigned ntoks = tokenize(text, toks);
    if (!ntoks) return 0;
    int budget = RM_BUDGET;
    if (match_from(toks, ntoks, 0, 0, q, qlen, 0, &budget)) return 2;
    for (unsigned i = 0; i < ntoks; ++i) {
        if (toks[i].splittable) {
            unsigned slen = strlen(toks[i].alt[0]);
            for (unsigned off = (i == 0 ? 1u : 0u); off < slen; ++off) {
                budget = RM_BUDGET;
                if (match_from(toks, ntoks, i, off, q, qlen, 0, &budget)) return 1;
            }
        } else if (i > 0) {
            budget = RM_BUDGET;
            if (match_from(toks, ntoks, i, 0, q, qlen, 0, &budget)) return 1;
        }
    }
    return 0;
}
