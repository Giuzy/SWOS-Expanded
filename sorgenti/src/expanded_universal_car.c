/* Universal fixture ledger in the EXISTING atomic career CAR.
 * Only native SDL career may use this; Amiga/Classic/DIY/Season remain intact.
 * CAR section is optional: old schema 3-6 and legacy careers have no field.
 * Canonical fixed-width hex is endian/ABI independent and checksummed; the
 * existing SaveJson_WriteCareer_Impl still performs full RAM validation,
 * Zstandard level 3 roundtrip and swos_io_save_atomic.
 */
#ifdef SWOS_SDL_BUILD
#include "expanded_universal_car.h"
#include "expanded_universal_live.h"
#include "save_format_json.h" /* SaveJson_SetNextWriteAsync */
#include "world.h"
#include "platform_sdl.h" /* monotonic CPU-forward CAR stage timings */
#include "expanded_car_compact.h"
#include "expanded_edition_archive.h"
#include "expanded_ce_engine.h"
#include "expanded_player_identity.h"
#include "expanded_fifa_ranking.h"
#include "expanded_ce_discipline.h"
#include "expanded_ce_player_discipline.h"
#include "expanded_transfer_agreements.h"
#include "expanded_ce_engine.h"
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

enum { EXP_CAR_HEX_HEAD=24, EXP_CAR_HEX_ROW=134, EXP_CAR_HEX_CRC=8 };
typedef struct ExpandedCarWorld {
    ExpandedUniversalRegistry reg;
    ExpandedUniversalFixture *fixtures;
    ExpandedFixtureLedgerEntry *ledger;
    ExpandedScheduledEvent *events;
    ExpandedEditionArchive archive;   /* v290: synthetic edition archive */
    /* Fase 2: "UL01:" lifecycle text read from the CAR, consumed by the
     * engine once the definitions exist (ExpandedUniversal_CarTakeLifecycle).
     * NULL = absent (pre-v296 CAR: the engine rebuilds from the registry). */
    char *lifecycle;
    /* FIFA ranking "FR01;" text (2627), consumed by the engine restore.
     * NULL = absent (pre-ranking CAR: rebuilt from persisted results). */
    char *fifa;
    char *disc;   /* v00.13.355 "DS01;" discipline text, NULL = absent */
    char *pdisc;  /* v00.13.359 "PD01;" player discipline text, NULL = absent */
    uint8_t active;
} ExpandedCarWorld;
static ExpandedCarWorld s_worlds[WORLD_COUNT];
/* Process-local, never encoded in CAR. Fresh identity even when a restored
 * registry reuses the same address and row count. Overflow disables reuse. */
static uint64_t s_position_revision;
static void exp_car_touch_positions(ExpandedUniversalRegistry *r)
{
    if(s_position_revision==UINT64_MAX){r->position_revision=0u;return;}
    r->position_revision=++s_position_revision;
}

static void exp_car_clear(ExpandedCarWorld *w)
{
    if(!w)return;
    free(w->fixtures);free(w->ledger);free(w->events);
    ExpArchive_Free(&w->archive);
    free(w->lifecycle);free(w->fifa);free(w->disc);free(w->pdisc);
    memset(w,0,sizeof *w);
}
static int exp_car_alloc(ExpandedCarWorld *w,uint16_t world,
                         uint32_t requested,ExpandedWorldDate start)
{
    const uint32_t n=requested?requested:1u;
    if(!w || world>=WORLD_COUNT)return 0;
#if SIZE_MAX < UINT64_MAX
    /* Only a 32-bit size_t can overflow while allocating UINT32_COUNT
     * objects here. On 64-bit GCC an always-false comparison is -Werror. */
    if((size_t)n>SIZE_MAX/sizeof *w->fixtures ||
       (size_t)n>SIZE_MAX/sizeof *w->ledger ||
       (size_t)n>SIZE_MAX/sizeof *w->events)return 0;
#endif
    memset(w,0,sizeof *w);
    w->fixtures=(ExpandedUniversalFixture *)calloc(n,sizeof *w->fixtures);
    w->ledger=(ExpandedFixtureLedgerEntry *)calloc(n,sizeof *w->ledger);
    w->events=(ExpandedScheduledEvent *)calloc(n,sizeof *w->events);
    if(!w->fixtures || !w->ledger || !w->events ||
       ExpandedUniversal_Init(&w->reg,w->fixtures,w->ledger,w->events,
                              world,n,start)!=EXP_UNIVERSAL_OK) {
        exp_car_clear(w);return 0;
    }
    w->active=1u;
    return 1;
}
ExpandedUniversalRegistry *ExpandedUniversal_CarRegistry(void)
{
    const WorldId world=World_Current();
    if(world>=WORLD_COUNT || !s_worlds[world].active)return NULL;
    return &s_worlds[world].reg;
}
void ExpandedUniversal_CarResetCurrent(void)
{
    if(World_Current()<WORLD_COUNT)exp_car_clear(&s_worlds[World_Current()]);
    ExpFifa_Reset(); /* ranking state belongs to the career of this world */
    ExpCeDisc_Reset();
    ExpPd_Reset();
    ExpTransfer_Reset();
    ExpPid_Reset();
    if(World_Current()==WORLD_2627)ExpandedUniversalLive_ResetCpuBatch();
}
int ExpandedUniversal_CarBegin(ExpandedWorldDate date,uint32_t capacity)
{
    const WorldId world=World_Current();
    if(world>=WORLD_COUNT || !capacity || s_worlds[world].active)return 0;
    if(!exp_car_alloc(&s_worlds[world],(uint16_t)world,capacity,date))
        return 0;
    /* START fills this newly allocated, empty registry before its first Tick. */
    exp_car_touch_positions(&s_worlds[world].reg);
    if(world==WORLD_2627)ExpandedUniversalLive_RegisterClock();
    return 1;
}

static int exp_hex_get(const char **p,const char *end,
                       unsigned digits,uint64_t *out)
{
    unsigned i;
    uint64_t value=0u;
    if(!p || !*p || !out || digits>16u ||
       (size_t)(end-*p)<digits)return 0;
    for(i=0;i<digits;++i) {
        const unsigned char c=(unsigned char)(*p)[i];
        unsigned d;
        if(c>='0' && c<='9')d=c-'0';
        else if(c>='a' && c<='f')d=c-'a'+10u;
        else return 0;
        value=(value<<4u)|(uint64_t)d;
    }
    *p+=digits;*out=value;
    return 1;
}
static uint32_t exp_car_hash(const char *text,size_t bytes)
{
    uint32_t h=2166136261u;
    size_t i;
    for(i=0;i<bytes;++i) {
        h^=(uint8_t)text[i];h*=16777619u;
    }
    return h;
}
typedef struct ExpandedCarEventIndex {
    uint64_t id;
    const ExpandedScheduledEvent *event;
} ExpandedCarEventIndex;
static int exp_car_event_index_cmp(const void *aa,const void *bb)
{
    const ExpandedCarEventIndex *a=(const ExpandedCarEventIndex *)aa,
        *b=(const ExpandedCarEventIndex *)bb;
    return a->id<b->id?-1:a->id>b->id?1:0;
}
static const ExpandedScheduledEvent *exp_car_event(
    const ExpandedCarEventIndex *events,uint32_t count,uint64_t id)
{
    uint32_t lo=0u,hi=count;
    while(lo<hi) {
        const uint32_t mid=lo+(hi-lo)/2u;
        if(events[mid].id<id)lo=mid+1u;
        else hi=mid;
    }
    return lo<count && events[lo].id==id?events[lo].event:NULL;
}
static int exp_car_chrono_cmp(const void *aa,const void *bb)
{
    const ExpandedScheduledEvent *a=(const ExpandedScheduledEvent *)aa,
        *b=(const ExpandedScheduledEvent *)bb;
    return ExpandedEvent_Before(a,b)?-1:ExpandedEvent_Before(b,a)?1:0;
}
/* Emit core: reads ONLY through r (live registry or an owned snapshot copy). */
typedef struct ExpCarRowCtx {
    const ExpandedUniversalRegistry *r;
    const ExpandedCarEventIndex *events;
    const uint32_t *emap;uint32_t emask;   /* v00.13.384 id -> event (O(1)), replaces the sorted index */
} ExpCarRowCtx;
static uint32_t exp_car_idhash(uint64_t id)
{id^=id>>33;id*=UINT64_C(0xFF51AFD7ED558CCD);id^=id>>33;return (uint32_t)id;}
static const ExpandedScheduledEvent *exp_car_event_map(const ExpCarRowCtx *x,uint64_t id)
{
    uint32_t s=exp_car_idhash(id)&x->emask;
    while(x->emap[s]) {
        const ExpandedScheduledEvent *e=&x->r->scheduler.events[x->emap[s]-1u];
        if(e->id==id)return e;
        s=(s+1u)&x->emask;
    }
    return NULL;
}
/* map of the scheduler events by id; NULL on memory shortage (caller falls back) */
static uint32_t *exp_car_event_map_build(const ExpandedUniversalRegistry *r,uint32_t *mask)
{
    uint32_t cap=16u,i;
    uint32_t *m;
    while(cap<2u*r->scheduler.count && cap<(1u<<30))cap<<=1;
    if(cap<2u*r->scheduler.count)return NULL;
    m=(uint32_t *)calloc(cap,sizeof *m);
    if(!m)return NULL;
    for(i=0;i<r->scheduler.count;++i) {
        uint32_t s=exp_car_idhash(r->scheduler.events[i].id)&(cap-1u);
        while(m[s])s=(s+1u)&(cap-1u);
        m[s]=i+1u;
    }
    *mask=cap-1u;
    return m;
}
static int exp_car_row_get(uint32_t i,uint64_t *v,void *user)
{
    const ExpCarRowCtx *x=(const ExpCarRowCtx *)user;
    const ExpandedUniversalFixture *f=&x->r->fixtures[i];
    const ExpandedFixtureLedgerEntry *claim=&x->r->ledger.entries[i];
    const ExpandedScheduledEvent *e=x->emap?exp_car_event_map(x,f->event_id):exp_car_event(
        x->events,x->r->scheduler.count,f->event_id);
    /* Rows stay aligned fixture/ledger/event; a misaligned ledger fails
     * closed instead of writing another fixture's result. */
    if(!ExpandedFixtureKey_Equal(claim->key,f->key) ||
       !e || e->kind!=EXP_EVENT_FIXTURE)return 0;
    v[0]=f->event_id;v[1]=e->requires_id;
    v[2]=f->key.edition.competition.stable_competition;
    v[3]=(uint32_t)f->key.edition.start_day;
    v[4]=f->key.edition.sequence;v[5]=f->key.stage;v[6]=f->key.tie;
    v[7]=f->key.leg;v[8]=f->key.replay;
    v[9]=f->home.stable_club;v[10]=f->away.stable_club;
    v[11]=(uint32_t)f->day_index;v[12]=f->country;v[13]=f->slot;
    v[14]=f->competition_type;v[15]=claim->state;
    v[16]=claim->score.home;v[17]=claim->score.away;
    v[18]=claim->score.penalties_home;v[19]=claim->score.penalties_away;
    v[20]=claim->score.flags;v[21]=e->state;v[22]=e->priority;
    v[23]=f->home.kind;v[24]=f->away.kind;
    return 1;
}
/* ===== v00.13.384 "UE04": the CE registry saved in blocks (one per civil week of play) =====
 * (block key = day_index/7 stored in the "competition" slot of the header
 * entry, start/sequence 0; the per-edition design was measured: with saves
 * after every week of play almost every edition is touched, a week is not) 
 * universal_engine = "UE04:" + hex(header) + hex(block 1) + ... + hex(block n).
 * header (little endian): world u16, day i32, nblocks u32, rows u32, then per
 * block {competition u32, start_day i32, sequence u16, pad u16, rows u32,
 * bytes u32, hash u64} and a trailing hash u64 of the header itself.
 * block = an independent UE03 compact stream (day field 0) of the edition's
 * rows in event-id order. Blocks are in strictly increasing edition order
 * (no duplicate edition). An edition whose rows did not change since the last
 * save reuses its encoded text (cache keyed by edition + content hash): the
 * encoded bytes are a pure function of the rows, so the file is identical to
 * a full re-encode (SWOS_CAR_BLOCK_VERIFY=1 re-encodes and compares). The
 * cache is derived data only, never in the CAR. */
#include <stdatomic.h>
#define EXP_UE4_HEAD 14u
#define EXP_UE4_ENTRY 28u
static uint64_t exp_h64(const void *data,size_t n,uint64_t h)
{
    const uint8_t *b=(const uint8_t *)data;
    size_t i=0u;
    h^=UINT64_C(0x9E3779B97F4A7C15)+n;
    for(;i+8u<=n;i+=8u) {
        uint64_t v;
        memcpy(&v,b+i,8u);
        h^=v*UINT64_C(0x87C37B91114253D5);
        h=(h<<31|h>>33)*UINT64_C(0x4CF5AD432745937F);
    }
    for(;i<n;++i){h^=b[i];h*=UINT64_C(0x100000001B3);}
    h^=h>>33;h*=UINT64_C(0xFF51AFD7ED558CCD);h^=h>>33;
    return h;
}
typedef struct ExpUe4Cache {
    uint32_t comp,nrows,binlen;int32_t start;uint16_t seq;uint16_t world;
    uint64_t content,binhash,used;
    char *hex;size_t hexlen;
} ExpUe4Cache;
static ExpUe4Cache *s_ue4c;
static uint32_t s_ue4n,s_ue4cap;
static uint64_t s_ue4gen;
static atomic_flag s_ue4lock=ATOMIC_FLAG_INIT;
static unsigned long s_ue4reused,s_ue4encoded;
static void exp_ue4_lock(void){while(atomic_flag_test_and_set(&s_ue4lock)){}}
static void exp_ue4_unlock(void){atomic_flag_clear(&s_ue4lock);}
typedef struct ExpUe4Block {
    uint32_t comp,first,nrows;int32_t start;uint16_t seq;
    uint64_t content;
    const char *hex;size_t hexlen;uint32_t binlen;uint64_t binhash;
    char *owned;   /* freshly encoded text not (yet) owned by the cache */
} ExpUe4Block;
typedef struct ExpUe4RowCtx {const ExpCarRowCtx *base;const uint32_t *rows;} ExpUe4RowCtx;
static int exp_ue4_row_get(uint32_t i,uint64_t *v,void *user)
{
    const ExpUe4RowCtx *x=(const ExpUe4RowCtx *)user;
    return exp_car_row_get(x->rows[i],v,(void *)x->base);
}
static int exp_ue4_key_cmp(uint32_t ca,int32_t sa,uint16_t qa,uint32_t cb,int32_t sb,uint16_t qb)
{
    return ca!=cb?(ca<cb?-1:1):sa!=sb?(sa<sb?-1:1):qa!=qb?(qa<qb?-1:1):0;
}
static ExpUe4Cache *exp_ue4_find(uint16_t world,const ExpUe4Block *b)
{
    uint32_t i;
    for(i=0;i<s_ue4n;++i) {   /* small: one entry per live edition */
        ExpUe4Cache *c=&s_ue4c[i];
        if(c->world==world && c->comp==b->comp && c->start==b->start && c->seq==b->seq)return c;
    }
    return NULL;
}
/* Builds the blocks of r (canonical order). Returns the number of blocks or
 * -1. rows_out: row indices grouped by block. */
