/* WORLD map: six disjoint selection layers from the approved pixel mask.
 * No sporting writer or static mockup numbers. */
#ifdef SWOS_SDL_BUILD
#include <SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "expanded_png.h"
#include "world.h"
#include "expanded_world_map_mask.h"

enum { WM_W=1536, WM_H=1024, WM_FIRST=80, WM_N=6 };
#include "expanded_world_map.h"
#include "expanded_world_flag_atlas.h"
#include "expanded_world_map_europe.h"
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
    {"GUYANA","GUY",NULL,924,207,924,229,0,{{0,0}}},
    {"SURINAME","SUR","SURINAM",974,253,974,253,0,{{0,0}}},
    {"FRENCH GUIANA","GUF",NULL,1032,269,1032,269,0,{{0,0}}},
    {"ECUADOR","ECU",NULL,573,283,580,280,0,{{0,0}}},
    {"PERU","PER",NULL,662,447,662,447,0,{{0,0}}},
    {"BRAZIL","BRA",NULL,916,402,916,402,0,{{0,0}}},
    {"BOLIVIA","BOL",NULL,747,446,747,446,0,{{0,0}}},
    {"PARAGUAY","PAR",NULL,829,575,829,575,0,{{0,0}}},
    {"CHILE","CHI",NULL,665,663,665,663,0,{{0,0}}},
    {"ARGENTINA","ARG",NULL,743,652,743,652,0,{{0,0}}},
    {"URUGUAY","URU",NULL,833,646,833,646,0,{{0,0}}},
};
static const ExpRegionMapEntry rm_north[]={
    {"BERMUDA","BER",NULL,1481,582,1510,565,2,{{1494,570},{1475,572}}},
    {"CANADA","CAN",NULL,880,341,872,338,0,{{0,0}}},
    {"COSTA RICA","CRC",NULL,782,897,840,860,2,{{848,867},{806,886}}},
    {"EL SALVADOR","SLV",NULL,729,897,797,827,2,{{805,834},{750,880}}},
    {"GUATEMALA","GUA",NULL,729,858,775,807,2,{{783,814},{750,841}}},
    {"GUYANA","GUY",NULL,155,374,-1,-1,0,{{0,0}}},
    {"HONDURAS","HON",NULL,941,819,828,812,2,{{836,819},{917,819}}},
    {"JAMAICA","JAM",NULL,1322,808,1338,774,2,{{1321,781},{1310,791}}},
    {"MEXICO","MEX",NULL,670,720,664,714,0,{{0,0}}},
    {"NICARAGUA","NCA",NULL,941,858,843,838,2,{{851,845},{917,855}}},
    {"PANAMA","PAN",NULL,941,897,870,865,2,{{878,872},{917,887}}},
    {"ST VINCENT AND THE GRENADINES","VIN",NULL,1534,730,1559,845,2,{{1544,852},{1510,747}}},
    {"SURINAME","SUR","SURINAM",221,374,-1,-1,0,{{0,0}}},
    {"UNITED STATES","USA","USA",850,579,842,574,0,{{0,0}}},
    {"ANGUILLA","AIA","ANGUILLA",1587,652,1534,772,3,{{1519,779},{1530,749},{1552,669}}},
    {"ARUBA","ARU","ARUBA",1345,847,1439,856,2,{{1423,863},{1369,852}}},
    {"ANTIGUA AND BARBUDA","ATG","ANTIGUA & BARB.",1623,613,1551,789,3,{{1536,796},{1584,672},{1603,630}}},
    {"BAHAMAS","BAH","BAHAMAS",1375,613,1336,672,2,{{1319,678},{1338,630}}},
    {"BELIZE","BLZ","BELIZE",676,858,804,788,3,{{812,795},{703,839},{700,847}}},
    {"BARBADOS","BRB","BARBADOS",1623,847,1582,846,2,{{1567,853},{1586,850}}},
    {"CAYMAN ISLANDS","CAY","CAYMAN ISLANDS",1232,769,1284,756,2,{{1266,763},{1210,767}}},
    {"CUBA","CUB","CUBA",1232,730,1308,720,2,{{1290,726},{1210,729}}},
    {"CURACAO","CUW","CURACAO",1428,886,1452,861,2,{{1436,868},{1422,875}}},
    {"DOMINICA","DMA","DOMINICA",1623,769,1557,813,2,{{1542,820},{1587,786}}},
    {"DOMINICAN REPUBLIC","DOM","DOMINICAN REP.",1375,808,1431,761,2,{{1415,768},{1369,794}}},
    {"GRENADA","GRN","GRENADA",1534,847,1552,862,2,{{1537,869},{1528,863}}},
    {"HAITI","HAI","HAITI",1428,652,1407,761,2,{{1390,768},{1397,669}}},
    {"ST LUCIA","LCA","ST LUCIA",1623,808,1562,836,2,{{1547,843},{1586,821}}},
    {"MONTSERRAT","MSR","MONTSERRAT",1623,730,1545,793,3,{{1530,800},{1584,750},{1591,747}}},
    {"PUERTO RICO","PUR","PUERTO RICO",1481,730,1487,772,2,{{1471,779},{1458,747}}},
    {"ST KITTS AND NEVIS","SKN","ST KITTS & NEVIS",1481,808,1538,786,2,{{1523,793},{1475,803}}},
    {"TURKS AND CAICOS ISLANDS","TCA","TURKS & CAICOS",1481,691,1414,720,2,{{1397,726},{1427,707}}},
    {"TRINIDAD AND TOBAGO","TRI","TRINIDAD & TOB.",1623,886,1558,886,2,{{1543,894},{1586,889}}},
    {"BRITISH VIRGIN ISLANDS","VGB","BRITISH VIRGIN",1623,691,1512,769,2,{{1496,776},{1587,708}}},
    {"US VIRGIN ISLANDS","VIR","US VIRGIN IS.",1534,691,1508,771,4,{{1492,778},{1478,749},{1478,711},{1502,708}}},
};
/* Approved OFC PNG, 1448x1086. Art IDs are local to the
 * mask, never packed national IDs. AUS modern is a geographic reference. */
