/* WORLD map v361: derive six disjoint selection layers from approved PNG.
 * No sporting writer or static mockup numbers. */
#ifdef SWOS_SDL_BUILD
#include <SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "expanded_png.h"
#include "expanded_world_map_mask.h"

enum { WM_W=1536, WM_H=1024, WM_FIRST=80, WM_N=6 };
#include "expanded_world_map.h"
/* Shared existing bitmap-font renderer adapter: x is centred; y is top;
 * max_width and x/y are 1664x936 reference units, sx/sy are output scales.
 * kind: 0 info, 1 small yellow focus name, 2 small white WORLD title.
 * 4/5: white label, green/red ratio after | (a space, not a glyph).
 * Adapter must measure/fit glyphs, outline for contrast, and never wrap. */

typedef struct {SDL_Texture *t; int x,y,w,h;} WmLayer;
static SDL_Renderer *wm_owner;
static SDL_Texture *wm_base,*wm_legend;
static WmLayer wm_layer[WM_N];
static const char *const wm_names[WM_N]={
    "EUROPE","AFRICA","SOUTH AMERICA","NORTH & CENTRAL AMERICA","ASIA","OCEANIA"};
/* Artwork positions, NOT country/confederation membership. Native region
 * IDs: Europe80, Africa81, South America82, North America83, Asia84, Oceania85. */
static const float wm_anchor[WM_N][2]={
    {786,413},{770,718},{374,744},{276,410},{1182,431},{1282,828}};
static const float wm_max_width[WM_N]={260,248,270,330,260,224};

void Expanded_WorldMap_Destroy(void)
{
    unsigned k;
    if(wm_base)SDL_DestroyTexture(wm_base);
    if(wm_legend)SDL_DestroyTexture(wm_legend);
    for(k=0;k<WM_N;++k)if(wm_layer[k].t)SDL_DestroyTexture(wm_layer[k].t);
    wm_base=wm_legend=NULL;
    memset(wm_layer,0,sizeof wm_layer);
    wm_owner=NULL;
}
static SDL_Texture *wm_tex(SDL_Renderer *r,unsigned char *p,int w,int h)
{
    SDL_Surface *s=SDL_CreateRGBSurfaceWithFormatFrom(p,w,h,32,w*4,
                                                       SDL_PIXELFORMAT_ABGR8888);
    SDL_Texture *t=s?SDL_CreateTextureFromSurface(r,s):NULL;
    if(s)SDL_FreeSurface(s);
    if(t){SDL_SetTextureBlendMode(t,SDL_BLENDMODE_BLEND);
          SDL_SetTextureScaleMode(t,SDL_ScaleModeNearest);}
    return t;
}
static unsigned char wm_clamp(unsigned v){return (unsigned char)(v>255u?255u:v);}
int Expanded_WorldMap_Load(SDL_Renderer *r)
{
    unsigned w=0,h=0,mw=0,mh=0,lw=0,lh=0,k;
    unsigned char *base=NULL,*mask=NULL,*legend=NULL,*pixels=NULL;
    int xmin[WM_N],ymin[WM_N],xmax[WM_N],ymax[WM_N];
    if(!r)return 0;
    if(wm_owner==r && wm_base && wm_legend)return 1;
    Expanded_WorldMap_Destroy();
    base=Expanded_PNG_LoadRGBA("assets/Pixel-Art World Football Map.png",&w,&h);
    if(base && w==WM_W && h==WM_H){
        mask=(unsigned char*)malloc((size_t)w*h*4u);
        if(mask){
            mw=w;mh=h;
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
                size_t p=((size_t)y*w+x)*4u;
                unsigned char v=(unsigned char)wm_mask_region((int)x,(int)y,base+p);
                mask[p]=mask[p+1]=mask[p+2]=v;mask[p+3]=255u;
            }
        }
    }
    legend=Expanded_PNG_LoadRGBA("assets/ui/legends/a_select_b_back.png",&lw,&lh);
    if(!base||!mask||!legend||w!=WM_W||h!=WM_H||mw!=w||mh!=h||
       !lw||!lh||lw>2048u||lh>2048u)goto fail;
    for(k=0;k<WM_N;++k){xmin[k]=WM_W;ymin[k]=WM_H;xmax[k]=ymax[k]=-1;}
    for(int y=0;y<WM_H;++y)for(int x=0;x<WM_W;++x){
        size_t p=((size_t)y*WM_W+(unsigned)x)*4u;
        unsigned v=mask[p];
        if(mask[p+1]!=v||mask[p+2]!=v||mask[p+3]!=255u)goto fail;
        if(!v)continue;
        if(v<WM_FIRST||v>=WM_FIRST+WM_N)goto fail;
        k=v-WM_FIRST;
        if(x<xmin[k])xmin[k]=x;
        if(x>xmax[k])xmax[k]=x;
        if(y<ymin[k])ymin[k]=y;
        if(y>ymax[k])ymax[k]=y;
    }
    wm_base=wm_tex(r,base,WM_W,WM_H);
    wm_legend=wm_tex(r,legend,(int)lw,(int)lh);
    if(!wm_base||!wm_legend)goto fail;
    for(k=0;k<WM_N;++k){
        WmLayer *a=&wm_layer[k];
        if(xmax[k]<xmin[k]||ymax[k]<ymin[k])goto fail;
        a->x=xmin[k];a->y=ymin[k];a->w=xmax[k]-xmin[k]+1;a->h=ymax[k]-ymin[k]+1;
        pixels=(unsigned char*)calloc((size_t)a->w*(size_t)a->h,4u);
        if(!pixels)goto fail;
        for(int y=0;y<a->h;++y)for(int x=0;x<a->w;++x){
            size_t p=((size_t)(a->y+y)*WM_W+(unsigned)(a->x+x))*4u;
            size_t q=((size_t)y*(unsigned)a->w+(unsigned)x)*4u;
            unsigned g=base[p+1];
            if(mask[p]!=(unsigned)(WM_FIRST+k))continue;
            pixels[q]=wm_clamp(g*123u/100u+12u);
            pixels[q+1]=wm_clamp(g*108u/100u+5u);
            pixels[q+2]=base[p+2]/4u;
            pixels[q+3]=255u;
        }
        a->t=wm_tex(r,pixels,a->w,a->h);
        free(pixels);pixels=NULL;
        if(!a->t)goto fail;
    }
    free(base);free(mask);free(legend);wm_owner=r;return 1;
