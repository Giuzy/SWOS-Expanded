/* 22/12/2026: dedicated test of the player value model (match_sim.c, pure helpers): base value by role weights,
 * role knowledge (natural 100%, adjacent 40%, other 0%), role efficacy 50..100%, goalkeeper rule (non-GK in goal 25%),
 * form (+-25%), morale and stamina (75..125% around the neutral 65), cap 125 and monotonicity. No OG state is touched. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "game_types.h"
#include "match_sim.h"

static PlayerFile mk(unsigned natural,unsigned pass,unsigned vel,unsigned head,unsigned tack,unsigned ctrl,
                     unsigned spd,unsigned fin,unsigned price)
{
    PlayerFile p;memset(&p,0,sizeof p);
    p.positionAndFace=(uint8_t)(natural<<PF_POSITION_SHIFT);
    p.passing=(int8_t)pass;
    p.velocityHeading=(int8_t)((vel<<4)|head);
    p.tacklingControl=(int8_t)((tack<<4)|ctrl);
    p.speedFinishing=(int8_t)((spd<<4)|fin);
    p.price=(uint8_t)price;
    return p;
}
int main(void)
{
    const uint8_t N=EXPANDED_PLAYER_MORALE_NEUTRAL,S=EXPANDED_PLAYER_STAMINA_NEUTRAL;
    PlayerFile st=mk(7,3,5,4,2,5,6,7,20),df=mk(3,3,3,6,7,4,4,0,20),gk=mk(0,0,0,0,0,0,0,0,49),zero=mk(6,0,0,0,0,0,0,0,10);
    unsigned f;
    /* base value: 0..100, ordered by skill, zero for a player without skills (non-GK) */
    assert(ExpandedPlayerValue_Base(NULL)==0);
    assert(ExpandedPlayerValue_Base(&st)>0 && ExpandedPlayerValue_Base(&st)<=100);
    assert(ExpandedPlayerValue_Base(&zero)==0);
    { PlayerFile best=mk(7,7,7,7,7,7,7,7,20); assert(ExpandedPlayerValue_Base(&best)==100); }
    /* provisional goalkeeper fallback: 7 GK skills at zero -> price 0..49 mapped on 0..100 */
    assert(ExpandedPlayerValue_Base(&gk)==100);
    { PlayerFile g2=mk(0,0,0,0,0,0,0,0,0); assert(ExpandedPlayerValue_Base(&g2)==0); }
    /* role knowledge: natural 100, adjacent 40, other 0; effect 50..100 */
    assert(ExpandedPlayerValue_RoleKnowledge(&st,7)==100);
    assert(ExpandedPlayerValue_RoleKnowledge(&st,4)==40 && ExpandedPlayerValue_RoleKnowledge(&st,6)==40);
    assert(ExpandedPlayerValue_RoleKnowledge(&st,3)==0 && ExpandedPlayerValue_RoleKnowledge(&st,0)==0);
    assert(ExpandedPlayerValue_RolesAdjacent(7,6)==1 && ExpandedPlayerValue_RolesAdjacent(6,7)==1);
    assert(ExpandedPlayerValue_RolesAdjacent(7,3)==0 && ExpandedPlayerValue_RolesAdjacent(0,3)==0);
    assert(ExpandedPlayerValue_RoleEffect(0)==50 && ExpandedPlayerValue_RoleEffect(40)==70 &&
           ExpandedPlayerValue_RoleEffect(100)==100 && ExpandedPlayerValue_RoleEffect(255)==100);
    /* neutral condition: natural role keeps the base; another role loses up to 50% */
    assert(ExpandedPlayerValue_Actual(&st,7,0,N,S)==ExpandedPlayerValue_Base(&st));
    assert(ExpandedPlayerValue_Actual(&st,3,0,N,S)<=ExpandedPlayerValue_Base(&st)/2+1);
    assert(ExpandedPlayerValue_Actual(&st,6,0,N,S)>ExpandedPlayerValue_Actual(&st,3,0,N,S));
    assert(ExpandedPlayerValue_Match(&st,7,0)==ExpandedPlayerValue_Actual(&st,7,0,N,S));
    /* goalkeeper rule: a field player in goal plays at ~25%, a goalkeeper keeps his value */
    { unsigned b=ExpandedPlayerValue_Base(&df),a=ExpandedPlayerValue_Actual(&df,0,0,N,S);
      assert(a>=(b*25u)/100u-1u && a<=(b*25u)/100u+1u); }
    assert(ExpandedPlayerValue_Actual(&gk,0,0,N,S)==ExpandedPlayerValue_Base(&gk));
    /* form: -25..+25% in steps of 1/4 point, clamped; monotonic */
    for(f=0;f<100;++f)
        assert(ExpandedPlayerValue_Actual(&df,3,(int8_t)(f-50),N,S)<=ExpandedPlayerValue_Actual(&df,3,(int8_t)(f-49),N,S));
    assert(ExpandedPlayerValue_Actual(&df,3,-50,N,S)<ExpandedPlayerValue_Actual(&df,3,0,N,S));
    assert(ExpandedPlayerValue_Actual(&df,3,50,N,S)>ExpandedPlayerValue_Actual(&df,3,0,N,S));
    assert(ExpandedPlayerValue_Actual(&df,3,127,N,S)==ExpandedPlayerValue_Actual(&df,3,100,N,S)); /* clamp +25% */
    assert(ExpandedPlayerValue_Actual(&df,3,-128,N,S)==ExpandedPlayerValue_Actual(&df,3,-100,N,S)); /* clamp -25% */
    /* morale and stamina: monotonic, bounded 75..125% around the neutral 65, cap 125 on the result */
    for(f=0;f<100;++f) {
        assert(ExpandedPlayerValue_Actual(&st,7,0,(uint8_t)f,S)<=ExpandedPlayerValue_Actual(&st,7,0,(uint8_t)(f+1),S));
        assert(ExpandedPlayerValue_Actual(&st,7,0,N,(uint8_t)f)<=ExpandedPlayerValue_Actual(&st,7,0,N,(uint8_t)(f+1)));
    }
    assert(ExpandedPlayerValue_Actual(&st,7,0,0,S)>=ExpandedPlayerValue_Base(&st)*75u/100u-1u);
    { PlayerFile best=mk(7,7,7,7,7,7,7,7,20);
      assert(ExpandedPlayerValue_Actual(&best,7,50,100,100)<=125); }
    puts("EXPANDED_PLAYER_VALUE_MODEL=PASS");
    return 0;
}
