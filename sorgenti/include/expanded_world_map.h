#ifndef EXPANDED_WORLD_MAP_H
#define EXPANDED_WORLD_MAP_H
#ifdef SWOS_SDL_BUILD
#include <stdint.h>
#include <SDL.h>
typedef struct ExpWorldMapCounts {
    int federations, official, clubs, nationals; /* -1 = unavailable */
    int clubs_total, nationals_total; /* distinct families in game catalogue */
} ExpWorldMapCounts;
typedef void (*ExpWorldMapText)(SDL_Renderer *,const char *,float,float,
                                float,float,float,int);
int Expanded_WorldMap_Load(SDL_Renderer *);
void Expanded_WorldMap_Destroy(void);
unsigned Expanded_WorldMap_Move(unsigned region,unsigned direction);
int Expanded_WorldMap_Draw(SDL_Renderer *,float,float,unsigned,
                          const ExpWorldMapCounts *,ExpWorldMapText);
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
