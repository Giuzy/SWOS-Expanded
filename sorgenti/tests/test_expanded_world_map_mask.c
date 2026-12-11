/* Isolated pixel-mask geometry test. No CE, SDL or sporting data. */
#include <assert.h>
#include <stdio.h>
#include "../include/expanded_world_map_mask.h"
int main(void)
{
    const unsigned char opaque[]={64,192,0,255},clear[]={64,192,0,0};
    unsigned totals[6]={0};
    const unsigned expected[6]={51694u,52190u,35712u,72430u,122640u,33290u};
    assert(wm_mask_region(655,340,opaque)==80u);
    assert(wm_mask_region(640,550,opaque)==81u);
    assert(wm_mask_region(340,780,opaque)==82u);
    assert(wm_mask_region(170,290,opaque)==83u);
    assert(wm_mask_region(1150,210,opaque)==84u);
    assert(wm_mask_region(1370,760,opaque)==85u);
    assert(wm_mask_region(511,173,opaque)==83u);
    assert(wm_mask_region(772,132,opaque)==80u);
    /* Reported v413 geography regression: British Isles, Greek tip,
     * Iberian tip and isolated sea speck; opposite-region witnesses. */
    assert(wm_mask_region(575,254,opaque)==80u);
    assert(wm_mask_region(610,230,opaque)==80u);
    assert(wm_mask_region(622,268,opaque)==80u);
    assert(wm_mask_region(645,260,opaque)==80u);
    assert(wm_mask_region(749,425,opaque)==80u);
    assert(wm_mask_region(534,430,opaque)==80u);
    assert(wm_mask_region(956,356,opaque)==0u);
    assert(wm_mask_region(819,430,opaque)==84u);
    assert(wm_mask_region(883,720,opaque)==81u);
    assert(wm_mask_region(1430,806,opaque)==85u);
    assert(wm_mask_region(1383,374,opaque)==84u);
    assert(wm_mask_region(359,493,opaque)==83u);
    assert(wm_mask_region(20,20,opaque)==0u);
    assert(wm_mask_region(780,280,opaque)==0u);
    assert(wm_mask_region(770,600,opaque)==0u);
    assert(wm_mask_region(1280,790,opaque)==0u);
    assert(wm_mask_region(0,1023,opaque)==0u);
    assert(wm_mask_region(-1,0,opaque)==0u);
    assert(wm_mask_region(1536,0,opaque)==0u);
    assert(wm_mask_region(0,1024,opaque)==0u);
    assert(wm_mask_region(655,340,clear)==0);
    assert(wm_mask_region(655,340,NULL)==0);
    assert(!wm_mask_art_matches(NULL,1536,1024));
    assert(!wm_mask_art_matches(opaque,1,1));
    assert(wm_mask_rows[0]==0 && wm_mask_rows[WM_MASK_H]==WM_MASK_RUNS);
    for(int y=0;y<WM_MASK_H;++y){
        assert(wm_mask_rows[y]<=wm_mask_rows[y+1]);
        int previous=-1;
        for(unsigned k=wm_mask_rows[y];k<wm_mask_rows[y+1];++k){
            uint32_t r=wm_mask_runs[k];
            unsigned a=r&2047u,b=(r>>11)&2047u,c=r>>22;
            assert((int)a>previous && a<=b && b<WM_MASK_W && c>=1 && c<=6);
            previous=(int)b;
        }
        for(int x=0;x<WM_MASK_W;++x){
            unsigned r=wm_mask_region(x,y,opaque);
            if(r){assert(r>=80 && r<=85);++totals[r-80];}
        }
    }
    for(unsigned k=0;k<6;++k)assert(totals[k]==expected[k]);
    puts("WORLD pixel mask geometry OK");
    return 0;
}
