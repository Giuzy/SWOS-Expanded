#include "expanded_transfer_agreements.h"
/* v00.13.359 player discipline per competition edition (Art 64 type). Isolated C. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "expanded_ce_player_discipline.h"
#define ED 13180930u,46470,0
int main(void)
{
    const ExpPdRules q={.nthr=2,.thr={3,5},.each_after=5,.red_matches=1}, f={.nthr=2,.thr={2,4},.red_matches=1};
    ExpPdCard y={0,7,1,0},rd={0,9,0,1},yb={1,7,1,0};
    uint32_t sp[8];uint8_t a,b,c;uint64_t ev=100;
    unsigned i;char *t;
    ExpPd_Reset();
    /* qualifying: suspended at the 3rd, 5th and every further yellow */
    for(i=1;i<=7;++i){assert(ExpPd_RecordCards(ED,ev,77u,&y,1,0,&q));
        assert(ExpPd_Get(ED,77u,7,&a,&b,&c) && a==i);
        assert(b==(i>=3)+(i>=5)+(i>=6)+(i>=7));++ev;}
    assert(!ExpPd_RecordCards(ED,ev-1,77u,&y,1,0,&q));               /* same event twice: no */
    /* a dismissal: one match, never cancelled by a yellow reset */
    assert(ExpPd_RecordCards(ED,ev,77u,&rd,1,0,&q));
    assert(ExpPd_Suspended(ED,77u,sp,8)==2u);
    ExpPd_Boundary(ED,1,1);                                          /* end of qualifying */
    assert(ExpPd_Get(ED,77u,7,&a,&b,&c) && a==0 && b==0);
    assert(ExpPd_Get(ED,77u,9,&a,&b,&c) && c==1);
    assert(ExpPd_Suspended(ED,77u,sp,8)==1u && sp[0]==9);
    assert(ExpPd_Serve(ED,ev+1,77u) && !ExpPd_Serve(ED,ev+1,77u));   /* served once */
    assert(ExpPd_Suspended(ED,77u,sp,8)==0u);
    /* other team, other side ignored; final rules 2 and 4 */
    assert(ExpPd_RecordCards(ED,ev+2,55u,&yb,1,1,&f) && ExpPd_RecordCards(ED,ev+3,55u,&yb,1,1,&f));
    assert(ExpPd_Get(ED,55u,7,&a,&b,&c) && a==2 && b==1);
    /* undo of an event (failed durable save) */
    assert(ExpPd_RecordCards(ED,ev+4,55u,&yb,1,1,&f));
    ExpPd_UndoEvent(ev+4);
    assert(ExpPd_Get(ED,55u,7,&a,&b,&c) && a==2 && b==1);
    /* another edition is independent */
    assert(!ExpPd_Suspended(13176834u,46200,0,55u,sp,8));
    t=ExpPd_Encode();assert(t && ExpPd_Validate(t));
    ExpPd_Reset();assert(ExpPd_Decode(t) && ExpPd_Get(ED,55u,7,&a,&b,&c) && a==2 && b==1);
    t[0]='X';assert(!ExpPd_Validate(t));free(t);
    /* league: 2nd yellow = 1 match up to team match 3, 4th = 2 matches up to match 6; later nothing */
    {   const ExpPdRules l={.nthr=2,.thr={2,4},.red_matches=1,.ban={1,2},.cut={3,6}};
        ExpPdRules r=l;
        ExpPd_Reset();
        for(i=1;i<=4;++i){r.match=ExpPd_Tick(ED,900+i,88u);assert(r.match==i);
            assert(ExpPd_Tick(ED,900+i,88u)==i);                      /* same event counted once */
            assert(ExpPd_RecordCards(ED,900+i,88u,&y,1,0,&r));}
        assert(ExpPd_Get(ED,88u,7,&a,&b,&c) && a==4 && b==3);
        ExpPd_UndoEvent(904);assert(ExpPd_Tick(ED,905,88u)==4);       /* undone event frees its number */
        ExpPd_Reset();                                               /* 2nd yellow after the cut-off */
        r.match=4;assert(ExpPd_RecordCards(ED,950,88u,&y,1,0,&r) && ExpPd_RecordCards(ED,951,88u,&y,1,0,&r));
        assert(ExpPd_Get(ED,88u,7,&a,&b,&c) && a==2 && b==0);
    }
    /* direct red 2 matches in the shared key: served in the league and in the cup; second yellow 1 */
    {   ExpPdRules l={.nthr=1,.thr={1},.red_matches=1,.red_direct=2,.pool=0x7F000008u};
        ExpPdCard direct={0,5,0,2},second={0,6,0,1},yel={0,5,1,0};
        ExpPd_Reset();
        assert(ExpPd_RecordCards(111u,1,0,2000,99u,&yel,1,0,&l));          /* league yellow ban pending */
        assert(ExpPd_RecordCards(222u,1,0,2001,99u,&direct,1,0,&l));       /* direct red in the cup */
        assert(ExpPd_RecordCards(222u,1,0,2002,99u,&second,1,0,&l));
        assert(ExpPd_Suspended(l.pool,0,0,99u,sp,8)==2u);
        assert(ExpPd_Get(l.pool,0,0,99u,5,&a,&b,&c) && c==2);
        assert(ExpPd_Get(l.pool,0,0,99u,6,&a,&b,&c) && c==1);
        ExpPd_ServePooled(111u,1,0,l.pool,2003,99u);                       /* league match */
        assert(ExpPd_Get(l.pool,0,0,99u,5,&a,&b,&c) && c==1);
        assert(ExpPd_Get(111u,1,0,99u,5,&a,&b,&c) && b==1);                /* yellow ban waits */
        ExpPd_ServePooled(222u,1,0,l.pool,2004,99u);                       /* cup match */
        assert(ExpPd_Get(l.pool,0,0,99u,5,&a,&b,&c) && c==0);
        ExpPd_ServePooled(111u,1,0,l.pool,2005,99u);
        assert(ExpPd_Get(111u,1,0,99u,5,&a,&b,&c) && b==0);
    }
    {
        ExpAcademyBatch batch;
        ExpPd_Reset();
        assert(ExpAcademy_SetBatch(17, (ExpAcademyBatch){123, 80, 3, 5}));
        assert(ExpAcademy_SetBatch(42, (ExpAcademyBatch){456, 90, 2, 0}));
        ExpTransfer_MarkBaseRosterChanged(17);
        t = ExpPd_Encode();
        assert(t && ExpPd_Validate(t));
        ExpPd_Reset();
        ExpTransfer_Reset();
        assert(!ExpAcademy_OpenBatch(17, 79, &batch));
        assert(ExpPd_Decode(t));
        assert(ExpTransfer_BaseRosterChanged(17));
        assert(ExpAcademy_OpenBatch(17, 80, &batch));
        assert(batch.seed == 123 && batch.count == 3 && batch.used_mask == 5);
        assert(!ExpAcademy_OpenBatch(17, 81, &batch));
        assert(ExpAcademy_OpenBatch(42, 81, &batch) && batch.seed == 456);
        free(t);
    }
    {
        const ExpandedTransferAgreement loan = {
            .player = 77, .seller = 17, .buyer = 42, .signed_day = 10,
            .arrival_day = 20, .completed_day = -1,
            .loan = {.kind = EXP_LOAN_STRAIGHT, .end_day = 80}
        };
        ExpTransfer_Reset();
        assert(ExpTransfer_AddPending(loan, 20));
        assert(ExpTransfer_CompletePurchase(0, 20));
        assert(ExpTransfer_PendingArrivals(17) == 1);
        assert(!ExpTransfer_CompleteLoan(0, 79, EXP_LOAN_RETIRED));
        assert(ExpTransfer_CompleteLoan(0, 80, EXP_LOAN_RETIRED));
        assert(ExpTransfer_PendingArrivals(17) == 0);
        t = ExpPd_Encode();
        assert(t && ExpPd_Validate(t));
        ExpTransfer_Reset();
        assert(ExpPd_Decode(t));
        assert(ExpTransfer_At(0)->loan.resolution == EXP_LOAN_RETIRED);
        assert(ExpTransfer_PendingArrivals(17) == 0);
        free(t);
    }
    puts("CE_PLAYER_DISCIPLINE_ART64_THRESHOLDS_RESETS_RED_CARRY_SERVE_UNDO_PD01=PASS");
    return 0;
}