static const ExpRegionMapEntry rm_oceania[]={
    {"AMERICAN SAMOA","ASA",NULL,1373,392,1195,401,0,{{0,0}}},
    {"AUSTRALIA","AUS",NULL,630,616,637,579,0,{{0,0}}},
    {"COOK ISLANDS","COK",NULL,1415,441,1214,465,0,{{0,0}}},
    {"FIJI","FIJ",NULL,1152,462,998,489,0,{{0,0}}},
    {"NEW CALEDONIA","NCL",NULL,930,532,834,527,0,{{0,0}}},
    {"NEW ZEALAND","NZL",NULL,1104,823,859,770,0,{{0,0}}},
    {"PAPUA NEW GUINEA","PNG",NULL,788,338,670,314,0,{{0,0}}},
    {"SAMOA","SAM",NULL,1277,347,1102,367,0,{{0,0}}},
    {"SOLOMON ISLANDS","SOL",NULL,1056,297,945,375,0,{{0,0}}},
    {"TAHITI","TAH",NULL,1517,468,1326,490,0,{{0,0}}},
    {"TONGA","TGA",NULL,1310,612,1093,569,0,{{0,0}}},
    {"VANUATU","VAN",NULL,953,446,865,433,0,{{0,0}}},
};
/* CAF artwork IDs follow the 54 sporting CAF registry rows. The first
 * 34 are exactly the original TEAM.081 ordinals 0..33; Mauritius is CAF
 * even though its modern packed storage remains TEAM.084. */
static const ExpRegionMapEntry rm_africa[]={
    {"ALGERIA","ALG",NULL,759,202,754,205,0,{{0,0}}},
    {"ANGOLA","ANG",NULL,821,565,814,561,0,{{0,0}}},
    {"BENIN","BEN",NULL,730,386,718,376,0,{{0,0}}},
    {"BOTSWANA","BOT",NULL,894,684,902,680,0,{{0,0}}},
    {"BURKINA FASO","BFA",NULL,682,337,689,342,0,{{0,0}}},
    {"BURUNDI","BDI",NULL,1033,498,1039,473,0,{{0,0}}},
    {"CAMEROON","CMR",NULL,803,409,798,409,0,{{0,0}}},
    {"CONGO","CGO",NULL,829,464,823,457,0,{{0,0}}},
    {"EGYPT","EGY",NULL,1074,194,1079,201,0,{{0,0}}},
    {"ETHIOPIA","ETH",NULL,1164,363,1170,365,0,{{0,0}}},
    {"GABON","GAB",NULL,776,504,775,474,0,{{0,0}}},
    {"GHANA","GHA",NULL,664,434,674,381,0,{{0,0}}},
    {"GUINEA","GUI",NULL,581,352,585,361,0,{{0,0}}},
    {"IVORY COAST","CIV",NULL,639,395,651,393,0,{{0,0}}},
    {"KENYA","KEN",NULL,1154,440,1150,444,0,{{0,0}}},
    {"LESOTHO","LES",NULL,966,826,950,787,0,{{0,0}}},
    {"LIBERIA","LBR",NULL,604,465,592,411,0,{{0,0}}},
    {"MALAWI","MWI",NULL,1109,597,1058,596,0,{{0,0}}},
    {"MALI","MLI",NULL,689,289,681,294,0,{{0,0}}},
    {"MOROCCO","MAR",NULL,694,137,700,152,0,{{0,0}}},
    {"MOZAMBIQUE","MOZ",NULL,1094,659,1062,653,0,{{0,0}}},
    {"NIGER","NIG",NULL,826,281,829,286,0,{{0,0}}},
    {"NIGERIA","NGA",NULL,784,361,778,363,0,{{0,0}}},
    {"SENEGAL","SEN",NULL,534,282,553,323,0,{{0,0}}},
    {"SIERRA LEONE","SLE",NULL,555,420,570,383,0,{{0,0}}},
    {"SOUTH AFRICA","RSA",NULL,875,818,901,804,0,{{0,0}}},
    {"SUDAN","SDN",NULL,1064,287,1074,283,0,{{0,0}}},
    {"ESWATINI","SWZ","SWAZILAND",1038,766,999,758,0,{{0,0}}},
    {"TANZANIA","TAN",NULL,1109,522,1105,518,0,{{0,0}}},
    {"TOGO","TOG",NULL,719,439,698,387,0,{{0,0}}},
    {"TUNISIA","TUN",NULL,875,95,858,134,0,{{0,0}}},
    {"UGANDA","UGA",NULL,1085,417,1087,425,0,{{0,0}}},
    {"ZAMBIA","ZAM",NULL,964,583,969,581,0,{{0,0}}},
    {"ZIMBABWE","ZIM",NULL,982,661,982,656,0,{{0,0}}},
    {"CHAD","CHA",NULL,944,306,944,309,0,{{0,0}}},
    {"DR CONGO","COD",NULL,944,467,950,468,0,{{0,0}}},
    {"COMOROS","COM",NULL,1204,533,1197,555,0,{{0,0}}},
    {"CABO VERDE","CPV",NULL,461,254,462,299,0,{{0,0}}},
    {"CENTRAL AFRICAN REPUBLIC","CTA","CENTRAL AFR. REP",934,380,932,382,0,{{0,0}}},
    {"DJIBOUTI","DJI",NULL,1214,312,1188,327,0,{{0,0}}},
    {"EQUATORIAL GUINEA","EQG","EQUAT. GUINEA",720,516,757,459,0,{{0,0}}},
    {"ERITREA","ERI",NULL,1170,263,1165,298,0,{{0,0}}},
    {"GAMBIA","GAM",NULL,483,341,547,338,0,{{0,0}}},
    {"GUINEA-BISSAU","GNB",NULL,519,380,549,348,0,{{0,0}}},
    {"LIBYA","LBY",NULL,951,189,938,205,0,{{0,0}}},
    {"MADAGASCAR","MAD",NULL,1216,646,1218,640,0,{{0,0}}},
    {"MAURITANIA","MTN",NULL,609,265,616,270,0,{{0,0}}},
    {"NAMIBIA","NAM",NULL,812,689,822,682,0,{{0,0}}},
    {"RWANDA","RWA",NULL,1004,457,1046,459,0,{{0,0}}},
    {"SEYCHELLES","SEY",NULL,1356,462,1353,495,0,{{0,0}}},
    {"SOMALIA","SOM",NULL,1255,380,1233,404,0,{{0,0}}},
    {"SOUTH SUDAN","SSD",NULL,1044,358,1049,365,0,{{0,0}}},
    {"SAO TOME AND PRINCIPE","STP","SAO TOME & PRIN.",664,494,705,475,0,{{0,0}}},
    {"MAURITIUS","MRI",NULL,1364,655,1322,652,0,{{0,0}}},
};
enum { RM_AFRICA_LEGACY_N=34, RM_AFRICA_N=54 };
_Static_assert(sizeof rm_africa/sizeof rm_africa[0]==RM_AFRICA_N,"CAF art count");
_Static_assert(RM_AFRICA_N<=EXP_REGION_MAP_MAX,"CAF art capacity");
/* Art IDs 1..45 are the exact approved mask order, 46 is AUS in
 * 2627, 47/48 preserve the historical Asian file's MRI/PNG entries.
 * External choices have a flag in the nameplate only, never fake land. */
