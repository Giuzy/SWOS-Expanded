/* Isolated mask geometry test. No CE, no SDL and no sporting data. */
#include <assert.h>
#include <stdio.h>
#include "../include/expanded_world_map_mask.h"
int main(void){
    const unsigned char green[]={64,192,0,255}, blue[]={0,10,180,255};
    const unsigned char transparent[]={64,192,0,0};
    assert(wm_mask_region(600,350,green)==80);
    assert(wm_mask_region(650,510,green)==81);
    assert(wm_mask_region(350,810,green)==82);
    assert(wm_mask_region(120,230,green)==83);
    assert(wm_mask_region(1200,200,green)==84);
    assert(wm_mask_region(1400,700,green)==85);
    assert(wm_mask_region(780,280,green)==0);
    assert(wm_mask_region(770,600,green)==0);
    assert(wm_mask_region(1280,790,green)==0);
    assert(wm_mask_region(120,230,blue)==0);
    assert(wm_mask_region(120,230,transparent)==0);
    puts("WORLD mask geometry OK");
    return 0;
}
