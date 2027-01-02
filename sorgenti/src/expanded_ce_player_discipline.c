/* v00.13.359 player discipline per competition edition: see header. */
#include "expanded_ce_player_discipline.h"
#include "expanded_quick_match.h"
#include "expanded_player_identity.h"
#include "expanded_recent_set.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct PdRec {
    ExpPdKey k;
    uint8_t yellows, susp_y, susp_r;
} PdRec;
static PdRec *s_rec;
static uint32_t s_n, s_cap;
/* journal of the latest events (undo after a failed durable save, idempotence) */
#define PD_JOURNAL 256u
typedef struct PdJ { uint64_t event_id; uint32_t team; uint8_t kind; int32_t idx; PdRec before; } PdJ;
/* v00.13.376 ring journal (O(1) push/pop, the oldest entry is overwritten
 * exactly as the former memmove dropped it) and O(1) applied-event set */
#define PD_JCAP (PD_JOURNAL * 8u)
static PdJ s_j[PD_JCAP];
static uint32_t s_jn,s_jhead;
static RecentSet s_done;

/* v00.13.376 derived index (edition, team) -> records (RG-CE-FORWARD-PERF):
 * hash heads + per-record next links; rebuilt whenever the record array is
 * replaced or shrinks, extended on every append. Readers per match no longer
 * scan every record of every competition. */
