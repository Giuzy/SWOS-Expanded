/* 22/12/2026: the pure core of the QUICK CE 2627 match model (expanded_universal_native_match.c), tested on the REAL
 * file (included, so its static helpers are reachable): lambda clamp, Poisson table and sampling, seasonal boost range,
 * hashes (deterministic per fixture). The rest of the file needs the OG world and is covered by the game checks. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include "../src/expanded_universal_native_match.c"

static uint32_t s_rng=0x1234567u;
uint16_t Rand2(void){s_rng^=s_rng<<13;s_rng^=s_rng>>17;s_rng^=s_rng<<5;return (uint16_t)(s_rng>>8);}

int main(void)
{
    int i,k;
    /* lambda clamp */
    assert(qm_clamp_lambda(-3.0)==0.15 && qm_clamp_lambda(0.0)==0.15 && qm_clamp_lambda(1.7)==1.7 && qm_clamp_lambda(99.0)==4.5);
    /* hashes: deterministic, spread */
    assert(qm_hash32(12345u)==qm_hash32(12345u) && qm_hash32(1u)!=qm_hash32(2u));
    /* Poisson table: sample mean follows lambda (+-0.08) and variance ~ lambda for lambda 0.15..4.5 */
    qm_pois_init();
    for(k=3;k<=90;k+=9) {
        const double lam=k*0.05;double sum=0,sq=0;const int N=200000;
        for(i=0;i<N;++i){const int g=qm_sample_goals(lam);assert(g>=0 && g<=10);sum+=g;sq+=(double)g*g;}
        { const double mean=sum/N,var=sq/N-mean*mean;
          assert(fabs(mean-lam)<0.08);
          assert(fabs(var-lam)<0.18+0.06*lam); }
    }
    assert(qm_sample_goals(-1.0)>=0 && qm_sample_goals(1000.0)<=10);   /* out of range lambdas are clamped */
    /* seasonal boost: no range -> factor 1; otherwise inside the range, deterministic per fixture and club */
    { double pct=-1.0;
      assert(qm_sample_boost(0,0,5u,7u,&pct)==1.0 && pct==0.0);
      for(i=0;i<5000;++i) {
          double p1=0,p2=0;
          const double f1=qm_sample_boost(-40,25,(uint64_t)i*7919u,(uint32_t)i,&p1);
          const double f2=qm_sample_boost(-40,25,(uint64_t)i*7919u,(uint32_t)i,&p2);
          assert(f1==f2 && p1==p2 && p1>=-40.0 && p1<=25.0 && fabs(f1-(1.0+p1/100.0))<1e-12);
      } }
    puts("EXPANDED_QUICK_CORE=PASS");
    return 0;
}