static int exp_ue4_blk_cmp(const void *aa,const void *bb)
{
    const ExpUe4Block *a=(const ExpUe4Block *)aa,*b=(const ExpUe4Block *)bb;
    return exp_ue4_key_cmp(a->comp,a->start,a->seq,b->comp,b->start,b->seq);
}
static uint32_t exp_ue4_khash(uint32_t c,int32_t st,uint16_t q)
{return exp_car_idhash(((uint64_t)c<<32)^((uint64_t)(uint32_t)st<<8)^q);}
/* Builds the blocks of r in canonical edition order, O(n): rows grouped by a
 * hash of the edition key, each block keeping the registry (event-id) row
 * order. rows_out: row indices grouped by block. Returns nblocks or -1. */
static long exp_ue4_build(const ExpandedUniversalRegistry *r,const ExpCarRowCtx *ctx,
                          uint32_t **rows_out,ExpUe4Block **blocks_out)
{
    const uint32_t n=r->fixture_count;
    uint32_t *rows=(uint32_t *)malloc(((size_t)n?n:1u)*sizeof *rows);
    uint32_t *blk=(uint32_t *)malloc(((size_t)n?n:1u)*sizeof *blk);
    uint32_t *map=NULL,*rank=NULL,*fill=NULL;
    ExpUe4Block *bl=NULL;
    uint32_t i,nb=0u,cap=0u,mcap=1024u;
    uint64_t v[EXP_CCOL];
    if(!rows || !blk)goto fail;
    map=(uint32_t *)calloc(mcap,sizeof *map);
    if(!map)goto fail;
    for(i=0;i<n;++i) {
        /* block key = civil WEEK of the match (day_index/7): a save after a
         * week of play re-encodes only that week's block, not every edition */
        const uint32_t c=(uint32_t)r->fixtures[i].day_index/7u;
        const struct {int32_t start_day;uint16_t sequence;} kk={0,0},*k=&kk;
        uint32_t sl=exp_ue4_khash(c,k->start_day,k->sequence)&(mcap-1u);
        while(map[sl] && exp_ue4_key_cmp(bl[map[sl]-1u].comp,bl[map[sl]-1u].start,bl[map[sl]-1u].seq,
                                         c,k->start_day,k->sequence))sl=(sl+1u)&(mcap-1u);
        if(!map[sl]) {
            if(nb==cap) {
                const uint32_t nc=cap?cap*2u:256u;
                ExpUe4Block *q=(ExpUe4Block *)realloc(bl,(size_t)nc*sizeof *q);
                if(!q)goto fail;
                bl=q;cap=nc;
            }
            memset(&bl[nb],0,sizeof bl[nb]);
            bl[nb].comp=c;bl[nb].start=k->start_day;bl[nb].seq=k->sequence;
            map[sl]=++nb;
            if(nb*2u>mcap) {   /* keep the table at most half full */
                uint32_t j,nm=mcap*2u,*m2=(uint32_t *)calloc(nm,sizeof *m2);
                if(!m2)goto fail;
                for(j=0;j<nb;++j) {
                    uint32_t t=exp_ue4_khash(bl[j].comp,bl[j].start,bl[j].seq)&(nm-1u);
                    while(m2[t])t=(t+1u)&(nm-1u);
                    m2[t]=j+1u;
                }
                free(map);map=m2;mcap=nm;
                sl=0u;   /* not used below */
                blk[i]=nb-1u;++bl[nb-1u].nrows;
                continue;
            }
        }
        blk[i]=map[sl]-1u;++bl[map[sl]-1u].nrows;
    }
    /* canonical order of the blocks, then counting placement of the rows */
    {
        uint32_t j,at=0u;
        for(j=0;j<nb;++j)bl[j].first=j;   /* remember the discovery id */
        qsort(bl,nb,sizeof *bl,exp_ue4_blk_cmp);
        rank=(uint32_t *)malloc(((size_t)nb?nb:1u)*sizeof *rank);
        fill=(uint32_t *)malloc(((size_t)nb?nb:1u)*sizeof *fill);
        if(!rank || !fill)goto fail;
        for(j=0;j<nb;++j){rank[bl[j].first]=j;fill[j]=at;bl[j].first=at;at+=bl[j].nrows;}
        for(i=0;i<n;++i)rows[fill[rank[blk[i]]]++]=i;
        for(j=0;j<nb;++j) {
            uint32_t k;
            bl[j].content=UINT64_C(0x6A09E667F3BCC908);
            for(k=0;k<bl[j].nrows;++k) {
                if(!exp_car_row_get(rows[bl[j].first+k],v,(void *)ctx))goto fail;
                bl[j].content=exp_h64(v,sizeof v,bl[j].content);
            }
        }
    }
    free(blk);free(map);free(rank);free(fill);
    *rows_out=rows;*blocks_out=bl;
    return (long)nb;
fail:
    free(rows);free(blk);free(map);free(rank);free(fill);free(bl);
    return -1;
}
static int exp_ue4_encode_block(const ExpandedUniversalRegistry *r,const ExpCarRowCtx *ctx,
                                const uint32_t *rows,ExpUe4Block *b)
{
    ExpUe4RowCtx x;
    size_t binlen=0u,hexlen;
    uint8_t *bin;
    x.base=ctx;x.rows=rows+b->first;
    bin=ExpCarCompact_Encode(r->world,0,b->nrows,exp_ue4_row_get,&x,&binlen);
    if(!bin || binlen>UINT32_MAX){free(bin);return 0;}
    hexlen=ExpCarCompact_HexEncode(bin,binlen,NULL,0u);
    b->owned=(hexlen==(size_t)-1)?NULL:(char *)malloc(hexlen+1u);
    if(!b->owned || ExpCarCompact_HexEncode(bin,binlen,b->owned,hexlen)!=hexlen) {
        free(bin);free(b->owned);b->owned=NULL;return 0;
    }
    b->owned[hexlen]=0;
    b->binhash=exp_h64(bin,binlen,0u);b->binlen=(uint32_t)binlen;
    b->hex=b->owned;b->hexlen=hexlen;
    free(bin);
    return 1;
}
static void put_le(uint8_t *o,uint64_t v,unsigned bytes){unsigned i;for(i=0;i<bytes;++i)o[i]=(uint8_t)(v>>(8u*i));}
static uint64_t get_le(const uint8_t *o,unsigned bytes){uint64_t v=0;unsigned i;for(i=0;i<bytes;++i)v|=(uint64_t)o[i]<<(8u*i);return v;}
/* Emits the UE04 universal_engine field. 1 on success. */
static int exp_ue4_emit(ExpandedUniversalRegistry *r,const ExpCarRowCtx *ctx,
                        mjson_print_fn_t output,void *user,size_t *bytes_out,
                        unsigned long *reused,unsigned long *encoded)
{
    uint32_t *rows=NULL;
    ExpUe4Block *bl=NULL;
    long nb;
    uint8_t *head=NULL;
    char *hhex=NULL;
    size_t hlen,hhexlen,total=0u;
    uint32_t i;
    int ok=0;
    const int verify=getenv("SWOS_CAR_BLOCK_VERIFY")!=NULL;
    *reused=*encoded=0u;
    exp_ue4_lock();                      /* also guards the qsort context */
    nb=exp_ue4_build(r,ctx,&rows,&bl);
    if(nb<0){exp_ue4_unlock();return 0;}
    ++s_ue4gen;
    for(i=0;i<(uint32_t)nb;++i) {
        ExpUe4Block *b=&bl[i];
        ExpUe4Cache *c=exp_ue4_find(r->world,b);
        if(c && c->content==b->content && c->nrows==b->nrows && c->hex) {
            b->hex=c->hex;b->hexlen=c->hexlen;b->binlen=c->binlen;b->binhash=c->binhash;
            c->used=s_ue4gen;++*reused;
            if(verify) {   /* debug: the cached text must equal a fresh encode */
                ExpUe4Block t=*b;
                t.owned=NULL;
                if(!exp_ue4_encode_block(r,ctx,rows,&t) || t.hexlen!=c->hexlen ||
                   memcmp(t.hex,c->hex,c->hexlen)) {
                    fprintf(stderr,"[universal-car] UE04_BLOCK_CACHE_MISMATCH comp=%lu start=%ld\n",
                            (unsigned long)b->comp,(long)b->start);
                    free(t.owned);goto out;
                }
                free(t.owned);
            }
            continue;
        }
        if(!exp_ue4_encode_block(r,ctx,rows,b))goto out;
        ++*encoded;
        if(!c) {
            if(s_ue4n==s_ue4cap) {
                const uint32_t nc=s_ue4cap?s_ue4cap*2u:256u;
                ExpUe4Cache *q=(ExpUe4Cache *)realloc(s_ue4c,(size_t)nc*sizeof *q);
                if(!q)goto out;
                s_ue4c=q;s_ue4cap=nc;
            }
            c=&s_ue4c[s_ue4n++];
            memset(c,0,sizeof *c);
            c->world=r->world;c->comp=b->comp;c->start=b->start;c->seq=b->seq;
        }
        free(c->hex);
        c->hex=b->owned;c->hexlen=b->hexlen;b->owned=NULL;
        c->content=b->content;c->nrows=b->nrows;c->binlen=b->binlen;c->binhash=b->binhash;
        c->used=s_ue4gen;
    }
    /* header */
    hlen=EXP_UE4_HEAD+(size_t)nb*EXP_UE4_ENTRY+8u;
    head=(uint8_t *)calloc(1u,hlen);
    if(!head)goto out;
    put_le(head,r->world,2u);put_le(head+2,(uint32_t)r->scheduler.clock.day_index,4u);
    put_le(head+6,(uint64_t)nb,4u);put_le(head+10,r->fixture_count,4u);
    for(i=0;i<(uint32_t)nb;++i) {
        uint8_t *e=head+EXP_UE4_HEAD+(size_t)i*EXP_UE4_ENTRY;
        put_le(e,bl[i].comp,4u);put_le(e+4,(uint32_t)bl[i].start,4u);put_le(e+8,bl[i].seq,2u);
        put_le(e+12,bl[i].nrows,4u);put_le(e+16,bl[i].binlen,4u);put_le(e+20,bl[i].binhash,8u);
    }
    put_le(head+hlen-8u,exp_h64(head,hlen-8u,0u),8u);
    hhexlen=ExpCarCompact_HexEncode(head,hlen,NULL,0u);
    hhex=(char *)malloc(hhexlen+1u);
    if(!hhex || ExpCarCompact_HexEncode(head,hlen,hhex,hhexlen)!=hhexlen)goto out;
    if(mjson_printf(output,user,",\n  %Q:\"UE04:","universal_engine")<=0 ||
       output(hhex,(int)hhexlen,user)<=0)goto out;
    total=5u+hhexlen;
    for(i=0;i<(uint32_t)nb;++i) {
        if(bl[i].hexlen>(size_t)INT_MAX || output(bl[i].hex,(int)bl[i].hexlen,user)<=0)goto out;
        total+=bl[i].hexlen;
    }
    if(output("\"",1,user)<=0)goto out;
    /* drop the cache entries of editions that left the registry (pruned) */
    {
        uint32_t k=0u;
        for(i=0;i<s_ue4n;++i) {
            if(s_ue4c[i].world==r->world && s_ue4c[i].used!=s_ue4gen){free(s_ue4c[i].hex);continue;}
            s_ue4c[k++]=s_ue4c[i];
        }
        s_ue4n=k;
    }
    *bytes_out=total;
    ok=1;
out:
    exp_ue4_unlock();
    for(i=0;bl && i<(uint32_t)nb;++i)free(bl[i].owned);
    free(bl);free(rows);free(head);free(hhex);
    if(ok){s_ue4reused+=*reused;s_ue4encoded+=*encoded;}
    return ok;
}
static int exp_ue4_hexbyte(const char *p,uint8_t *o)
{
    int i,v=0;
    for(i=0;i<2;++i) {
        const char c=p[i];
        v=v*16+(c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1000);
    }
    if(v<0)return 0;
    *o=(uint8_t)v;return 1;
}
static int exp_ue4_hexle(const char *p,unsigned bytes,uint64_t *v)
{
    unsigned i;uint8_t b;
    *v=0u;
    for(i=0;i<bytes;++i){if(!exp_ue4_hexbyte(p+2u*i,&b))return 0;*v|=(uint64_t)b<<(8u*i);}
    return 1;
}
uint64_t ExpandedUniversal_Ue04Hash(const void *data,size_t n){return exp_h64(data,n,0u);}
uint32_t ExpandedUniversal_Ue04BlockCuts(const char *ce,size_t len,uint32_t *cuts,
                                         uint32_t cap,size_t min_bytes)
{
    static const char tag[]="\"universal_engine\":\"UE04:";
    const char *p=NULL,*end=ce?ce+len:NULL;
    size_t i,hhex,at,last;
    uint64_t nb=0u,v;
    uint32_t n=0u;
    if(!ce || !cuts || !cap)return 0u;
    for(i=0;i+sizeof tag-1u<=len;++i)
        if(ce[i]=='"' && !memcmp(ce+i,tag,sizeof tag-1u)){p=ce+i+sizeof tag-1u;break;}
    if(!p || (size_t)(end-p)<2u*(EXP_UE4_HEAD+8u) || !exp_ue4_hexle(p+12,4u,&nb))return 0u;
    hhex=2u*(EXP_UE4_HEAD+(size_t)nb*EXP_UE4_ENTRY+8u);
    if((size_t)(end-p)<hhex)return 0u;
    at=(size_t)(p-ce)+hhex;last=(size_t)(p-ce);
    for(i=0;i<(size_t)nb;++i) {
        if(!exp_ue4_hexle(p+2u*(EXP_UE4_HEAD+i*EXP_UE4_ENTRY+16u),4u,&v))return 0u;
        if(at-last>=min_bytes && n<cap && at<=UINT32_MAX){cuts[n++]=(uint32_t)at;last=at;}
        at+=2u*(size_t)v;
        if(at>len)return 0u;
    }
    return n;
}
/* Emit core: reads ONLY through r (live registry or an owned snapshot copy).
 * v290: compact "UE02:" columnar binary (hex text in the same JSON field). */
