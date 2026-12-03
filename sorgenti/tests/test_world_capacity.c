/* Capacity plan phases 1-2 (world.c): extension region and segmented countries. Pure: no game data. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "world.h"
uint16_t _teamsCountryNumbers[256]={[255]=2313u};
void *_competitionsTable[256],*_countriesTable[256];
static uint8_t s_baked2[256];
uint8_t World_BakedSecondFile(uint8_t c){return s_baked2[c];}
uint8_t World_BakedFileCountry(uint8_t f){return f==197?20:f;}
const uint8_t *World_BakedContinentCountries(uint8_t r){static const uint8_t l[]={1,2,255};return r==84?l:0;}
int main(void)
{
    uint32_t i;
    uint8_t file;
    World_Set("2627");
    World_ExtReset();
    s_baked2[20]=197;
    /* bounds: country 255 has no successor entry */
    assert(World_CountryCount(255)==0 && World_NativeEnd()==2313);
    /* extension region starts after the legacy table and never moves anything below it */
    assert(World_GlobalEnd()==2629);
    assert(World_ExtRegister(99,40) && World_ExtBase(99)==2629 && World_GlobalBase(99)==2629);
    assert(World_ExtRegister(100,7) && World_ExtBase(100)==2669 && World_GlobalEnd()==2676);
    assert(World_ExtRegister(99,40));                       /* same size again: idempotent */
    assert(!World_ExtRegister(99,41));                      /* another size: refused, nothing moves */
    assert(World_ExtBase(99)==2629 && World_GlobalEnd()==2676);
    assert(!World_ExtRegister(101,0));
    assert(World_GlobalBase(20)==_teamsCountryNumbers[20]);  /* native countries untouched */
    assert(World_GlobalBase(197)==(uint16_t)(_teamsCountryNumbers[20]+256));   /* the baked second file */
    /* the int16 ceiling of TeamFile.globalTeamNumber: refused, not wrapped */
    assert(!World_ExtRegister(150,(uint16_t)(WORLD_GLOBAL_CEILING-World_GlobalEnd()+1u)));
    assert(World_ExtRegister(150,(uint16_t)(WORLD_GLOBAL_CEILING-World_GlobalEnd())) && World_GlobalEnd()==WORLD_GLOBAL_CEILING);
    assert(!World_ExtRegister(151,1));
    World_ExtReset();
    assert(World_GlobalEnd()==2629 && World_ExtBase(99)==0);
    /* segments: baked second = 1, registered ones follow, a country is ONE logical country */
    assert(World_Segments(20)==1 && World_SegFile(20,1)==197 && World_SecondFile(20)==197);
    assert(World_Slot(20,5)==5 && World_Slot(197,5)==261 && World_SlotTeam(20,261)==(uint16_t)(197u<<8|5));
    assert(World_ExtRegister(46,256));
    for(i=0,file=101;i<20;++i,++file) {                       /* 20 more segments: a 5,376-club country */
        assert(World_SegRegister(46,file,256));
        assert(World_FileCountry(file)==46);
        assert(World_Slot(file,9)==256u*(i+1u)+9u && World_SlotTeam(46,(uint16_t)(256u*(i+1u)+9u))==(uint16_t)((uint16_t)file<<8|9));
    }
    assert(World_Segments(46)==20 && World_SegFile(46,20)==120 && World_SegFile(46,21)==0);
    assert(!World_SegRegister(46,101,256) && !World_SegRegister(46,46,1));      /* taken / itself */
    assert(!World_SegRegister(46,197,1));                                          /* a baked segment of another country */
    assert(World_GlobalBase(101)==2629+256 && World_GlobalBase(102)==2629+512);   /* registration order, contiguous */
    /* no collision of raw ids / globals between segments */
    for(i=1;i<=20;++i)assert(World_GlobalBase((uint8_t)(100+i))==2629u+256u*i);
    assert(World_GlobalEnd()==2629u+256u*21u);
    World_ExtReset();
    assert(World_Segments(46)==0 && World_FileCountry(101)==101);
    /* the registry belongs to World 2026-27: 9697 sees none of it */
    World_Set("2627");World_ExtReset();
    assert(World_ExtRegister(99,40) && World_SegRegister(20,150,10));
    assert(World_GlobalBase(99)==2629 && World_FileCountry(150)==20);
    World_Set("9697");
    assert(World_GlobalBase(99)==_teamsCountryNumbers[99] && World_FileCountry(150)==150 && World_Segments(20)==1);
    World_Set("2627");
    assert(World_GlobalBase(99)==2629 && World_FileCountry(150)==20);
    /* a manifest country joins its continent's list; 9697 sees the baked list only */
    assert(World_RegionAdd(84,99) && World_RegionAdd(84,99) && !World_RegionAdd(79,99));
    for(int c=0;c<200;++c) assert(World_RegionAdd(81,(uint8_t)c));   /* no small cap on new countries */
    assert(World_ContinentCountries(84)[2]==99 && World_ContinentCountries(84)[3]==255);
    World_Set("9697");
    assert(World_ContinentCountries(84)[2]==255);
    World_Set("2627");World_ExtReset();
    assert(World_ContinentCountries(84)[2]==255);
    puts("WORLD_CAPACITY_EXT_AND_SEGMENTS=PASS");
    return 0;
}