static const ExpRegionMapEntry rm_asia[]={
    {"BAHRAIN","BHR",NULL,725,562,744,546,0,{{0,0}}},
    {"BANGLADESH","BAN",NULL,990,562,1004,573,0,{{0,0}}},
    {"BRUNEI","BRU",NULL,1202,718,1189,732,0,{{0,0}}},
    {"CHINA","CHN",NULL,1149,484,1134,486,0,{{0,0}}},
    {"HONG KONG","HKG",NULL,1202,601,1209,604,0,{{0,0}}},
    {"INDIA","IND",NULL,937,562,922,573,0,{{0,0}}},
    {"INDONESIA","IDN",NULL,1149,757,1171,774,0,{{0,0}}},
    {"IRAN","IRN",NULL,778,484,767,478,0,{{0,0}}},
    {"IRAQ","IRQ",NULL,672,484,669,502,0,{{0,0}}},
    {"JAPAN","JPN",NULL,1361,484,1367,477,0,{{0,0}}},
    {"JORDAN","JOR",NULL,566,562,537,554,0,{{0,0}}},
    {"KUWAIT","KUW",NULL,725,523,723,532,0,{{0,0}}},
    {"LAOS","LAO",NULL,1096,601,1095,591,0,{{0,0}}},
    {"MALAYSIA","MAS",NULL,1096,718,1080,737,0,{{0,0}}},
    {"MYANMAR","MYA",NULL,1043,601,1047,618,0,{{0,0}}},
    {"NORTH KOREA","PRK",NULL,1255,445,1268,455,0,{{0,0}}},
    {"OMAN","OMA",NULL,725,601,714,619,0,{{0,0}}},
    {"PAKISTAN","PAK",NULL,778,523,794,533,0,{{0,0}}},
    {"PHILIPPINES","PHI",NULL,1255,718,1271,720,0,{{0,0}}},
    {"QATAR","QAT",NULL,778,562,757,568,0,{{0,0}}},
    {"SAUDI ARABIA","KSA",NULL,566,601,588,595,0,{{0,0}}},
    {"SINGAPORE","SGP",NULL,1096,757,1090,760,0,{{0,0}}},
    {"SOUTH KOREA","KOR",NULL,1308,484,1284,478,0,{{0,0}}},
    {"SRI LANKA","SRI",NULL,937,718,929,714,0,{{0,0}}},
    {"SYRIA","SYR",NULL,513,523,537,525,0,{{0,0}}},
    {"CHINESE TAIPEI","TPE","TAIWAN",1255,601,1244,600,0,{{0,0}}},
    {"UNITED ARAB EMIRATES","UAE","UNITED ARAB EMIS",778,601,764,589,0,{{0,0}}},
    {"VIETNAM","VIE",NULL,1149,679,1133,679,0,{{0,0}}},
    {"YEMEN","YEM",NULL,619,718,606,731,0,{{0,0}}},
    {"AFGHANISTAN","AFG",NULL,831,523,838,518,0,{{0,0}}},
    {"BHUTAN","BHU",NULL,990,523,1006,518,0,{{0,0}}},
    {"CAMBODIA","CAM",NULL,1096,679,1107,662,0,{{0,0}}},
    {"GUAM","GUM",NULL,1414,679,1424,685,0,{{0,0}}},
    {"KYRGYZSTAN","KGZ",NULL,884,406,907,416,0,{{0,0}}},
    {"LEBANON","LBN",NULL,460,562,494,557,0,{{0,0}}},
    {"MACAU","MAC",NULL,1202,640,1197,608,0,{{0,0}}},
    {"MALDIVES","MDV",NULL,884,718,872,731,0,{{0,0}}},
    {"MONGOLIA","MNG",NULL,1043,367,1049,368,0,{{0,0}}},
    {"NEPAL","NEP",NULL,937,523,941,511,0,{{0,0}}},
    {"PALESTINE","PLE",NULL,513,562,524,566,0,{{0,0}}},
    {"THAILAND","THA",NULL,1096,640,1083,625,0,{{0,0}}},
    {"TAJIKISTAN","TJK",NULL,884,445,865,440,0,{{0,0}}},
    {"TURKMENISTAN","TKM",NULL,831,445,810,429,0,{{0,0}}},
    {"TIMOR-LESTE","TLS",NULL,1255,835,1259,837,0,{{0,0}}},
    {"UZBEKISTAN","UZB",NULL,831,406,856,400,0,{{0,0}}},
    {"AUSTRALIA","AUS",NULL,70,300,-1,-1,0,{{0,0}}},
    {"MAURITIUS","MRI",NULL,130,300,-1,-1,0,{{0,0}}},
    {"PAPUA NEW GUINEA","PNG","PAPUA N. GUINEA",190,300,-1,-1,0,{{0,0}}},
};
enum { RM_ASIA_MASK_N=45, RM_ASIA_MODERN_N=46, RM_ASIA_N=48 };
_Static_assert(sizeof rm_asia/sizeof rm_asia[0]==RM_ASIA_N,"Asia art count");
_Static_assert(RM_ASIA_N<=EXP_REGION_MAP_MAX,"Asia art capacity");
/* OFC source is 4:3; crop only ocean, identically for base and highlight. */
enum { RM_OFC_CROP_Y=24, RM_OFC_CROP_H=815 };
static const ExpRegionMapArt rm_arts[]={
    {80u,1671u,941u,RM_EUROPE_N,1u,"EUROPE",
     "assets/ui/world/europe.png","assets/ui/world/europe_mask.png",
     SHINY_ATLAS_PATH,rm_europe},
    {84u,1664u,936u,RM_ASIA_N,30u,"ASIA",
     "assets/ui/world/asia.png","assets/ui/world/asia_mask.png",
     SHINY_ATLAS_PATH,rm_asia},
    {81u,1670u,942u,RM_AFRICA_N,1u,"AFRICA",
     "assets/ui/world/africa.png","assets/ui/world/africa_mask.png",
     SHINY_ATLAS_PATH,rm_africa},
    {82u,1670u,942u,13u,8u,"SOUTH AMERICA",
     "assets/ui/world/south_america.png","assets/ui/world/south_america_mask.png",
     SHINY_ATLAS_PATH,rm_south},
    {83u,1648u,928u,35u,14u,"NORTH AMERICA",
     "assets/ui/world/north_america.png","assets/ui/world/north_america_mask.png",
     SHINY_ATLAS_PATH,rm_north},
    {85u,1448u,1086u,12u,6u,"OCEANIA",
     "assets/ui/world/oceania.png","assets/ui/world/oceania_mask.png",
     SHINY_ATLAS_PATH,rm_oceania}
};
const ExpRegionMapArt *Expanded_RegionMap_Art(unsigned region)
{
    for(unsigned i=0;i<sizeof rm_arts/sizeof rm_arts[0];++i)
        if(rm_arts[i].region==region)return &rm_arts[i];
    return NULL;
}
/* Display-only eligibility; never renumber art masks or native rows. */
int Expanded_RegionMap_IsSelectable(unsigned region,unsigned id)
{
    const ExpRegionMapArt *art=Expanded_RegionMap_Art(region);
    if(!art||!id||id>art->n)return 0;
    const char *code=art->entries[id-1u].code;
    if(region==80u)return World_Current()==WORLD_2627||id<=RM_EUROPE_LEGACY_N;
    if(region==81u)return World_Current()==WORLD_2627||id<=RM_AFRICA_LEGACY_N;
    if(region==82u)return strcmp(code,"GUY")&&strcmp(code,"SUR");
    if(region==84u){
        if(World_Current()==WORLD_2627)return id<=RM_ASIA_MODERN_N;
        return id<=29u||id>=47u; /* original 29 mapped + 2 external */
    }
    if(region==85u){
        /* AUS is a geographic reference, not an additional OFC member. */
        if(World_Current()==WORLD_2627)return 1;
        /* Original 9697 OCEANIA TEAM file: AUS, FIJ, NZL, SOL only. */
        return !strcmp(code,"AUS")||!strcmp(code,"FIJ")||
               !strcmp(code,"NZL")||!strcmp(code,"SOL");
    }
    return 1;
}
enum { RM_MAP_FW=40, RM_MAP_FH=30, RM_EU_RAISE=28, RM_EU_MAP_LEFT=360 };
#define RM_MAP_FOCUS_SCALE 1.25f /* regional only; generic Shiny draw unchanged */
static uint16_t rm_flag_slots[EXP_REGION_MAP_MAX];
static SDL_Renderer *rm_flags_owner;
static SDL_Rect rm_flag_rect[SHINY_COUNT];
static SDL_Texture *rm_base,*rm_flags,*rm_flags_dim,*rm_highlight;
static unsigned char *rm_rgba,*rm_mask,*rm_pixels;
static unsigned rm_loaded_region,rm_highlight_id;
static int rm_highlight_legacy;
static void rm_destroy(void)
{
    if(rm_base)SDL_DestroyTexture(rm_base);
    if(rm_highlight)SDL_DestroyTexture(rm_highlight);
    rm_base=rm_highlight=NULL;
    free(rm_rgba);free(rm_mask);free(rm_pixels);
    rm_rgba=rm_mask=rm_pixels=NULL;
    rm_loaded_region=rm_highlight_id=0u;
    rm_highlight_legacy=0;
}

