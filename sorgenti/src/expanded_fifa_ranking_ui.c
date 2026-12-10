/* NATION RANKING viewer (WORLD 2627). Readonly: it never applies a result,
 * rolls a week or writes the CAR; it only reads expanded_fifa_ranking.c at
 * the CE civil day. Native packed menu (_expandedNationRankingMenu) with the
 * original SWOS font and menu palette; rows painted after the entries. */
#include "expanded_fifa_ranking.h"
#include "expanded_universal_world_catalog.h"
#include "team_db.h"
#include "squad_extras.h"
#include "expanded_ct_roster.h"
#include "expanded_ce_engine.h"
#include <stdlib.h>
#include "expanded_universal_car.h"
#include "menu_system.h"
#include "text_render.h"
#include "world.h"
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <SDL.h>

extern uint8_t *_charTables[];
extern uint16_t _menuPalette[256];
extern uint16_t _controlMask;
extern uintptr_t _currentMenuPtr;
extern uint8_t _expandedNationRankingMenu[];
extern uint16_t _gameType;
extern void FillRectangle(uint16_t x,uint16_t y,uint16_t w,uint16_t h,uint16_t color);
extern void DrawMenu(void);
extern void SetExitMenuFlag(void);
extern MenuEntry _menuEntries[];

#define NR_ROWS 15
#define NR_X0 8                /* left edge of the row boxes (wide -16 + 24) */
#define NR_Y0 65               /* first row box (29 + 36) */
#define NR_STEP 10
static int s_nr_top;           /* first visible rank (0-based), view state only */
static int s_nr_open;
static int s_ct_suggest, s_ct_role, s_ct_cursor;
static const char *s_ct_message;
static char s_ct_title[48];
static const char *const s_ct_roles[8]={"GOALKEEPERS","RIGHT BACKS","LEFT BACKS","CENTRE BACKS","RIGHT WINGERS","LEFT WINGERS","MIDFIELDERS","STRIKERS"};
typedef struct CtSuggestion {char name[24],club[18];uint8_t raw_name[sizeof(((PlayerFile *)0)->playerName)];uint16_t team;uint8_t slot,role,score,called;} CtSuggestion;
static CtSuggestion *s_ct_rows;
static size_t s_ct_count,s_ct_cap,s_ct_start[9];
extern uint8_t _nationalTeamNationality;
extern uint16_t _selTeamNumber;
extern uint16_t _isNationalSelector;
extern uint16_t _careerNumPlayers;
extern TeamFileEx *GetTeamPointer(uint16_t teamId);
extern int Expanded_CtSuggestionAdd(uint16_t,uint16_t,const PlayerFile *,const uint8_t *);
extern int Expanded_CtSuggestionSlot(uint16_t,uint16_t,const uint8_t *);
extern int Expanded_CtSuggestionRemove(uint16_t,uint16_t,const uint8_t *);
static int s_ct_cached;
static WorldId s_ct_world;
static uint16_t s_ct_nation_team;
static uint8_t s_ct_nation;