static uint32_t *s_ix_head,s_ix_cap,s_ix_n;   /* head: record+1, 0 empty */
static uint32_t *s_ix_next;                   /* per record: next record+1 */
static uint32_t ix_hash(uint32_t c,int32_t s,uint16_t q,uint32_t team)
{
    uint64_t h=UINT64_C(14695981039346656037);
    const uint32_t v[4]={c,(uint32_t)s,q,team};
    unsigned i;
    for(i=0;i<sizeof v;++i){h^=((const uint8_t *)v)[i];h*=UINT64_C(1099511628211);}
    return (uint32_t)(h^(h>>32));
}
static void ix_free(void){free(s_ix_head);free(s_ix_next);s_ix_head=s_ix_next=NULL;s_ix_cap=s_ix_n=0u;}
static int ix_rebuild(void)
{
    uint32_t cap=256u,i;
    ix_free();
    while(cap<s_n*2u+2u)cap*=2u;
    s_ix_head=(uint32_t *)calloc(cap,sizeof *s_ix_head);
    s_ix_next=(uint32_t *)calloc(s_cap?s_cap:1u,sizeof *s_ix_next);
    if(!s_ix_head || !s_ix_next){ix_free();return 0;}
    s_ix_cap=cap;
    for(i=0;i<s_n;++i) {
        const uint32_t b=ix_hash(s_rec[i].k.competition,s_rec[i].k.start_day,s_rec[i].k.sequence,s_rec[i].k.team)&(cap-1u);
        s_ix_next[i]=s_ix_head[b];s_ix_head[b]=i+1u;
    }
    s_ix_n=s_n;
    return 1;
}
/* first record+1 of the bucket of (edition, team); callers re-check the key */
static uint32_t ix_first(uint32_t c,int32_t s,uint16_t q,uint32_t team)
{
    if(s_ix_n!=s_n && !ix_rebuild())return 0u;
    if(!s_ix_cap)return 0u;
    return s_ix_head[ix_hash(c,s,q,team)&(s_ix_cap-1u)];
}
void ExpPd_Reset(void)
{
    free(s_rec);s_rec=NULL;s_n=s_cap=0u;s_jn=0u;s_jhead=0u;rs_reset(&s_done);
    ix_free();
}
uint32_t ExpPd_Count(void){return s_n;}
static int same_ed(const ExpPdKey *k,uint32_t c,int32_t s,uint16_t q)
{return k->competition==c && k->start_day==s && k->sequence==q;}
static int find(uint32_t c,int32_t s,uint16_t q,uint32_t team,uint32_t player)
{
    uint32_t i=ix_first(c,s,q,team);
    if(s_ix_cap || !s_n) {
        for(;i;i=s_ix_next[i-1u])
            if(same_ed(&s_rec[i-1u].k,c,s,q) && s_rec[i-1u].k.team==team && s_rec[i-1u].k.player==player)return (int)(i-1u);
        return -1;
    }
    for(i=0;i<s_n;++i)   /* index unavailable (memory): the original scan */
        if(same_ed(&s_rec[i].k,c,s,q) && s_rec[i].k.team==team && s_rec[i].k.player==player)return (int)i;
    return -1;
}
static int add(uint32_t c,int32_t s,uint16_t q,uint32_t team,uint32_t player)
{
    if(s_n==s_cap) {
        const uint32_t nc=s_cap?s_cap*2u:64u;
        PdRec *nr=(PdRec *)realloc(s_rec,nc*sizeof *nr);
        if(!nr)return -1;
        s_rec=nr;s_cap=nc;
    }
    memset(&s_rec[s_n],0,sizeof s_rec[s_n]);
    s_rec[s_n].k.competition=c;s_rec[s_n].k.start_day=s;s_rec[s_n].k.sequence=q;
    s_rec[s_n].k.team=team;s_rec[s_n].k.player=player;
    if(s_ix_cap && s_ix_n==s_n && (s_n+1u)*2u+2u<=s_ix_cap) {   /* append to the index */
        uint32_t *nn=(uint32_t *)realloc(s_ix_next,(size_t)s_cap*sizeof *nn);
        if(nn) {
            const uint32_t b=ix_hash(c,s,q,team)&(s_ix_cap-1u);
            s_ix_next=nn;s_ix_next[s_n]=s_ix_head[b];s_ix_head[b]=s_n+1u;++s_ix_n;
        }
    }
    return (int)s_n++;
}
static int done(uint64_t ev,uint32_t team,uint8_t kind){return rs_has(&s_done,ev,team,kind);}
static void mark(uint64_t ev,uint32_t team,uint8_t kind){rs_add(&s_done,ev,team,kind);}
static void journal(uint64_t ev,uint32_t team,uint8_t kind,int32_t idx,const PdRec *before)
{
    PdJ *j=&s_j[s_jhead];
    j->event_id=ev;j->team=team;j->kind=kind;j->idx=idx;
    if(before)j->before=*before;else memset(&j->before,0,sizeof j->before);
    s_jhead=(s_jhead+1u)%PD_JCAP;
    if(s_jn<PD_JCAP)++s_jn;
}
/* number of new yellow-accumulation suspensions when the count goes a -> b */
static uint8_t crossed(const ExpPdRules *r,uint8_t a,uint8_t b)
{
    uint8_t n=0,v,t;
    for(v=(uint8_t)(a+1u);v<=b && v;++v) {
        int hit=0;
        for(t=0;t<r->nthr;++t)
            if(r->thr[t]==v && (!r->cut[t] || r->match<=r->cut[t]))hit=r->ban[t]?r->ban[t]:1;
        if(!hit && r->each_after && v>r->each_after)hit=1;
        n=(uint8_t)(n+hit);
    }
    return n;
}
uint8_t ExpPd_Tick(uint32_t c,int32_t s,uint16_t q,uint64_t ev,uint32_t team)
{
    int ix=find(c,s,q,team,UINT32_C(0xFFFFFFFF));
    PdRec before;
    if(ix<0 && (ix=add(c,s,q,team,UINT32_C(0xFFFFFFFF)))<0)return 0u;
    if(done(ev,team,3u))return s_rec[ix].yellows;
    before=s_rec[ix];journal(ev,team,3u,ix,&before);
    if(s_rec[ix].yellows<255u)++s_rec[ix].yellows;
    mark(ev,team,3u);
    return s_rec[ix].yellows;
}
int ExpPd_RecordCards(uint32_t c,int32_t s,uint16_t q,uint64_t ev,uint32_t team,
                      const ExpPdCard *cards,uint32_t n,uint8_t side,const ExpPdRules *rules)
{
    uint32_t i;
    if(!rules || done(ev,team,1u))return 0;
    for(i=0;i<n;++i) {
        int ix;
        PdRec before;
        if(cards[i].side!=side || (!cards[i].yellow && !cards[i].red))continue;
        const int shared=cards[i].red && rules->pool;
        const uint32_t rc=shared?rules->pool:c;
        const int32_t rs=shared?0:s;
        const uint16_t rq=shared?0u:q;
        ix=find(rc,rs,rq,team,cards[i].player);
        if(ix<0){if((ix=add(rc,rs,rq,team,cards[i].player))<0)return 0;journal(ev,team,1u,ix,NULL);}
        else {before=s_rec[ix];journal(ev,team,1u,ix,&before);}
        if(cards[i].red) {
            /* a dismissal: red suspension; the yellow(s) of the dismissal are not counted */
            uint8_t m=rules->red_matches?rules->red_matches:1u;
            if(cards[i].red==2u && rules->red_direct)m=rules->red_direct;
            s_rec[ix].susp_r=(uint8_t)(s_rec[ix].susp_r+m);
        } else {
            const uint8_t a=s_rec[ix].yellows,b=(uint8_t)(a+cards[i].yellow);
            s_rec[ix].yellows=b;
            s_rec[ix].susp_y=(uint8_t)(s_rec[ix].susp_y+crossed(rules,a,b));
        }
    }
    mark(ev,team,1u);
    return 1;
}
/* records of (edition, team) in ascending record order (= the original scan order) */
static uint32_t team_records(uint32_t c,int32_t s,uint16_t q,uint32_t team,uint32_t *out,uint32_t cap)
{
    uint32_t i=ix_first(c,s,q,team),n=0u;
    if(s_ix_cap || !s_n) {
        for(;i && n<cap;i=s_ix_next[i-1u])
            if(same_ed(&s_rec[i-1u].k,c,s,q) && s_rec[i-1u].k.team==team)out[n++]=i-1u;
        {   uint32_t a,b;   /* bucket order is newest first: restore ascending order */
            for(a=1u;a<n;++a){const uint32_t x=out[a];b=a;while(b && out[b-1u]>x){out[b]=out[b-1u];--b;}out[b]=x;}
        }
        return n;
    }
    for(i=0;i<s_n && n<cap;++i)if(same_ed(&s_rec[i].k,c,s,q) && s_rec[i].k.team==team)out[n++]=i;
    return n;
}
uint32_t ExpPd_Suspended(uint32_t c,int32_t s,uint16_t q,uint32_t team,uint32_t *players,uint32_t cap)
{
    uint32_t rec[256],i,m,n=0;
    m=team_records(c,s,q,team,rec,256u);
    for(i=0;i<m && n<cap;++i)
        if(s_rec[rec[i]].susp_y || s_rec[rec[i]].susp_r)players[n++]=s_rec[rec[i]].k.player;
    return n;
}
static int serve(uint32_t c,int32_t s,uint16_t q,uint32_t pool,uint64_t ev,uint32_t team,uint8_t kind)
{
    uint32_t i;
    uint32_t rec[256],m,z;
    if(done(ev,team,kind))return 0;
    m=team_records(c,s,q,team,rec,256u);
    for(z=0;z<m;++z) {
        PdRec before;
        i=rec[z];
        if(!same_ed(&s_rec[i].k,c,s,q) || s_rec[i].k.team!=team || (!s_rec[i].susp_y && !s_rec[i].susp_r))continue;
        if(pool) {
            const int p=find(pool,0,0u,team,s_rec[i].k.player);
            if(p>=0 && s_rec[p].susp_r)continue;
        }
        before=s_rec[i];journal(ev,team,kind,(int32_t)i,&before);
        if(s_rec[i].susp_r)--s_rec[i].susp_r;   /* the dismissal suspension first */
        else --s_rec[i].susp_y;
    }
    mark(ev,team,kind);
    return 1;
}
int ExpPd_Serve(uint32_t c,int32_t s,uint16_t q,uint64_t ev,uint32_t team)
{
    return serve(c,s,q,0u,ev,team,2u);
}
int ExpPd_ServePooled(uint32_t c,int32_t s,uint16_t q,uint32_t pool,uint64_t ev,uint32_t team)
{
    /* the edition first: it must see the shared dismissals still pending */
    const int a=serve(c,s,q,pool,ev,team,2u);
    if(pool)(void)serve(pool,0,0u,0u,ev,team,4u);
    return a;
}
void ExpPd_Boundary(uint32_t c,int32_t s,uint16_t q,int clear_y,int clear_sy)
{
    uint32_t i;
    for(i=0;i<s_n;++i) {
        if(!same_ed(&s_rec[i].k,c,s,q))continue;
        if(clear_y)s_rec[i].yellows=0u;
        if(clear_sy)s_rec[i].susp_y=0u;     /* never the red suspension */
    }
}
int ExpPd_Get(uint32_t c,int32_t s,uint16_t q,uint32_t team,uint32_t player,
              uint8_t *y,uint8_t *sy,uint8_t *sr)
{
    const int ix=find(c,s,q,team,player);
    if(ix<0)return 0;
    if(y)*y=s_rec[ix].yellows;
    if(sy)*sy=s_rec[ix].susp_y;
    if(sr)*sr=s_rec[ix].susp_r;
    return 1;
}
void ExpPd_UndoEvent(uint64_t ev)
{
    uint32_t i;
    int created_max=-1;
    while(s_jn && s_j[(s_jhead+PD_JCAP-1u)%PD_JCAP].event_id==ev) {
        PdJ *j;
        s_jhead=(s_jhead+PD_JCAP-1u)%PD_JCAP;--s_jn;
        j=&s_j[s_jhead];
        if(j->before.k.competition)s_rec[j->idx]=j->before;
        else if(j->idx>created_max)created_max=j->idx;
    }
    if(created_max>=0 && (uint32_t)created_max+1u==s_n) {   /* records created by this event (at the end) */
        while(s_n && s_rec[s_n-1u].yellows==0u && s_rec[s_n-1u].susp_y==0u && s_rec[s_n-1u].susp_r==0u)--s_n;
        ix_free();   /* shrunk: the index is rebuilt on the next read */
    }
    (void)i;
    rs_remove_event(&s_done,ev);
}
void ExpPd_Totals(uint32_t c,int32_t s,uint16_t q,uint32_t *y,uint32_t *sy,uint32_t *sr)
{
    uint32_t i,a=0,b=0,d=0;
    for(i=0;i<s_n;++i)if(same_ed(&s_rec[i].k,c,s,q)){a+=s_rec[i].yellows;b+=s_rec[i].susp_y;d+=s_rec[i].susp_r;}
    if(y)*y=a;
    if(sy)*sy=b;
    if(sr)*sr=d;
}
/* Transfer agreements share the atomic CAR transaction, with their own version. */
#include "expanded_transfer_agreements.h"