/* The common flag textures belong to the renderer, not to one region. */
static void rm_destroy_flags(void)
{
    if(rm_flags)SDL_DestroyTexture(rm_flags);
    if(rm_flags_dim)SDL_DestroyTexture(rm_flags_dim);
    rm_flags=rm_flags_dim=NULL;rm_flags_owner=NULL;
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
    rm_destroy();rm_destroy_flags();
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
static uint32_t rm_hash(const unsigned char *p,size_t n)
{
    uint32_t hash=2166136261u;
    for(size_t i=0;i<n;++i)hash=(hash^p[i])*16777619u;
    return hash;
}
static int rm_load_flags(SDL_Renderer *r,const char *path)
{
    if(rm_flags&&rm_flags_dim&&rm_flags_owner==r)return 1;
    rm_destroy_flags();
    unsigned fw=0,fh=0;
    uint32_t hash=0;
    unsigned char *flags=Expanded_PNG_LoadRGBA(path,&fw,&fh);
    if(!flags||fw!=SHINY_TILE*RM_FLAG_COLS||fh!=SHINY_TILE*RM_FLAG_ROWS)goto fail;
    const size_t bytes=(size_t)fw*fh*4u;
    hash=rm_hash(flags,bytes);
    if(hash!=RM_FLAG_RGBA_FNV)goto fail;
    for(unsigned i=0;i<SHINY_COUNT;++i){
        unsigned x0=(i%RM_FLAG_COLS)*SHINY_TILE,y0=(i/RM_FLAG_COLS)*SHINY_TILE;
        unsigned l=SHINY_TILE,t=SHINY_TILE,rr=0,b=0;
        for(unsigned y=0;y<SHINY_TILE;++y)for(unsigned x=0;x<SHINY_TILE;++x)
            if(flags[((size_t)(y0+y)*fw+x0+x)*4u+3u]){
                if(x<l)l=x;if(y<t)t=y;if(x+1u>rr)rr=x+1u;if(y+1u>b)b=y+1u;
            }
        if(l>=rr||t>=b)goto fail;
        rm_flag_rect[i]=(SDL_Rect){(int)(x0+l),(int)(y0+t),(int)(rr-l),(int)(b-t)};
    }
    rm_flags=wm_tex(r,flags,(int)fw,(int)fh);
    if(!rm_flags)goto fail;
    /* Full colour only for the selected flag; preserve atlas alpha. */
    for(size_t z=0;z<bytes;z+=4u){
        unsigned grey=(77u*flags[z]+150u*flags[z+1]+29u*flags[z+2])/256u;
        unsigned char dim=(unsigned char)(grey*80u/100u);
        flags[z]=flags[z+1]=flags[z+2]=dim;
    }
    rm_flags_dim=wm_tex(r,flags,(int)fw,(int)fh);
    if(!rm_flags_dim)goto fail;
    rm_flags_owner=r;free(flags);return 1;
fail:
    fprintf(stderr,"[region-map] COMMON_FLAGS_INVALID path=%s size=%ux%u hash=%08x SDL=%s\n",
            path,fw,fh,(unsigned)hash,SDL_GetError());
    free(flags);rm_destroy_flags();return 0;
}
/* Preserve the approved European texture only. CAF uses its original art. */
static int rm_texture_land(unsigned char *rgba,unsigned w,unsigned h,unsigned region)
{
    if(region!=80u)return 1;
    unsigned tw=0,th=0;
    unsigned char *sample=Expanded_PNG_LoadRGBA("assets/ui/world/europe_land_texture.png",&tw,&th);
    if(!sample||tw!=64u||th!=64u||
       rm_hash(sample,(size_t)tw*th*4u)!=0x2bcc89b3u){
        free(sample);return 0;
    }
    for(unsigned y=0;y<h;++y)for(unsigned x=380u;x<w;++x){
        unsigned char *p=rgba+((size_t)y*w+x)*4u;
        const unsigned r=p[0],g=p[1],b=p[2];
        const int interior=g>145u&&g>r+25u&&g>b+40u;
        if(!interior)continue;
        const unsigned char *t=sample+((size_t)(y%64u)*tw+(x%64u))*4u;
        p[0]=t[0];p[1]=t[1];p[2]=t[2];
    }
    free(sample);return 1;
}
/* CAF v428: exact, offline-reconstructed one-pixel seams in the approved
 * 1670x942 source; the original art and yellow inline stay untouched on disk.
 * These offsets are exclusively unselectable pixels of africa_mask.png. */
static const uint32_t rm_caf_border_pixels[]={
    184547u,214515u,216186u,216187u,216188u,217859u,217981u,219529u,219650u,221199u,
    221319u,222869u,222988u,224539u,224657u,226209u,226326u,227878u,227995u,229664u,
    231334u,233003u,234672u,236341u,238011u,239680u,241349u,243016u,243017u,243018u,
    263199u,264869u,266539u,268210u,269881u,271552u,273223u,274894u,276564u,278234u,
    279903u,281572u,283241u,284912u,286583u,288254u,289925u,291596u,293267u,294938u,
    294939u,294940u,347954u,349625u,351295u,352966u,354637u,356308u,357979u,359650u,
    361321u,362992u,364662u,366333u,368004u,369674u,371344u,373015u,406950u,408619u,
    462082u,462083u,462084u,462085u,462086u,463751u,504894u,520561u,522230u,523899u,
    525568u,527237u,528906u,537079u,537253u,538750u,538923u,540421u,540439u,540440u,
    540441u,540442u,540443u,540444u,540445u,540446u,540594u,542092u,542102u,542103u,
    542104u,542105u,542106u,542107u,542108u,542117u,542118u,542264u,543763u,543764u,
    543765u,543766u,543767u,543768u,543769u,543770u,543771u,543789u,543790u,543935u,
    545461u,545462u,545605u,547133u,547134u,547135u,547274u,548806u,548807u,548830u,
    548831u,548832u,548833u,548834u,548945u,549978u,550478u,550479u,550495u,550496u,
    550497u,550498u,550499u,550505u,550616u,551643u,551644u,551645u,551646u,551647u,
    551649u,551650u,552150u,552151u,552160u,552161u,552162u,552163u,552164u,552176u,
    552177u,552287u,552288u,552289u,552290u,552291u,552292u,552293u,552294u,553312u,
    553822u,553823u,553824u,553825u,553826u,553827u,553828u,553829u,553848u,554981u,
    555519u,556651u,557190u,558319u,558320u,558861u,559985u,559986u,559987u,559988u,
    560532u,561654u,562203u,563323u,563874u,563910u,564993u,565545u,565546u,565575u,
    565576u,565577u,565578u,565579u,565581u,566658u,566663u,566863u,567217u,567241u,
    567242u,567243u,567244u,567252u,567253u,568329u,568330u,568333u,568534u,568888u,
    568906u,568907u,568908u,568909u,568910u,568924u,568925u,568926u,570559u,570572u,
    570573u,570574u,570575u,570675u,572230u,572237u,572238u,572239u,572240u,572241u,
    572344u,573345u,573901u,573902u,573903u,573904u,573905u,573906u,574013u,575016u,
    575682u,577351u,600075u,600225u,601744u,601896u,603413u,603567u,605082u,605238u,
    606752u,606908u,608422u,608578u,610247u,611917u,613587u,615257u,616927u,618597u,
    620268u,620283u,621938u,621953u,623609u,623623u,625132u,625293u,626801u,626962u,
    628632u,630302u,631972u,633641u,635311u,636968u,636981u,638637u,638651u,640306u,
    640321u,641976u,641991u,643645u,643660u,645315u,645330u,646984u,647000u,648654u,
    650324u,651994u,653665u,655335u,655350u,657006u,657020u,658690u,660360u,662030u,
    663700u,665370u,667040u,668694u,668710u,670363u,670380u,672032u,672050u,673702u,
    673720u,673731u,673778u,673779u,673780u,675371u,675390u,675400u,675447u,677041u,
    677060u,677069u,677116u,678711u,678731u,678738u,678785u,680407u,680454u,681939u,
    682016u,682123u,683687u,683721u,683741u,683791u,683792u,685358u,685460u,687029u,
    687130u,688700u,688800u,690370u,692040u,693710u,695380u,697050u,697144u,697145u,
    697146u,698720u,698813u,700390u,700483u,702061u,702152u,703731u,703821u,705401u,
    705490u,707071u,707159u,708741u,708828u,710363u,710411u,710497u,712034u,712081u,
    712166u,713704u,713751u,713837u,715374u,715421u,715508u,717044u,717091u,717179u,
    718714u,718761u,749207u,749214u,749215u,749216u,750876u,750883u,750887u,752255u,
    752256u,752257u,752545u,752558u,753928u,754214u,754228u,755598u,755601u,755602u,
    755603u,755604u,755882u,755883u,757268u,757270u,757275u,757550u,757551u,758938u,
    758939u,759218u,759219u,760607u,760886u,760887u,762555u,764224u,765893u,767562u,
    769231u,770900u,772569u,772726u,772727u,774239u,774398u,775908u,776069u,776070u,
    776071u,777577u,777742u,777743u,779246u,779247u,779414u,780915u,780918u,780928u,
    781085u,782315u,782316u,782317u,782318u,782585u,782597u,782756u,783989u,784254u,
    785924u,787594u,789264u,824133u,840790u,840791u,844156u,845827u,847498u,849169u,
    850840u,852511u,859169u,859170u,860839u,860840u,862509u,862511u,864180u,865852u,
    865853u,865854u,865855u,867522u,869192u,870862u,872532u,874201u,969759u,971424u,
    971429u,973094u,973099u,974764u,974769u,976435u,976436u,976437u,976438u,1031167u,
    1031168u,1032835u,1032836u,1032839u,1032840u,1032841u,1034504u,1034512u,1221659u,1245154u,
    1246824u,1248494u,1250149u,1250164u,1251818u,1251835u,1253488u,1253506u,1255157u,1255177u,
    1256827u,1256848u,1256849u,1256850u,1258497u,1258521u,1260167u,1260191u,1260192u,1260193u,
    1260194u,1260195u,1260198u,1260199u,1260200u,1260201u,1260202u,1260203u,1261837u,1261867u,
    1263507u,1263537u,1265177u,1265207u,1266847u,1266874u,1266875u,1266876u,1268517u,1268544u,
    1270188u,1270214u,1271859u,1271884u,1273530u,1273554u,1275201u,1275224u,1276872u,1276873u,
    1276894u,1278544u,1278545u,1278546u,1278548u,1278564u,1280219u,1280220u,1280221u,1280222u,
    1280223u,1280231u,1280234u,1281902u,1281903u,1291729u,1291730u,1291731u,
};
/* CAF v429: thicken only the v428 seam centreline, preserving the approved
 * PNG and ID mask on disk. Remove painted pixels from the display mask so
 * the selected country cannot cover the dark-green stroke. */
static int rm_caf_border_interior(const unsigned char *p)
{
    const unsigned r=p[0],g=p[1],b=p[2];
    return g>145u&&g>r+25u&&g>b+40u&&
           !(r>=100u&&g>=140u&&b<110u&&r*5u>=g*3u&&r<=g+35u);
}
static int rm_caf_complete_borders(unsigned char *rgba,unsigned char *mask)
{
    const size_t count=sizeof(rm_caf_border_pixels)/sizeof(rm_caf_border_pixels[0]);
    for(size_t i=0;i<count;++i){
        const size_t pixel=rm_caf_border_pixels[i];
        if(pixel>=1670u*942u||mask[pixel*4u]||
           !rm_caf_border_interior(rgba+pixel*4u))return 0;
    }
    for(size_t i=0;i<count;++i){
        const int x=(int)(rm_caf_border_pixels[i]%1670u);
        const int y=(int)(rm_caf_border_pixels[i]/1670u);
        for(int dy=-2;dy<=2;++dy)for(int dx=-2;dx<=2;++dx){
            if(dx*dx+dy*dy>5||x+dx<0||x+dx>=1670||y+dy<0||y+dy>=942)continue;
            const size_t p=((size_t)(y+dy)*1670u+(unsigned)(x+dx))*4u;
            if(!rm_caf_border_interior(rgba+p))continue;
            rgba[p]=1u;rgba[p+1]=114u;rgba[p+2]=1u;
            mask[p]=mask[p+1]=mask[p+2]=0u;
        }
    }
    return rm_hash(rgba,1670u*942u*4u)==0x0633e90au&&
           rm_hash(mask,1670u*942u*4u)==0xf565f605u;
}
/* Lift the European map and its exact selection mask together, keeping
 * the left crest and panel background stationary. Only ocean is discarded;
 * original asset/anchor validation happens before this display transform. */
static int rm_raise_europe(unsigned char *rgba,unsigned char *mask,unsigned w,unsigned h)
{
    if(w!=1671u||h!=941u)return 0;
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)
        if(mask[((size_t)y*w+x)*4u]&&
           (x<RM_EU_MAP_LEFT||y<RM_EU_RAISE||y>=h-RM_EU_RAISE))return 0;
    const size_t row=(w-RM_EU_MAP_LEFT)*4u;
    for(unsigned y=0;y<h-RM_EU_RAISE;++y){
        const size_t dst=((size_t)y*w+RM_EU_MAP_LEFT)*4u;
        const size_t src=((size_t)(y+RM_EU_RAISE)*w+RM_EU_MAP_LEFT)*4u;
        memmove(rgba+dst,rgba+src,row);
        memmove(mask+dst,mask+src,row);
    }
    /* The untouched bottom rows are ocean (mask preflight above). */
    return 1;
}
static int rm_load(SDL_Renderer *r,const ExpRegionMapArt *art)
{
    unsigned w=0,h=0,mw=0,mh=0,bad_id=0,bad_x=0,bad_y=0;
    uint32_t hash=0,mask_hash=0;
    unsigned pixels[EXP_REGION_MAP_MAX]={0};
    const char *why="UNKNOWN";
    if(!art||!Expanded_WorldMap_Load(r))return 0;
    if(rm_loaded_region==art->region&&rm_base&&rm_flags&&rm_flags_dim&&rm_highlight)
        return 1;
    rm_destroy();
    rm_rgba=Expanded_PNG_LoadRGBA(art->base,&w,&h);
    rm_mask=Expanded_PNG_LoadRGBA(art->mask,&mw,&mh);
    why="BASE_PNG_MISSING_OR_INVALID";if(!rm_rgba)goto fail;
    why="MASK_PNG_MISSING_OR_INVALID";if(!rm_mask)goto fail;
    why="ASSET_DIMENSIONS";if(w!=art->w||h!=art->h||mw!=w||mh!=h||
                            art->n>EXP_REGION_MAP_MAX)goto fail;
    const size_t bytes=(size_t)w*h*4u;
    if(art->region==80u){
        hash=rm_hash(rm_rgba,bytes);mask_hash=rm_hash(rm_mask,bytes);
        why="BASE_HASH";if(hash!=RM_EUROPE_BASE_FNV)goto fail;
        why="MASK_HASH";if(mask_hash!=RM_EUROPE_MASK_FNV)goto fail;
    }
    if(art->region>=81u&&art->region<=85u){
        /* Exact approved artwork; the North inset is already in the PNG. */
        const uint32_t expected=art->region==81u?0xb1854edfu:art->region==82u?0xd80d1d54u:
            art->region==83u?0xdfed475du:art->region==84u?0xe98cd19fu:0x8c490e9fu;
        hash=rm_hash(rm_rgba,bytes);
        why="BASE_HASH";if(hash!=expected)goto fail;
        {
            const uint32_t expected_mask=art->region==81u?0x85499c2eu:art->region==82u?0xfeb03197u:
                art->region==83u?0x65608a3du:art->region==84u?0xb2f7deb6u:0xdf231558u;
            mask_hash=rm_hash(rm_mask,bytes);
            why="MASK_HASH";if(mask_hash!=expected_mask)goto fail;
        }
    }
    for(size_t p=0;p<bytes;p+=4u){
        unsigned id=rm_mask[p];
        if(id>art->n||rm_mask[p+1]!=id||rm_mask[p+2]!=id||rm_mask[p+3]!=255u||
           (id&&(rm_rgba[p+1]<=rm_rgba[p]||rm_rgba[p+1]<=rm_rgba[p+2]))){
            why="MASK_PIXEL";bad_id=id;bad_x=(unsigned)((p/4u)%w);bad_y=(unsigned)((p/4u)/w);
            goto fail;
        }
        if(art->region==85u&&id&&
           (p/4u/w<RM_OFC_CROP_Y||p/4u/w>=RM_OFC_CROP_Y+RM_OFC_CROP_H)){
            why="OCEANIA_CROP_MASK";bad_id=id;bad_x=(unsigned)((p/4u)%w);bad_y=(unsigned)((p/4u)/w);
            goto fail;
        }
        if(id)++pixels[id-1u];
    }
    for(unsigned i=0;i<art->n;++i){
        const ExpRegionMapEntry *e=&art->entries[i];
        bad_id=i+1u;
        const int slot=rm_flag_slot(e->code);
        why="FLAG_CODE";if(slot<0)goto fail;
        rm_flag_slots[i]=(uint16_t)slot;
        why="FLAG_POSITION";
        const int display_y=e->flag_y-(art->region==80u?RM_EU_RAISE:0);
        const float half_w=RM_MAP_FW*RM_MAP_FOCUS_SCALE*.5f;
        const float half_h=RM_MAP_FH*RM_MAP_FOCUS_SCALE*.5f;
        if(e->flag_x<half_w||e->flag_x>1664-half_w||
           display_y<half_h||display_y>936-half_h||e->leader_n>4u)goto fail;
        why="MASK_ANCHOR";
        if(e->land_x<0||e->land_y<0){
            const int external=(art->region==83u&&(!strcmp(e->code,"GUY")||!strcmp(e->code,"SUR")))||
                (art->region==84u&&i>=RM_ASIA_MASK_N&&
                 (!strcmp(e->code,"AUS")||!strcmp(e->code,"MRI")||!strcmp(e->code,"PNG")));
            if(pixels[i]||e->land_x!=-1||e->land_y!=-1||!external)goto fail;
        }else if(!pixels[i]||(unsigned)e->land_x>=w||(unsigned)e->land_y>=h||
                 rm_mask[((size_t)e->land_y*w+(unsigned)e->land_x)*4u]!=i+1u)
            goto fail;
        why="FLAG_OVERLAP";
        for(unsigned j=0;j<i;++j){
            const ExpRegionMapEntry *a=&art->entries[j];
            /* One selected flag at a time: selected half-size + inactive half-size. */
            if(abs(e->flag_x-a->flag_x)<RM_MAP_FW*(1.f+RM_MAP_FOCUS_SCALE)*.5f&&
               abs(e->flag_y-a->flag_y)<RM_MAP_FH*(1.f+RM_MAP_FOCUS_SCALE)*.5f)
                goto fail;
        }
    }
    bad_id=0;
    why="COMMON_FLAGS";if(!rm_load_flags(r,art->flags))goto fail;
    why="LAND_TEXTURE";if(!rm_texture_land(rm_rgba,w,h,art->region))goto fail;
    if(art->region==81u){
        why="CAF_BORDER_ART";if(!rm_caf_complete_borders(rm_rgba,rm_mask))goto fail;
    }
    if(art->region==80u){
        why="EUROPE_RAISE";if(!rm_raise_europe(rm_rgba,rm_mask,w,h))goto fail;
    }
    why="BASE_TEXTURE";rm_base=wm_tex(r,rm_rgba,(int)w,(int)h);
    why="BASE_TEXTURE";if(!rm_base)goto fail;
    rm_highlight=SDL_CreateTexture(r,SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STREAMING,
                                    (int)w,(int)h);
    rm_pixels=(unsigned char*)malloc(bytes);
    why="HIGHLIGHT_TEXTURE";if(!rm_highlight||!rm_pixels)goto fail;
    SDL_SetTextureBlendMode(rm_highlight,SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(rm_highlight,SDL_ScaleModeNearest);
    rm_loaded_region=art->region;return 1;
fail:
    fprintf(stderr,"[region-map] region=%u reason=%s base=%s %ux%u mask=%s %ux%u hashes=%08x/%08x id=%u xy=%u,%u SDL=%s\n",
            art->region,why,art->base,w,h,art->mask,mw,mh,(unsigned)hash,(unsigned)mask_hash,
            bad_id,bad_x,bad_y,SDL_GetError());
    rm_destroy();return 0;
}
static int rm_focus_texture(const ExpRegionMapArt *art,unsigned focus)
{
    const int legacy=art->region==80u&&World_Current()!=WORLD_2627;
    if(rm_highlight_id==focus&&rm_highlight_legacy==legacy)return 1;
    const size_t bytes=(size_t)art->w*art->h*4u;
    memset(rm_pixels,0,bytes);
    for(size_t p=0;p<bytes;p+=4u){
        unsigned g=rm_rgba[p+1];
        if(art->region==80u ? !rm_europe_mask_matches(focus,rm_mask[p],legacy) :
                            rm_mask[p]!=focus)continue;
        rm_pixels[p]=wm_clamp(g*123u/100u+12u);
        rm_pixels[p+1]=wm_clamp(g*108u/100u+5u);
        rm_pixels[p+2]=rm_rgba[p+2]/4u;rm_pixels[p+3]=255u;
    }
    if(SDL_UpdateTexture(rm_highlight,NULL,rm_pixels,(int)art->w*4)<0)return 0;
    rm_highlight_id=focus;rm_highlight_legacy=legacy;return 1;
}
static int rm_draw_index(SDL_Renderer *r,unsigned index,int focused,float x,float y,float w,float h)
{
    unsigned slot=rm_flag_cell(index,World_Current()==WORLD_2627);
    if(slot>=SHINY_COUNT||w<=0||h<=0||!rm_load_flags(r,SHINY_ATLAS_PATH))return 0;
    SDL_Rect src=rm_flag_rect[slot];
    float scale=w/src.w;
    if(h/src.h<scale)scale=h/src.h;
    float dw=src.w*scale,dh=src.h*scale;
    SDL_FRect dst={x+(w-dw)*.5f,y+(h-dh)*.5f,dw,dh};
    return SDL_RenderCopyF(r,focused?rm_flags:rm_flags_dim,&src,&dst)==0;
}
int Expanded_ShinyFlag_Draw(SDL_Renderer *r,const char *code,float x,float y,float w,float h,int focused)
{
    int index=rm_flag_slot(code);
    return index>=0&&rm_draw_index(r,(unsigned)index,focused,x,y,w,h);
}
/* Regional-only trial: force the approved fuller destination rectangle.
 * The one-reference-pixel black alpha outline is INSIDE that rectangle.
 * Keep generic Shiny aspect fit and immutable atlas separate. */
static int rm_flag(SDL_Renderer *r,unsigned i,int focused,float x,float y,float sx,float sy)
{
    const unsigned slot=rm_flag_cell(rm_flag_slots[i],World_Current()==WORLD_2627);
    if(slot>=SHINY_COUNT||!rm_load_flags(r,SHINY_ATLAS_PATH))return 0;
    SDL_Texture *tex=focused?rm_flags:rm_flags_dim;
    SDL_Rect src=rm_flag_rect[slot];
    const float k=focused?RM_MAP_FOCUS_SCALE:1.f;
    const float w=RM_MAP_FW*k*sx,h=RM_MAP_FH*k*sy;
    SDL_FRect dst={x*sx-w*.5f+sx,y*sy-h*.5f+sy,w-2.f*sx,h-2.f*sy};
    Uint8 oldr,oldg,oldb;
    if(SDL_GetTextureColorMod(tex,&oldr,&oldg,&oldb)<0||
       SDL_SetTextureColorMod(tex,0,0,0)<0)return 0;
    int ok=1;
    for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){
        if(!dx&&!dy)continue;
        SDL_FRect edge=dst;edge.x+=dx*sx;edge.y+=dy*sy;
        if(SDL_RenderCopyF(r,tex,&src,&edge)<0)ok=0;
    }
    if(SDL_SetTextureColorMod(tex,oldr,oldg,oldb)<0)return 0;
    return ok&&SDL_RenderCopyF(r,tex,&src,&dst)==0;
}
/* Log once per geometry/region change, not per flag/frame. The Windows
 * screenshot's actual aspect is not explained by source inspection alone. */