fail:
    free(base);free(mask);free(legend);free(pixels);
    Expanded_WorldMap_Destroy();
    fprintf(stderr,"[world-map] asset/region mask validation failed; map NOT READY\n");
    return 0;
}
/* Candidate directional graph (L,R,U,D); integrate with the ONE native
 * picker focus and edge handling, never with a second input/event loop. */
unsigned Expanded_WorldMap_Move(unsigned region,unsigned direction)
{
    static const uint8_t graph[WM_N][4]={
        {83,84,80,81},{82,84,80,81},{85,81,83,82},
        {84,80,83,82},{80,83,84,85},{81,82,84,85}};
    if(region<WM_FIRST||region>=WM_FIRST+WM_N||direction>=4u)return region;
    return graph[region-WM_FIRST][direction];
}
static void wm_number(char *dst,size_t n,int v)
{
    if(v<0)snprintf(dst,n,"N/A");
    else snprintf(dst,n,"%d",v);
}
static void wm_ratio(SDL_Renderer *r,ExpWorldMapText text,const char *label,
    int active,int total,float x,float y,float maxw,float sx,float sy)
{
    char a[24],b[24],line[96];
    /* Never turn an inconsistency into a green result or silently clamp it. */
    const int known=active>=0 && total>=0 && active<=total;
    wm_number(a,sizeof a,active);
    wm_number(b,sizeof b,active>total && total>=0?-1:total);
    snprintf(line,sizeof line,"%s%s%s/%s",label,known?"|":" ",a,b);
    text(r,line,x,y,maxw,sx,sy,known?(active==total?4:5):0);
}
/* Present only. Caller supplies active-world counts derived from current
 * catalog and CE/OG read-only adapters, and the existing font adapter.
 * No hardcoded membership, totals, competition IDs or persisted UI state. */
int Expanded_WorldMap_Draw(SDL_Renderer *r,float w,float h,unsigned region,
                          const ExpWorldMapCounts *c,ExpWorldMapText text)
{
    unsigned k;
    if(!r||r!=wm_owner||!wm_base||!wm_legend||!text||
       w<=0.f||h<=0.f||(region!=0u&&(region<WM_FIRST||region>=WM_FIRST+WM_N)))return 0;
    k=region?region-WM_FIRST:0u;
    const float sx=w/1664.f,sy=h/936.f;
    /* preserve 3:2 artwork on the 1664x936 reference canvas. */
    const float ax=130.f,ay=0.f,sc=936.f/1024.f;
    SDL_Rect ocean={0,0,120,96};
    SDL_FRect full={0,0,w,h};
    SDL_FRect map={ax*sx,ay*sy,WM_W*sc*sx,WM_H*sc*sy};
    WmLayer *a=&wm_layer[k];
    SDL_FRect hi={(ax+a->x*sc)*sx,(ay+a->y*sc)*sy,a->w*sc*sx,a->h*sc*sy};
    SDL_FRect legend={1476.f*sx,755.f*sy,176.f*sx,96.f*sy};
    if(SDL_RenderCopyF(r,wm_base,&ocean,&full)<0||
       SDL_RenderCopyF(r,wm_base,NULL,&map)<0||
       (region && SDL_RenderCopyF(r,a->t,NULL,&hi)<0))return 0;
    text(r,"WORLD",832.f,24.f,220.f,sx,sy,2);
    if(!region)return SDL_RenderCopyF(r,wm_legend,NULL,&legend)==0;
    const float tx=ax+wm_anchor[k][0]*sc,ty=ay+wm_anchor[k][1]*sc;
    const float maxw=wm_max_width[k]*sc;
    text(r,wm_names[k],tx,ty,maxw,sx,sy,3);
    wm_ratio(r,text,"FEDERATIONS:",c?c->federations:-1,c?c->official:-1,tx,ty+19.f,maxw,sx,sy);
    wm_ratio(r,text,"COMPETITIONS CLUB:",c?c->clubs:-1,c?c->clubs_total:-1,tx,ty+38.f,maxw,sx,sy);
    wm_ratio(r,text,"COMPETITIONS NATIONALS:",c?c->nationals:-1,c?c->nationals_total:-1,tx,ty+57.f,maxw,sx,sy);
    return SDL_RenderCopyF(r,wm_legend,NULL,&legend)==0;
}
#endif