static ExpandedTransferAgreement *agreements;
static size_t agreementCount, agreementCapacity;
static size_t pendingByBuyer[UINT16_MAX];
static int32_t nextArrival = INT32_MAX;
static int32_t nextLoanEnd = INT32_MAX;

int32_t ExpTransfer_NextLoanEnd(void)
{
    return nextLoanEnd;
}

static int activeLoan(const ExpandedTransferAgreement *a)
{
    return a->loan.kind && a->completed_day >= 0 && !a->loan.resolution;
}

static void refreshLoanEnd(void)
{
    nextLoanEnd = INT32_MAX;
    for (size_t i = 0; i < agreementCount; i++)
        if (activeLoan(&agreements[i]) && agreements[i].loan.end_day < nextLoanEnd)
            nextLoanEnd = agreements[i].loan.end_day;
}

int32_t ExpTransfer_NextArrival(void)
{
    return nextArrival;
}
static int32_t clubBalances[UINT16_MAX];
static uint8_t clubBalancePresent[UINT16_MAX];
static unsigned clubBalanceCount;
static uint32_t listedPlayers[UINT16_MAX];
static unsigned listingCount;
static uint8_t baseRosterChanged[UINT16_MAX];
static unsigned baseRosterCount;

int ExpTransfer_BaseRosterChanged(uint16_t club)
{
    return club < UINT16_MAX && baseRosterChanged[club];
}

void ExpTransfer_MarkBaseRosterChanged(uint16_t club)
{
    if (club < UINT16_MAX && !baseRosterChanged[club]) {
        baseRosterChanged[club] = 1;
        baseRosterCount++;
    }
}

uint32_t ExpTransfer_ListedPlayer(uint16_t club)
{
    return club < UINT16_MAX ? listedPlayers[club] : 0;
}

void ExpTransfer_SetListedPlayer(uint16_t club, uint32_t player)
{
    if (club == UINT16_MAX)
        return;
    if (player && !listedPlayers[club])
        listingCount++;
    else if (!player && listedPlayers[club])
        listingCount--;
    listedPlayers[club] = player;
}

static ExpAcademyBatch academyBatches[UINT16_MAX];
static unsigned academyBatchCount;

int ExpAcademy_SetBatch(uint16_t club, ExpAcademyBatch batch)
{
    if (club == UINT16_MAX || !batch.seed || batch.closes < 0 ||
        batch.count < 1 || batch.count > 8 || batch.used_mask >= (1u << batch.count))
        return 0;
    if (!academyBatches[club].seed)
        academyBatchCount++;
    academyBatches[club] = batch;
    return 1;
}

int ExpAcademy_OpenBatch(uint16_t club, int32_t today, ExpAcademyBatch *batch)
{
    if (club == UINT16_MAX || today < 0 || !batch || !academyBatches[club].seed ||
        today > academyBatches[club].closes)
        return 0;
    *batch = academyBatches[club];
    return 1;
}

int ExpTransfer_HasSaveData(void)
{
    return agreementCount != 0 || clubBalanceCount != 0 || listingCount != 0 || baseRosterCount != 0 || academyBatchCount != 0;
}

int ExpTransfer_GetClubBalance(uint16_t club, int32_t *balance)
{
    if (club == UINT16_MAX || !balance || !clubBalancePresent[club])
        return 0;
    *balance = clubBalances[club];
    return 1;
}