static int exp_car_emit_registry(ExpandedUniversalRegistry *r,
                                 uint16_t expected_world,
                                 const ExpandedEditionArchive *archive,
                                 const char *lifecycle_hex,
                                 const char *fifa_text,
                                 const char *disc_text,
                                 const char *pdisc_text,
                                 mjson_print_fn_t output,void *user)
{
    ExpandedCarEventIndex *events=NULL;
    uint32_t i;
    int result=0;
    const Uint64 started_ms=Platform_NowMs();
    Uint64 validated_ms;
    uint8_t *bin=NULL;
    char *text=NULL;
    size_t binlen=0u,hexlen;
    ExpCarRowCtx ctx;
    if(!output || !r)return 0;
    if(r->world!=expected_world ||
       !ExpandedUniversal_ValidateRestore(r))return 0;
    validated_ms=Platform_NowMs();
#if SIZE_MAX < UINT64_MAX
    if((size_t)r->scheduler.count>SIZE_MAX/sizeof *events)return 0;
#endif
    memset(&ctx,0,sizeof ctx);
    ctx.r=r;
    {   uint32_t *em=exp_car_event_map_build(r,&ctx.emask);
        ctx.emap=em;
        events=NULL;
        if(!em) {   /* memory short: the sorted index, as before */
            events=(ExpandedCarEventIndex *)malloc(
                ((size_t)r->scheduler.count?(size_t)r->scheduler.count:1u)*sizeof *events);
            if(!events)return 0;
            for(i=0;i<r->scheduler.count;++i)
                events[i]=(ExpandedCarEventIndex){
                    r->scheduler.events[i].id,&r->scheduler.events[i]};
            qsort(events,(size_t)r->scheduler.count,sizeof *events,
                  exp_car_event_index_cmp);
        }
        ctx.events=events;
    }
    if(!getenv("SWOS_CAR_UE03")) {
        /* v00.13.384 one block per edition (UE04); SWOS_CAR_UE03=1 keeps the
         * single-stream format for comparisons */
        unsigned long reused=0u,encoded=0u;
        size_t bytes=0u;
        result=exp_ue4_emit(r,&ctx,output,user,&bytes,&reused,&encoded);
        free(events);free((void *)ctx.emap);
        binlen=bytes;hexlen=bytes>5u?bytes-5u:0u;
        fprintf(stderr,"[universal-perf] CAR_UE04_BLOCKS reused=%lu encoded=%lu\n",reused,encoded);
        if(result<=0){result=0;goto ue4_done;}
    } else {
    bin=ExpCarCompact_Encode(r->world,r->scheduler.clock.day_index,
        r->fixture_count,exp_car_row_get,&ctx,&binlen);
    free(events);free((void *)ctx.emap);
    if(!bin)return 0;
    hexlen=ExpCarCompact_HexEncode(bin,binlen,NULL,0u);
    if(hexlen==(size_t)-1 || hexlen>(size_t)INT_MAX-16u) {free(bin);return 0;}
    text=(char *)malloc(5u+hexlen+1u);
    if(!text) {free(bin);return 0;}
    memcpy(text,"UE03:",5u); /* v299: + participant kinds */
    if(ExpCarCompact_HexEncode(bin,binlen,text+5,hexlen)!=hexlen) {
        free(bin);free(text);return 0;
    }
    text[5u+hexlen]=0;
    result=mjson_printf(output,user,",\n  %Q:%Q","universal_engine",text);
    }
    if(result>0 && archive && archive->count) {
        /* v290: edition archive (absent field = empty archive) */
        size_t alen=0u,ahex;
        uint8_t *ab=ExpArchive_Encode(archive,r->world,&alen);
        char *at=NULL;
        result=0;
        if(ab) {
            ahex=ExpCarCompact_HexEncode(ab,alen,NULL,0u);
            at=(char *)malloc(5u+ahex+1u);
            if(at) {
                memcpy(at,"UA01:",5u);
                if(ExpCarCompact_HexEncode(ab,alen,at+5,ahex)==ahex) {
                    at[5u+ahex]=0;
                    result=mjson_printf(output,user,",\n  %Q:%Q",
                                        "universal_archive",at);
                }
            }
        }
        free(ab);free(at);
    }
    if(result>0 && lifecycle_hex) {
        /* Fase 2: competition editions/lifecycle (absent = rebuilt) */
        const size_t ll=strlen(lifecycle_hex);
        char *lt=(char *)malloc(5u+ll+1u);
        result=0;
        if(lt) {
            memcpy(lt,"UL01:",5u);memcpy(lt+5,lifecycle_hex,ll+1u);
            result=mjson_printf(output,user,",\n  %Q:%Q","universal_lifecycle",lt);
            free(lt);
        }
    }
    if(result>0 && fifa_text) /* FIFA ranking: same atomic CAR, absent = none */
        result=mjson_printf(output,user,",\n  %Q:%Q","fifa_ranking",fifa_text);
    if(result>0 && disc_text)
        result=mjson_printf(output,user,",\n  %Q:%Q","ce_discipline",disc_text);
    if(result>0 && pdisc_text)
        result=mjson_printf(output,user,",\n  %Q:%Q","ce_player_discipline",pdisc_text);
ue4_done:
    fprintf(stderr,"[universal-perf] CAR_EMIT_TIMING format=%s "
        "fixtures=%lu binary_bytes=%lu json_bytes=%lu validate_ms=%llu "
        "encode_ms=%llu status=%s\n",getenv("SWOS_CAR_UE03")?"UE03":"UE04",
        (unsigned long)r->fixture_count,(unsigned long)binlen,
        (unsigned long)(5u+hexlen),
        (unsigned long long)(validated_ms-started_ms),
        (unsigned long long)(Platform_NowMs()-validated_ms),
        result>0?"OK":"FAILED");
    free(bin);free(text);
    return result>0;
}
int ExpandedUniversal_CarEmit(mjson_print_fn_t output,void *user)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    if(!output)return 0;
    if(!r)
        return mjson_printf(output,user,",\n  %Q:null","universal_engine")>0;
    {
        size_t ll=0u;
        char *hex=ExpCe_EditionCount()?ExpCe_EncodeHex((uint16_t)World_Current(),&ll):NULL;
        int ok;
        char *fifa=ExpFifa_Active()?ExpFifa_Encode():NULL;
        char *disc=ExpCeDisc_Encode();
        char *pdisc=(ExpPd_Count()||ExpPid_HasData()||ExpTransfer_HasSaveData())?ExpPd_Encode():NULL;
        if(ExpCe_EditionCount() && !hex){free(fifa);free(disc);free(pdisc);return 0;} /* never drop the lifecycle */
        if(ExpFifa_Active() && !fifa){free(hex);free(disc);free(pdisc);return 0;} /* never drop the ranking */
        if(ExpCeDisc_Count() && !disc){free(hex);free(fifa);free(pdisc);return 0;}
        if((ExpPd_Count()||ExpPid_HasData()||ExpTransfer_HasSaveData()) && !pdisc){free(hex);free(fifa);free(disc);return 0;}
        ok=exp_car_emit_registry(r,(uint16_t)World_Current(),
            &s_worlds[World_Current()].archive,hex,fifa,disc,pdisc,output,user);
        free(hex);free(fifa);free(disc);free(pdisc);
        return ok;
    }
}
/* v288: IMMUTABLE, SELF-SUFFICIENT copy of the CE registry (fixtures, ledger,
 * events, clock, flags). The emitter below reads only this copy, so it may
 * run on the CarWriter thread while the game keeps simulating. */
struct ExpandedUniversalCarSnapshot {
    ExpandedUniversalRegistry reg;
    ExpandedUniversalFixture *fixtures;
    ExpandedFixtureLedgerEntry *ledger;
    ExpandedScheduledEvent *events;
    size_t bytes;
    uint16_t world;   /* captured on the main thread: the worker never asks */
    ExpandedEditionArchive archive;   /* owned copy */
    ExpCeSnapshot *lifecycle;         /* Fase 2: owned copy, NULL = none */
    char *fifa;                       /* FIFA ranking text, NULL = none */
    char *disc;                       /* discipline text, NULL = none */
    char *pdisc;                      /* v00.13.359 player discipline text, NULL = none */
};
int ExpandedUniversal_CarSnapshotCapture(ExpandedUniversalCarSnapshot **out)
{
    ExpandedUniversalRegistry *const r=ExpandedUniversal_CarRegistry();
    ExpandedUniversalCarSnapshot *s;
    uint32_t nf,nl,ne;
    if(!out)return 0;
    *out=NULL;
    if(!r)return 1; /* inactive registry: the caller emits null */
    if(r->world!=(uint16_t)World_Current())return 0;
    nf=r->fixture_count;nl=r->ledger.count;ne=r->scheduler.count;
    if(nf==0u || nl!=nf || ne!=nf || !r->fixtures || !r->ledger.entries ||
       !r->scheduler.events)return 0;
    s=(ExpandedUniversalCarSnapshot *)calloc(1u,sizeof *s);
    if(!s)return 0;
    s->fixtures=(ExpandedUniversalFixture *)malloc((size_t)nf*sizeof *s->fixtures);
    s->ledger=(ExpandedFixtureLedgerEntry *)malloc((size_t)nl*sizeof *s->ledger);
    s->events=(ExpandedScheduledEvent *)malloc((size_t)ne*sizeof *s->events);
    if(!s->fixtures || !s->ledger || !s->events ||
       !ExpArchive_Copy(&s->archive,&s_worlds[World_Current()].archive)) {
        free(s->fixtures);free(s->ledger);free(s->events);
        ExpArchive_Free(&s->archive);free(s);
        return 0;
    }
    if(ExpCe_EditionCount() && !(s->lifecycle=ExpCe_SnapshotCapture())) {
        free(s->fixtures);free(s->ledger);free(s->events);
        ExpArchive_Free(&s->archive);free(s);
        return 0;
    }
    if((ExpPd_Count()||ExpPid_HasData()||ExpTransfer_HasSaveData()) && !(s->pdisc=ExpPd_Encode())) {
        free(s->fixtures);free(s->ledger);free(s->events);
        ExpArchive_Free(&s->archive);ExpCe_SnapshotRelease(s->lifecycle);free(s);
        return 0;
    }
    if(ExpCeDisc_Count() && !(s->disc=ExpCeDisc_Encode())) {
        free(s->pdisc);
        free(s->fixtures);free(s->ledger);free(s->events);
        ExpArchive_Free(&s->archive);ExpCe_SnapshotRelease(s->lifecycle);free(s);
        return 0;
    }
    if(ExpFifa_Active() && !(s->fifa=ExpFifa_Encode())) {
        free(s->disc);free(s->pdisc);
        free(s->fixtures);free(s->ledger);free(s->events);
        ExpArchive_Free(&s->archive);ExpCe_SnapshotRelease(s->lifecycle);free(s);
        return 0;
    }
    memcpy(s->fixtures,r->fixtures,(size_t)nf*sizeof *s->fixtures);
    memcpy(s->ledger,r->ledger.entries,(size_t)nl*sizeof *s->ledger);
    memcpy(s->events,r->scheduler.events,(size_t)ne*sizeof *s->events);
    s->world=r->world;
    s->reg=*r;
    s->reg.fixtures=s->fixtures;s->reg.fixture_capacity=nf;
    s->reg.ledger.entries=s->ledger;s->reg.ledger.capacity=nl;
    s->reg.scheduler.events=s->events;s->reg.scheduler.capacity=ne;
    s->bytes=sizeof *s+(size_t)nf*sizeof *s->fixtures+
        (size_t)nl*sizeof *s->ledger+(size_t)ne*sizeof *s->events;
    *out=s;
    return 1;
}
size_t ExpandedUniversal_CarSnapshotBytes(const ExpandedUniversalCarSnapshot *s)
{
    return s?s->bytes:0u;
}
int ExpandedUniversal_CarEmitSnapshot(ExpandedUniversalCarSnapshot *s,
                                      mjson_print_fn_t output,void *user)
{
    if(!s)return mjson_printf(output,user,",\n  %Q:null","universal_engine")>0;
    {
        size_t ll=0u;
        char *hex=s->lifecycle?ExpCe_SnapshotEncodeHex(s->lifecycle,s->world,&ll):NULL;
        int ok;
        if(s->lifecycle && !hex)return 0;
        ok=exp_car_emit_registry(&s->reg,s->world,&s->archive,hex,s->fifa,s->disc,s->pdisc,output,user);
        free(hex);
        return ok;
    }
}
uint16_t ExpandedUniversal_CarSnapshotWorld(const ExpandedUniversalCarSnapshot *s)
{
    return s?s->world:0xffffu;
}
void ExpandedUniversal_CarSnapshotRelease(ExpandedUniversalCarSnapshot *s)
{
    if(!s)return;
    free(s->fixtures);free(s->ledger);free(s->events);
    ExpArchive_Free(&s->archive);ExpCe_SnapshotRelease(s->lifecycle);
    free(s->fifa);free(s->disc);free(s->pdisc);free(s);
}
/* Parse a complete candidate in TEMPORARY heap memory. No current world
 * state changes on failed CRC, world, civil clock, event or ledger proof.
 * Nor is a missing optional section an invitation to invent fixtures. */
/* v290: UE02 decoder. Same validation tail as UE01. */
static int exp_car_parse_ue02(const char *json,int size,const char *text,
    size_t len,ExpandedCarWorld *candidate,int *present,uint16_t expected_world)
{
    ExpCarCompactReader rd;
    uint8_t *bin=NULL;
    size_t binlen;
    uint64_t v[EXP_CCOL];
    uint32_t i,n;
    ExpandedWorldDate date;
    long civil_day=0;
    uint16_t world;
    if(len<5u+4u)return 0;
    binlen=ExpCarCompact_HexDecode(text+5,len-5u,NULL,0u);
    if(binlen==(size_t)-1 || !binlen)return 0;
    bin=(uint8_t *)malloc(binlen);
    if(!bin || ExpCarCompact_HexDecode(text+5,len-5u,bin,binlen)!=binlen) {
        free(bin);return 0;
    }
    if(!ExpCarCompact_Open(&rd,bin,binlen) || rd.world>=WORLD_COUNT ||
       rd.world!=expected_world || rd.day<0 ||
       !ExpandedWorld_IndexToDate(rd.day,&date) ||
       mjson_get_long(json,size,"$.living_world.now",&civil_day)<=0 ||
       civil_day!=rd.day) {free(bin);return 0;}
    world=rd.world;n=rd.n;
    /* each row needs >= EXP_CCOL bytes: bounds n against the payload */
    if((uint64_t)n*rd.ncol>binlen || !exp_car_alloc(candidate,world,n,date)) {
        free(bin);return 0;
    }
    candidate->reg.fixture_count=n;
    candidate->reg.ledger.count=n;
    candidate->reg.scheduler.count=n;
    for(i=0;i<n;++i) {
        ExpandedUniversalFixture *f=&candidate->fixtures[i];
        ExpandedFixtureLedgerEntry *claim=&candidate->ledger[i];
        ExpandedScheduledEvent e={0};
        if(!ExpCarCompact_Next(&rd,v))goto fail;
        f->event_id=v[0];e.id=f->event_id;e.requires_id=v[1];
        f->key.edition.competition.stable_competition=(uint32_t)v[2];
        f->key.edition.start_day=(int32_t)(uint32_t)v[3];
        f->key.edition.sequence=(uint16_t)v[4];
        f->key.stage=(uint32_t)v[5];f->key.tie=(uint32_t)v[6];
        f->key.leg=(uint16_t)v[7];f->key.replay=(uint16_t)v[8];
        f->home.stable_club=(uint32_t)v[9];f->away.stable_club=(uint32_t)v[10];
        f->home.kind=(uint8_t)v[23];f->away.kind=(uint8_t)v[24];
        f->day_index=(int32_t)(uint32_t)v[11];
        f->country=(uint16_t)v[12];f->slot=(uint8_t)v[13];
        f->competition_type=(uint8_t)v[14];
        claim->state=(uint8_t)v[15];
        claim->score.home=(uint16_t)v[16];claim->score.away=(uint16_t)v[17];
        claim->score.penalties_home=(uint16_t)v[18];
        claim->score.penalties_away=(uint16_t)v[19];
        claim->score.flags=(uint8_t)v[20];
        e.state=(uint8_t)v[21];e.priority=(uint16_t)v[22];
        f->key.edition.competition.world=world;
        f->home.world=world;f->away.world=world;
        claim->key=f->key;
        e.day_index=f->day_index;e.kind=EXP_EVENT_FIXTURE;
        candidate->events[i]=e;
        if(claim->state==EXP_FIXTURE_CLAIMED)
            candidate->reg.recovery_required=1u;
    }
    if(!ExpCarCompact_Finish(&rd))goto fail;
    qsort(candidate->events,n,sizeof *candidate->events,exp_car_chrono_cmp);
    candidate->reg.fixtures_sorted_by_event=1u;
    for(i=1u;i<n;++i)
        if(candidate->fixtures[i-1u].event_id>=candidate->fixtures[i].event_id) {
            candidate->reg.fixtures_sorted_by_event=0u;
            break;
        }
    if(!ExpandedUniversal_ValidateRestore(&candidate->reg))goto fail;
    free(bin);*present=1;return 1;
fail:
    free(bin);exp_car_clear(candidate);return 0;
}

