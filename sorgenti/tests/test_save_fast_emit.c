/* v00.13.376 RG-CE-SAVE-SCALE: the fast CAR emitters produce exactly the
 * bytes of the mjson_printf forms they replace (all int8/uint8/int16/uint16/
 * uint32 values, literals, plain keys; escaped keys keep the mjson path). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "save_fast_emit.h"
void *swos_io_realloc(void *p,unsigned n){return realloc(p,n);}
void *swos_io_alloc(unsigned n){return malloc(n);}
void swos_io_free(void *p){free(p);}
typedef struct Buf{char b[256];int n;}Buf;
static int out(const char *s,int n,void *u){Buf *b=(Buf *)u;memcpy(b->b+b->n,s,(size_t)n);b->n+=n;return n;}
static void cmp(Buf *a,Buf *b){assert(a->n==b->n && !memcmp(a->b,b->b,(size_t)a->n));a->n=b->n=0;}
int main(void)
{
    static const char *keys[]={"nationality","x","player_values_dirty","we\"ird","tab\tkey"};
    Buf a={{0},0},b={{0},0};
    long v;unsigned k;
    for(k=0;k<5;++k) {
        for(v=-32768;v<=65535;++v) {
            if(v<0){sfj_kv_d(out,&a,keys[k],v);mjson_printf(out,&b,"%Q:%d",keys[k],(int)v);}
            else {sfj_kv_u(out,&a,keys[k],(unsigned long)v);mjson_printf(out,&b,"%Q:%u",keys[k],(unsigned)v);}
            cmp(&a,&b);
        }
        sfj_kv_u(out,&a,keys[k],4294967295ul);mjson_printf(out,&b,"%Q:%lu",keys[k],4294967295ul);cmp(&a,&b);
    }
    sfj_lit(out,&a,"]}");mjson_printf(out,&b,"%s","]}");cmp(&a,&b);
    sfj_lit(out,&a,",");mjson_printf(out,&b,"%s",",");cmp(&a,&b);
    puts("SAVE_FAST_EMIT_BYTE_IDENTICAL=PASS");
    return 0;
}