void ExpTransfer_SetClubBalance(uint16_t club, int32_t balance)
{
    if (club == UINT16_MAX)
        return;
    if (!clubBalancePresent[club]) {
        clubBalancePresent[club] = 1;
        clubBalanceCount++;
    }
    clubBalances[club] = balance;
}

size_t ExpTransfer_Count(void) { return agreementCount; }

const ExpandedTransferAgreement *ExpTransfer_At(size_t index)
{
    return index < agreementCount ? &agreements[index] : NULL;
}

static int validLoanTerms(const ExpandedTransferAgreement *a)
{
    const ExpTransferLoanTerms *loan = &a->loan;
    if (loan->kind == EXP_LOAN_NONE)
        return !loan->condition && !loan->option_exercised && !loan->end_day &&
               !loan->competition && !loan->threshold && !loan->buyout &&
               !loan->resolution && !loan->resolved_day;
    if (loan->kind > EXP_LOAN_OBLIGATION || loan->condition > EXP_LOAN_POSITION ||
        loan->option_exercised > 1 || loan->end_day <= a->arrival_day)
        return 0;
    if (loan->resolution > EXP_LOAN_RETIRED ||
        (loan->resolution && (a->completed_day < 0 || loan->resolved_day < loan->end_day)) ||
        (!loan->resolution && loan->resolved_day))
        return 0;
    if (loan->kind != EXP_LOAN_OPTION && loan->option_exercised)
        return 0;
    if (loan->kind == EXP_LOAN_STRAIGHT && loan->buyout)
        return 0;
    if (loan->condition == EXP_LOAN_ALWAYS)
        return !loan->competition && !loan->threshold;
    return loan->kind == EXP_LOAN_OBLIGATION && loan->threshold &&
           ((loan->condition < EXP_LOAN_TROPHIES) || loan->competition);
}

ExpTransferLoanOutcome ExpTransfer_ResolveLoan(const ExpandedTransferAgreement *agreement,
                                                int32_t today, int known, uint32_t value)
{
    if (!agreement || agreement->completed_day < 0 ||
        agreement->loan.kind == EXP_LOAN_NONE || agreement->loan.resolution ||
        today < agreement->loan.end_day)
        return EXP_LOAN_WAIT;
    const ExpTransferLoanTerms *loan = &agreement->loan;
    if (loan->kind == EXP_LOAN_STRAIGHT)
        return EXP_LOAN_RETURN;
    if (loan->kind == EXP_LOAN_OPTION)
        return loan->option_exercised ? EXP_LOAN_BUYOUT : EXP_LOAN_RETURN;
    if (loan->condition == EXP_LOAN_ALWAYS)
        return EXP_LOAN_BUYOUT;
    if (!known)
        return EXP_LOAN_WAIT;
    if (loan->condition == EXP_LOAN_POSITION)
        return value && value <= loan->threshold ? EXP_LOAN_BUYOUT : EXP_LOAN_RETURN;
    return value >= loan->threshold ? EXP_LOAN_BUYOUT : EXP_LOAN_RETURN;
}

static int validAgreement(ExpandedTransferAgreement a)
{
    return validLoanTerms(&a) && a.player && a.seller != a.buyer && a.seller != UINT16_MAX &&
           a.buyer != UINT16_MAX && a.signed_day >= 0 &&
           a.arrival_day >= a.signed_day &&
           (a.completed_day == -1 || a.completed_day >= a.arrival_day);
}

static int addAgreement(ExpandedTransferAgreement agreement)
{
    if (!validAgreement(agreement))
        return 0;
    for (size_t i = 0; i < agreementCount; i++)
        if (agreements[i].player == agreement.player &&
            (agreements[i].completed_day == -1 || activeLoan(&agreements[i])))
            return 0;
    if (agreementCount == agreementCapacity) {
        if (agreementCapacity > SIZE_MAX / 2 / sizeof *agreements)
            return 0;
        size_t capacity = agreementCapacity ? agreementCapacity * 2 : 16;
        ExpandedTransferAgreement *next = realloc(agreements, capacity * sizeof *next);
        if (!next)
            return 0;
        agreements = next;
        agreementCapacity = capacity;
    }
    agreements[agreementCount++] = agreement;
    if (agreement.completed_day == -1) {
        pendingByBuyer[agreement.buyer]++;
        if (agreement.arrival_day < nextArrival)
            nextArrival = agreement.arrival_day;
    }
    return 1;
}

int ExpTransfer_HasUnreservedSlot(uint16_t club, unsigned occupied)
{
    return occupied < EXP_TRANSFER_ROSTER_LIMIT &&
        ExpTransfer_PendingArrivals(club) < EXP_TRANSFER_ROSTER_LIMIT - occupied;
}

size_t ExpTransfer_PendingArrivals(uint16_t buyer)
{
    return buyer < UINT16_MAX ? pendingByBuyer[buyer] : 0;
}

int ExpTransfer_Add(ExpandedTransferAgreement agreement)
{
    return agreement.completed_day >= 0 && addAgreement(agreement);
}

int ExpTransfer_AddPending(ExpandedTransferAgreement agreement, unsigned occupied)
{
    if (agreement.completed_day != -1 || !ExpTransfer_HasUnreservedSlot(agreement.buyer, occupied))
        return 0;
    return addAgreement(agreement);
}

int ExpTransfer_SignPurchase(ExpandedTransferAgreement agreement, unsigned occupied,
                             int32_t buyerBalance, int32_t sellerBalance)
{
    if (buyerBalance < 0 || agreement.fee > (uint32_t)buyerBalance ||
        (int64_t)sellerBalance + agreement.fee > INT32_MAX ||
        !ExpTransfer_AddPending(agreement, occupied))
        return 0;

    ExpTransfer_SetClubBalance(agreement.buyer, buyerBalance - (int32_t)agreement.fee);
    ExpTransfer_SetClubBalance(agreement.seller, sellerBalance + (int32_t)agreement.fee);
    return 1;
}

static int loanHasStatCondition(const ExpTransferLoanTerms *loan)
{
    return loan->condition == EXP_LOAN_APPEARANCES || loan->condition == EXP_LOAN_GOALS;
}