static void rm_log_flag_geometry(SDL_Renderer *r,const ExpRegionMapArt *art,
                                  float w,float h,float sx,float sy)
{
    static unsigned last_region;
    static float last_w,last_h,last_rx,last_ry;
    static int last_ow,last_oh,last_vw,last_vh,last_tw,last_th;
    int ow=0,oh=0,lw=0,lh=0,tw=0,th=0;
    float rx=1.f,ry=1.f;
    SDL_Rect vp={0,0,0,0};
    SDL_GetRendererOutputSize(r,&ow,&oh);
    SDL_RenderGetLogicalSize(r,&lw,&lh);
    SDL_RenderGetScale(r,&rx,&ry);
    SDL_RenderGetViewport(r,&vp);
    SDL_Texture *target=SDL_GetRenderTarget(r);
    if(target)SDL_QueryTexture(target,NULL,NULL,&tw,&th);
    if(last_region==art->region&&last_w==w&&last_h==h&&last_rx==rx&&last_ry==ry&&
       last_ow==ow&&last_oh==oh&&last_vw==vp.w&&last_vh==vp.h&&last_tw==tw&&last_th==th)return;
    last_region=art->region;last_w=w;last_h=h;last_rx=rx;last_ry=ry;
    last_ow=ow;last_oh=oh;last_vw=vp.w;last_vh=vp.h;last_tw=tw;last_th=th;
    fprintf(stderr,"[region-map] flag geometry region=%u canvas=%.2fx%.2f refscale=%.4f,%.4f output=%dx%d logical=%dx%d viewport=%d,%d,%d,%d render-scale=%.4f,%.4f target=%dx%d inactive=%.2fx%.2f selected=%.2fx%.2f\n",
            art->region,w,h,sx,sy,ow,oh,lw,lh,vp.x,vp.y,vp.w,vp.h,rx,ry,tw,th,
            RM_MAP_FW*sx,RM_MAP_FH*sy,RM_MAP_FW*sx*RM_MAP_FOCUS_SCALE,RM_MAP_FH*sy*RM_MAP_FOCUS_SCALE);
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
/* Pixel-stepped yellow arrows; not separate controls or mouse targets. */
static void rm_arrow(SDL_Renderer *r,int cx,int cy,int right,float sx,float sy)
{
    Uint8 rr,gg,bb,aa;SDL_GetRenderDrawColor(r,&rr,&gg,&bb,&aa);
    for(int pass=0;pass<2;++pass){
        const int border=pass?0:1;
        SDL_SetRenderDrawColor(r,pass?255:0,pass?219:0,pass?43:0,255);
        for(int j=-7;j<=7;++j){
            int span=15-2*abs(j);
            int left=right?cx-7:cx+8-span;
            SDL_FRect row={(left-border)*sx,(cy+j-border)*sy,
                          (span+2*border)*sx,(1+2*border)*sy};
            SDL_RenderFillRectF(r,&row);
        }
    }
    SDL_SetRenderDrawColor(r,rr,gg,bb,aa);
}
static unsigned rm_number(const ExpRegionMapArt *art,unsigned i)
{
    unsigned rank=1;
    for(unsigned j=0;j<art->n;++j)
        if(Expanded_RegionMap_IsSelectable(art->region,j+1u)&&
           strcmp(Expanded_RegionMap_Name(art->region,j+1u),
                  Expanded_RegionMap_Name(art->region,i+1u))<0)++rank;
    return rank;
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
                            const ExpWorldMapCounts *region_counts,ExpWorldMapText text)
{
    const ExpRegionMapArt *art=Expanded_RegionMap_Art(region);
    if(!r||!text||!art||focus>art->n||w<=0.f||h<=0.f||!rm_load(r,art))return 0;
    const float sx=w/1664.f,sy=h/936.f;
    const int north=region==83u,left_panel=region!=82u;
    SDL_FRect full={0,0,w,h},legend={(north?12.f:1476.f)*sx,755.f*sy,176.f*sx,96.f*sy};
    SDL_Rect ofc_source={0,RM_OFC_CROP_Y,(int)art->w,RM_OFC_CROP_H};
    const SDL_Rect *map_source=region==85u?&ofc_source:NULL;
    if(SDL_RenderCopyF(r,rm_base,map_source,&full)<0)return 0;
    if(Expanded_RegionMap_IsSelectable(region,focus)&&art->entries[focus-1u].land_x>=0){
        if(!rm_focus_texture(art,focus)||SDL_RenderCopyF(r,rm_highlight,map_source,&full)<0)return 0;
    }
    rm_log_flag_geometry(r,art,w,h,sx,sy);
    /* Selected flag is rendered last, centred on its audited display anchor.
     * Each native land anchor is validated separately from its flag centre. */
    for(unsigned pass=0;pass<2u;++pass)for(unsigned i=0;i<art->n;++i){
        const ExpRegionMapEntry *e=&art->entries[i];
        const int selected=focus==i+1u;
        if(selected!=(int)pass||!Expanded_RegionMap_IsSelectable(region,i+1u))continue;
        if(region==84u&&e->land_x<0)continue; /* selector-only external flag */
        if(!rm_flag(r,i,selected,e->flag_x,
                    e->flag_y-(region==80u?RM_EU_RAISE:0),sx,sy))return 0;
    }
    /* Same WORLD font; only regional flag geometry changed. */
    (void)region_counts; /* WORLD alone displays the aggregate ratios. */
    text(r,art->title,832.f,region==80u?18.f:24.f,430.f,sx,sy,2);
    if(north)text(r,"SOUTH AMERICA",188.f,326.f,224.f,sx,sy,0);
    if(Expanded_RegionMap_IsSelectable(region,focus)&&info&&info->name){
        const int px=left_panel?12:1214,py=region==80u?360:(left_panel?421:348);
        const float tx=(float)px+176.f;
        char numbered[96];
        snprintf(numbered,sizeof numbered,"%u - %s",rm_number(art,focus-1u),info->name);
        rm_nameplate(r,px,py,sx,sy);
        rm_arrow(r,px+20,py+39,0,sx,sy);
        rm_arrow(r,px+332,py+39,1,sx,sy);
        if(!rm_flag(r,focus-1u,1,px+66.f,py+40.f,sx,sy))return 0;
        text(r,numbered,px+204.f,py+23.f,212.f,sx,sy,6);
        rm_stat(r,text,"LEAGUES",info->leagues,tx,py+92.f,sx,sy);
        rm_stat(r,text,"CUPS",info->cups,tx,py+128.f,sx,sy);
        rm_stat(r,text,"CLUBS",info->clubs,tx,py+164.f,sx,sy);
        if(info->confederation)text(r,info->confederation,tx,py+206.f,340.f,sx,sy,7);
    }
    return SDL_RenderCopyF(r,wm_legend,NULL,&legend)==0;
}
#endif