/* v00.13.384 UE04 reader: every check of UE03 plus the block structure
 * (header hash, strictly increasing editions = no duplicate, per-block length
 * and hash, rows belong to their declared edition, row total, nothing after
 * the last block). Rows are put back in event-id order, so the restored
 * registry is the one that was saved. */
/* LSD radix sort (16-bit digits, stable) of (hi,lo,idx) records by hi then lo;
 * nhi/nlo = number of 16-bit digits to sort. Exact total order, O(n). */
typedef struct ExpUe4Rec {uint64_t lo,hi;uint32_t idx;} ExpUe4Rec;
static int exp_ue4_radix(ExpUe4Rec *a,uint32_t n,unsigned nlo,unsigned nhi)
{
    ExpUe4Rec *b=(ExpUe4Rec *)malloc(((size_t)n?n:1u)*sizeof *b),*src=a,*dst;
    uint32_t *cnt=(uint32_t *)malloc(65536u*sizeof *cnt);
    unsigned pass;
    if(!b || !cnt){free(b);free(cnt);return 0;}
    dst=b;
    for(pass=0;pass<nlo+nhi;++pass) {
        const int use_hi=pass>=nlo;
        const unsigned shift=16u*(use_hi?pass-nlo:pass);
        uint32_t i,sum=0u;
        memset(cnt,0,65536u*sizeof *cnt);
        for(i=0;i<n;++i)++cnt[((use_hi?src[i].hi:src[i].lo)>>shift)&0xFFFFu];
        for(i=0;i<65536u;++i){const uint32_t c=cnt[i];cnt[i]=sum;sum+=c;}
        for(i=0;i<n;++i)dst[cnt[((use_hi?src[i].hi:src[i].lo)>>shift)&0xFFFFu]++]=src[i];
        {ExpUe4Rec *t=src;src=dst;dst=t;}
    }
    if(src!=a)memcpy(a,src,(size_t)n*sizeof *a);
    free(b);free(cnt);
    return 1;
}
static int exp_car_parse_ue04(const char *json,int size,const char *text,
    size_t len,ExpandedCarWorld *candidate,int *present,uint16_t expected_world)
{
    uint8_t *bin=NULL;
    size_t binlen,hlen,at;
    uint32_t nb,total,i,row=0u;
    uint16_t world;
    int32_t day;
    ExpandedWorldDate date;
    long civil_day=0;
    uint64_t v[EXP_CCOL];
    int32_t pstart=0;uint32_t pcomp=0;uint16_t pseq=0;
    const Uint64 tm0=Platform_NowMs();
    Uint64 tm1=0,tm2=0,tm3=0,tm4=0;
    const int dbgv=getenv("SWOS_CAR_VALIDATE_DEBUG")!=NULL;
    if(len<5u+2u*(EXP_UE4_HEAD+8u)){if(dbgv)fprintf(stderr,"[car-validate] ue04 short len=%lu\n",(unsigned long)len);return 0;}
    binlen=ExpCarCompact_HexDecode(text+5,len-5u,NULL,0u);
    if(binlen==(size_t)-1 || binlen<EXP_UE4_HEAD+8u){if(dbgv)fprintf(stderr,"[car-validate] ue04 hex1 fail binlen=%ld\n",(long)binlen);return 0;}
    bin=(uint8_t *)malloc(binlen);
    if(!bin || ExpCarCompact_HexDecode(text+5,len-5u,bin,binlen)!=binlen){if(dbgv)fprintf(stderr,"[car-validate] ue04 hex2 fail\n");free(bin);return 0;}
    tm1=Platform_NowMs();
    world=(uint16_t)get_le(bin,2u);day=(int32_t)(uint32_t)get_le(bin+2,4u);
    nb=(uint32_t)get_le(bin+6,4u);total=(uint32_t)get_le(bin+10,4u);
    if(world>=WORLD_COUNT || world!=expected_world || day<0 ||
       !ExpandedWorld_IndexToDate(day,&date) ||
       (uint64_t)nb*EXP_UE4_ENTRY+EXP_UE4_HEAD+8u>binlen ||
       mjson_get_long(json,size,"$.living_world.now",&civil_day)<=0 || civil_day!=day) {
        if(dbgv)fprintf(stderr,"[car-validate] ue04 header fail world=%u exp=%u day=%d civil=%ld nb=%u total=%u binlen=%lu\n",
            (unsigned)world,(unsigned)expected_world,(int)day,civil_day,(unsigned)nb,(unsigned)total,(unsigned long)binlen);
        goto fail0;
    }
    hlen=EXP_UE4_HEAD+(size_t)nb*EXP_UE4_ENTRY+8u;
    if(get_le(bin+hlen-8u,8u)!=exp_h64(bin,hlen-8u,0u)){if(dbgv)fprintf(stderr,"[car-validate] ue04 header hash fail\n");goto fail0;}
    if((uint64_t)total*EXP_CCOL_UE02>binlen || !exp_car_alloc(candidate,world,total,date)){if(dbgv)fprintf(stderr,"[car-validate] ue04 alloc fail total=%u binlen=%lu\n",(unsigned)total,(unsigned long)binlen);goto fail0;}
    candidate->reg.fixture_count=candidate->reg.ledger.count=candidate->reg.scheduler.count=total;
    at=hlen;
    for(i=0;i<nb;++i) {
        const uint8_t *e=bin+EXP_UE4_HEAD+(size_t)i*EXP_UE4_ENTRY;
        const uint32_t comp=(uint32_t)get_le(e,4u),nrows=(uint32_t)get_le(e+12,4u),blen=(uint32_t)get_le(e+16,4u);
        const int32_t start=(int32_t)(uint32_t)get_le(e+4,4u);
        const uint16_t seq=(uint16_t)get_le(e+8,2u);
        ExpCarCompactReader rd;
        uint32_t k;
        if(i && exp_ue4_key_cmp(pcomp,pstart,pseq,comp,start,seq)>=0)goto fail;   /* order / duplicate */
        pcomp=comp;pstart=start;pseq=seq;
        if(!nrows || (uint64_t)at+blen>binlen || (uint64_t)row+nrows>total ||
           get_le(e+20,8u)!=exp_h64(bin+at,blen,0u) ||
           !ExpCarCompact_Open(&rd,bin+at,blen) || rd.world!=world || rd.day!=0 || rd.n!=nrows)
            goto fail;
        for(k=0;k<nrows;++k,++row) {
            ExpandedUniversalFixture *f=&candidate->fixtures[row];
            ExpandedFixtureLedgerEntry *claim=&candidate->ledger[row];
            ExpandedScheduledEvent ev={0};
            if(!ExpCarCompact_Next(&rd,v))goto fail;
            f->event_id=v[0];ev.id=f->event_id;ev.requires_id=v[1];
            f->key.edition.competition.stable_competition=(uint32_t)v[2];
            f->key.edition.start_day=(int32_t)(uint32_t)v[3];
            f->key.edition.sequence=(uint16_t)v[4];
            f->key.stage=(uint32_t)v[5];f->key.tie=(uint32_t)v[6];
            f->key.leg=(uint16_t)v[7];f->key.replay=(uint16_t)v[8];
            f->home.stable_club=(uint32_t)v[9];f->away.stable_club=(uint32_t)v[10];
            f->home.kind=(uint8_t)v[23];f->away.kind=(uint8_t)v[24];
            f->day_index=(int32_t)(uint32_t)v[11];
            if(f->day_index<0 || (uint32_t)f->day_index/7u!=comp || start!=0 || seq!=0)goto fail;  /* row of another week block */
            f->country=(uint16_t)v[12];f->slot=(uint8_t)v[13];
            f->competition_type=(uint8_t)v[14];
            claim->state=(uint8_t)v[15];
            claim->score.home=(uint16_t)v[16];claim->score.away=(uint16_t)v[17];
            claim->score.penalties_home=(uint16_t)v[18];
            claim->score.penalties_away=(uint16_t)v[19];
            claim->score.flags=(uint8_t)v[20];
            ev.state=(uint8_t)v[21];ev.priority=(uint16_t)v[22];
            f->key.edition.competition.world=world;
            f->home.world=world;f->away.world=world;
            claim->key=f->key;
            ev.day_index=f->day_index;ev.kind=EXP_EVENT_FIXTURE;
            candidate->events[row]=ev;
            if(claim->state==EXP_FIXTURE_CLAIMED)candidate->reg.recovery_required=1u;
        }
        if(!ExpCarCompact_Finish(&rd))goto fail;
        at+=blen;
    }
    if(at!=binlen || row!=total)goto fail;   /* missing rows or trailing bytes */
    tm2=Platform_NowMs();
    {   /* back to event-id order (the saved registry order) and the events to
         * chronological order (day, priority, id): exact radix sorts */
        ExpUe4Rec *rec=(ExpUe4Rec *)malloc(((size_t)total?total:1u)*sizeof *rec);
        ExpandedUniversalFixture *nf=(ExpandedUniversalFixture *)malloc(((size_t)total?total:1u)*sizeof *nf);
        ExpandedFixtureLedgerEntry *nl=(ExpandedFixtureLedgerEntry *)malloc(((size_t)total?total:1u)*sizeof *nl);
        ExpandedScheduledEvent *ne=(ExpandedScheduledEvent *)malloc(((size_t)total?total:1u)*sizeof *ne);
        if(!rec || !nf || !nl || !ne){free(rec);free(nf);free(nl);free(ne);goto fail;}
        for(i=0;i<total;++i){rec[i].lo=candidate->fixtures[i].event_id;rec[i].hi=0u;rec[i].idx=i;}
        if(!exp_ue4_radix(rec,total,4u,0u)){free(rec);free(nf);free(nl);free(ne);goto fail;}
        for(i=0;i<total;++i){nf[i]=candidate->fixtures[rec[i].idx];nl[i]=candidate->ledger[rec[i].idx];}
        memcpy(candidate->fixtures,nf,(size_t)total*sizeof *nf);
        memcpy(candidate->ledger,nl,(size_t)total*sizeof *nl);
        for(i=0;i<total;++i) {
            const ExpandedScheduledEvent *e=&candidate->events[i];
            rec[i].lo=e->id;
            rec[i].hi=((uint64_t)((uint32_t)e->day_index^0x80000000u)<<16)|e->priority;
            rec[i].idx=i;
        }
        if(!exp_ue4_radix(rec,total,4u,3u)){free(rec);free(nf);free(nl);free(ne);goto fail;}
        for(i=0;i<total;++i)ne[i]=candidate->events[rec[i].idx];
        memcpy(candidate->events,ne,(size_t)total*sizeof *ne);
        free(rec);free(nf);free(nl);free(ne);
    }
    tm3=Platform_NowMs();
    candidate->reg.fixtures_sorted_by_event=1u;
    for(i=1u;i<total;++i)
        if(candidate->fixtures[i-1u].event_id>=candidate->fixtures[i].event_id) {
            candidate->reg.fixtures_sorted_by_event=0u;break;
        }
    if(!ExpandedUniversal_ValidateRestore(&candidate->reg)){if(dbgv)fprintf(stderr,"[car-validate] ue04 restore validation FAIL rows=%u\n",(unsigned)total);goto fail;}   /* global: ids, keys, club/day, pairing */
    tm4=Platform_NowMs();
    if(getenv("SWOS_UE04_TIMING"))
        fprintf(stderr,"[universal-perf] UE04_PARSE rows=%lu hex_ms=%llu decode_ms=%llu sort_ms=%llu validate_ms=%llu\n",
            (unsigned long)total,(unsigned long long)(tm1-tm0),(unsigned long long)(tm2-tm1),
            (unsigned long long)(tm3-tm2),(unsigned long long)(tm4-tm3));
    free(bin);*present=1;return 1;
fail:
    if(dbgv)fprintf(stderr,"[car-validate] ue04 parse FAIL block=%u/%u row=%u/%u at=%lu binlen=%lu\n",
        (unsigned)i,(unsigned)nb,(unsigned)row,(unsigned)total,(unsigned long)at,(unsigned long)binlen);
    exp_car_clear(candidate);
fail0:
    free(bin);return 0;
}
static int exp_car_parse_registry(const char *json,int size,
                          ExpandedCarWorld *candidate,int *present,
                          uint16_t expected_world)
{
    const char *token=NULL,*p,*end;
    int tok_len=0,kind;
    char *text=NULL;
    uint64_t v=0u,crc=0u;
    uint32_t i,n;
    uint16_t world;
    int32_t day;
    ExpandedWorldDate date;
    size_t len;
    long civil_day=0;
    if(candidate)memset(candidate,0,sizeof *candidate);
    if(present)*present=0;
    if(!json || size<=0 || !candidate || !present)return 0;
    kind=mjson_find(json,size,"$.universal_engine",&token,&tok_len);
    if(kind==MJSON_TOK_INVALID || kind==MJSON_TOK_NULL)return 1;
    if(kind!=MJSON_TOK_STRING || tok_len<0 || tok_len>INT_MAX-1)return 0;
    text=(char *)malloc((size_t)tok_len+1u);
    if(!text)return 0;
    if(mjson_get_string(json,size,"$.universal_engine",text,tok_len+1)<=0) {
        free(text);return 0;
    }
    len=strlen(text);
    if(len>=5u && memcmp(text,"UE04:",5u)==0) {
        const int ok=exp_car_parse_ue04(json,size,text,len,candidate,present,expected_world);
        free(text);
        return ok;
    }
    if(len>=5u && (memcmp(text,"UE02:",5u)==0 || memcmp(text,"UE03:",5u)==0)) {
        const int ok=exp_car_parse_ue02(json,size,text,len,candidate,
                                        present,expected_world);
        free(text);
        return ok;
    }
    if(len<EXP_CAR_HEX_HEAD+EXP_CAR_HEX_CRC ||
       (len-EXP_CAR_HEX_HEAD-EXP_CAR_HEX_CRC)%EXP_CAR_HEX_ROW) {
        free(text);return 0;
    }
    p=text;end=text+len;
    if(memcmp(p,"UE01",4u)!=0) {free(text);return 0;}
    p+=4;
    if(!exp_hex_get(&p,end,4u,&v) || v>=WORLD_COUNT ||
       v!=expected_world) {free(text);return 0;}
    world=(uint16_t)v;
    if(!exp_hex_get(&p,end,8u,&v) || v>INT32_MAX ||
       !ExpandedWorld_IndexToDate((int32_t)v,&date)) {
        free(text);return 0;
    }
    day=(int32_t)v;
    if(!exp_hex_get(&p,end,8u,&v) || v>UINT32_MAX) {
        free(text);return 0;
    }
    n=(uint32_t)v;
    if((size_t)n!=(len-EXP_CAR_HEX_HEAD-EXP_CAR_HEX_CRC)/
                    EXP_CAR_HEX_ROW ||
       mjson_get_long(json,size,"$.living_world.now",&civil_day)<=0 ||
       civil_day!=day ||
       !exp_car_alloc(candidate,world,n,date)) {
        free(text);return 0;
    }
    candidate->reg.fixture_count=n;
    candidate->reg.ledger.count=n;
    candidate->reg.scheduler.count=n;
    for(i=0;i<n;++i) {
        ExpandedUniversalFixture *f=&candidate->fixtures[i];
        ExpandedFixtureLedgerEntry *claim=&candidate->ledger[i];
        ExpandedScheduledEvent e={0};
#define READ_HEX(width,dst) do { \
        if(!exp_hex_get(&p,end,width,&v))goto fail; \
        (dst)=v; \
    } while(0)
        READ_HEX(16u,f->event_id);
        e.id=f->event_id;
        READ_HEX(16u,e.requires_id);
        READ_HEX(8u,f->key.edition.competition.stable_competition);
        READ_HEX(8u,f->key.edition.start_day);
        READ_HEX(4u,f->key.edition.sequence);
        READ_HEX(8u,f->key.stage);
        READ_HEX(8u,f->key.tie);
        READ_HEX(4u,f->key.leg);
        READ_HEX(4u,f->key.replay);
        READ_HEX(8u,f->home.stable_club);
        READ_HEX(8u,f->away.stable_club);
        READ_HEX(8u,f->day_index);
        READ_HEX(4u,f->country);
        READ_HEX(2u,f->slot);
        READ_HEX(2u,f->competition_type);
        READ_HEX(2u,claim->state);
        READ_HEX(4u,claim->score.home);
        READ_HEX(4u,claim->score.away);
        READ_HEX(4u,claim->score.penalties_home);
        READ_HEX(4u,claim->score.penalties_away);
        READ_HEX(2u,claim->score.flags);
        READ_HEX(2u,e.state);
        READ_HEX(4u,e.priority);
#undef READ_HEX
        f->key.edition.competition.world=world;
        f->home.world=world;f->away.world=world;
        claim->key=f->key;
        e.day_index=f->day_index;e.kind=EXP_EVENT_FIXTURE;
        /* Order only once after decoding all rows. Insertion sorting each
         * event made CAR restore quadratic for 27k scheduled fixtures. */
        candidate->events[i]=e;
        if(claim->state==EXP_FIXTURE_CLAIMED)
            candidate->reg.recovery_required=1u;
    }
    qsort(candidate->events,n,sizeof *candidate->events,
          exp_car_chrono_cmp);
    candidate->reg.fixtures_sorted_by_event=1u;
    for(i=1u;i<n;++i)
        if(candidate->fixtures[i-1u].event_id>=candidate->fixtures[i].event_id) {
            candidate->reg.fixtures_sorted_by_event=0u;
            break;
        }
    if(!exp_hex_get(&p,end,8u,&crc) || p!=end ||
       (uint32_t)crc!=exp_car_hash(text,len-EXP_CAR_HEX_CRC) ||
       !ExpandedUniversal_ValidateRestore(&candidate->reg))
        goto fail;
    free(text);*present=1;return 1;