static uint32_t loanStat(const ExpandedTransferAgreement *a)
{
    uint32_t appearances, goals;
    ExpPid_Stats(a->player, a->loan.competition, EXP_PID_KIND_CLUB, &appearances, &goals);
    return a->loan.condition == EXP_LOAN_APPEARANCES ? appearances : goals;
}

int ExpTransfer_LoanStatAtExpiry(size_t index, int32_t day, uint32_t *value)
{
    if (index >= agreementCount || !value)
        return 0;
    ExpandedTransferAgreement *a = &agreements[index];
    ExpTransferLoanTerms *loan = &a->loan;
    if (!activeLoan(a) || !loanHasStatCondition(loan) || !loan->stat_snapshots || day < loan->end_day)
        return 0;
    if (loan->stat_snapshots == 1) {
        loan->stat_at_expiry = loanStat(a);
        loan->stat_snapshots = 2;
    }
    *value = loan->stat_at_expiry >= loan->stat_at_arrival ?
        loan->stat_at_expiry - loan->stat_at_arrival : 0;
    return 1;
}

int ExpTransfer_CompletePurchase(size_t index, int32_t day)
{
    if (index >= agreementCount || agreements[index].completed_day != -1 ||
        day < agreements[index].arrival_day)
        return 0;

    agreements[index].completed_day = day;
    if (loanHasStatCondition(&agreements[index].loan)) {
        agreements[index].loan.stat_at_arrival = loanStat(&agreements[index]);
        agreements[index].loan.stat_snapshots = 1;
    }
    pendingByBuyer[agreements[index].buyer]--;
    if (activeLoan(&agreements[index])) {
        pendingByBuyer[agreements[index].seller]++;
        if (agreements[index].loan.end_day < nextLoanEnd)
            nextLoanEnd = agreements[index].loan.end_day;
    }
    if (agreements[index].arrival_day == nextArrival) {
        nextArrival = INT32_MAX;
        for (size_t i = 0; i < agreementCount; i++)
            if (agreements[i].completed_day == -1 && agreements[i].arrival_day < nextArrival)
                nextArrival = agreements[i].arrival_day;
    }
    return 1;
}

int ExpTransfer_ExerciseOption(size_t index, uint16_t borrower, int32_t day)
{
    if (index >= agreementCount)
        return 0;
    ExpandedTransferAgreement *a = &agreements[index];
    if (!activeLoan(a) || a->buyer != borrower || a->loan.kind != EXP_LOAN_OPTION ||
        day < a->completed_day || day > a->loan.end_day)
        return 0;
    a->loan.option_exercised = 1;
    return 1;
}

int ExpTransfer_CompleteLoan(size_t index, int32_t day, ExpTransferLoanOutcome outcome)
{
    if (index >= agreementCount)
        return 0;
    ExpandedTransferAgreement *a = &agreements[index];
    if (!activeLoan(a) || day < a->loan.end_day ||
        (outcome < EXP_LOAN_RETURN || outcome > EXP_LOAN_RETIRED))
        return 0;
    a->loan.resolution = (uint8_t)outcome;
    a->loan.resolved_day = day;
    pendingByBuyer[a->seller]--;
    refreshLoanEnd();
    return 1;
}

void ExpTransfer_PruneHistory(int32_t first_day)
{
    size_t kept = 0;
    for (size_t i = 0; i < agreementCount; i++) {
        const int32_t completed = agreements[i].completed_day;
        if (completed == -1 || completed >= first_day || activeLoan(&agreements[i]) ||
            agreements[i].loan.resolved_day >= first_day)
            agreements[kept++] = agreements[i];
    }
    agreementCount = kept;
}

void ExpTransfer_Reset(void)
{
    free(agreements);
    agreements = NULL;
    agreementCount = agreementCapacity = 0;
    memset(pendingByBuyer, 0, sizeof pendingByBuyer);
    nextArrival = INT32_MAX;
    nextLoanEnd = INT32_MAX;
    memset(clubBalancePresent, 0, sizeof clubBalancePresent);
    clubBalanceCount = 0;
    memset(listedPlayers, 0, sizeof listedPlayers);
    listingCount = 0;
    memset(baseRosterChanged, 0, sizeof baseRosterChanged);
    baseRosterCount = 0;
    memset(academyBatches, 0, sizeof academyBatches);
    academyBatchCount = 0;
}

