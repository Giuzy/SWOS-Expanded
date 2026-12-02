#include <assert.h>
#include <stdio.h>
#include "expanded_team_mood.h"
int main(void) {
    assert(Expanded_FaceTier(0)==0 && Expanded_FaceTier(19)==0);
    assert(Expanded_FaceTier(20)==1 && Expanded_FaceTier(39)==1);
    assert(Expanded_FaceTier(40)==2 && Expanded_FaceTier(59)==2);
    assert(Expanded_FaceTier(60)==3 && Expanded_FaceTier(79)==3);
    assert(Expanded_FaceTier(80)==4 && Expanded_FaceTier(100)==4);
    assert(EXPANDED_TEAM_MOOD_NEUTRAL==65u);
    for(unsigned f=0;f<=255u;f++)
        for(unsigned m=0;m<=255u;m++)
            assert(Expanded_TeamPerformancePct(f,m)==100u);
    puts("PASS team form/morale frozen: 65536 input pairs neutral, 5 faces unchanged");
}
