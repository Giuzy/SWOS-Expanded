/* Pure inset regression: no SDL/gameplay dependencies. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "expanded_world_map_north_inset.h"
static size_t pos(int x,int y){return ((size_t)y*RM_NA_W+(unsigned)x)*4u;}
static void marker(uint8_t *b,uint8_t *m,int x,int y,uint8_t id)
{
    const size_t p=pos(x,y);
    b[p]=20;b[p+1]=170;b[p+2]=12;b[p+3]=255;
    m[p]=m[p+1]=m[p+2]=id;m[p+3]=255;
}
int main(void)
{
    const size_t bytes=(size_t)RM_NA_W*RM_NA_H*4u;
    uint8_t *b=malloc(bytes),*m=malloc(bytes),*before=malloc(bytes),*prior=malloc(bytes);
    assert(b&&m&&before&&prior);
    for(size_t p=0;p<bytes;p+=4u){b[p]=0;b[p+1]=8;b[p+2]=155;b[p+3]=255;m[p]=m[p+1]=m[p+2]=0;m[p+3]=255;}
    marker(b,m,842,574,14); /* outside: USA remains exactly here */
    marker(b,m,1172,553,22); /* near the left/top of the detail */
    marker(b,m,1554,909,24); /* near the right/bottom of the detail */
    marker(b,m,1300,700,7);
    memcpy(before,b,bytes);memcpy(prior,m,bytes);
    assert(!rm_north_reframe(b,m,RM_NA_W-1,RM_NA_H));
    assert(!memcmp(before,b,bytes)&&!memcmp(prior,m,bytes));
    assert(rm_north_reframe(b,m,RM_NA_W,RM_NA_H));
    unsigned n[36]={0},old[36]={0};
    for(int y=0;y<RM_NA_H;++y)for(int x=0;x<RM_NA_W;++x){
        size_t p=pos(x,y);assert(m[p]<=35);n[m[p]]++;old[prior[p]]++;
        if(x<RM_NA_OLD_L||x>RM_NA_R||y<RM_NA_T||y>RM_NA_B){
            assert(!memcmp(b+p,before+p,4));assert(!memcmp(m+p,prior+p,4));
        }
        if(prior[p]&&rm_na_old_inset(x,y)){
            assert(!memcmp(b+pos(x+RM_NA_DX,y),before+p,4));
            assert(!memcmp(m+pos(x+RM_NA_DX,y),prior+p,4));
        }
        if(m[p])assert(rm_na_green(b+p));
    }
    assert(!memcmp(n,old,sizeof n));
    /* Negative: crop, ocean source, and newly occupied strip must reject
     * without mutating either array. */
    const int bad[][2]={{1150,600},{1581,700},{1635,700},{1200,545}};
    for(unsigned i=0;i<sizeof bad/sizeof bad[0];++i){
        memcpy(b,before,bytes);memcpy(m,prior,bytes);
        marker(b,m,bad[i][0],bad[i][1],5);
        uint8_t *bb=malloc(bytes),*mm=malloc(bytes);assert(bb&&mm);
        memcpy(bb,b,bytes);memcpy(mm,m,bytes);
        assert(!rm_north_reframe(b,m,RM_NA_W,RM_NA_H));
        assert(!memcmp(bb,b,bytes)&&!memcmp(mm,m,bytes));
        free(bb);free(mm);
    }
    free(b);free(m);free(before);free(prior);
    puts("NA inset: PASS (lossless translation, outside unchanged, 4 atomic rejections, wrong dimensions)");
    return 0;
}
