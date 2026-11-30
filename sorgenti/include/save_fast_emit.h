#ifndef SAVE_FAST_EMIT_H
#define SAVE_FAST_EMIT_H
#include <string.h>
#include "mjson.h"
/* v00.13.376 fast emitters (RG-CE-SAVE-SCALE): byte-identical to the
 * mjson_printf forms they replace ("%s" literal, "%Q:%u"/"%Q:%d"/"%Q:%lu"
 * with a plain identifier key). mjson_printf parsed its format string for
 * every comma of the ~12 MB roster text. A key that would need escaping
 * keeps the original mjson path. Equivalence: tests/test_save_fast_emit.c. */
static inline void sfj_lit(mjson_print_fn_t fn, void *fnd, const char *s)
{
    fn(s, (int)strlen(s), fnd);
}
static inline int sfj_plain_key(const char *k, size_t *len)
{
    size_t n = 0;
    for (; k[n]; n++) {
        const unsigned char c = (unsigned char)k[n];
        if (c < 0x20 || c == '"' || c == '\\' || c >= 0x7f || n >= 64) return 0;
    }
    *len = n;
    return 1;
}
static inline void sfj_kv_num(mjson_print_fn_t fn, void *fnd, const char *key,
                       int negative, unsigned long mag)
{
    char b[96], d[24];
    size_t kl, o = 0;
    int dn = 0;
    if (!sfj_plain_key(key, &kl)) {
        if (negative) mjson_printf(fn, fnd, "%Q:%ld", key, -(long)mag);
        else mjson_printf(fn, fnd, "%Q:%lu", key, mag);
        return;
    }
    b[o++] = '"'; memcpy(b + o, key, kl); o += kl; b[o++] = '"'; b[o++] = ':';
    if (negative) b[o++] = '-';
    do { d[dn++] = (char)('0' + mag % 10u); mag /= 10u; } while (mag);
    while (dn) b[o++] = d[--dn];
    fn(b, (int)o, fnd);
}
static inline void sfj_kv_u(mjson_print_fn_t fn, void *fnd, const char *key, unsigned long v)
{ sfj_kv_num(fn, fnd, key, 0, v); }
static inline void sfj_kv_d(mjson_print_fn_t fn, void *fnd, const char *key, long v)
{ if (v < 0) sfj_kv_num(fn, fnd, key, 1, (unsigned long)(-(v + 1)) + 1u); else sfj_kv_num(fn, fnd, key, 0, (unsigned long)v); }
#endif
