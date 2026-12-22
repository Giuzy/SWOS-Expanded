#ifndef EXPANDED_CE_SNAPSHOT_H
#define EXPANDED_CE_SNAPSHOT_H
/* Binary snapshot of the world 2627 CE definitions (one file, one read).
 * Built by the importer after insertion; the runtime verifies the source
 * fingerprint and falls back to the JSON loaders on any mismatch. */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct ExpCeSnapBuf {
    unsigned char *p;
    size_t n, cap;
    int bad;
} ExpCeSnapBuf;

static inline void ExpCeSnap_BufFree(ExpCeSnapBuf *b)
{
    free(b->p); b->p = NULL; b->n = b->cap = 0u; b->bad = 0;
}

static inline int ExpCeSnap_Put(ExpCeSnapBuf *b, const void *src, size_t len)
{
    size_t need;
    unsigned char *g;
    if(b->bad) return 0;
    if(!len) return 1;
    if(len > SIZE_MAX - b->n) { b->bad = 1; return 0; }
    need = b->n + len;
    if(need > b->cap) {
        size_t cap = b->cap ? b->cap : 4096u;
        while(cap < need) {
            if(cap > SIZE_MAX / 2u) { cap = need; break; }
            cap *= 2u;
        }
        g = (unsigned char *)realloc(b->p, cap);
        if(!g) { b->bad = 1; return 0; }
        b->p = g; b->cap = cap;
    }
    memcpy(b->p + b->n, src, len);
    b->n = need;
    return 1;
}

typedef struct ExpCeSnapRd {
    const unsigned char *p;
    size_t n, off;
    int bad;
} ExpCeSnapRd;

static inline int ExpCeSnap_Get(ExpCeSnapRd *r, void *dst, size_t len)
{
    if(r->bad) return 0;
    if(len > r->n || r->off > r->n - len) { r->bad = 1; return 0; }
    if(len && dst) memcpy(dst, r->p + r->off, len);
    r->off += len;
    return 1;
}
static inline int ExpCeSnap_PutU32(ExpCeSnapBuf *b, uint32_t v){return ExpCeSnap_Put(b,&v,sizeof v);}
static inline int ExpCeSnap_GetU32(ExpCeSnapRd *r, uint32_t *v){return ExpCeSnap_Get(r,v,sizeof *v);}
static inline int ExpCeSnap_PutI32(ExpCeSnapBuf *b, int32_t v){return ExpCeSnap_Put(b,&v,sizeof v);}
static inline int ExpCeSnap_GetI32(ExpCeSnapRd *r, int32_t *v){return ExpCeSnap_Get(r,v,sizeof *v);}
static inline int ExpCeSnap_PutU16(ExpCeSnapBuf *b, uint16_t v){return ExpCeSnap_Put(b,&v,sizeof v);}
static inline int ExpCeSnap_GetU16(ExpCeSnapRd *r, uint16_t *v){return ExpCeSnap_Get(r,v,sizeof *v);}
static inline int ExpCeSnap_PutU8(ExpCeSnapBuf *b, uint8_t v){return ExpCeSnap_Put(b,&v,sizeof v);}
static inline int ExpCeSnap_GetU8(ExpCeSnapRd *r, uint8_t *v){return ExpCeSnap_Get(r,v,sizeof *v);}
static inline int ExpCeSnap_PutU64(ExpCeSnapBuf *b, uint64_t v){return ExpCeSnap_Put(b,&v,sizeof v);}
static inline int ExpCeSnap_GetU64(ExpCeSnapRd *r, uint64_t *v){return ExpCeSnap_Get(r,v,sizeof *v);}
#endif