void Expanded_CtSuggestionsReset(void)
{
    free(s_ct_rows);s_ct_rows=NULL;
    s_ct_count=s_ct_cap=0;s_ct_cached=0;
    memset(s_ct_start,0,sizeof s_ct_start);
}
static void ct_suggest_refresh_called(void)
{
    for(size_t i=0;i<s_ct_count;++i){
        CtSuggestion *v=&s_ct_rows[i];
        v->called=Expanded_CtSuggestionSlot(v->team,v->slot,v->raw_name)>=0;
    }
}
static void ct_suggest_action_label(void)
{
    const size_t at=s_ct_start[s_ct_role]+(size_t)s_ct_cursor;
    const int called=at<s_ct_start[s_ct_role+1] && s_ct_rows[at].called;
    _menuEntries[17].fg=(uintptr_t)(called?"REMOVE PLAYER":
        (_careerNumPlayers>=EXP_CT_CAPACITY?"REPLACE":"ADD PLAYER"));
}
static int ct_suggest_append(const TeamFileEx *t,const PlayerFile *p,unsigned slot)
{
    if(!p || !p->playerName[0] || (uint8_t)p->playerName[0]==0xffu ||
       (uint8_t)p->nationality!=_nationalTeamNationality)return 1;
    if(s_ct_count==s_ct_cap){
        size_t cap=s_ct_cap?s_ct_cap*2u:128u;
        if(cap<s_ct_cap || cap>SIZE_MAX/sizeof *s_ct_rows)return 0;
        CtSuggestion *rows=realloc(s_ct_rows,cap*sizeof *rows);
        if(!rows)return 0;
        s_ct_rows=rows;s_ct_cap=cap;
    }
    CtSuggestion *v=&s_ct_rows[s_ct_count++];
    memset(v,0,sizeof *v);
    memcpy(v->raw_name,p->playerName,sizeof v->raw_name);
    snprintf(v->name,sizeof v->name,"%.23s",(const char *)p->playerName);
    snprintf(v->club,sizeof v->club,"%.17s",(const char *)t->team.teamName);
    v->team=(uint16_t)(((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal);
    v->slot=(uint8_t)slot;v->role=(uint8_t)(p->positionAndFace>>5);
    /* Seven native 3-bit skills; OG goalkeepers use the stored price value. */
    if(!v->role)v->score=(uint8_t)p->price;
    else{
        uint32_t skills=(((uint32_t)(uint8_t)p->passing<<24)|((uint32_t)(uint8_t)p->velocityHeading<<16)|
            ((uint32_t)(uint8_t)p->tacklingControl<<8)|(uint8_t)p->speedFinishing)&0x07777777u;
        for(unsigned k=0;k<7u;++k){v->score+=(uint8_t)(skills&7u);skills>>=4;}
    }
    return 1;
}
static int ct_suggest_team(const TeamFileEx *t,int extras)
{
    if(!t || (t->team.countryNumber>=80u && t->team.countryNumber<=85u))return 1;
    for(unsigned i=0;i<16u;++i)if(!ct_suggest_append(t,&t->players[i],i))return 0;
    if(extras){const uint16_t raw=(uint16_t)(((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal);
        PlayerFile p[SQX_MAX];
        const uint16_t mask=SquadExtras_CopyCallupRoster(raw,p);
        for(unsigned i=0;i<SQX_MAX;++i)
            if((mask&(1u<<i)) && !ct_suggest_append(t,&p[i],16u+i))return 0;
    }
    return 1;
}
static int ct_suggest_cmp(const void *a,const void *b)
{
    const CtSuggestion *x=a,*y=b;
    if(x->role!=y->role)return (int)x->role-(int)y->role;
    if(x->score!=y->score)return (int)y->score-(int)x->score;
    int c=strcmp(x->name,y->name);if(c)return c;
    if(x->team!=y->team)return x->team<y->team?-1:1;
    return (int)x->slot-(int)y->slot;
}
static void ct_suggest_title(void)
{
    snprintf(s_ct_title,sizeof s_ct_title,"%s %u/%u",s_ct_roles[s_ct_role],
        (unsigned)_careerNumPlayers,(unsigned)EXP_CT_CAPACITY);
    _menuEntries[0].fg=(uintptr_t)s_ct_title;
}

/* Same screen for the club ranking of a country (CBF): clubs, and the states
 * (sum of the points of their clubs). LEFT/RIGHT switches. */
static const ExpCePublicRanking *s_club;
static int s_club_states,s_nstates;
static struct {const char *name;uint32_t points;} s_state[32];
static char s_club_title[48];
static void club_title(void)
{
    snprintf(s_club_title,sizeof s_club_title,"%.40s%s",s_club->title,s_club_states?" STATES":"");
    _menuEntries[0].fg=(uintptr_t)s_club_title;
}

int Expanded_NationRanking_Active(void)
{
    return s_nr_open && _currentMenuPtr==(uintptr_t)_expandedNationRankingMenu;
}

static uint8_t nr_nearest(unsigned r,unsigned g,unsigned b)
{
    uint8_t best=0;
    unsigned bestd=UINT_MAX,i;
    for(i=0;i<256u;++i) {
        const unsigned v=_menuPalette[i];
        const int dr=(int)r-(int)(((v>>8)&15u)*17u);
        const int dg=(int)g-(int)(((v>>4)&15u)*17u);
        const int db=(int)b-(int)((v&15u)*17u);
        const unsigned d=(unsigned)(2*dr*dr+3*dg*dg+2*db*db);
        if(d<bestd){bestd=d;best=(uint8_t)i;}
    }
    return best;
}
/* flag colour letters -> nearest menu palette index (same table as the
 * generator tools/fifa_ranking/build_fifa_nations.py) */
static int nr_flag_colour(char c)
{
    static const struct {char c;uint8_t r,g,b;} k[]={
        {'R',200,16,46},{'W',255,255,255},{'B',0,36,125},{'U',0,87,183},
        {'L',100,170,230},{'G',0,130,60},{'Y',250,205,0},{'K',0,0,0},
        {'O',240,120,0},{'M',130,20,45},{'N',140,90,40},{'S',160,160,160}};
    static int cache[16],ready;
    unsigned i;
    if(!ready){for(i=0;i<sizeof k/sizeof k[0];++i)cache[i]=nr_nearest(k[i].r,k[i].g,k[i].b);ready=1;}
    for(i=0;i<sizeof k/sizeof k[0];++i)if(k[i].c==c)return cache[i];
    return -1;                 /* 'T' transparent: the OG row box shows */
}
static void nr_flag(int x,int y,const char *px)
{
    int r,c;
    for(r=0;r<EXP_FIFA_FLAG_H;++r)
        for(c=0;c<EXP_FIFA_FLAG_W;++c) {
            const int col=nr_flag_colour(px[r*EXP_FIFA_FLAG_W+c]);
            if(col>=0)FillRectangle((uint16_t)(x+c),(uint16_t)(y+r),1,1,(uint16_t)col);
        }
}
/* small 5x3 triangle: up (gained) or down (lost) */
static void nr_arrow(int x,int y,int up,uint16_t col)
{
    int k;
    for(k=0;k<3;++k) {
        const int row=up?y+k:y+2-k;
        FillRectangle((uint16_t)(x+2-k),(uint16_t)row,(uint16_t)(1+2*k),1,col);
    }
}
static void nr_text(int x,int y,uint16_t col,const char *s)
{
    DrawMenuText((uint16_t)x,(uint16_t)y,col,(uint8_t *)s,_charTables[0]);
}
static void nr_right(int x,int y,uint16_t col,const char *s)
{
    DrawMenuTextRightAligned((uint16_t)x,(uint16_t)y,col,(uint8_t *)s,_charTables[0]);
}
static int32_t nr_today(void)
{
    const ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    return r?r->scheduler.clock.day_index:INT32_MIN;
}

void Expanded_NationRankingDraw(void)
{
    const uint16_t white=2;
    static int green=-1,red=-1,grey=-1;
    const int32_t today=nr_today();
    int i;
    if(!Expanded_NationRanking_Active())return;
    if(green<0){green=nr_nearest(40,200,60);red=nr_nearest(230,40,40);grey=nr_nearest(170,170,170);}
    if(s_ct_suggest){
        nr_text(NR_X0+4,NR_Y0-10,white,"PLAYER");
        nr_text(NR_X0+143,NR_Y0-10,white,"CLUB");
        nr_right(NR_X0+298,NR_Y0-10,white,s_ct_role?"TOTAL":"GK VALUE");
        for(i=0;i<NR_ROWS;++i){
            size_t at=s_ct_start[s_ct_role]+(size_t)s_nr_top+(size_t)i;
            if(at>=s_ct_start[s_ct_role+1])break;
            const CtSuggestion *v=&s_ct_rows[at];
            const int y=NR_Y0+i*NR_STEP+1;
            char name[24],club[18],score[12];
            snprintf(name,sizeof name,"%.20s",v->name);
            snprintf(club,sizeof club,"%.17s",v->club);
            while(name[0] && GetTextWidth((uint8_t *)name,_charTables[0])>126u)name[strlen(name)-1]=0;
            while(club[0] && GetTextWidth((uint8_t *)club,_charTables[0])>108u)club[strlen(club)-1]=0;
            const uint16_t ink=(int)(at-s_ct_start[s_ct_role])==s_ct_cursor?
                (uint16_t)nr_nearest(255,215,40):white;
            nr_text(NR_X0+4,y,ink,name);
            nr_text(NR_X0+143,y,ink,club);
            if(v->called)nr_text(NR_X0+255,y,green,"CT");
            else if(v->slot>=16u)nr_text(NR_X0+255,y,white,"X");
            snprintf(score,sizeof score,"%u",(unsigned)v->score);
            nr_right(NR_X0+298,y,ink,score);
        }
        nr_text(12,217,white,s_ct_message?s_ct_message:"LEFT/RIGHT ROLE  UP/DOWN SELECT  B BACK");
        return;
    }
    if(s_club){
        nr_text(NR_X0+4,NR_Y0-10,white,s_club_states?"":"MOV");
        nr_right(NR_X0+56,NR_Y0-10,white,"POS");
        nr_text(NR_X0+76,NR_Y0-10,white,s_club_states?"STATE":"CLUB");
        if(!s_club_states)nr_text(NR_X0+222,NR_Y0-10,white,"STATE");
        nr_right(NR_X0+298,NR_Y0-10,white,"POINTS");
        for(i=0;i<NR_ROWS;++i){
            const int at=s_nr_top+i,y=NR_Y0+i*NR_STEP,ty=y+1;
            char buf[32];
            if(at>=(s_club_states?s_nstates:(int)s_club->n))break;
            snprintf(buf,sizeof buf,"%d",at+1);nr_right(NR_X0+56,ty,white,buf);
            if(s_club_states){
                nr_text(NR_X0+76,ty,white,s_state[at].name);
                snprintf(buf,sizeof buf,"%u",(unsigned)s_state[at].points);
            }else{
                const ExpCeRankRow *v=&s_club->rows[at];
                if(v->move>0){
                    nr_arrow(NR_X0+4,y+3,1,(uint16_t)green);
                    snprintf(buf,sizeof buf,"%d",(int)v->move);nr_text(NR_X0+11,ty,(uint16_t)green,buf);
                }else if(v->move<0){
                    nr_arrow(NR_X0+4,y+3,0,(uint16_t)red);
                    snprintf(buf,sizeof buf,"%d",-(int)v->move);nr_text(NR_X0+11,ty,(uint16_t)red,buf);
                }else FillRectangle(NR_X0+4,(uint16_t)(y+4),6,1,(uint16_t)grey);
                nr_text(NR_X0+76,ty,white,v->name);
                nr_text(NR_X0+228,ty,white,v->uf);
                snprintf(buf,sizeof buf,"%u",(unsigned)v->points);
            }
            nr_right(NR_X0+298,ty,white,buf);
        }
        nr_text(12,217,white,s_club_states?"L/R CLUBS":"L/R STATES");
        return;
    }
    /* column header (on the native header strip) */
    nr_text(NR_X0+4,NR_Y0-10,white,"MOV");
    nr_right(NR_X0+56,NR_Y0-10,white,"POS");
    nr_text(NR_X0+76,NR_Y0-10,white,"NATION");
    nr_right(NR_X0+240,NR_Y0-10,white,"+/-");
    nr_right(NR_X0+298,NR_Y0-10,white,"POINTS");
    for(i=0;i<NR_ROWS;++i) {
        ExpFifaViewRow v;
        char buf[32];
        const int y=NR_Y0+i*NR_STEP,ty=y+1;
        long long c;
        if(!ExpFifa_ViewRow((uint32_t)(s_nr_top+i),today,&v))break;
        /* 1. weekly position change */
        if(v.move>0) {
            nr_arrow(NR_X0+4,y+3,1,(uint16_t)green);
            snprintf(buf,sizeof buf,"%d",(int)v.move);nr_text(NR_X0+11,ty,(uint16_t)green,buf);
        } else if(v.move<0) {
            nr_arrow(NR_X0+4,y+3,0,(uint16_t)red);
            snprintf(buf,sizeof buf,"%d",-(int)v.move);nr_text(NR_X0+11,ty,(uint16_t)red,buf);
        } else FillRectangle(NR_X0+4,(uint16_t)(y+4),6,1,(uint16_t)grey);
        /* 2. position */
        snprintf(buf,sizeof buf,"%u",(unsigned)v.pos);nr_right(NR_X0+56,ty,white,buf);
        /* 3. flag, 4. name */
        nr_flag(NR_X0+61,y,v.nation->flag);
        nr_text(NR_X0+76,ty,white,v.nation->name);
        /* 5. weekly points change, 2 decimals (internal precision kept) */
        c=llround(v.week_delta*100.0);
        snprintf(buf,sizeof buf,"%c%lld.%02lld",c<0?'-':'+',(c<0?-c:c)/100,(c<0?-c:c)%100);
        nr_right(NR_X0+240,ty,(uint16_t)(c>0?green:c<0?red:white),buf);
        /* 6. total points */
        c=llround(v.nation->points*100.0);
        snprintf(buf,sizeof buf,"%lld.%02lld",c/100,c%100);
        nr_right(NR_X0+298,ty,white,buf);
    }
}

void Expanded_NationRankingInit(void)
{
    MenuEntry *back=&_menuEntries[17];
    /* BACK keeps the focus: FIRE closes, UP/DOWN scroll (bits 0,5 fire,
     * 3 up, 4 down). Mouse never drives this viewer. */
    /* bit 5 = FIRE edge (as OG "fire only" 0x20). Bit 0 is the HELD fire:
     * the press that opened this screen is still down on its first frame
     * and closed it immediately (Windows 27/11). */
    back->controlMask=(1u<<5)|(1u<<3)|(1u<<4);
    if(s_ct_suggest){back->controlMask|=(1u<<1)|(1u<<2);
        ct_suggest_action_label();ct_suggest_title();}
    if(s_club){back->controlMask|=(1u<<1)|(1u<<2);club_title();}
}
void Expanded_NationRankingControl(void)
{
    const int n=s_ct_suggest?(int)(s_ct_start[s_ct_role+1]-s_ct_start[s_ct_role]):
        s_club?(s_club_states?s_nstates:(int)s_club->n):(int)ExpFifa_Count();
    const int max_top=n>NR_ROWS?n-NR_ROWS:0;
    if(_controlMask&(1u<<5)) {
        if(!s_ct_suggest){SetExitMenuFlag();return;}
        if(n<=0 || s_ct_cursor<0 || s_ct_cursor>=n)return;
        CtSuggestion *v=&s_ct_rows[s_ct_start[s_ct_role]+(size_t)s_ct_cursor];
        if(v->called){
            if(Expanded_CtSuggestionRemove(v->team,v->slot,v->raw_name)){
                s_ct_message="PLAYER REMOVED";ct_suggest_refresh_called();ct_suggest_title();
            }else s_ct_message="PLAYER UNAVAILABLE";
        }
        else {
            const TeamFileEx *t=NULL;
            if(World_Current()==WORLD_2627)t=ExpandedUniversalCatalog_RosterByRaw(v->team);
            else if(TeamDb_Team(v->team>>8,v->team&0xffu))t=GetTeamPointer(v->team);
            const PlayerFile *pf=NULL;
            if(t && v->slot<16u)pf=&t->players[v->slot];
            else if(t && World_Current()==WORLD_2627 && v->slot<16u+SQX_MAX)
                pf=SquadExtras_PeekCallupRecord(v->team,v->slot);
            if(!pf || memcmp(pf->playerName,v->raw_name,sizeof v->raw_name) ||
               pf->nationality!=(int8_t)_nationalTeamNationality ||
               (((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal)!=v->team)
                s_ct_message="PLAYER DATA CHANGED";
            else {
                const int added=Expanded_CtSuggestionAdd(v->team,v->slot,pf,(const uint8_t *)t->team.teamName);
                if(added==1){s_ct_message="PLAYER ADDED";ct_suggest_refresh_called();ct_suggest_title();}
                else if(added==2){SetExitMenuFlag();return;}
                else if(added==-2)s_ct_message="ALREADY CALLED / IDENTITY";
                else if(added==-3)s_ct_message="NO COMPATIBLE SLOT";
                else s_ct_message="PLAYER UNAVAILABLE";
            }
        }
        ct_suggest_action_label();DrawMenu();return;
    }
    if(s_ct_suggest && (_controlMask&((1u<<1)|(1u<<2)))){
        static uint32_t last;
        uint32_t now=SDL_GetTicks();
        if(now-last<250u)return;
        last=now;s_ct_role=(s_ct_role+((_controlMask&(1u<<1))?7:1))%8;
        s_nr_top=0;s_ct_cursor=0;s_ct_message=NULL;ct_suggest_title();ct_suggest_action_label();DrawMenu();return;
    }
    if(s_club && (_controlMask&((1u<<1)|(1u<<2)))){
        static uint32_t last;
        const uint32_t now=SDL_GetTicks();
        if(now-last<250u)return;
        last=now;s_club_states=!s_club_states;
        s_nr_top=0;club_title();DrawMenu();return;
    }
    if(_controlMask&((1u<<3)|(1u<<4))) {
        /* UP/DOWN are HELD states (every frame): one row on press, then
         * auto-repeat after 300 ms every 60 ms, like a held cursor key */
        static uint32_t last,next;
        const uint32_t now=SDL_GetTicks();
        if(now-last>120u)next=now;          /* new press */
        last=now;
        if((int32_t)(now-next)<0)return;
        next=now+(next==now?300u:60u);
        if(s_ct_suggest){
            if(n<=0)return;
            if(_controlMask&(1u<<3))s_ct_cursor=s_ct_cursor>0?s_ct_cursor-1:n-1;
            else s_ct_cursor=s_ct_cursor+1<n?s_ct_cursor+1:0;
            if(s_ct_cursor<s_nr_top)s_nr_top=s_ct_cursor;
            if(s_ct_cursor>=s_nr_top+NR_ROWS)s_nr_top=s_ct_cursor-NR_ROWS+1;
            s_ct_message=NULL;ct_suggest_action_label();DrawMenu();return;
        }
        if((_controlMask&(1u<<3)) && s_nr_top>0){--s_nr_top;DrawMenu();}
        else if((_controlMask&(1u<<4)) && s_nr_top<max_top){++s_nr_top;DrawMenu();}
        return;
    }
}
/* Button action (WORLD -> regions screen). Opens the viewer at rank 1. */
void Expanded_NationRankingOpen(void)
{
    if(World_Current()!=WORLD_2627 || !ExpFifa_Active())return;
    s_nr_top=0;s_nr_open=1;
    ShowMenu(_expandedNationRankingMenu);
    s_nr_open=0;
}
/* Button of the competitions screen of a country with a club ranking. */
void Expanded_ClubRankingOpen(uint8_t country)
{
    const ExpCePublicRanking *p;
    uint32_t i,k;
    int j;
    if(s_nr_open)return;
    p=ExpCe_Ranking(ExpandedUniversal_CarRegistry(),country);
    if(!p)return;
    s_nstates=0;
    for(k=0u;k<p->nstates;++k){
        uint32_t sum=0u;
        for(i=0u;i<p->n;++i)if(!strcmp(p->rows[i].uf,p->states[k].uf))sum+=p->rows[i].points;
        for(j=s_nstates;j && s_state[j-1].points<sum;--j)s_state[j]=s_state[j-1];
        s_state[j].name=p->states[k].name;s_state[j].points=sum;++s_nstates;
    }
    s_club=p;s_club_states=0;s_nr_top=0;s_nr_open=1;
    ShowMenu(_expandedNationRankingMenu);
    s_nr_open=0;s_club=NULL;
}
/* The WORLD -> regions screen of a 2026/27 career (club or unemployed). */
int Expanded_NationRankingButtonWanted(uint16_t country,uint16_t depth)
{
    return World_Current()==WORLD_2627 && _gameType==4 && ExpFifa_Active() &&
           country==254u && depth==0u;
}

/* Reuse the native ranking list; only explicit CT ADD invokes the OG writer. */
void Expanded_CtSuggestionsOpen(void)
{
    if(_gameType!=4 || !_isNationalSelector || s_nr_open)return;
    if(s_ct_cached && (s_ct_world!=World_Current() || s_ct_nation!=_nationalTeamNationality ||
                       s_ct_nation_team!=_selTeamNumber))Expanded_CtSuggestionsReset();
    int ok=1;
    if(!s_ct_cached && World_Current()==WORLD_2627){
        const uint32_t n=ExpandedUniversalCatalog_RosterCount();
        if(!n)ok=0;
        for(uint32_t i=0;ok && i<n;++i)ok=ct_suggest_team(ExpandedUniversalCatalog_RosterAt(i),1);
    }else if(!s_ct_cached){
        for(int country=0;ok && country<256;++country){
            if(country>=80 && country<=85)continue;
            for(int k=0;ok;++k){
                const TeamDbEntry *e=TeamDb_Entry(country,k);
                if(!e)break;
                ok=ct_suggest_team(&e->team,0);
            }
        }
    }
    if(ok && !s_ct_cached){
        if(s_ct_count>1u)qsort(s_ct_rows,s_ct_count,sizeof *s_ct_rows,ct_suggest_cmp);
        size_t at=0;
        for(unsigned role=0;role<8u;++role){
            s_ct_start[role]=at;
            while(at<s_ct_count && s_ct_rows[at].role==role)++at;
        }
        s_ct_start[8]=at;
        s_ct_world=World_Current();s_ct_nation=_nationalTeamNationality;
        s_ct_nation_team=_selTeamNumber;s_ct_cached=1;
    }
    if(ok){
        ct_suggest_refresh_called();
        s_ct_role=0;s_nr_top=0;s_ct_cursor=0;s_ct_message=NULL;s_ct_suggest=1;s_nr_open=1;
        ShowMenu(_expandedNationRankingMenu);
        s_nr_open=0;s_ct_suggest=0;
    }else{
        extern void ShowErrorMenu(uint8_t *);
        static uint8_t error[]="PLAYER DATA UNAVAILABLE";
        Expanded_CtSuggestionsReset();
        ShowErrorMenu(error);
    }
}
