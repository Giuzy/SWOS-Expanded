#ifndef EXPANDED_CT_SCROLL_H
#define EXPANDED_CT_SCROLL_H
#include <stdint.h>
#define EXP_CT_SCROLL_ROWS 16u
/* Viewport only: the mask is in display-ordinal order, not storage order.
 * Does not write the OG permutation, player records or CAR. */
static inline unsigned ExpCtScroll_Clamp(unsigned span, unsigned offset)
{
    unsigned max=span>EXP_CT_SCROLL_ROWS?span-EXP_CT_SCROLL_ROWS:0u;
    return offset>max?max:offset;
}
static inline int ExpCtScroll_Move(unsigned span, uint32_t selectable,
                                   unsigned offset, unsigned row, int step,
                                   unsigned *new_offset, unsigned *new_row)
{
    if(!new_offset || !new_row || span>32u || row>=EXP_CT_SCROLL_ROWS ||
       offset!=ExpCtScroll_Clamp(span,offset) || offset+row>=span ||
       (step!=-1 && step!=1))return 0;
    for(int i=(int)(offset+row)+step;i>=0 && i<(int)span;i+=step){
        if(!(selectable & (UINT32_C(1)<<(unsigned)i)))continue;
        unsigned o=offset,p=(unsigned)i;
        if(p<o)o=p;
        else if(p>=o+EXP_CT_SCROLL_ROWS)o=p-EXP_CT_SCROLL_ROWS+1u;
        *new_offset=o;*new_row=p-o;return 1;
    }
    return 0;
}
#endif
