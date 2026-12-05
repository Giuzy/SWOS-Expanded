#include <assert.h>
#include <stdio.h>
#include "team_source.h"
int main(void)
{
    const char *segment="teams/ITALY_2.json";
    unsigned w,g,m,f;
    for(w=0;w<WORLD_COUNT;++w)
        for(g=0;g<8u;++g)
            for(m=0;m<3u;++m) {
                const char *path=m==0?NULL:m==1?"":segment;
                const int modern=TeamSource_ManifestCareer((WorldId)w,(uint16_t)g,path);
                assert(modern==(w==WORLD_2627 && g==4u && m==2u));
                for(f=0;f<256u;++f)
                    assert(TeamSource_EditedCustom((uint8_t)f,modern)==(f==100u && !modern));
            }
    puts("TEAM_SOURCE_MANIFEST_CUSTOM_ROUTE=PASS");
    return 0;
}
