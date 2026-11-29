#include "expanded_ct_scroll.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    for(unsigned span=0;span<=32;span++)for(unsigned off=0;off<=32;off++){
        unsigned o=ExpCtScroll_Clamp(span,off);assert(o<=off);assert(o<=(span>16?span-16:0));
        for(unsigned row=0;row<16;row++)for(int step=-1;step<=1;step+=2){
            for(unsigned m=0;m<5;m++){
                uint32_t mask=m==0?UINT32_MAX:m==1?0:m==2?0x55555555u:m==3?0x80010001u:0x00080000u;
                unsigned no=999,nr=999;int expected=-1;
                if(o+row<span)for(int i=(int)(o+row)+step;i>=0&&i<(int)span;i+=step)if(mask&(UINT32_C(1)<<i)){expected=i;break;}
                int ok=ExpCtScroll_Move(span,mask,o,row,step,&no,&nr);
                assert(ok==(expected>=0));if(ok){assert(no+nr==(unsigned)expected);assert(nr<16);assert(no==ExpCtScroll_Clamp(span,no));}else{assert(no==999&&nr==999);}
            }
        }
    }
    unsigned a=0,b=0;assert(!ExpCtScroll_Move(33,UINT32_MAX,0,0,1,&a,&b));assert(!ExpCtScroll_Move(20,UINT32_MAX,0,0,0,&a,&b));puts("CT_SCROLL_ISOLATED_PASS");
}