fail:
    free(text);exp_car_clear(candidate);return 0;
}
/* v290: registry + optional edition archive, both fail-closed. */
/* Fase 2: "UL01:" section, decoded and validated in scratch (no engine
 * state changes); the text is kept for the engine after the restore. */
static int exp_car_parse_lifecycle(const char *json,int size,
    ExpandedCarWorld *candidate,int present,uint16_t world)
{
    const char *tok=NULL;
    int tlen=0;
    const int kind=mjson_find(json,size,"$.universal_lifecycle",&tok,&tlen);
    char *text;
    size_t tl;
    if(kind==MJSON_TOK_INVALID || kind==MJSON_TOK_NULL)return 1;
    if(!present || kind!=MJSON_TOK_STRING || tlen<5 || tlen>INT_MAX-1)return 0;
    text=(char *)malloc((size_t)tlen+1u);
    if(!text)return 0;
    if(mjson_get_string(json,size,"$.universal_lifecycle",text,tlen+1)<=0 ||
       (tl=strlen(text))<6u || memcmp(text,"UL01:",5u)!=0 ||
       !ExpCe_ValidateHex(text+5,tl-5u,world)) {
        free(text);return 0;
    }
    memmove(text,text+5,tl-5u+1u);
    candidate->lifecycle=text;
    return 1;
}
/* FIFA ranking "FR01;" section: validated in scratch, kept for the restore. */
static int exp_car_parse_fifa(const char *json,int size,
    ExpandedCarWorld *candidate,int present,uint16_t world)
{
    const char *tok=NULL;
    int tlen=0;
    const int kind=mjson_find(json,size,"$.fifa_ranking",&tok,&tlen);
    char *text;
    if(kind==MJSON_TOK_INVALID || kind==MJSON_TOK_NULL)return 1;
    if(!present || world!=WORLD_2627 || kind!=MJSON_TOK_STRING ||
       tlen<8 || tlen>INT_MAX-1)return 0;
    text=(char *)malloc((size_t)tlen+1u);
    if(!text)return 0;
    if(mjson_get_string(json,size,"$.fifa_ranking",text,tlen+1)<=0 ||
       !ExpFifa_Validate(text)) {
        free(text);return 0;
    }
    candidate->fifa=text;
    return 1;
}
/* v00.13.355 "DS01;" discipline section (validated in scratch) */
static int exp_car_parse_disc(const char *json,int size,ExpandedCarWorld *candidate,int present)
{
    const char *tok=NULL;
    int tlen=0;
    const int kind=mjson_find(json,size,"$.ce_discipline",&tok,&tlen);
    char *text;
    if(kind==MJSON_TOK_INVALID || kind==MJSON_TOK_NULL)return 1;
    if(!present || kind!=MJSON_TOK_STRING || tlen<6 || tlen>INT_MAX-1)return 0;
    text=(char *)malloc((size_t)tlen+1u);
    if(!text)return 0;
    if(mjson_get_string(json,size,"$.ce_discipline",text,tlen+1)<=0 || !ExpCeDisc_Validate(text)) {
        free(text);return 0;
    }
    candidate->disc=text;
    return 1;
}
/* v00.13.359 "PD01;" player discipline section (validated in scratch) */
static int exp_car_parse_pdisc(const char *json,int size,ExpandedCarWorld *candidate,int present)
{
    const char *tok=NULL;
    int tlen=0;
    const int kind=mjson_find(json,size,"$.ce_player_discipline",&tok,&tlen);
    char *text;
    if(kind==MJSON_TOK_INVALID || kind==MJSON_TOK_NULL)return 1;
    if(!present || kind!=MJSON_TOK_STRING || tlen<6 || tlen>INT_MAX-1)return 0;
    text=(char *)malloc((size_t)tlen+1u);
    if(!text)return 0;
    if(mjson_get_string(json,size,"$.ce_player_discipline",text,tlen+1)<=0 || !ExpPd_Validate(text)) {
        free(text);return 0;
    }
    candidate->pdisc=text;
    return 1;
}
static int exp_car_parse(const char *json,int size,
                         ExpandedCarWorld *candidate,int *present,
                         uint16_t expected_world)
{
    const char *tok=NULL;
    int tlen=0,kind;
    const int dbgv=getenv("SWOS_CAR_VALIDATE_DEBUG")!=NULL;
    if(!exp_car_parse_registry(json,size,candidate,present,expected_world)) {
        if(dbgv)fprintf(stderr,"[car-validate] FAIL registry world=%u\n",(unsigned)expected_world);
        return 0;
    }
    if(!exp_car_parse_lifecycle(json,size,candidate,*present,expected_world)) {
        if(dbgv)fprintf(stderr,"[car-validate] FAIL lifecycle present=%d\n",*present);
        goto fail;
    }
    if(!exp_car_parse_fifa(json,size,candidate,*present,expected_world)) {
        if(dbgv)fprintf(stderr,"[car-validate] FAIL fifa\n");
        goto fail;
    }
    if(!exp_car_parse_disc(json,size,candidate,*present)) {
        if(dbgv)fprintf(stderr,"[car-validate] FAIL disc\n");
        goto fail;
    }
    if(!exp_car_parse_pdisc(json,size,candidate,*present)) {
        if(dbgv)fprintf(stderr,"[car-validate] FAIL pdisc\n");
        goto fail;
    }
    kind=mjson_find(json,size,"$.universal_archive",&tok,&tlen);
    if(kind==MJSON_TOK_INVALID || kind==MJSON_TOK_NULL) {
        if(*present && !ExpArchive_AuditFixtures(&candidate->archive,
               candidate->fixtures,candidate->ledger,0u))goto fail;
        return 1; /* old CAR / no closed edition yet */
    }
    if(!*present || kind!=MJSON_TOK_STRING || tlen<5+8 || tlen>INT_MAX-1)
        goto fail;
    {
        char *text=(char *)malloc((size_t)tlen+1u);
        uint8_t *bin=NULL;
        size_t blen,tl;
        int ok=0;
        if(!text)goto fail;
        if(mjson_get_string(json,size,"$.universal_archive",text,tlen+1)>0) {
            tl=strlen(text);
            if(tl>5u && memcmp(text,"UA01:",5u)==0 &&
               (blen=ExpCarCompact_HexDecode(text+5,tl-5u,NULL,0u))!=(size_t)-1 &&
               blen>0u && (bin=(uint8_t *)malloc(blen))!=NULL &&
               ExpCarCompact_HexDecode(text+5,tl-5u,bin,blen)==blen &&
               ExpArchive_Decode(&candidate->archive,bin,blen,expected_world) &&
               ExpArchive_AuditFixtures(&candidate->archive,candidate->fixtures,
                   candidate->ledger,candidate->reg.fixture_count))ok=1;
        }
        free(bin);free(text);
        if(ok)return 1;
    }
fail:
    exp_car_clear(candidate);
    *present=0;
    return 0;
}
int ExpandedUniversal_CarValidateFor(const char *json,int size,uint16_t world)
{
    ExpandedCarWorld candidate={0};
    int present=0;
    const int ok=exp_car_parse(json,size,&candidate,&present,world);
    exp_car_clear(&candidate);
    return ok;
}
int ExpandedUniversal_CarValidatePeekFor(const char *json,int size,uint16_t world,
                                         int *present,int32_t *day)
{
    ExpandedCarWorld candidate={0};
    int p=0;
    const int ok=exp_car_parse(json,size,&candidate,&p,world);
    if(present)*present=ok && p;
    if(day)*day=ok && p ? candidate.reg.scheduler.clock.day_index : 0;
    exp_car_clear(&candidate);
    return ok;
}
int ExpandedUniversal_CarValidate(const char *json,int size)
{
    return ExpandedUniversal_CarValidateFor(json,size,(uint16_t)World_Current());
}
int ExpandedUniversal_CarPeekClockFor(const char *json,int size,uint16_t world,
                                      int32_t *day)
{
    ExpandedCarWorld candidate={0};
    int present=0,ok;
    ok=day && exp_car_parse(json,size,&candidate,&present,world) && present;
    if(ok)*day=candidate.reg.scheduler.clock.day_index;
    exp_car_clear(&candidate);
    return ok;
}
int ExpandedUniversal_CarPeekClock(const char *json,int size,int32_t *day)
{
    return ExpandedUniversal_CarPeekClockFor(json,size,(uint16_t)World_Current(),day);
}
static int exp_key_cmp(const void *aa,const void *bb)
{
    const uint32_t a=*(const uint32_t *)aa,b=*(const uint32_t *)bb;
    return a<b?-1:a>b?1:0;
}
int ExpandedUniversal_CarCoversClubs(const char *json,int size,
    const uint32_t *sorted_keys,uint32_t n)
{
    ExpandedCarWorld candidate={0};
    int present=0,ok;
    uint32_t i;
    ok=sorted_keys && n && exp_car_parse(json,size,&candidate,&present,(uint16_t)World_Current()) &&
       present;
    for(i=0;ok && i<candidate.reg.fixture_count;++i) {
        const ExpandedUniversalFixture *f=&candidate.reg.fixtures[i];
        /* v299: national teams have no club roster entry; their squads
         * are the national call-up state, checked by its own section */
        if(ExpandedClubKey_IsNational(f->home) || ExpandedClubKey_IsNational(f->away))
            continue;
        if(!bsearch(&f->home.stable_club,sorted_keys,n,sizeof *sorted_keys,
                    exp_key_cmp) ||
           !bsearch(&f->away.stable_club,sorted_keys,n,sizeof *sorted_keys,
                    exp_key_cmp))ok=0;
    }
    exp_car_clear(&candidate);
    return ok;
}
void ExpandedUniversal_CarMarkRecovery(void)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    if(r)r->recovery_required=1u;
}
int ExpandedUniversal_CarRestore(const char *json,int size)
{
    ExpandedCarWorld candidate={0};
    int present=0;
    const WorldId world=World_Current();
    if(world>=WORLD_COUNT ||
       !exp_car_parse(json,size,&candidate,&present,(uint16_t)World_Current()))return 0;
    exp_car_clear(&s_worlds[world]);
    if(world==WORLD_2627)ExpandedUniversalLive_ResetCpuBatch();
    if(present) {
        uint32_t i,scheduled=0u,claimed=0u,completed=0u,released=0u;
        s_worlds[world]=candidate;
        exp_car_touch_positions(&s_worlds[world].reg);
        if(world==WORLD_2627)ExpandedUniversalLive_RegisterClock();
        /* Fase 1, user decision 23/11/2026 ("come ESC"): only an
         * interactive 50 Hz match is ever durably CLAIMED (CPU and VIEW
         * RESULT claims stay in RAM). A CLAIMED row in a CAR therefore means
         * the 50 Hz match was interrupted (window close / crash) before a
         * result existed. Like the v284 ESC abort and the original OG
         * (`if(_gameCanceled) return 1`), it goes back to the state BEFORE
         * the match: SCHEDULED, explicitly logged, never silently replayed
         * and never scored. Only a CLAIMED fixture of TODAY with a PENDING
         * event is released; anything else keeps recovery. No CAR write
         * here (transactional CONTINUE v285): the next atomic CAR (PLAY's
         * own CLAIMED save, VIEW RESULT completion, menu exit, quit)
         * persists it; a new crash before that repeats the same release. */
        if(candidate.reg.recovery_required) {
            ExpandedUniversalRegistry *const r=&s_worlds[world].reg;
            int releasable=1;
            for(i=0;i<r->ledger.count && releasable;++i) {
                const ExpandedFixtureLedgerEntry *e=&r->ledger.entries[i];
                const ExpandedUniversalFixture *f;
                const ExpandedScheduledEvent *ev=NULL;
                uint32_t j;
                if(e->state!=EXP_FIXTURE_CLAIMED)continue;
                f=i<r->fixture_count &&
                  ExpandedFixtureKey_Equal(r->fixtures[i].key,e->key)?
                  &r->fixtures[i]:NULL;
                if(f)for(j=0;j<r->scheduler.count;++j)
                    if(r->scheduler.events[j].id==f->event_id) {
                        ev=&r->scheduler.events[j];break;
                    }
                if(!f || !ev || ev->state!=EXP_EVENT_PENDING ||
                   f->day_index!=r->scheduler.clock.day_index)releasable=0;
            }
            if(releasable) {
                for(i=0;i<r->ledger.count;++i) {
                    ExpandedFixtureLedgerEntry *e=&r->ledger.entries[i];
                    if(e->state!=EXP_FIXTURE_CLAIMED)continue;
                    e->state=EXP_FIXTURE_SCHEDULED;
                    ++released;
                    fprintf(stderr,"[universal-car] CLAIMED_RELEASED_ON_CONTINUE "
                        "world=%u event=%llu country=%u competition=%lu "
                        "day=%ld home=%lu away=%lu state=CLAIMED->SCHEDULED "
                        "cause=V:interrupted-50hz-no-result "
                        "OG=BACK_TO_PRE_MATCH persisted=NEXT_ATOMIC_CAR\n",
                        (unsigned)world,
                        (unsigned long long)r->fixtures[i].event_id,
                        (unsigned)r->fixtures[i].country,
                        (unsigned long)r->fixtures[i].key.edition.competition.stable_competition,
                        (long)r->fixtures[i].day_index,
                        (unsigned long)r->fixtures[i].home.stable_club,
                        (unsigned long)r->fixtures[i].away.stable_club);
                }
                r->recovery_required=0u;
                if(!ExpandedUniversal_ValidateRestore(r)) {
                    r->recovery_required=1u; /* never continue half-released */
                    fprintf(stderr,"[universal-car] CLAIMED_RELEASE_REJECTED "
                        "world=%u reason=registry-invalid recovery=1\n",
                        (unsigned)world);
                }
            } else
                fprintf(stderr,"[universal-car] CLAIMED_NOT_RELEASABLE "
                    "world=%u reason=not-today-or-event-not-pending "
                    "recovery=1 replay=FORBIDDEN\n",(unsigned)world);
        }
        for(i=0;i<candidate.reg.ledger.count;++i) {
            const ExpandedFixtureLedgerEntry *e=&candidate.ledger[i];
            if(e->state==EXP_FIXTURE_SCHEDULED)++scheduled;
            else if(e->state==EXP_FIXTURE_CLAIMED)++claimed;
            else if(e->state==EXP_FIXTURE_PLAYED)++completed;
        }
        fprintf(stderr,"[universal-car] CONTINUE_RESTORED "
            "world=%u scheduled=%lu claimed=%lu completed=%lu "
            "released=%lu recovery=%u replay=FORBIDDEN_ON_CLAIMED\n",
            (unsigned)world,(unsigned long)scheduled,
            (unsigned long)claimed,(unsigned long)completed,
            (unsigned long)released,
            (unsigned)s_worlds[world].reg.recovery_required);
    }
    return 1;
}
/* The only permitted durable transaction boundary for this registry.
 * SaveChecked calls existing SaveJson_WriteCareer_Impl, not a sidecar.
 * Never claim success if the whole OG/civil/CAR prewrite rejected. */
