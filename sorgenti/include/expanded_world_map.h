#ifndef EXPANDED_WORLD_MAP_H
#define EXPANDED_WORLD_MAP_H
#ifdef SWOS_SDL_BUILD
#include <stdint.h>
#include <SDL.h>
typedef struct ExpWorldMapCounts {
    int federations, official, clubs, nationals; /* -1 = unavailable */
    int clubs_total, nationals_total; /* distinct families in game catalogue */
} ExpWorldMapCounts;
/* Regional indices describe artwork, not a FIFA code. Full name only. */
/* Same upper bound as the existing native 64-country region selector. */
enum { EXP_REGION_MAP_MAX=64 };
typedef struct ExpRegionMapEntry {
    const char *name,*code,*alias;
    int16_t flag_x,flag_y,land_x,land_y;
    uint8_t leader_n;
    int16_t leader[4][2];
} ExpRegionMapEntry;
typedef struct ExpRegionMapArt {
    unsigned region,w,h,n,initial;
    const char *title,*base,*mask,*flags;
    const ExpRegionMapEntry *entries;
} ExpRegionMapArt;
const ExpRegionMapArt *Expanded_RegionMap_Art(unsigned region);
int Expanded_RegionMap_IsSelectable(unsigned region,unsigned id);
typedef struct ExpRegionMapInfo {
    const char *name,*confederation; /* optional already formatted IN ... */
    int leagues,cups,clubs;          /* -1 unavailable; read-only caller */
} ExpRegionMapInfo;
typedef void (*ExpWorldMapText)(SDL_Renderer *,const char *,float,float,
                                float,float,float,int);
int Expanded_ShinyFlag_Draw(SDL_Renderer *,const char *,float,float,float,float,int);
void Expanded_NewCareer_DrawNationalityFlags(SDL_Renderer *,float,float);
void Expanded_NationRanking_DrawShiny(SDL_Renderer *,float,float);
void Expanded_RegionMap_DrawNativeFlags(SDL_Renderer *,float,float);
int Expanded_WorldMap_Load(SDL_Renderer *);
void Expanded_WorldMap_Destroy(void);
unsigned Expanded_WorldMap_Move(unsigned region,unsigned direction);
int Expanded_WorldMap_Draw(SDL_Renderer *,float,float,unsigned,
                          const ExpWorldMapCounts *,ExpWorldMapText);
int Expanded_RegionMap_Draw(SDL_Renderer *,float,float,unsigned,unsigned,
                           const ExpRegionMapInfo *,const ExpWorldMapCounts *,ExpWorldMapText);
int Expanded_RegionMap_Begin(unsigned region,unsigned n,unsigned globals);
unsigned Expanded_RegionMap_TakeSelection(void);
const char *Expanded_RegionMap_Name(unsigned region,unsigned id);
uint8_t Expanded_RegionMap_Home(unsigned region,unsigned id);
uint16_t Expanded_RegionMap_NationalRaw(unsigned region,unsigned id);
void Expanded_WorldMap_SetScope(int enabled);
int Expanded_WorldMap_PickerScope(void);
int Expanded_WorldMap_RootActive(void);
int Expanded_WorldMap_BeginRoot(const uint8_t *ids,unsigned n,unsigned globals);
void Expanded_WorldMap_EndRoot(void);
int Expanded_WorldMap_DrawRoot(SDL_Renderer *,float,float);
int Expanded_WorldMap_Proc(void);
void Expanded_NewCareer_WorldMapText(SDL_Renderer *,const char *,float,float,float,float,float,int);
#endif
#endif
