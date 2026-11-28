/* v00.13.359 player discipline per competition edition (Art 64 type). Isolated C. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "expanded_ce_player_discipline.h"
#define ED 13180930u,46470,0
int main(void)
{
    const ExpPdRules q={2,{3,5},5,1}, f={2,{2,4},0,1};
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
    puts("CE_PLAYER_DISCIPLINE_ART64_THRESHOLDS_RESETS_RED_CARRY_SERVE_UNDO_PD01=PASS");
    return 0;
}