extern int Expanded_AutoCareer_SaveChecked(const char *reason);

/* Commit a completed group of ORIGINAL OG quick scores at one atomic
 * boundary. Until this succeeds, the whole unsaved group is speculative:
 * on process loss CONTINUE loads the previous complete CAR and recomputes it.
 * The caller must never invoke this while a fixture remains CLAIMED. */
/* v287: async=1 lets the CarWriter thread encode/write/verify the already
 * validated image while the game continues; the outcome is reported later by
 * CarWriter_TakeFailure(). async=0 returns only after the file is durable. */
int ExpandedUniversal_CarSaveCpuBatchEx(uint32_t completed_count,int async)
{
    ExpandedUniversalRegistry *const r=ExpandedUniversal_CarRegistry();
    const Uint64 started_ms=Platform_NowMs();
    Uint64 validated_ms;
    int ok;
    uint32_t i;
    if(!completed_count || !r || r->recovery_required)return 0;
    /* Structural validation is O(N) and therefore happens PER BATCH,
     * never before every CPU quick match. v288: an ASYNC batch is validated
     * by the writer thread on its immutable snapshot (the CE emitter always
     * validates what it serialises; measured 53 ms per 100k fixtures, 684 ms
     * per 1.2M, so it must not stay on the FORWARD thread). A failure there
     * is reported through CarWriter_TakeFailure and the next flush is
     * synchronous, i.e. validated here. */
    if(!async && !ExpandedUniversal_ValidateRestore(r)) {
        r->recovery_required=1u;
        fprintf(stderr,"[universal-perf] CPU_BATCH_REJECTED reason=registry\n");
        return 0;
    }
    for(i=0;i<r->ledger.count;++i)
        if(r->ledger.entries[i].state==EXP_FIXTURE_CLAIMED) {
            r->recovery_required=1u;
            fprintf(stderr,"[universal-perf] CPU_BATCH_REJECTED reason=claimed\n");
            return 0;
        }
    validated_ms=Platform_NowMs();
#ifdef SWOS_CAR_ZSTD
    SaveJson_SetNextWriteAsync(async);
#else
    (void)async;
#endif
    ok=Expanded_AutoCareer_SaveChecked("universal-cpu-batch");
#ifdef SWOS_CAR_ZSTD
    SaveJson_SetNextWriteAsync(0);
#endif
    fprintf(stderr,"[universal-perf] CPU_BATCH_CAR count=%lu "
        "validate_ms=%llu full_save_ms=%llu status=%s\n",
        (unsigned long)completed_count,
        (unsigned long long)(validated_ms-started_ms),
        (unsigned long long)(Platform_NowMs()-validated_ms),
        ok?"SAVED":"REJECTED");
    if(!ok)r->recovery_required=1u;
    return ok;
}
int ExpandedUniversal_CarSaveCpuBatch(uint32_t completed_count)
{
    return ExpandedUniversal_CarSaveCpuBatchEx(completed_count,0);
}

int ExpandedUniversal_CarSaveClaim(void *user,
    const ExpandedUniversalRegistry *r,const ExpandedUniversalFixture *f)
{
    ExpandedFixtureLedgerEntry *entry;
    const Uint64 started_ms=Platform_NowMs();
    Uint64 validated_ms;
    (void)user;
    if(!r || r!=ExpandedUniversal_CarRegistry() || !f ||
       !ExpandedUniversal_ValidateRestore((ExpandedUniversalRegistry *)r))
        return 0;
    validated_ms=Platform_NowMs();
    entry=ExpandedUniversal_EntryFor((ExpandedUniversalRegistry *)r,f);
    if(!entry || entry->state!=EXP_FIXTURE_CLAIMED)return 0;
    {
        const int ok=Expanded_AutoCareer_SaveChecked(
            "universal-fixture-claimed");
        fprintf(stderr,"[universal-perf] CAR_CLAIM_TIMING "
            "event=%llu validate_ms=%llu full_save_ms=%llu status=%s\n",
            (unsigned long long)f->event_id,
            (unsigned long long)(validated_ms-started_ms),
            (unsigned long long)(Platform_NowMs()-validated_ms),
            ok?"SAVED":"REJECTED");
        if(ok)fprintf(stderr,"[universal-car] CLAIMED_PERSISTED "
            "event=%llu replay=FORBIDDEN\n",
            (unsigned long long)f->event_id);
        return ok;
    }
}
int ExpandedUniversal_CarSaveRelease(void *user,
    const ExpandedUniversalRegistry *r,const ExpandedUniversalFixture *f)
{
    ExpandedFixtureLedgerEntry *entry;
    (void)user;
    if(!r || r!=ExpandedUniversal_CarRegistry() || !f ||
       !ExpandedUniversal_ValidateRestore((ExpandedUniversalRegistry *)r))
        return 0;
    entry=ExpandedUniversal_EntryFor((ExpandedUniversalRegistry *)r,f);
    /* The caller already restored SCHEDULED in RAM; nothing was played. */
    if(!entry || entry->state!=EXP_FIXTURE_SCHEDULED)return 0;
    if(!Expanded_AutoCareer_SaveChecked("universal-fixture-abandoned")) {
        fprintf(stderr,"[universal-car] RELEASE_REJECTED event=%llu\n",
            (unsigned long long)f->event_id);
        return 0;
    }
    fprintf(stderr,"[universal-car] RELEASED_PERSISTED event=%llu "
        "state=SCHEDULED OG-abort=BACK_TO_PRE_MATCH\n",
        (unsigned long long)f->event_id);
    return 1;
}
int ExpandedUniversal_CarSaveCompletion(void *user,
    const ExpandedUniversalRegistry *r,const ExpandedUniversalFixture *f,
    const ExpandedUniversalCompletion *proposal)
{
    ExpandedFixtureLedgerEntry *entry,saved;
    ExpandedScheduledEvent *event=NULL;
    ExpandedScheduledEvent old_event;
    uint32_t i;
    int ok;
    const Uint64 started_ms=Platform_NowMs();
    Uint64 validated_ms,saved_ms;
    (void)user;
    if(!r || r!=ExpandedUniversal_CarRegistry() || !f || !proposal ||
       !proposal->witness.valid ||
       !ExpandedFixtureKey_Equal(proposal->witness.key,f->key) ||
       !ExpandedClubKey_Equal(proposal->witness.home,f->home) ||
       !ExpandedClubKey_Equal(proposal->witness.away,f->away) ||
       proposal->witness.day_index!=f->day_index ||
       !ExpandedFixtureScore_Equal(proposal->witness.score,
                                    proposal->played.score))
        return 0;
    entry=ExpandedUniversal_EntryFor((ExpandedUniversalRegistry *)r,f);
    for(i=0;i<r->scheduler.count;++i)
        if(r->scheduler.events[i].id==f->event_id) {
            event=&r->scheduler.events[i];break;
        }
    if(!entry || entry->state!=EXP_FIXTURE_CLAIMED ||
       !event || event->state!=EXP_EVENT_PENDING ||
       !ExpandedFixtureKey_Equal(proposal->played.key,f->key) ||
       proposal->played.state!=EXP_FIXTURE_PLAYED ||
       proposal->completed.id!=f->event_id ||
       proposal->completed.state!=EXP_EVENT_COMPLETE)
        return 0;
    saved=*entry;old_event=*event;
    /* Temporarily expose EXACT proposed result + event ACK to the one
     * atomic SaveJson transaction, including current OG/RNG/club state.
     * Then restore CLAIMED so the core can Finish/Complete exactly once. */
    *entry=proposal->played;
    *event=proposal->completed;
    /* A proposed snapshot must itself be structurally recoverable BEFORE
     * any disk write; a rejected proposal preserves the previous CAR. */
    ok=ExpandedUniversal_ValidateRestore((ExpandedUniversalRegistry *)r);
    validated_ms=Platform_NowMs();
    {
        /* FIFA ranking staged into the SAME atomic CAR; rolled back exactly
         * if the save is rejected (no point without its persisted result). */
        static ExpFifaUndo fifa_undo;
        const int fifa=ok?ExpandedUniversal_FifaRecord(f,&proposal->played.score,&fifa_undo):0;
        const int disc=ok?ExpandedUniversal_DisciplineRecord(f,&proposal->witness):0;
        const int pdisc=ok?ExpandedUniversal_PlayerDisciplineRecord(f,&proposal->witness):0;
        const int identity=ok?ExpandedUniversal_PlayerIdentityRecord(f,&proposal->witness):0;
        const int youth=ok?ExpCeDisc_RecordYouth(f->event_id,proposal->witness.youth_home,
                                                 proposal->witness.youth_away):0;
        if(ok)ok=Expanded_AutoCareer_SaveChecked("universal-fixture-complete");
        if(!ok && fifa==1)ExpFifa_Undo(&fifa_undo);
        if(!ok && (disc==1 || youth==1))ExpCeDisc_Undo(f->event_id);
        if(!ok && pdisc==1)ExpPd_UndoEvent(f->event_id);
        if(!ok && identity==1)ExpPid_UndoEvent(f->event_id);
    }
    saved_ms=Platform_NowMs();
    *entry=saved;*event=old_event;
    fprintf(stderr,"[universal-perf] CAR_COMPLETE_TIMING "
        "event=%llu precheck_ms=%llu full_save_ms=%llu status=%s\n",
        (unsigned long long)f->event_id,
        (unsigned long long)(validated_ms-started_ms),
        (unsigned long long)(saved_ms-validated_ms),
        ok?"SAVED":"REJECTED");
    if(ok)fprintf(stderr,"[universal-car] COMPLETED_PERSISTED "
        "event=%llu score=%u:%u state=COMPLETED "
        "one-atomic-CAR=1\n",
        (unsigned long long)f->event_id,
        (unsigned)proposal->played.score.home,
        (unsigned)proposal->played.score.away);
    return ok;
}
/* ---- v290 edition archive API ---- */
int ExpandedUniversal_ArchiveCloseEdition(ExpandedEditionKey edition,
    uint32_t champion,uint32_t runner_up,int32_t closed_day)
{
    ExpandedCarWorld *w;
    if(World_Current()>=WORLD_COUNT)return EXP_ARCHIVE_INVALID;
    w=&s_worlds[World_Current()];
    if(!w->active || edition.competition.world!=w->reg.world)
        return EXP_ARCHIVE_INVALID;
    return (int)ExpArchive_CloseFromRegistry(&w->archive,w->fixtures,w->ledger,
        w->reg.fixture_count,edition,champion,runner_up,closed_day);
}
uint32_t ExpandedUniversal_ArchiveCount(void)
{
    return World_Current()<WORLD_COUNT?s_worlds[World_Current()].archive.count:0u;
}
const ExpandedEditionSummary *ExpandedUniversal_ArchiveAt(uint32_t index)
{
    const ExpandedEditionArchive *a;
    if(World_Current()>=WORLD_COUNT)return NULL;
    a=&s_worlds[World_Current()].archive;
    return index<a->count?&a->items[index]:NULL;
}
int ExpandedUniversal_ArchiveContains(ExpandedEditionKey edition)
{
    return World_Current()<WORLD_COUNT &&
           ExpArchive_Find(&s_worlds[World_Current()].archive,edition)!=NULL;
}


/* ---- Fase 2: lifecycle text and registry mutations for the engine ---- */
char *ExpandedUniversal_CarTakeLifecycle(void)
{
    char *t;
    if(World_Current()>=WORLD_COUNT)return NULL;
    t=s_worlds[World_Current()].lifecycle;
    s_worlds[World_Current()].lifecycle=NULL;
    return t;
}
char *ExpandedUniversal_CarTakePlayerDiscipline(void)
{
    char *t;
    if(World_Current()>=WORLD_COUNT)return NULL;
    t=s_worlds[World_Current()].pdisc;
    s_worlds[World_Current()].pdisc=NULL;
    return t;
}
/* v00.13.360 shared identity: appearances/goals of the tracked persons of a
 * completed fixture (once per event; kind from the side's participant kind) */
int ExpandedUniversal_PlayerIdentityRecord(const ExpandedUniversalFixture *f,
                                           const ExpandedUniversalMatchWitness *w)
{
    uint8_t kind[EXP_WITNESS_MAX_PSTATS];
    uint32_t i;
    if(!f || !w || (!w->nps && !w->ps_complete) || w->nps>EXP_WITNESS_MAX_PSTATS)return 0;
    for(i=0;i<w->nps && i<EXP_WITNESS_MAX_PSTATS;++i)
        kind[i]=(uint8_t)((w->ps_side[i]?f->away.kind:f->home.kind)==EXP_PARTICIPANT_NATIONAL?
                          EXP_PID_KIND_NATIONAL:EXP_PID_KIND_CLUB);
    return ExpPid_RecordEditionWitness(f->event_id,f->key.edition,
                              w->nps,w->ps_pid,kind,w->ps_app,w->ps_goals,w->ps_complete);
}
/* v00.13.359: player discipline of a completed fixture (competition rules of
 * its phase): suspended players served this match, then the new cards count */