int ExpTransfer_AppendSave(char **text)
{
    if (!ExpTransfer_HasSaveData())
        return 1;
    const size_t length = strlen(*text);
    if (length > SIZE_MAX - 32 || agreementCount > (SIZE_MAX - length - 32) / 192)
        return 0;
    size_t capacity = length + 32 + agreementCount * 192;
    const size_t extra = 72 + ((size_t)clubBalanceCount + listingCount) * 20 + (size_t)baseRosterCount * 8 + (size_t)academyBatchCount * 48;
    if (capacity > SIZE_MAX - extra)
        return 0;
    capacity += extra;
    char *next = realloc(*text, capacity);
    if (!next)
        return 0;
    *text = next;
    size_t used = length + (size_t)snprintf(next + length, capacity - length,
                                           "TM01;%zu;", agreementCount);
    for (size_t i = 0; i < agreementCount; i++) {
        const ExpandedTransferAgreement *a = &agreements[i];
        used += (size_t)snprintf(next + used, capacity - used,
            "%lu,%u,%u,%lu,%ld,%ld,%ld;",
            (unsigned long)a->player, (unsigned)a->seller, (unsigned)a->buyer,
            (unsigned long)a->fee, (long)a->signed_day,
            (long)a->arrival_day, (long)a->completed_day);
        if (a->loan.kind) {
            used += (size_t)snprintf(next + used, capacity - used, "T%u,%u,%u,%ld,%lu,%lu,%lu;",
                (unsigned)a->loan.kind, (unsigned)a->loan.condition,
                (unsigned)a->loan.option_exercised, (long)a->loan.end_day,
                (unsigned long)a->loan.buyout, (unsigned long)a->loan.competition,
                (unsigned long)a->loan.threshold);
            if (a->loan.stat_snapshots)
                used += (size_t)snprintf(next + used, capacity - used, "S%u,%lu,%lu;",
                    (unsigned)a->loan.stat_snapshots, (unsigned long)a->loan.stat_at_arrival,
                    (unsigned long)a->loan.stat_at_expiry);
            if (a->loan.resolution)
                used += (size_t)snprintf(next + used, capacity - used, "F%u,%ld;",
                    (unsigned)a->loan.resolution, (long)a->loan.resolved_day);
        }
    }
    if (clubBalanceCount) {
        used += (size_t)snprintf(next + used, capacity - used, "B%u;", clubBalanceCount);
        for (unsigned club = 0; club < UINT16_MAX; club++) {
            if (clubBalancePresent[club])
                used += (size_t)snprintf(next + used, capacity - used, "%u,%ld;",
                                         club, (long)clubBalances[club]);
        }
    }
    if (listingCount) {
        used += (size_t)snprintf(next + used, capacity - used, "L%u;", listingCount);
        for (unsigned club = 0; club < UINT16_MAX; club++) {
            if (listedPlayers[club])
                used += (size_t)snprintf(next + used, capacity - used, "%u,%lu;",
                                         club, (unsigned long)listedPlayers[club]);
        }
    }
    if (baseRosterCount) {
        used += (size_t)snprintf(next + used, capacity - used, "R%u;", baseRosterCount);
        for (unsigned club = 0; club < UINT16_MAX; club++)
            if (baseRosterChanged[club])
                used += (size_t)snprintf(next + used, capacity - used, "%u;", club);
    }
    if (academyBatchCount) {
        used += (size_t)snprintf(next + used, capacity - used, "Y%u;", academyBatchCount);
        for (unsigned club = 0; club < UINT16_MAX; club++) {
            const ExpAcademyBatch *batch = &academyBatches[club];
            if (batch->seed)
                used += (size_t)snprintf(next + used, capacity - used, "%u,%lu,%ld,%u,%u;",
                    club, (unsigned long)batch->seed, (long)batch->closes,
                    (unsigned)batch->count, (unsigned)batch->used_mask);
        }
    }
    return 1;
}

static int readAcademyBatches(const char *text, int restore)
{
    if (!*text)
        return 1;
    unsigned count, previous = 0;
    int used = 0;
    if (sscanf(text, "Y%u;%n", &count, &used) != 1 || !used || count > UINT16_MAX)
        return 0;
    text += used;
    for (unsigned i = 0; i < count; i++) {
        unsigned club, candidates, mask;
        unsigned long seed;
        long closes;
        used = 0;
        if (sscanf(text, "%u,%lu,%ld,%u,%u;%n", &club, &seed, &closes, &candidates,
                   &mask, &used) != 5 || !used || club >= UINT16_MAX ||
            (i && club <= previous) || !seed || seed > UINT32_MAX ||
            closes < 0 || closes > INT32_MAX || candidates < 1 || candidates > 8 ||
            mask >= (1u << candidates))
            return 0;
        if (restore)
            ExpAcademy_SetBatch((uint16_t)club, (ExpAcademyBatch){
                (uint32_t)seed, (int32_t)closes, (uint8_t)candidates, (uint8_t)mask});
        previous = club;
        text += used;
    }
    return !*text;
}

static int readChangedRosters(const char *text, int restore)
{
    if (*text != 'R')
        return readAcademyBatches(text, restore);
    unsigned count, previous = 0;
    int used = 0;
    if (sscanf(text, "R%u;%n", &count, &used) != 1 || !used || count > UINT16_MAX)
        return 0;
    text += used;
    for (unsigned i = 0; i < count; i++) {
        unsigned club;
        used = 0;
        if (sscanf(text, "%u;%n", &club, &used) != 1 || !used ||
            club >= UINT16_MAX || (i && club <= previous))
            return 0;
        if (restore)
            ExpTransfer_MarkBaseRosterChanged((uint16_t)club);
        previous = club;
        text += used;
    }
    return readAcademyBatches(text, restore);
}

static int readListings(const char *text, int restore)
{
    if (*text != 'L')
        return readChangedRosters(text, restore);
    unsigned count;
    int used = 0;
    if (sscanf(text, "L%u;%n", &count, &used) != 1 || !used || count > UINT16_MAX)
        return 0;
    text += used;
    unsigned previous = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned club;
        unsigned long player;
        used = 0;
        if (sscanf(text, "%u,%lu;%n", &club, &player, &used) != 2 || !used ||
            club >= UINT16_MAX || (i && club <= previous) || !player || player > UINT32_MAX)
            return 0;
        if (restore)
            ExpTransfer_SetListedPlayer((uint16_t)club, (uint32_t)player);
        previous = club;
        text += used;
    }
    return readChangedRosters(text, restore);
}

static int readClubBalances(const char *text, int restore)
{
    if (*text != 'B')
        return readListings(text, restore);
    unsigned count;
    int used = 0;
    if (sscanf(text, "B%u;%n", &count, &used) != 1 || !used || count > UINT16_MAX)
        return 0;
    text += used;
    unsigned previous = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned club;
        long balance;
        used = 0;
        if (sscanf(text, "%u,%ld;%n", &club, &balance, &used) != 2 || !used ||
            club >= UINT16_MAX || (i && club <= previous) ||
            balance < INT32_MIN || balance > INT32_MAX)
            return 0;
        if (restore)
            ExpTransfer_SetClubBalance((uint16_t)club, (int32_t)balance);
        previous = club;
        text += used;
    }
    return readListings(text, restore);
}

