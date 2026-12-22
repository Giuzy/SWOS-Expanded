#include "expanded_ce_geo.h"
#include "mjson.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {uint32_t club;int32_t lat,lon;} GeoRow;
static GeoRow *s_rows;
static uint32_t s_n;

void ExpCeGeo_SnapshotWrite(ExpCeSnapBuf *b)
{
    uint32_t i;
    ExpCeSnap_PutU32(b,s_n);
    for(i=0u;i<s_n;++i){
        ExpCeSnap_PutU32(b,s_rows[i].club);
        ExpCeSnap_PutI32(b,s_rows[i].lat);
        ExpCeSnap_PutI32(b,s_rows[i].lon);
    }
}
int ExpCeGeo_SnapshotRead(ExpCeSnapRd *r)
{
    uint32_t n=0u,i;
    GeoRow *rows;
    if(!ExpCeSnap_GetU32(r,&n) || n>10000000u)return 0;
    rows=n?(GeoRow *)malloc((size_t)n*sizeof *rows):NULL;
    if(n && !rows)return 0;
    for(i=0u;i<n;++i){
        uint32_t club=0u;int32_t lat=0,lon=0;
        if(!ExpCeSnap_GetU32(r,&club) || !ExpCeSnap_GetI32(r,&lat) || !ExpCeSnap_GetI32(r,&lon)){
            free(rows);return 0;
        }
        rows[i].club=club;rows[i].lat=lat;rows[i].lon=lon;
    }
    ExpCeGeo_Clear();
    s_rows=rows;s_n=n;
    return 1;
}
static int row_cmp(const void *a,const void *b)
{
    const uint32_t x=((const GeoRow *)a)->club,y=((const GeoRow *)b)->club;
    return x<y?-1:x>y;
}
void ExpCeGeo_Clear(void){free(s_rows);s_rows=NULL;s_n=0u;}
int ExpCeGeo_Find(uint32_t club,int32_t *lat,int32_t *lon)
{
    GeoRow k;
    const GeoRow *r;
    k.club=club;k.lat=k.lon=0;
    r=s_n?(const GeoRow *)bsearch(&k,s_rows,s_n,sizeof *s_rows,row_cmp):NULL;
    if(!r)return 0;
    if(lat)*lat=r->lat;
    if(lon)*lon=r->lon;
    return 1;
}
int ExpCeGeo_LoadJson(const char *json,int len)
{
    const char *a=NULL;
    int al=0,off=0,ko,kl,vo,vl,vt;
    GeoRow *rows;
    uint32_t n=0u,cap=64u;
    if(!json || len<2 || mjson_find(json,len,"$.clubs",&a,&al)!=MJSON_TOK_ARRAY)return -1;
    rows=(GeoRow *)malloc(cap*sizeof *rows);
    if(!rows)return -1;
    while((off=mjson_next(a,al,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *o=a+vo;
        char st[8],ck[24];
        long lat=0,lon=0;
        unsigned c=0,s=0;
        if(vt!=MJSON_TOK_OBJECT)continue;
        if(mjson_get_string(o,vl,"$.state",st,(int)sizeof st)<=0 || strcmp(st,"V")!=0)continue;   /* only verified */
        if(mjson_get_string(o,vl,"$.club",ck,(int)sizeof ck)<=0 || sscanf(ck,"%u:%u",&c,&s)!=2 || c>255u || !s || s>65535u)continue;
        if(mjson_get_long(o,vl,"$.lat_e6",&lat)<=0 || mjson_get_long(o,vl,"$.lon_e6",&lon)<=0 ||
           lat<-90000000L || lat>90000000L || lon<-180000000L || lon>180000000L)continue;
        if(n==cap) {
            GeoRow *g;
            cap*=2u;
            g=(GeoRow *)realloc(rows,cap*sizeof *rows);
            if(!g){free(rows);return -1;}
            rows=g;
        }
        rows[n].club=((uint32_t)c<<16)|s;
        rows[n].lat=(int32_t)lat;
        rows[n].lon=(int32_t)lon;
        ++n;
    }
    ExpCeGeo_Clear();
    s_rows=rows;s_n=n;
    qsort(s_rows,s_n,sizeof *s_rows,row_cmp);
    return (int)n;
}

/* cos(lat) x 10000 per 5 degrees, integers only (platform independent) */
static const int32_t k_cos[19]={10000,9962,9848,9659,9397,9063,8660,8192,7660,7071,6428,5736,5000,4226,3420,2588,1736,872,0};
static int32_t cosq(int32_t lat_e6)
{
    const int32_t d=lat_e6<0?-lat_e6:lat_e6;
    const int32_t i=(d+2500000)/5000000;
    return k_cos[i>18?18:i];
}
typedef struct {int64_t x,y;uint32_t key;uint32_t idx;} Pt;
static void to_pts(const int32_t *lat,const int32_t *lon,const uint32_t *key,uint32_t n,Pt *p)
{
    uint32_t i;
    for(i=0;i<n;++i){p[i].y=lat[i];p[i].x=((int64_t)lon[i]*cosq(lat[i]))/10000;p[i].key=key[i];p[i].idx=i;}
}
static int cmp_x(const void *a,const void *b)
{
    const Pt *p=(const Pt *)a,*q=(const Pt *)b;
    if(p->x!=q->x)return p->x<q->x?-1:1;
    return p->key<q->key?-1:p->key>q->key;
}
static int cmp_y(const void *a,const void *b)
{
    const Pt *p=(const Pt *)a,*q=(const Pt *)b;
    if(p->y!=q->y)return p->y<q->y?-1:1;
    return p->key<q->key?-1:p->key>q->key;
}
static void bisect(Pt *p,uint32_t n,const uint32_t *sizes,uint32_t g,uint8_t base,uint8_t *out)
{
    uint32_t g1,i,n1=0u;
    int64_t minx,maxx,miny,maxy;
    if(g==1u){for(i=0;i<n;++i)out[p[i].idx]=base;return;}
    g1=g/2u;
    for(i=0;i<g1;++i)n1+=sizes[i];
    minx=maxx=p[0].x;miny=maxy=p[0].y;
    for(i=1;i<n;++i) {
        if(p[i].x<minx)minx=p[i].x;
        if(p[i].x>maxx)maxx=p[i].x;
        if(p[i].y<miny)miny=p[i].y;
        if(p[i].y>maxy)maxy=p[i].y;
    }
    qsort(p,n,sizeof *p,(maxx-minx)>=(maxy-miny)?cmp_x:cmp_y);
    bisect(p,n1,sizes,g1,base,out);
    bisect(p+n1,n-n1,sizes+g1,g-g1,(uint8_t)(base+g1),out);
}
int ExpCeGeo_Balance(const int32_t *lat,const int32_t *lon,const uint32_t *key,uint32_t n,
                     uint32_t groups,uint8_t *out)
{
    Pt *p;
    uint32_t sizes[16],s,r,i;
    if(!groups || groups>16u || (n&1u) || n<2u*groups)return 0;
    s=(n/groups)&~1u;
    r=n-s*groups;
    for(i=0;i<groups;++i)sizes[i]=s;
    for(i=0;r;i=(i+1u)%groups,r-=2u)sizes[i]+=2u;
    p=(Pt *)malloc((size_t)n*sizeof *p);
    if(!p)return 0;
    to_pts(lat,lon,key,n,p);
    bisect(p,n,sizes,groups,1u,out);
    free(p);
    return 1;
}
static int64_t dist2(int64_t x1,int64_t y1,int64_t x2,int64_t y2)
{
    const int64_t dx=(x1-x2)/16,dy=(y1-y2)/16;
    return dx*dx+dy*dy;
}
int ExpCeGeo_PlaceLate(const int32_t *lat,const int32_t *lon,const uint8_t *grp,uint32_t n,
                       uint32_t groups,const int32_t *llat,const int32_t *llon,uint32_t m,
                       uint8_t *out)
{
    int64_t cx[16],cy[16],cost[16][16];
    uint32_t cnt[16],i,j,k;
    if(!groups || groups>16u || !n || !m || m>16u)return 0;
    memset(cx,0,sizeof cx);
    memset(cy,0,sizeof cy);
    memset(cnt,0,sizeof cnt);
    for(i=0;i<n;++i) {
        const uint32_t g=grp[i];
        if(!g || g>groups)return 0;
        cx[g-1u]+=((int64_t)lon[i]*cosq(lat[i]))/10000;
        cy[g-1u]+=lat[i];
        ++cnt[g-1u];
    }
    for(k=0;k<groups;++k){if(!cnt[k])return 0;cx[k]/=cnt[k];cy[k]/=cnt[k];}
    for(j=0;j<m;++j)
        for(k=0;k<groups;++k)
            cost[j][k]=dist2(((int64_t)llon[j]*cosq(llat[j]))/10000,llat[j],cx[k],cy[k]);
    if(m==groups && m<=8u) {   /* exactly one per group: exhaustive, first minimum in lexicographic order */
        uint32_t perm[8],best[8];
        int64_t bestc=-1;
        for(k=0;k<m;++k)perm[k]=k;
        for(;;) {
            int64_t c=0;
            uint32_t a,b;
            for(j=0;j<m;++j)c+=cost[j][perm[j]];
            if(bestc<0 || c<bestc){bestc=c;memcpy(best,perm,sizeof perm);}
            for(a=m-1u;a>0u && perm[a-1u]>=perm[a];--a){}
            if(a==0u)break;
            for(b=m-1u;perm[b]<=perm[a-1u];--b){}
            {const uint32_t t=perm[a-1u];perm[a-1u]=perm[b];perm[b]=t;}
            for(b=a,k=m-1u;b<k;++b,--k){const uint32_t t=perm[b];perm[b]=perm[k];perm[k]=t;}
        }
        for(j=0;j<m;++j)out[j]=(uint8_t)(best[j]+1u);
        return 1;
    }
    for(j=0;j<m;++j) {   /* otherwise: the nearest group, the lowest number on a tie */
        uint32_t bk=0u;
        for(k=1;k<groups;++k)if(cost[j][k]<cost[j][bk])bk=k;
        out[j]=(uint8_t)(bk+1u);
    }
    return 1;
}
