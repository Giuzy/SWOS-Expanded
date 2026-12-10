/* WORLD map: six disjoint selection layers from the approved pixel mask.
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

typedef struct {SDL_Texture *t;} WmLayer;
static SDL_Renderer *wm_owner;
static SDL_Texture *wm_base,*wm_legend;
static WmLayer wm_layer[WM_N];
/* Regional artwork identities are UI indices only, never sporting IDs.
 * North order is exactly the 35 confederationRegion 83 rows in
 * expanded_national_2627.h. Native pixel anchors refer to approved PNG;
 * flag and leader positions are common WORLD reference coordinates. */
static const ExpRegionMapEntry rm_south[]={
    {"COLOMBIA","COL",NULL,679,253,679,253,0,{{0,0}}},
    {"VENEZUELA","VEN",NULL,819,194,819,194,0,{{0,0}}},
    {"GUYANA","GUY",NULL,900,207,900,207,0,{{0,0}}},
    {"SURINAME","SUR","SURINAM",951,241,951,241,0,{{0,0}}},
    {"FRENCH GUIANA","GUF",NULL,1002,260,1002,260,0,{{0,0}}},
    {"ECUADOR","ECU",NULL,574,365,574,365,0,{{0,0}}},
    {"PERU","PER",NULL,662,447,662,447,0,{{0,0}}},
    {"BRAZIL","BRA",NULL,916,402,916,402,0,{{0,0}}},
    {"BOLIVIA","BOL",NULL,755,531,755,531,0,{{0,0}}},
    {"PARAGUAY","PAR",NULL,829,575,829,575,0,{{0,0}}},
    {"CHILE","CHI",NULL,665,663,665,663,0,{{0,0}}},
    {"ARGENTINA","ARG",NULL,743,652,743,652,0,{{0,0}}},
    {"URUGUAY","URU",NULL,833,646,833,646,0,{{0,0}}},
};
static const ExpRegionMapEntry rm_north[]={
    {"BERMUDA","BER",NULL,1451,574,1480,565,2,{{1494,570},{1475,572}}},
    {"CANADA","CAN",NULL,880,341,872,338,0,{{0,0}}},
    {"COSTA RICA","CRC",NULL,782,897,840,860,2,{{848,867},{806,886}}},
    {"EL SALVADOR","SLV",NULL,729,897,797,827,2,{{805,834},{750,880}}},
    {"GUATEMALA","GUA",NULL,729,858,775,807,2,{{783,814},{750,841}}},
    {"GUYANA","GUY",NULL,90,686,-1,-1,0,{{0,0}}},
    {"HONDURAS","HON",NULL,941,819,828,812,2,{{836,819},{917,819}}},
    {"JAMAICA","JAM",NULL,1292,808,1308,774,2,{{1321,781},{1310,791}}},
    {"MEXICO","MEX",NULL,670,720,664,714,0,{{0,0}}},
    {"NICARAGUA","NCA",NULL,941,858,843,838,2,{{851,845},{917,855}}},
    {"PANAMA","PAN",NULL,941,897,870,865,2,{{878,872},{917,887}}},
    {"ST VINCENT AND THE GRENADINES","VIN",NULL,1504,730,1529,845,2,{{1544,852},{1510,747}}},
    {"SURINAME","SUR","SURINAM",155,686,-1,-1,0,{{0,0}}},
    {"UNITED STATES","USA","USA",850,579,842,574,0,{{0,0}}},
    {"ANGUILLA","AIA","ANGUILLA",1557,652,1504,772,3,{{1519,779},{1530,749},{1552,669}}},
    {"ARUBA","ARU","ARUBA",1345,847,1409,856,2,{{1423,863},{1369,852}}},
    {"ANTIGUA AND BARBUDA","ATG","ANTIGUA & BARB.",1610,613,1521,789,3,{{1536,796},{1584,672},{1603,630}}},
    {"BAHAMAS","BAH","BAHAMAS",1345,613,1306,672,2,{{1319,678},{1338,630}}},
    {"BELIZE","BLZ","BELIZE",676,858,804,788,3,{{812,795},{703,839},{700,847}}},
    {"BARBADOS","BRB","BARBADOS",1610,847,1552,846,2,{{1567,853},{1586,850}}},
    {"CAYMAN ISLANDS","CAY","CAYMAN ISLANDS",1186,769,1254,756,2,{{1266,763},{1210,767}}},
    {"CUBA","CUB","CUBA",1186,730,1278,720,2,{{1290,726},{1210,729}}},
    {"CURACAO","CUW","CURACAO",1398,886,1422,861,2,{{1436,868},{1422,875}}},
    {"DOMINICA","DMA","DOMINICA",1610,769,1527,813,2,{{1542,820},{1587,786}}},
    {"DOMINICAN REPUBLIC","DOM","DOMINICAN REP.",1345,808,1401,761,2,{{1415,768},{1369,794}}},
    {"GRENADA","GRN","GRENADA",1504,847,1522,862,2,{{1537,869},{1528,863}}},
    {"HAITI","HAI","HAITI",1398,652,1377,761,2,{{1390,768},{1397,669}}},
    {"ST LUCIA","LCA","ST LUCIA",1610,808,1532,836,2,{{1547,843},{1586,821}}},
    {"MONTSERRAT","MSR","MONTSERRAT",1610,730,1515,793,3,{{1530,800},{1584,750},{1591,747}}},
    {"PUERTO RICO","PUR","PUERTO RICO",1451,730,1457,772,2,{{1471,779},{1458,747}}},
    {"ST KITTS AND NEVIS","SKN","ST KITTS & NEVIS",1451,808,1508,786,2,{{1523,793},{1475,803}}},
    {"TURKS AND CAICOS ISLANDS","TCA","TURKS & CAICOS",1451,691,1384,720,2,{{1397,726},{1427,707}}},
    {"TRINIDAD AND TOBAGO","TRI","TRINIDAD & TOB.",1610,886,1528,886,2,{{1543,894},{1586,889}}},
    {"BRITISH VIRGIN ISLANDS","VGB","BRITISH VIRGIN",1610,691,1482,769,2,{{1496,776},{1587,708}}},
    {"US VIRGIN ISLANDS","VIR","US VIRGIN IS.",1504,691,1478,771,4,{{1492,778},{1478,749},{1478,711},{1502,708}}},
};
static const ExpRegionMapArt rm_arts[]={
    {82u,1664u,936u,13u,8u,"SOUTH AMERICA",
     "assets/ui/world/south_america.png","assets/ui/world/south_america_mask.png",
     "assets/ui/world/south_america_flags.png",rm_south},
    {83u,1648u,928u,35u,14u,"NORTH AMERICA",
     "assets/ui/world/north_america.png","assets/ui/world/north_america_mask.png",
     "assets/ui/world/north_america_flags.png",rm_north}
};
const ExpRegionMapArt *Expanded_RegionMap_Art(unsigned region)
{
    if(region<82u||region>83u)return NULL;
    return &rm_arts[region-82u];
}
enum { RM_FW=48,RM_FH=34 };
static SDL_Texture *rm_base,*rm_flags,*rm_flags_dim,*rm_highlight;
static unsigned char *rm_rgba,*rm_mask,*rm_pixels;
static unsigned rm_loaded_region,rm_highlight_id;
static void rm_destroy(void)
{
    if(rm_base)SDL_DestroyTexture(rm_base);
    if(rm_flags)SDL_DestroyTexture(rm_flags);
    if(rm_flags_dim)SDL_DestroyTexture(rm_flags_dim);
    if(rm_highlight)SDL_DestroyTexture(rm_highlight);
    rm_base=rm_flags=rm_flags_dim=rm_highlight=NULL;
    free(rm_rgba);free(rm_mask);free(rm_pixels);
    rm_rgba=rm_mask=rm_pixels=NULL;
    rm_loaded_region=rm_highlight_id=0u;
}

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
    rm_destroy();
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
    unsigned region_pixels[WM_N]={0};
    if(!r)return 0;
    if(wm_owner==r && wm_base && wm_legend)return 1;
    Expanded_WorldMap_Destroy();
    base=Expanded_PNG_LoadRGBA("assets/Pixel-Art World Football Map.png",&w,&h);
    if(wm_mask_art_matches(base,w,h)){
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
    for(int y=0;y<WM_H;++y)for(int x=0;x<WM_W;++x){
        size_t p=((size_t)y*WM_W+(unsigned)x)*4u;
        unsigned v=mask[p];
        if(mask[p+1]!=v||mask[p+2]!=v||mask[p+3]!=255u)goto fail;
        if(!v)continue;
        if(v<WM_FIRST||v>=WM_FIRST+WM_N)goto fail;
        ++region_pixels[v-WM_FIRST];
    }
    wm_base=wm_tex(r,base,WM_W,WM_H);
    wm_legend=wm_tex(r,legend,(int)lw,(int)lh);
    if(!wm_base||!wm_legend)goto fail;
    /* All layers have the identical canvas and sampling rectangle as the
     * background. Cropped textures can round differently at fractional scale. */
    for(k=0;k<WM_N;++k){
        WmLayer *a=&wm_layer[k];
        if(!region_pixels[k])goto fail;
        pixels=(unsigned char*)calloc((size_t)WM_W*WM_H,4u);
        if(!pixels)goto fail;
        for(int y=0;y<WM_H;++y)for(int x=0;x<WM_W;++x){
            size_t p=((size_t)y*WM_W+(unsigned)x)*4u;
            unsigned g=base[p+1];
            if(mask[p]!=(unsigned)(WM_FIRST+k))continue;
            pixels[p]=wm_clamp(g*123u/100u+12u);
            pixels[p+1]=wm_clamp(g*108u/100u+5u);
            pixels[p+2]=base[p+2]/4u;
            pixels[p+3]=255u;
        }
        a->t=wm_tex(r,pixels,WM_W,WM_H);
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
    SDL_FRect legend={1476.f*sx,755.f*sy,176.f*sx,96.f*sy};
    if(SDL_RenderCopyF(r,wm_base,&ocean,&full)<0||
       SDL_RenderCopyF(r,wm_base,NULL,&map)<0||
       (region && SDL_RenderCopyF(r,a->t,NULL,&map)<0))return 0;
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

/* Regional assets use one common full-canvas highlight texture. Identical
 * destination rectangle/nearest sampling avoids fractional crop seams.
 * Load immutable PNGs once per region; refresh the overlay only on focus. */
static int rm_load(SDL_Renderer *r,const ExpRegionMapArt *art)
{
    unsigned w=0,h=0,mw=0,mh=0,fw=0,fh=0;
    unsigned char *flags=NULL;
    unsigned pixels[EXP_REGION_MAP_MAX]={0};
    if(!art||!Expanded_WorldMap_Load(r))return 0;
    if(rm_loaded_region==art->region&&rm_base&&rm_flags&&rm_flags_dim&&rm_highlight)
        return 1;
    rm_destroy();
    rm_rgba=Expanded_PNG_LoadRGBA(art->base,&w,&h);
    rm_mask=Expanded_PNG_LoadRGBA(art->mask,&mw,&mh);
    flags=Expanded_PNG_LoadRGBA(art->flags,&fw,&fh);
    if(!rm_rgba||!rm_mask||!flags||w!=art->w||h!=art->h||
       mw!=w||mh!=h||art->n>EXP_REGION_MAP_MAX||fw!=art->n*RM_FW||fh!=RM_FH)
        goto fail;
    const size_t bytes=(size_t)w*h*4u;
    for(size_t p=0;p<bytes;p+=4u){
        unsigned id=rm_mask[p];
        if(id>art->n||rm_mask[p+1]!=id||rm_mask[p+2]!=id||rm_mask[p+3]!=255u)
            goto fail;
        if(!id)continue;
        if(rm_rgba[p+1]<=rm_rgba[p]||rm_rgba[p+1]<=rm_rgba[p+2])goto fail;
        ++pixels[id-1u];
    }
    for(unsigned i=0;i<art->n;++i){
        const ExpRegionMapEntry *e=&art->entries[i];
        if(e->flag_x<RM_FW/2||e->flag_x>1664-RM_FW/2||
           e->flag_y<RM_FH/2||e->flag_y>936-RM_FH/2||e->leader_n>4u)goto fail;
        if(e->land_x<0||e->land_y<0){
            /* Only genuine geographical external references have no local
             * land mask; never manufacture a rectangle of selectable sea. */
            if(pixels[i]||e->land_x!=-1||e->land_y!=-1||
               art->region!=83u||(strcmp(e->code,"GUY")&&strcmp(e->code,"SUR")))goto fail;
        }else if(!pixels[i]||(unsigned)e->land_x>=w||(unsigned)e->land_y>=h||
                 rm_mask[((size_t)e->land_y*w+(unsigned)e->land_x)*4u]!=i+1u)
            goto fail;
        for(unsigned j=0;j<i;++j){
            const ExpRegionMapEntry *a=&art->entries[j];
            if(abs(e->flag_x-a->flag_x)<RM_FW&&abs(e->flag_y-a->flag_y)<RM_FH)
                goto fail;
        }
    }
    rm_base=wm_tex(r,rm_rgba,(int)w,(int)h);
    rm_flags=wm_tex(r,flags,(int)fw,(int)fh);
    if(!rm_base||!rm_flags)goto fail;
    for(size_t z=0;z<(size_t)fw*fh*4u;z+=4u){
        unsigned grey=(77u*flags[z]+150u*flags[z+1]+29u*flags[z+2])/256u;
        for(unsigned j=0;j<3u;++j)flags[z+j]=(unsigned char)((82u*flags[z+j]+18u*grey)/100u);
    }
    rm_flags_dim=wm_tex(r,flags,(int)fw,(int)fh);
    rm_highlight=SDL_CreateTexture(r,SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STREAMING,
                                    (int)w,(int)h);
    rm_pixels=(unsigned char*)malloc(bytes);
    if(!rm_flags_dim||!rm_highlight||!rm_pixels)goto fail;
    SDL_SetTextureBlendMode(rm_highlight,SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(rm_highlight,SDL_ScaleModeNearest);
    free(flags);rm_loaded_region=art->region;return 1;
fail:
    free(flags);rm_destroy();
    fprintf(stderr,"[region-map] region %u asset/mask/flags invalid\n",art->region);
    return 0;
}
static int rm_focus_texture(const ExpRegionMapArt *art,unsigned focus)
{
    if(rm_highlight_id==focus)return 1;
    const size_t bytes=(size_t)art->w*art->h*4u;
    memset(rm_pixels,0,bytes);
    for(size_t p=0;p<bytes;p+=4u){
        unsigned g=rm_rgba[p+1];
        if(rm_mask[p]!=focus)continue;
        rm_pixels[p]=wm_clamp(g*123u/100u+12u);
        rm_pixels[p+1]=wm_clamp(g*108u/100u+5u);
        rm_pixels[p+2]=rm_rgba[p+2]/4u;rm_pixels[p+3]=255u;
    }
    if(SDL_UpdateTexture(rm_highlight,NULL,rm_pixels,(int)art->w*4)<0)return 0;
    rm_highlight_id=focus;return 1;
}
static int rm_flag(SDL_Renderer *r,unsigned i,int focused,float x,float y,float sx,float sy)
{
    SDL_Rect src={(int)i*RM_FW,0,RM_FW,RM_FH};
    SDL_FRect dst={x*sx,y*sy,RM_FW*sx,RM_FH*sy};
    return SDL_RenderCopyF(r,focused?rm_flags:rm_flags_dim,&src,&dst)==0;
}
static void rm_leaders(SDL_Renderer *r,const ExpRegionMapArt *art,unsigned focus,float sx,float sy)
{
    Uint8 rr,gg,bb,aa;SDL_GetRenderDrawColor(r,&rr,&gg,&bb,&aa);
    /* Selected leader last and yellow, other links subtle. Coordinates
     * derived from real island anchors, not a second selection hitbox. */
    for(unsigned pass=0;pass<2u;++pass)for(unsigned i=0;i<art->n;++i){
        const ExpRegionMapEntry *e=&art->entries[i];
        int selected=focus==i+1u;
        if(selected!=(int)pass||e->leader_n<2u)continue;
        SDL_FPoint line[4];
        for(unsigned j=0;j<e->leader_n;++j){
            line[j].x=e->leader[j][0]*sx;line[j].y=e->leader[j][1]*sy;
        }
        SDL_SetRenderDrawColor(r,selected?255:105,selected?228:151,selected?32:208,255);
        SDL_RenderDrawLinesF(r,line,e->leader_n);
    }
    SDL_SetRenderDrawColor(r,rr,gg,bb,aa);
}
static void rm_nameplate(SDL_Renderer *r,int x,int y,float sx,float sy)
{
    const int w=352,h=80,cut=18;
    Uint8 rr,gg,bb,aa;SDL_GetRenderDrawColor(r,&rr,&gg,&bb,&aa);
    for(int j=0;j<h;++j){
        int inset=j<cut?cut-j:j>=h-cut?j-(h-cut-1):0;
        SDL_FRect row={(x+inset)*sx,(y+j)*sy,(w-2*inset)*sx,sy};
        SDL_SetRenderDrawColor(r,255,219,43,255);SDL_RenderFillRectF(r,&row);
        if(j>=4&&j<h-4){
            row.x+=4*sx;row.w-=8*sx;
            SDL_SetRenderDrawColor(r,7,30,121,255);SDL_RenderFillRectF(r,&row);
        }
    }
    SDL_SetRenderDrawColor(r,rr,gg,bb,aa);
}
static void rm_stat(SDL_Renderer *r,ExpWorldMapText text,const char *label,int count,
                    float x,float y,float sx,float sy)
{
    char n[24],line[64];wm_number(n,sizeof n,count);
    snprintf(line,sizeof line,"%s: %s",label,n);
    text(r,line,x,y,340.f,sx,sy,7);
}
int Expanded_RegionMap_Draw(SDL_Renderer *r,float w,float h,unsigned region,
                            unsigned focus,const ExpRegionMapInfo *info,
                            ExpWorldMapText text)
{
    const ExpRegionMapArt *art=Expanded_RegionMap_Art(region);
    if(!r||!text||!art||focus>art->n||w<=0.f||h<=0.f||!rm_load(r,art))return 0;
    const float sx=w/1664.f,sy=h/936.f;
    const int north=region==83u;
    SDL_FRect full={0,0,w,h},legend={(north?12.f:1476.f)*sx,755.f*sy,176.f*sx,96.f*sy};
    if(SDL_RenderCopyF(r,rm_base,NULL,&full)<0)return 0;
    if(focus&&art->entries[focus-1u].land_x>=0){
        if(!rm_focus_texture(art,focus)||SDL_RenderCopyF(r,rm_highlight,NULL,&full)<0)return 0;
    }
    rm_leaders(r,art,focus,sx,sy);
    for(unsigned i=0;i<art->n;++i){
        const ExpRegionMapEntry *e=&art->entries[i];
        if(!rm_flag(r,i,focus==i+1u,e->flag_x-RM_FW*.5f,e->flag_y-RM_FH*.5f,sx,sy))return 0;
    }
    /* Exact same WORLD font, title baseline, sprite size and statistics
     * in both regional screens; the background contains no baked UI. */
    text(r,art->title,832.f,24.f,430.f,sx,sy,2);
    if(north)text(r,"SOUTH AMERICA",122.5f,640.f,224.f,sx,sy,0);
    if(focus&&info&&info->name){
        const int px=north?12:1214,py=north?398:348;
        const float tx=(float)px+176.f;
        rm_nameplate(r,px,py,sx,sy);
        if(!rm_flag(r,focus-1u,1,px+18.f,py+23.f,sx,sy))return 0;
        text(r,info->name,px+206.f,py+23.f,276.f,sx,sy,6);
        rm_stat(r,text,"LEAGUES",info->leagues,tx,py+92.f,sx,sy);
        rm_stat(r,text,"CUPS",info->cups,tx,py+128.f,sx,sy);
        rm_stat(r,text,"CLUBS",info->clubs,tx,py+164.f,sx,sy);
        if(info->confederation)text(r,info->confederation,tx,py+206.f,340.f,sx,sy,7);
    }
    return SDL_RenderCopyF(r,wm_legend,NULL,&legend)==0;
}
#endif