int ExpTransfer_ReadSave(const char *tail, int restore)
{
    unsigned count;
    int used = 0;
    if (!tail) {
        if (restore)
            ExpTransfer_Reset();
        return 1;
    }
    if (sscanf(tail, "TM01;%u;%n", &count, &used) != 1 || !used ||
        count > strlen(tail + used) / 14)
        return 0;
    tail += used;
    ExpandedTransferAgreement *rows = count ? calloc(count, sizeof *rows) : NULL;
    if (count && !rows)
        return 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned long player, fee;
        unsigned seller, buyer;
        long signedDay, arrivalDay, completedDay;
        used = 0;
        if (sscanf(tail, "%lu,%u,%u,%lu,%ld,%ld,%ld;%n",
                   &player, &seller, &buyer, &fee, &signedDay, &arrivalDay,
                   &completedDay, &used) != 7 || !used ||
            player > UINT32_MAX || fee > UINT32_MAX || seller >= UINT16_MAX ||
            buyer >= UINT16_MAX || signedDay < 0 || signedDay > INT32_MAX ||
            arrivalDay < 0 || arrivalDay > INT32_MAX ||
            completedDay < -1 || completedDay > INT32_MAX) {
            free(rows);
            return 0;
        }
        rows[i] = (ExpandedTransferAgreement){
            (uint32_t)player, (uint16_t)seller, (uint16_t)buyer, (uint32_t)fee,
            (int32_t)signedDay, (int32_t)arrivalDay, (int32_t)completedDay, {0}
        };
        tail += used;
        if (*tail == 'T') {
            unsigned kind, condition, exercised;
            unsigned long buyout, competition, threshold;
            long endDay;
            used = 0;
            if (sscanf(tail,"T%u,%u,%u,%ld,%lu,%lu,%lu;%n",
                       &kind,&condition,&exercised,&endDay,&buyout,&competition,&threshold,&used) != 7 ||
                !used || !kind || kind > EXP_LOAN_OBLIGATION || condition > EXP_LOAN_POSITION ||
                exercised > 1 || endDay < 0 || endDay > INT32_MAX ||
                buyout > UINT32_MAX || competition > UINT32_MAX || threshold > UINT32_MAX) {
                free(rows);
                return 0;
            }
            rows[i].loan = (ExpTransferLoanTerms){(int32_t)endDay,(uint32_t)buyout,
                (uint32_t)competition,(uint32_t)threshold,(uint8_t)kind,
                (uint8_t)condition,(uint8_t)exercised,0,0,0,0,0};
            tail += used;
            if (*tail == 'S') {
                unsigned snapshots;
                unsigned long arrival, expiry;
                used = 0;
                if (sscanf(tail,"S%u,%lu,%lu;%n",&snapshots,&arrival,&expiry,&used)!=3 || !used ||
                    !snapshots || snapshots > 2 || arrival > UINT32_MAX || expiry > UINT32_MAX ||
                    (snapshots == 1 && expiry) || rows[i].completed_day < 0 ||
                    !loanHasStatCondition(&rows[i].loan)) {
                    free(rows);
                    return 0;
                }
                rows[i].loan.stat_snapshots = (uint8_t)snapshots;
                rows[i].loan.stat_at_arrival = (uint32_t)arrival;
                rows[i].loan.stat_at_expiry = (uint32_t)expiry;
                tail += used;
            }
            if (*tail == 'F') {
                unsigned outcome;
                long day;
                used = 0;
                if (sscanf(tail,"F%u,%ld;%n",&outcome,&day,&used)!=2 || !used ||
                    outcome < EXP_LOAN_RETURN || outcome > EXP_LOAN_RETIRED ||
                    day < 0 || day > INT32_MAX) {
                    free(rows);
                    return 0;
                }
                rows[i].loan.resolution = (uint8_t)outcome;
                rows[i].loan.resolved_day = (int32_t)day;
                tail += used;
            }
        }
        if (!validAgreement(rows[i])) {
            free(rows);
            return 0;
        }
    }
    if (!readClubBalances(tail, 0)) {
        free(rows);
        return 0;
    }
    if (restore) {
        ExpTransfer_Reset();
        agreements = rows;
        agreementCount = agreementCapacity = count;
        for (size_t i = 0; i < agreementCount; i++) {
            if (activeLoan(&agreements[i]))
                pendingByBuyer[agreements[i].seller]++;
            if (agreements[i].completed_day != -1)
                continue;
            pendingByBuyer[agreements[i].buyer]++;
            if (agreements[i].arrival_day < nextArrival)
                nextArrival = agreements[i].arrival_day;
        }
        refreshLoanEnd();
        (void)readClubBalances(tail, 1);
    } else {
        free(rows);
    }
    return 1;
}