int ExpandedUniversal_PlayerDisciplineRecord(const ExpandedUniversalFixture *f,
                                             const ExpandedUniversalMatchWitness *w)
{
    ExpPdRules rules;
    ExpPdCard cards[EXP_WITNESS_MAX_PCARDS];
    const ExpandedEditionKey *k;
    uint32_t i,n=0;
    if(!f || !w)return 0;
    k=&f->key.edition;
    if(!ExpCe_PlayerDisciplineRules(k->competition.stable_competition,EXP_CE_STAGE_PHASE(f->key.stage),&rules))return 0;
    (void)ExpPd_ServePooled(k->competition.stable_competition,k->start_day,k->sequence,rules.pool,f->event_id,
                            f->home.stable_club);
    (void)ExpPd_ServePooled(k->competition.stable_competition,k->start_day,k->sequence,rules.pool,f->event_id,
                            f->away.stable_club);
    for(i=0;i<w->npcards && i<EXP_WITNESS_MAX_PCARDS;++i)
        cards[n++]=(ExpPdCard){w->pc_side[i],w->pc_player[i],w->pc_yellow[i],w->pc_red[i]};
    uint32_t cuts=0u;
    for(i=0;i<6u;++i)cuts|=rules.cut[i];
    if(cuts)rules.match=ExpPd_Tick(k->competition.stable_competition,k->start_day,k->sequence,f->event_id,
                                   f->home.stable_club);
    (void)ExpPd_RecordCards(k->competition.stable_competition,k->start_day,k->sequence,f->event_id,
                            f->home.stable_club,cards,n,0u,&rules);
    if(cuts)rules.match=ExpPd_Tick(k->competition.stable_competition,k->start_day,k->sequence,f->event_id,
                                   f->away.stable_club);
    (void)ExpPd_RecordCards(k->competition.stable_competition,k->start_day,k->sequence,f->event_id,
                            f->away.stable_club,cards,n,1u,&rules);
    return 1;
}
char *ExpandedUniversal_CarTakeDiscipline(void)
{
    char *t;
    if(World_Current()>=WORLD_COUNT)return NULL;
    t=s_worlds[World_Current()].disc;
    s_worlds[World_Current()].disc=NULL;
    return t;
}
/* v00.13.355: discipline of a completed fixture (real 50 Hz match only) */
int ExpandedUniversal_DisciplineRecord(const ExpandedUniversalFixture *f,
                                       const ExpandedUniversalMatchWitness *w)
{
    if(!f || !w || !w->disc_known)return 0;
    return ExpCeDisc_RecordCards(f->event_id,w->disc_home,w->disc_away,w->red_home,w->red_away);
}
char *ExpandedUniversal_CarTakeFifa(void)
{
    char *t;
    if(World_Current()>=WORLD_COUNT)return NULL;
    t=s_worlds[World_Current()].fifa;
    s_worlds[World_Current()].fifa=NULL;
    return t;
}
/* FIFA ranking update of one completed CE fixture, from the single CE
 * completion writer (durable save and CPU QUICK batch alike). 1 applied,
 * 0 not eligible / already counted, -1 refused (eligible but unknown
 * nation: logged, the fixture result itself is unaffected). */
int ExpandedUniversal_FifaRecord(const ExpandedUniversalFixture *f,
                                 const ExpandedFixtureScore *sc,struct ExpFifaUndo *undo)
{
    int importance=0,protect=0,r;
    if(undo)memset(undo,0,sizeof *undo);
    if(!f || !sc || !ExpFifa_Active() ||
       !ExpCe_FixtureFifa(f,&importance,&protect))return 0;
    if(sc->flags&EXP_CE_SCORE_HISTORICAL_PRE) {   /* v00.13.360 already in the FIFA seed */
        fprintf(stderr,"[fifa-ranking] SKIPPED_PRE_START event=%llu (included in the seed)\n",
                (unsigned long long)f->event_id);
        return 0;
    }
    r=ExpFifa_Apply(f->event_id,f->day_index,f->home.stable_club,f->away.stable_club,
                    importance,protect,
                    ExpFifa_ResultFromScore(sc->home,sc->away,
                        sc->penalties_home,sc->penalties_away),undo);
    fprintf(stderr,"[fifa-ranking] %s event=%llu home=%lu away=%lu score=%u:%u "
        "pen=%u:%u I=%d protect=%d\n",r==1?"APPLIED":r==0?"ALREADY":"REFUSED",
        (unsigned long long)f->event_id,(unsigned long)f->home.stable_club,
        (unsigned long)f->away.stable_club,(unsigned)sc->home,(unsigned)sc->away,
        (unsigned)sc->penalties_home,(unsigned)sc->penalties_away,importance,protect);
    return r;
}
static int exp_car_reserve(ExpandedCarWorld *w,uint32_t need)
{
    uint32_t cap=w->reg.fixture_capacity;
    ExpandedUniversalFixture *f;
    ExpandedFixtureLedgerEntry *l;
    ExpandedScheduledEvent *e;
    if(need<=cap)return 1;
    while(cap<need){if(cap>0x7fffffffu)return 0;cap=cap?cap*2u:64u;}
    f=(ExpandedUniversalFixture *)realloc(w->fixtures,(size_t)cap*sizeof *f);
    if(!f)return 0;
    /* Publish each successful relocation immediately. If the next allocation
     * fails, counts and logical capacities stay old but all aliases are valid. */
    w->fixtures=f;w->reg.fixtures=f;
    l=(ExpandedFixtureLedgerEntry *)realloc(w->ledger,(size_t)cap*sizeof *l);
    if(!l)return 0;
    w->ledger=l;w->reg.ledger.entries=l;
    e=(ExpandedScheduledEvent *)realloc(w->events,(size_t)cap*sizeof *e);
    if(!e)return 0;
    w->events=e;w->reg.scheduler.events=e;
    w->reg.fixtures=w->fixtures;w->reg.fixture_capacity=cap;
    w->reg.ledger.entries=w->ledger;w->reg.ledger.capacity=cap;
    w->reg.scheduler.events=w->events;w->reg.scheduler.capacity=cap;
    return 1;
}
typedef struct ExpCarPair {ExpandedUniversalFixture f;ExpandedFixtureLedgerEntry l;} ExpCarPair;
static int exp_car_pair_cmp(const void *aa,const void *bb)
{
    const ExpCarPair *a=(const ExpCarPair *)aa,*b=(const ExpCarPair *)bb;
    return a->f.event_id<b->f.event_id?-1:a->f.event_id>b->f.event_id?1:0;
}
/* Re-establish the registry layout: fixtures+ledger paired and sorted by
 * event id, events in chronological order, hints reset. */
static int exp_car_resort(ExpandedCarWorld *w)
{
    ExpandedUniversalRegistry *r=&w->reg;
    const uint32_t n=r->fixture_count;
    uint32_t i;
    if(!n)return 1;
    /* Prune keeps the original event-id order; reschedule changes dates only.
     * Prove sortedness instead of relying on a potentially stale flag.
     * If ordered already, avoid a full pair allocation/copy/sort/copy. */
    for(i=1u;i<n;++i)
        if(r->fixtures[i-1u].event_id>=r->fixtures[i].event_id)break;
    if(i<n) {
        ExpCarPair *p=(ExpCarPair *)malloc((size_t)n*sizeof *p);
        if(!p)return 0;
        for(i=0;i<n;++i){p[i].f=r->fixtures[i];p[i].l=r->ledger.entries[i];}
        qsort(p,(size_t)n,sizeof *p,exp_car_pair_cmp);
        for(i=0;i<n;++i){r->fixtures[i]=p[i].f;r->ledger.entries[i]=p[i].l;}
        free(p);
    }
    for(i=1u;i<r->scheduler.count;++i)
        if(exp_car_chrono_cmp(&r->scheduler.events[i-1u],
                              &r->scheduler.events[i])>0)break;
    if(i<r->scheduler.count)
        qsort(r->scheduler.events,(size_t)r->scheduler.count,
              sizeof *r->scheduler.events,exp_car_chrono_cmp);
    r->fixtures_sorted_by_event=1u;
    for(i=1u;i<n;++i)
        if(r->fixtures[i-1u].event_id>=r->fixtures[i].event_id)
            r->fixtures_sorted_by_event=0u;
    r->pending_hint=0u;r->scheduler.pending_hint=0u;
    return 1;
}
typedef struct ExpCarBackup {
    ExpandedUniversalFixture *f;ExpandedFixtureLedgerEntry *l;
    ExpandedScheduledEvent *e;uint32_t n;
} ExpCarBackup;
static int exp_car_backup(const ExpandedCarWorld *w,ExpCarBackup *b)
{
    const uint32_t n=w->reg.fixture_count;
    memset(b,0,sizeof *b);
    b->n=n;
    if(!n)return 1;
    b->f=(ExpandedUniversalFixture *)malloc((size_t)n*sizeof *b->f);
    b->l=(ExpandedFixtureLedgerEntry *)malloc((size_t)n*sizeof *b->l);
    b->e=(ExpandedScheduledEvent *)malloc((size_t)n*sizeof *b->e);
    if(!b->f || !b->l || !b->e){free(b->f);free(b->l);free(b->e);return 0;}
    memcpy(b->f,w->reg.fixtures,(size_t)n*sizeof *b->f);
    memcpy(b->l,w->reg.ledger.entries,(size_t)n*sizeof *b->l);
    memcpy(b->e,w->reg.scheduler.events,(size_t)n*sizeof *b->e);
    return 1;
}
static void exp_car_restore_backup(ExpandedCarWorld *w,ExpCarBackup *b)
{
    ExpandedUniversalRegistry *r=&w->reg;
    if(b->n) {
        memcpy(r->fixtures,b->f,(size_t)b->n*sizeof *b->f);
        memcpy(r->ledger.entries,b->l,(size_t)b->n*sizeof *b->l);
        memcpy(r->scheduler.events,b->e,(size_t)b->n*sizeof *b->e);
    }
    r->fixture_count=r->ledger.count=r->scheduler.count=b->n;
    (void)exp_car_resort(w);
}
static void exp_car_free_backup(ExpCarBackup *b)
{
    free(b->f);free(b->l);free(b->e);memset(b,0,sizeof *b);
}
/* The pre-insert backup already contains the old registry. Sort only
 * the appended batch and merge from the disjoint backup + batch buffers.
 * All failure paths before merging leave the original resort available.
 * Caller still performs the full canonical proof and rollback. */
static int exp_car_merge_insert(ExpandedCarWorld *w,const ExpCarBackup *b,
                               uint32_t added,int *merged)
{
    ExpandedUniversalRegistry *r=&w->reg;
    ExpCarPair *p;
    ExpandedScheduledEvent *events;
    uint32_t i,j,k;
    const uint32_t base=b->n;
    *merged=0;
    if(!base || !added || base>=r->fixture_count ||
       r->fixture_count-base!=added || r->scheduler.count!=r->fixture_count ||
       r->ledger.count!=r->fixture_count)return exp_car_resort(w);
    for(i=1u;i<base;++i)
        if(b->f[i-1u].event_id>=b->f[i].event_id ||
           exp_car_chrono_cmp(&b->e[i-1u],&b->e[i])>0)
            return exp_car_resort(w);
#if SIZE_MAX < UINT64_MAX
    if((size_t)added>SIZE_MAX/sizeof *p ||
       (size_t)added>SIZE_MAX/sizeof *events)return exp_car_resort(w);
#endif
    p=(ExpCarPair *)malloc((size_t)added*sizeof *p);
    events=(ExpandedScheduledEvent *)malloc((size_t)added*sizeof *events);
    if(!p || !events) {
        free(p);free(events);
        return exp_car_resort(w);
    }
    for(i=0u;i<added;++i) {
        p[i].f=r->fixtures[base+i];
        p[i].l=r->ledger.entries[base+i];
        events[i]=r->scheduler.events[base+i];
    }
    qsort(p,added,sizeof *p,exp_car_pair_cmp);
    qsort(events,added,sizeof *events,exp_car_chrono_cmp);
    i=j=0u;
    for(k=0u;k<r->fixture_count;++k) {
        if(i<base && (j==added || b->f[i].event_id<=p[j].f.event_id)) {
            r->fixtures[k]=b->f[i];r->ledger.entries[k]=b->l[i];++i;
        } else {
            r->fixtures[k]=p[j].f;r->ledger.entries[k]=p[j].l;++j;
        }
    }
    i=j=0u;
    for(k=0u;k<r->scheduler.count;++k) {
        if(i<base && (j==added || exp_car_chrono_cmp(&b->e[i],&events[j])<=0))
            r->scheduler.events[k]=b->e[i++];
        else r->scheduler.events[k]=events[j++];
    }
    free(p);free(events);
    r->fixtures_sorted_by_event=1u;
    for(i=1u;i<r->fixture_count;++i)
        if(r->fixtures[i-1u].event_id>=r->fixtures[i].event_id)
            r->fixtures_sorted_by_event=0u;
    r->pending_hint=0u;r->scheduler.pending_hint=0u;
    *merged=1;
    return 1;
}
/* ---- v00.13.376 incremental insertion proof (RG-CE-FORWARD-PERF) ----
 * Inserting n CE fixtures into a registry already proven valid needs the
 * full ValidateRestore (O(N log N) over the whole world, plus a full backup
 * copy) only when the new rows could collide with old ones. Derived sets of
 * fixture-key hashes and (day, world, kind, club) hashes, rebuilt from the
 * registry whenever it changed by another path, prove the new rows in
 * O(n log N): ids absent (indexed Find), keys and club-days absent, new rows
 * unique among themselves, event fields valid. Any hash hit (true duplicate
 * or a 64-bit collision) takes the original slow path with its complete
 * proof, so the accepted/rejected outcome is unchanged. */
/* 64-bit fingerprints: with 1.2 M rows a 32-bit set sends ~30% of the
 * inserts to the full proof (measured); 64-bit makes that negligible. The
 * club-day set holds only days >= the civil clock at build time (new rows
 * are never earlier; an earlier row takes the full proof). */
typedef struct ExpCarHashSet { uint64_t *v; uint32_t cap,n; } ExpCarHashSet;
static struct { ExpCarHashSet key,day; const ExpandedUniversalRegistry *reg;
                uint32_t count; uint64_t rev; int32_t day_from; int ok; } s_fast;
