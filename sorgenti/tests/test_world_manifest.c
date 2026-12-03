/* Capacity plan phases 2-3: the team-file manifest (countries, segments, aliases). Pure. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "world.h"
#include "world_manifest.h"
uint16_t _teamsCountryNumbers[256]={[255]=2313u};
void *_competitionsTable[256],*_countriesTable[256];
uint8_t World_BakedSecondFile(uint8_t c){(void)c;return 0;}
uint8_t World_BakedFileCountry(uint8_t f){return f;}
const uint8_t *World_BakedContinentCountries(uint8_t r){(void)r;return 0;}
int main(void)
{
    WorldManifestReport r;
    static const char good[]="{\"files\":["
        "{\"number\":99,\"name\":\"CAMBODIA\",\"file\":\"teams/CAMBODIA.json\",\"teams\":8},"
        "{\"number\":100,\"name\":\"ENGLAND_2\",\"file\":\"teams/ENGLAND_2.json\",\"teams\":256,\"country\":99},"
        "{\"number\":101,\"name\":\"X\",\"file\":\"teams/X_2.json\",\"teams\":40,\"country\":99}],"
        "\"aliases\":[{\"from\":\"187:3\",\"to\":\"99:1\"},{\"from\":\"187:4\",\"to\":\"99:2\"}]}";
    World_Set("2627");
    World_ExtReset();WorldManifest_Reset();
    assert(WorldManifest_Apply(good,(int)strlen(good),&r) && r.files==1 && r.segments==2 && r.refused==0 && r.aliases==2);
    assert(World_ExtBase(99)==2629 && World_ExtBase(100)==2637 && World_ExtBase(101)==2637+256);
    assert(World_FileCountry(100)==99 && World_Segments(99)==2 && World_Slot(101,3)==256*2+3);
    assert(!strcmp(WorldManifest_TeamFile(99),"teams/CAMBODIA.json") && !strcmp(WorldManifest_TeamFile(101),"teams/X_2.json"));
    assert(WorldManifest_TeamFile(98)==NULL);
    assert(WorldManifest_AliasOf((187u<<16)|3u)==((99u<<16)|1u) && WorldManifest_AliasOf((187u<<16)|4u)==((99u<<16)|2u));
    assert(WorldManifest_AliasOf((187u<<16)|5u)==0u && WorldManifest_AliasCount()==2u);
    /* bad input: nothing moves, nothing half-registered */
    {   static const char bad[]="{\"files\":["
            "{\"number\":99,\"file\":\"teams/AGAIN.json\",\"teams\":3},"                   /* number taken */
            "{\"number\":120,\"file\":\"../evil.json\",\"teams\":3},"                        /* path escape */
            "{\"number\":121,\"file\":\"teams/Z.json\",\"teams\":0},"                        /* no clubs */
            "{\"number\":122,\"file\":\"teams/Z.json\",\"teams\":999}],"                     /* over one file */
            "\"aliases\":[{\"from\":\"5:5\",\"to\":\"5:5\"},{\"from\":\"x\",\"to\":\"1:1\"}]}";
        uint32_t end=World_GlobalEnd();
        assert(!WorldManifest_Apply(bad,(int)strlen(bad),&r) && r.refused==4 && r.alias_refused==2);
        assert(World_GlobalEnd()==end && WorldManifest_TeamFile(120)==NULL && WorldManifest_TeamFile(122)==NULL);
    }
    /* identity rules: duplicate source, chain and loop are refused; a clean alias beside them still applies */
    {   static const char ids[]="{\"aliases\":["
            "{\"from\":\"10:1\",\"to\":\"20:1\"},{\"from\":\"10:1\",\"to\":\"20:2\"},"   /* second source = refused */
            "{\"from\":\"20:1\",\"to\":\"30:1\"},"                                         /* 10:1->20:1 is now a chain */
            "{\"from\":\"40:1\",\"to\":\"41:1\"},{\"from\":\"41:1\",\"to\":\"40:1\"},"     /* loop */
            "{\"from\":\"50:1\",\"to\":\"51:1\"}]}";
        World_ExtReset();WorldManifest_Reset();
        assert(!WorldManifest_Apply(ids,(int)strlen(ids),&r));
        assert(WorldManifest_AliasOf((50u<<16)|1u)==((51u<<16)|1u));
        assert(WorldManifest_AliasOf((40u<<16)|1u)==0u && WorldManifest_AliasOf((41u<<16)|1u)==0u);   /* loop dropped */
        assert(r.alias_refused>=4);
    }
    /* scale: 20,000 aliases are sorted once and answered by binary search */
    {   static char big[20000*40+64];
        int n=0;uint32_t i;
        n+=sprintf(big+n,"{\"aliases\":[");
        for(i=0;i<20000;++i)n+=sprintf(big+n,"%s{\"from\":\"%u:%u\",\"to\":\"%u:%u\"}",i?",":"",100+i/250,1+i%250,200u,1+i);
        n+=sprintf(big+n,"]}");
        World_ExtReset();WorldManifest_Reset();
        assert(WorldManifest_Apply(big,n,&r) && r.aliases==20000u);
        assert(WorldManifest_AliasOf((100u<<16)|1u)==((200u<<16)|1u) && WorldManifest_AliasOf((179u<<16)|250u)==((200u<<16)|20000u));
    }
    World_ExtReset();WorldManifest_Reset();
    assert(WorldManifest_AliasCount()==0u && !WorldManifest_Apply("",0,&r));
    puts("WORLD_MANIFEST_COUNTRIES_SEGMENTS_ALIASES=PASS");
    return 0;
}
#include <stdlib.h>
void *swos_io_realloc(void *p,uint32_t n){return realloc(p,n);}
void *swos_io_alloc(uint32_t n){return malloc(n);}
void swos_io_free(void *p){free(p);}
