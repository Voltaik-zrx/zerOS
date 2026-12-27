/*
 * Bash-style shell pattern matching (glob patterns for `case`,
 * `${var#pat}`, `${var/pat/rep}` and, later, pathname expansion).
 *
 * Behaviour follows GNU Bash's pattern language subset:
 *   *        any string (including empty)
 *   ?        any single character
 *   [...]    bracket expression, optionally [!...] or [^...], with a-z ranges
 *   \x       literal x
 * Matching here operates on explicit lengths so it also serves for bounding
 * prefixes/suffixes; the public wrapper takes NUL-terminated strings.
 */
#include "zb_internal.h"
#include <zerox/string.h>

static char pat_fold_char(char c, int fold)
{
    if (fold && c >= 'A' && c <= 'Z') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

/*
 * Match one bracket expression starting at p[*pi] == '['.
 * Returns 1 on a match (advancing *pi past ']'), 0 on a non-match (also
 * advancing *pi), or -1 when the bracket is unterminated (caller treats '['
 * as a literal).
 */
static int pat_bracket(const char *p, size_t pn, size_t *pi, char ch,
                       int fold)
{
    size_t i = *pi + 1;
    int negate = 0;
    if (i < pn && (p[i] == '!' || p[i] == '^')) {
        negate = 1;
        i++;
    }
    int matched = 0;
    int first = 1;
    size_t start = i;
    char fc = pat_fold_char(ch, fold);
    while (i < pn) {
        if (p[i] == ']' && !first) {
            i++;
            *pi = i;
            return negate ? !matched : matched;
        }
        first = 0;
        char lo = p[i++];
        if (lo == '\\' && i < pn) {
            lo = p[i++];
        }
        if (i + 1 < pn && p[i] == '-' && p[i + 1] != ']') {
            i++;
            char hi = p[i++];
            if (hi == '\\' && i < pn) {
                hi = p[i++];
            }
            char flo = pat_fold_char(lo, fold);
            char fhi = pat_fold_char(hi, fold);
            if (flo > fhi) {
                char t = flo;
                flo = fhi;
                fhi = t;
            }
            if (fc >= flo && fc <= fhi) {
                matched = 1;
            }
        } else {
            if (fc == pat_fold_char(lo, fold)) {
                matched = 1;
            }
        }
    }
    (void)start;
    *pi = pn;
    return -1;
}

static int pat_match_rec(const char *p, size_t pn, size_t pi,
                         const char *s, size_t sn, size_t si,
                         int fold, int *steps)
{
    if (++(*steps) > 200000) {
        return 0;
    }
    while (pi < pn) {
        char pc = p[pi];
        if (pc == '*') {
            while (pi < pn && p[pi] == '*') {
                pi++;
            }
            if (pi == pn) {
                return 1;
            }
            for (size_t k = si; k <= sn; k++) {
                if (pat_match_rec(p, pn, pi, s, sn, k, fold, steps)) {
                    return 1;
                }
            }
            return 0;
        }
        if (si >= sn) {
            return 0;
        }
        if (pc == '?') {
            pi++;
            si++;
            continue;
        }
        if (pc == '\\') {
            pi++;
            if (pi >= pn) {
                return 0;
            }
            if (pat_fold_char(p[pi], fold) != pat_fold_char(s[si], fold)) {
                return 0;
            }
            pi++;
            si++;
            continue;
        }
        if (pc == '[') {
            size_t next = pi;
            int m = pat_bracket(p, pn, &next, s[si], fold);
            if (m < 0) {
                /* Unterminated '[' is a literal '['. */
                if (s[si] != '[') {
                    return 0;
                }
                pi++;
                si++;
                continue;
            }
            if (!m) {
                return 0;
            }
            pi = next;
            si++;
            continue;
        }
        if (pat_fold_char(pc, fold) != pat_fold_char(s[si], fold)) {
            return 0;
        }
        pi++;
        si++;
    }
    return si == sn;
}

int zb_pat_match_n(const char *pat, size_t pat_len,
                   const char *str, size_t str_len, int fold)
{
    int steps = 0;
    return pat_match_rec(pat, pat_len, 0, str, str_len, 0, fold, &steps);
}

int zb_pat_match(const char *pat, const char *str, int fold)
{
    return zb_pat_match_n(pat, strlen(pat), str, strlen(str), fold);
}

int zb_pat_has_glob(const char *pat)
{
    for (size_t i = 0; pat[i] != '\0'; i++) {
        if (pat[i] == '\\' && pat[i + 1] != '\0') {
            i++;
            continue;
        }
        if (pat[i] == '*' || pat[i] == '?' || pat[i] == '[') {
            return 1;
        }
    }
    return 0;
}