static void fast_invalidate(void){s_fast.ok=0;}
static uint64_t fast_fnv(const void *d,size_t n)
{
    const uint8_t *b=(const uint8_t *)d;
    uint64_t h=UINT64_C(14695981039346656037);
    size_t i;
    for(i=0;i<n;++i){h^=b[i];h*=UINT64_C(1099511628211);}
    return h|1u;
}
static uint64_t fast_key_h(const ExpandedFixtureKey *k)
{
    const uint32_t v[8]={k->edition.competition.world,k->edition.competition.stable_competition,
        (uint32_t)k->edition.start_day,k->edition.sequence,k->stage,k->tie,k->leg,k->replay};
    return fast_fnv(v,sizeof v);
}
static uint64_t fast_day_h(int32_t day,ExpandedClubKey c)
{
    const uint32_t v[4]={(uint32_t)day,c.world,c.kind,c.stable_club};   /* same fields as the full proof */
    return fast_fnv(v,sizeof v);
}
static int hs_has(const ExpCarHashSet *s,uint64_t x)
{
    uint32_t h;
    if(!s->cap)return 0;
    h=(uint32_t)(x^(x>>32))&(s->cap-1u);
    while(s->v[h]){if(s->v[h]==x)return 1;h=(h+1u)&(s->cap-1u);}
    return 0;
}
static int hs_add(ExpCarHashSet *s,uint64_t x)
{
    uint32_t h;
    if((s->n+1u)*2u>s->cap) {
        const uint32_t nc=s->cap?s->cap*2u:4096u;
        uint64_t *nv=(uint64_t *)calloc(nc,sizeof *nv);
        uint32_t i;
        if(!nv)return 0;
        for(i=0;i<s->cap;++i)if(s->v[i]) {
            uint32_t k=(uint32_t)(s->v[i]^(s->v[i]>>32))&(nc-1u);
            while(nv[k])k=(k+1u)&(nc-1u);
            nv[k]=s->v[i];
        }
        free(s->v);s->v=nv;s->cap=nc;
    }
    h=(uint32_t)(x^(x>>32))&(s->cap-1u);
    while(s->v[h]){if(s->v[h]==x)return 1;h=(h+1u)&(s->cap-1u);}
    s->v[h]=x;++s->n;
    return 1;
}
static void hs_free(ExpCarHashSet *s){free(s->v);memset(s,0,sizeof *s);}
static int fast_ready(const ExpandedUniversalRegistry *r)
{
    uint32_t i;
    if(s_fast.ok && s_fast.reg==r && s_fast.count==r->fixture_count && s_fast.rev==r->position_revision &&
       r->position_revision)return 1;
    hs_free(&s_fast.key);hs_free(&s_fast.day);s_fast.ok=0;
    if(!r->position_revision || !r->fixtures_sorted_by_event)return 0;
    s_fast.day_from=r->scheduler.clock.day_index;
    for(i=0;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        if(!hs_add(&s_fast.key,fast_key_h(&f->key)) ||
           (f->day_index>=s_fast.day_from && (!hs_add(&s_fast.day,fast_day_h(f->day_index,f->home)) ||
            !hs_add(&s_fast.day,fast_day_h(f->day_index,f->away))))){hs_free(&s_fast.key);hs_free(&s_fast.day);return 0;}
    }
    s_fast.reg=r;s_fast.count=r->fixture_count;s_fast.rev=r->position_revision;s_fast.ok=1;
    return 1;
}
static int u64_cmp(const void *a,const void *b)
{const uint64_t x=*(const uint64_t *)a,y=*(const uint64_t *)b;return x<y?-1:x>y?1:0;}
/* 1 inserted (proven), 0 not decidable here: caller takes the slow path */
static int fast_insert(ExpandedCarWorld *w,const ExpandedUniversalFixture *f,uint32_t n)
{
    ExpandedUniversalRegistry *r=&w->reg;
    ExpCarPair *p=NULL;
    ExpandedScheduledEvent *ev=NULL;
    uint64_t *tmp=NULL;
    uint32_t i,base=r->fixture_count;
    int ok=0;
    if(!n || n>65536u || !r->fixtures_sorted_by_event || !fast_ready(r))return 0;
    if(!(tmp=(uint64_t *)malloc((size_t)n*2u*sizeof *tmp)))return 0;
    for(i=0;i<n;++i) {           /* ids, keys: absent and unique */
        if(f[i].day_index<s_fast.day_from)goto out;   /* earlier than the club-day set */
        if(!f[i].event_id || ExpandedUniversal_Find(r,f[i].event_id) ||
           hs_has(&s_fast.key,fast_key_h(&f[i].key)))goto out;
        tmp[i]=f[i].event_id;tmp[n+i]=fast_key_h(&f[i].key);
    }
    qsort(tmp,n,sizeof *tmp,u64_cmp);qsort(tmp+n,n,sizeof *tmp,u64_cmp);
    for(i=1;i<n;++i)if(tmp[i]==tmp[i-1u] || tmp[n+i]==tmp[n+i-1u])goto out;
    free(tmp);
    if(!(tmp=(uint64_t *)malloc((size_t)n*2u*sizeof *tmp)))return 0;
    for(i=0;i<n;++i) {           /* club-days: absent and unique */
        tmp[2u*i]=fast_day_h(f[i].day_index,f[i].home);tmp[2u*i+1u]=fast_day_h(f[i].day_index,f[i].away);
        if(hs_has(&s_fast.day,tmp[2u*i]) || hs_has(&s_fast.day,tmp[2u*i+1u]))goto out;
    }
    qsort(tmp,2u*n,sizeof *tmp,u64_cmp);
    for(i=1;i<2u*n;++i)if(tmp[i]==tmp[i-1u])goto out;
    /* rows, sorted: pairs by id, events chronologically */
    p=(ExpCarPair *)malloc((size_t)n*sizeof *p);
    ev=(ExpandedScheduledEvent *)malloc((size_t)n*sizeof *ev);
    if(!p || !ev)goto out;
    for(i=0;i<n;++i) {
        ExpandedFixtureScore hs;
        const int past=f[i].day_index<r->scheduler.clock.day_index && ExpCe_HistoricalResult(&f[i],&hs);
        ExpandedWorldDate dt;
        if(!ExpandedWorld_IndexToDate(f[i].day_index,&dt))goto out;
        p[i].f=f[i];
        memset(&p[i].l,0,sizeof p[i].l);
        p[i].l.key=f[i].key;
        p[i].l.state=past?EXP_FIXTURE_PLAYED:EXP_FIXTURE_SCHEDULED;
        if(past)p[i].l.score=hs;
        ev[i]=(ExpandedScheduledEvent){f[i].event_id,0u,f[i].day_index,10u,EXP_EVENT_FIXTURE,
                                       past?EXP_EVENT_COMPLETE:EXP_EVENT_PENDING};
    }
    qsort(p,n,sizeof *p,exp_car_pair_cmp);
    qsort(ev,n,sizeof *ev,exp_car_chrono_cmp);
    exp_car_touch_positions(r);
    if(!exp_car_reserve(w,base+n))goto out;
    {   /* in-place backward merges: the old rows stay sorted, nothing is lost on any path */
        int64_t a=(int64_t)base-1,b2=(int64_t)n-1,k=(int64_t)(base+n)-1;
        while(b2>=0) {
            if(a>=0 && r->fixtures[a].event_id>p[b2].f.event_id) {
                r->fixtures[k]=r->fixtures[a];r->ledger.entries[k]=r->ledger.entries[a];--a;
            } else {r->fixtures[k]=p[b2].f;r->ledger.entries[k]=p[b2].l;--b2;}
            --k;
        }
        a=(int64_t)base-1;b2=(int64_t)n-1;k=(int64_t)(base+n)-1;
        while(b2>=0) {
            if(a>=0 && exp_car_chrono_cmp(&r->scheduler.events[a],&ev[b2])>0)r->scheduler.events[k--]=r->scheduler.events[a--];
            else r->scheduler.events[k--]=ev[b2--];
        }
    }
    r->fixture_count=r->ledger.count=r->scheduler.count=base+n;
    r->fixtures_sorted_by_event=1u;r->pending_hint=0u;r->scheduler.pending_hint=0u;
    for(i=0;i<n;++i) {
        if(!hs_add(&s_fast.key,fast_key_h(&f[i].key)) || !hs_add(&s_fast.day,fast_day_h(f[i].day_index,f[i].home)) ||
           !hs_add(&s_fast.day,fast_day_h(f[i].day_index,f[i].away))){s_fast.ok=0;break;}
    }
    if(s_fast.ok){s_fast.count=r->fixture_count;s_fast.rev=r->position_revision;}
    ok=1;
out:
    free(tmp);free(p);free(ev);
    return ok;
}
int ExpandedUniversal_CarInsertFixtures(const ExpandedUniversalFixture *f,
                                        uint32_t n)
{
    const WorldId world=World_Current();
    ExpandedCarWorld *w;
    ExpandedUniversalRegistry *r;
    ExpCarBackup b;
    uint32_t i,base;
    Uint64 started,prepared,sorted,validated;
    int merged=0,sort_ok,valid;
    if(world>=WORLD_COUNT || !s_worlds[world].active || !f || !n)return 0;
    w=&s_worlds[world];r=&w->reg;
    if(r->recovery_required || r->fixture_count>UINT32_MAX-n)return 0;
    for(i=0;i<n;++i) {
        ExpandedFixtureScore hs;
        if(!ExpandedUniversal_FixtureValid(&f[i]) ||
           f[i].key.edition.competition.world!=r->world)return 0;
        /* v00.13.360 a past date only for a verified result played before the
         * career START (approved historical edition): inserted as PLAYED */
        if(f[i].day_index<r->scheduler.clock.day_index &&
           !(ExpCe_HistoricalResult(&f[i],&hs) && (hs.flags&EXP_CE_SCORE_HISTORICAL_PRE)))return 0;
    }
    started=Platform_NowMs();
    if(!getenv("SWOS_CAR_FULL_INSERT_PROOF") && fast_insert(w,f,n)) {   /* v00.13.376 */
        validated=Platform_NowMs();
        if(validated-started>=100u || getenv("SWOS_DIAGNOSTIC_SESSION"))
            fprintf(stderr,"[universal-perf] INSERT_TIMING old=%lu added=%lu fast=1 total_ms=%llu\n",
                    (unsigned long)(r->fixture_count-n),(unsigned long)n,(unsigned long long)(validated-started));
        return 1;
    }
    fast_invalidate();
    /* Invalidate before reserve, merge or rollback, including failed attempts. */
    exp_car_touch_positions(r);
    if(!exp_car_reserve(w,r->fixture_count+n) || !exp_car_backup(w,&b))return 0;
    base=r->fixture_count;
    for(i=0;i<n;++i) {
        ExpandedFixtureScore hs;
        const int past=f[i].day_index<r->scheduler.clock.day_index && ExpCe_HistoricalResult(&f[i],&hs);
        r->fixtures[base+i]=f[i];
        memset(&r->ledger.entries[base+i],0,sizeof r->ledger.entries[0]);
        r->ledger.entries[base+i].key=f[i].key;
        r->ledger.entries[base+i].state=past?EXP_FIXTURE_PLAYED:EXP_FIXTURE_SCHEDULED;
        if(past)r->ledger.entries[base+i].score=hs;
        r->scheduler.events[base+i]=(ExpandedScheduledEvent){
            f[i].event_id,0u,f[i].day_index,10u,EXP_EVENT_FIXTURE,past?EXP_EVENT_COMPLETE:EXP_EVENT_PENDING};
    }
    r->fixture_count=r->ledger.count=r->scheduler.count=base+n;
    /* Full proof remains mandatory, including both merge and fallback. */
    prepared=Platform_NowMs();
    sort_ok=exp_car_merge_insert(w,&b,n,&merged);
    sorted=Platform_NowMs();
    valid=sort_ok && r->fixtures_sorted_by_event &&
          ExpandedUniversal_ValidateRestore(r);
    validated=Platform_NowMs();
    if(!valid) {
        exp_car_restore_backup(w,&b);exp_car_free_backup(&b);
        fprintf(stderr,"[universal-car] INSERT_REJECTED fixtures=%lu "
            "reason=collision-or-duplicate registry-unchanged=1\n",(unsigned long)n);
        return 0;
    }
    exp_car_free_backup(&b);
    if(validated-started>=100u || getenv("SWOS_DIAGNOSTIC_SESSION"))
        fprintf(stderr,"[universal-perf] INSERT_TIMING old=%lu added=%lu "
                "merge=%d prepare_ms=%llu sort_ms=%llu validate_ms=%llu\n",
                (unsigned long)base,(unsigned long)n,merged,
                (unsigned long long)(prepared-started),
                (unsigned long long)(sorted-prepared),
                (unsigned long long)(validated-sorted));
    return 1;
}
int ExpandedUniversal_CarPruneEdition(ExpandedEditionKey edition)
{
    const WorldId world=World_Current();
    ExpandedCarWorld *w;
    ExpandedUniversalRegistry *r;
    uint32_t i,k=0u,removed=0u;
    if(world>=WORLD_COUNT || !s_worlds[world].active)return 0;
    w=&s_worlds[world];r=&w->reg;
    for(i=0;i<r->fixture_count;++i)
        if(ExpandedEditionKey_Equal(r->fixtures[i].key.edition,edition) &&
           r->ledger.entries[i].state!=EXP_FIXTURE_PLAYED)return 0;
    exp_car_touch_positions(r);
    for(i=0;i<r->fixture_count;++i) {
        if(ExpandedEditionKey_Equal(r->fixtures[i].key.edition,edition)){++removed;continue;}
        r->fixtures[k]=r->fixtures[i];r->ledger.entries[k]=r->ledger.entries[i];++k;
    }
    r->fixture_count=r->ledger.count=r->fixture_count-removed;
    /* keep only the events whose fixture is kept (fixtures still sorted) */
    r->fixtures_sorted_by_event=1u;
    for(i=1u;i<r->fixture_count;++i)
        if(r->fixtures[i-1u].event_id>=r->fixtures[i].event_id)return 0;
    {
        ExpandedScheduledEvent *ev=r->scheduler.events;
        uint32_t m=0u;
        for(i=0;i<r->scheduler.count;++i) {
            const uint64_t id=ev[i].id;
            uint32_t lo=0u,hi=r->fixture_count;
            while(lo<hi){const uint32_t mid=lo+(hi-lo)/2u;
                if(r->fixtures[mid].event_id<id)lo=mid+1u;else hi=mid;}
            if(lo<r->fixture_count && r->fixtures[lo].event_id==id)ev[m++]=ev[i];
        }
        r->scheduler.count=m;
    }
    if(!exp_car_resort(w) || !ExpandedUniversal_ValidateRestore(r)) {
        r->recovery_required=1u;
        fprintf(stderr,"[universal-car] PRUNE_INVALID recovery=1\n");
        return 0;
    }
    ExpPid_PruneEdition(edition); /* detailed scorer aggregates follow the same archive boundary */
    fprintf(stderr,"[universal-car] EDITION_PRUNED competition=%lu removed=%lu "
        "kept=%lu archive-holds-summary=1\n",
        (unsigned long)edition.competition.stable_competition,
        (unsigned long)removed,(unsigned long)r->fixture_count);
    return 1;
}
int ExpandedUniversal_CarHoldEdition(ExpandedEditionKey edition,int hold)
{
    const WorldId world=World_Current();
    ExpandedUniversalRegistry *r;
    uint32_t i,n=0u;
    if(world>=WORLD_COUNT || !s_worlds[world].active)return 0;
    r=&s_worlds[world].reg;
    for(i=0;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        uint32_t j;
        if(!ExpandedEditionKey_Equal(f->key.edition,edition) ||
           r->ledger.entries[i].state!=EXP_FIXTURE_SCHEDULED)continue;
        for(j=0;j<r->scheduler.count;++j)
            if(r->scheduler.events[j].id==f->event_id) {
                ExpandedScheduledEvent *e=&r->scheduler.events[j];
                if(hold && e->state==EXP_EVENT_PENDING){e->state=EXP_EVENT_HELD;++n;}
                else if(!hold && e->state==EXP_EVENT_HELD) {
                    if(f->day_index<r->scheduler.clock.day_index)return 0;
                    e->state=EXP_EVENT_PENDING;++n;
                }
                break;
            }
    }
    r->pending_hint=0u;r->scheduler.pending_hint=0u;
    fprintf(stderr,"[universal-car] EDITION_%s competition=%lu events=%lu\n",
        hold?"HELD":"RELEASED",
        (unsigned long)edition.competition.stable_competition,(unsigned long)n);
    return 1;
}
int ExpandedUniversal_CarRescheduleEvent(uint64_t event_id,int32_t new_day)
{
    const WorldId world=World_Current();
    ExpandedCarWorld *w;
    ExpandedUniversalRegistry *r;
    ExpandedUniversalFixture *f;
    ExpCarBackup b;
    uint32_t j;
    if(world>=WORLD_COUNT || !s_worlds[world].active)return 0;
    w=&s_worlds[world];r=&w->reg;
    f=ExpandedUniversal_Find(r,event_id);
    fast_invalidate();   /* v00.13.376 club-day set changes */
    if(!f || new_day<r->scheduler.clock.day_index ||
       new_day<f->key.edition.start_day || !exp_car_backup(w,&b))return 0;
    if(ExpandedUniversal_EntryFor(r,f)->state!=EXP_FIXTURE_SCHEDULED) {
        exp_car_free_backup(&b);return 0;
    }
    exp_car_touch_positions(r); /* resort may move paired rows even at identical count */
    f->day_index=new_day;
    for(j=0;j<r->scheduler.count;++j)
        if(r->scheduler.events[j].id==event_id)r->scheduler.events[j].day_index=new_day;
    if(!exp_car_resort(w) || !ExpandedUniversal_ValidateRestore(r)) {
        exp_car_restore_backup(w,&b);exp_car_free_backup(&b);return 0;
    }
    exp_car_free_backup(&b);
    return 1;
}
#endif
