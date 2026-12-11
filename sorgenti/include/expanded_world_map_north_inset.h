/* Pure presentation transform of the exact approved North America PNG/mask.
 * The old inset is translated, NOT scaled: every green and selected pixel
 * survives. Called once at regional asset load, after original validation. */
#ifndef EXPANDED_WORLD_MAP_NORTH_INSET_H
#define EXPANDED_WORLD_MAP_NORTH_INSET_H
#include <stdint.h>
#include <string.h>
enum { RM_NA_W=1648, RM_NA_H=928, RM_NA_OLD_L=1148,
       RM_NA_OLD_R=1632, RM_NA_T=545, RM_NA_B=917,
       RM_NA_L=1188, RM_NA_R=1637, RM_NA_DX=30, RM_NA_RIM=6,
       RM_NA_SEA=1580, RM_NA_GAP=RM_NA_L-RM_NA_OLD_L };
static inline int rm_na_green(const uint8_t *p)
{ return p[1]>p[0] && p[1]>p[2]; }
static inline int rm_na_old_inset(int x,int y)
{
    return x>=RM_NA_OLD_L&&x<=RM_NA_OLD_R&&y>=RM_NA_T&&y<=RM_NA_B;
}
static inline int rm_na_new_interior(int x,int y)
{
    return x>=RM_NA_L+RM_NA_RIM&&x<=RM_NA_R-RM_NA_RIM&&
           y>=RM_NA_T+RM_NA_RIM&&y<=RM_NA_B-RM_NA_RIM;
}
static inline int rm_north_reframe(uint8_t *base,uint8_t *mask,unsigned w,unsigned h)
{
    if(!base||!mask||w!=RM_NA_W||h!=RM_NA_H)return 0;
    /* Preflight: never erase a mainland/territory pixel or crop an island.
     * Also ensure the source ocean used to fill the vacated strip is clean.
     * All failures occur before writing either array. */
    for(int y=RM_NA_T;y<=RM_NA_B;++y)
        for(int x=RM_NA_OLD_L;x<=RM_NA_R;++x){
            size_t p=((size_t)y*w+(unsigned)x)*4u;
            if(!mask[p]&&!rm_na_green(base+p))continue;
            if(x>RM_NA_OLD_R||!rm_na_new_interior(x+RM_NA_DX,y))return 0;
            if(x>=RM_NA_SEA&&x<RM_NA_SEA+RM_NA_GAP)return 0;
        }
    uint8_t row[RM_NA_W*4],mrow[RM_NA_W*4];
    uint8_t sea_top[RM_NA_GAP*4],sea_bottom[RM_NA_GAP*4];
    memcpy(sea_top,base+((size_t)549*w+RM_NA_SEA)*4u,sizeof sea_top);
    memcpy(sea_bottom,base+((size_t)913*w+RM_NA_SEA)*4u,sizeof sea_bottom);
    static const uint8_t rim[RM_NA_RIM][4]={
        {5,12,43,255},{5,12,43,255},{22,105,182,255},
        {77,214,255,255},{16,73,157,255},{4,13,64,255}};
    static const uint8_t empty[4]={0,0,0,255};
    for(int y=RM_NA_T;y<=RM_NA_B;++y){
        uint8_t *b=base+(size_t)y*w*4u,*m=mask+(size_t)y*w*4u;
        memcpy(row,b,sizeof row);memcpy(mrow,m,sizeof mrow);
        const uint8_t *sea=y<549?sea_top:y>913?sea_bottom:row+RM_NA_SEA*4;
        for(int x=RM_NA_OLD_L;x<RM_NA_L;++x){
            memcpy(b+x*4,sea+(x-RM_NA_OLD_L)*4,4);
            memcpy(m+x*4,empty,4);
        }
        for(int x=RM_NA_L;x<=RM_NA_R;++x){
            int d=x-RM_NA_L;
            if(RM_NA_R-x<d)d=RM_NA_R-x;
            if(y-RM_NA_T<d)d=y-RM_NA_T;
            if(RM_NA_B-y<d)d=RM_NA_B-y;
            if(d<RM_NA_RIM){
                memcpy(b+x*4,rim[d],4);memcpy(m+x*4,empty,4);
            }else{
                memcpy(b+x*4,row+(x-RM_NA_DX)*4,4);
                memcpy(m+x*4,mrow+(x-RM_NA_DX)*4,4);
            }
        }
    }
    return 1;
}
#endif