char *ExpPd_Encode(void)
{
    const size_t cap=16u+(size_t)s_n*64u;
    char *t=(char *)malloc(cap);
    size_t o;
    uint32_t i;
    if(!t)return NULL;
    o=(size_t)snprintf(t,cap,"PD01;%u;",(unsigned)s_n);
    for(i=0;i<s_n && o<cap;++i) {
        const PdRec *r=&s_rec[i];
        o+=(size_t)snprintf(t+o,cap-o,"%lu,%ld,%u,%lu,%lu,%u,%u,%u;",(unsigned long)r->k.competition,
            (long)r->k.start_day,(unsigned)r->k.sequence,(unsigned long)r->k.team,(unsigned long)r->k.player,
            (unsigned)r->yellows,(unsigned)r->susp_y,(unsigned)r->susp_r);
    }
    if(o>=cap){free(t);return NULL;}
    if(ExpPid_HasData()) {   /* shared identity/edition coverage in the same section */
        char *pi=ExpPid_Encode(),*pc=ExpPid_ConditionEncode(),*pe=ExpandedQuickCE_EventsEncode();
        char *u;
        if(!pi || !pc || !pe){free(pi);free(pc);free(pe);free(t);return NULL;}
        u=(char *)realloc(t,o+strlen(pi)+strlen(pc)+strlen(pe)+1u);
        if(!u){free(pi);free(pc);free(pe);free(t);return NULL;}
        t=u;memcpy(t+o,pi,strlen(pi));o+=strlen(pi);
        memcpy(t+o,pc,strlen(pc));o+=strlen(pc);
        memcpy(t+o,pe,strlen(pe)+1u);free(pi);free(pc);free(pe);
    }
    if (!ExpTransfer_AppendSave(&t)) { free(t); return NULL; }
    return t;
}
static int parse(const char *t,PdRec **out,uint32_t *n)
{
    unsigned cnt=0,i;
    const char *p;
    PdRec *r=NULL;
    if(!t || strncmp(t,"PD01;",5) || sscanf(t+5,"%u;",&cnt)!=1 || cnt>1000000u)return 0;
    p=strchr(t+5,';');
    if(!p)return 0;
    ++p;
    if(cnt && !(r=(PdRec *)calloc(cnt,sizeof *r)))return 0;
    for(i=0;i<cnt;++i) {
        unsigned long c,team,pl;long s;unsigned q,y,sy,sr;int used=0;
        if(sscanf(p,"%lu,%ld,%u,%lu,%lu,%u,%u,%u;%n",&c,&s,&q,&team,&pl,&y,&sy,&sr,&used)!=8 || !used ||
           q>65535u || pl>0xFFFFFFFFul || y>255u || sy>255u || sr>255u || !c){free(r);return 0;}
        r[i].k.competition=(uint32_t)c;r[i].k.start_day=(int32_t)s;r[i].k.sequence=(uint16_t)q;
        r[i].k.team=(uint32_t)team;r[i].k.player=(uint32_t)pl;
        r[i].yellows=(uint8_t)y;r[i].susp_y=(uint8_t)sy;r[i].susp_r=(uint8_t)sr;
        p+=used;
    }
    if(*p) {   /* v00.13.360 identity + condition + event tails, in any order */
        const char *cur=p;
        while(*cur) {
            const char *end=NULL;
            if(!strncmp(cur,"PI01;",5)||!strncmp(cur,"PI02;",5)) {
                const char *a1=strstr(cur+5,"PC01;"),*a2=strstr(cur+5,"PE01;");
                end=!a1?a2:(!a2?a1:(a1<a2?a1:a2));
                { size_t len=(size_t)((end?end:cur+strlen(cur))-cur);char *tmp=(char *)malloc(len+1u);
                  if(!tmp){free(r);return 0;}memcpy(tmp,cur,len);tmp[len]=0;
                  if(!ExpPid_Validate(tmp)){free(tmp);free(r);return 0;}free(tmp);}
            } else if(!strncmp(cur,"PC01;",5)) {
                const char *e2=strstr(cur+5,"PE01;");const char *e1=strstr(cur+5,"PC01;");
                end=e2&&(!e1||e2<e1)?e2:(e1?e1:NULL);
                if(e1&&(!e2||e1<e2)){free(r);return 0;}
                { size_t len=(size_t)((end?end:cur+strlen(cur))-cur);char *tmp=(char *)malloc(len+1u);
                  if(!tmp){free(r);return 0;}memcpy(tmp,cur,len);tmp[len]=0;
                  if(!ExpPid_ConditionValidate(tmp)){free(tmp);free(r);return 0;}free(tmp);}
            } else if(!strncmp(cur,"PE01;",5)) {
                if(!ExpandedQuickCE_EventsValidate(cur)){free(r);return 0;}
                end=NULL;
            } else { free(r); return 0; }
            if(!end)break;
            cur=end;
        }
    }
    *out=r;*n=cnt;
    return 1;
}
static int parseWithTransfers(const char *text, PdRec **rows, uint32_t *count,
                              char **base, const char **tail)
{
    *base = NULL;
    *tail = text ? strstr(text, "TM01;") : NULL;
    if (!*tail)
        return parse(text, rows, count);
    size_t size = (size_t)(*tail - text);
    *base = malloc(size + 1);
    if (!*base)
        return 0;
    memcpy(*base, text, size);
    (*base)[size] = 0;
    return parse(*base, rows, count);
}

int ExpPd_Validate(const char *text)
{
    PdRec *rows = NULL;
    uint32_t count = 0;
    char *base;
    const char *tail;
    int ok = parseWithTransfers(text, &rows, &count, &base, &tail) &&
             ExpTransfer_ReadSave(tail, 0);
    free(base);
    free(rows);
    return ok;
}

int ExpPd_Decode(const char *text)
{
    PdRec *r = NULL;
    uint32_t n = 0;
    const char *pi, *tail;
    char *base;
    if (!parseWithTransfers(text, &r, &n, &base, &tail) ||
        !ExpTransfer_ReadSave(tail, 1)) {
        free(base);
        free(r);
        return 0;
    }
    const char *t = base ? base : text;
    ExpPd_Reset();
    s_rec=r;s_n=s_cap=n;   /* the index is rebuilt on the next read */
    {
        const char *pc=strstr(t,"PC01;");
        pi=strstr(t,"PI01;");
        if(!pi)pi=strstr(t,"PI02;");
        if(pi) {
            if(pc && pc>pi) {
                size_t len=(size_t)(pc-pi);
                char *tmp=(char *)malloc(len+1u);
                if(tmp){memcpy(tmp,pi,len);tmp[len]=0;(void)ExpPid_Decode(tmp);free(tmp);}
            } else (void)ExpPid_Decode(pi);
        }
        const char *pe=strstr(t,"PE01;");
        if(pc && pe && pe>pc) {
            size_t len=(size_t)(pe-pc);
            char *tmp=(char *)malloc(len+1u);
            if(tmp){memcpy(tmp,pc,len);tmp[len]=0;(void)ExpPid_ConditionDecode(tmp);free(tmp);}
        } else if(pc)(void)ExpPid_ConditionDecode(pc);
        if(pe)(void)ExpandedQuickCE_EventsDecode(pe);
    }
    free(base);
    return 1;
}
/* The gate's isolated CE cycle does not link the full native match module;
 * its CAR round-trip only needs a valid empty quick-event tail. */
#ifdef EXP_CE_VIEWER_MANIFEST_TEST
char *ExpandedQuickCE_EventsEncode(void)
{
    char *t=(char *)malloc(6u);
    if(t)memcpy(t,"PE01;",6u);
    return t;
}
int ExpandedQuickCE_EventsValidate(const char *text)
{
    return text && !strncmp(text,"PE01;",5) && !text[5];
}
int ExpandedQuickCE_EventsDecode(const char *text)
{
    return ExpandedQuickCE_EventsValidate(text);
}
#endif
