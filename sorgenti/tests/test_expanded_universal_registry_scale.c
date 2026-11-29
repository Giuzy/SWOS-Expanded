/* Scale test of REAL registry validation and chronological read path only.
 * Synthetic identities, not a real competition database. No OG scorer,
 * no CAR writes, no second simulation. Use the standalone runner. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include "expanded_universal_fixture_registry.h"

#define REQUIRE(x) do { if(!(x)) { fprintf(stderr,"FAIL line=%d check=%s\n",__LINE__,#x); goto done; } } while(0)

static int scale(uint32_t n,int negative)
{
    const uint32_t per_day=(n+364u)/365u;
    const ExpandedWorldDate start={2026u,7u,1u};
    ExpandedUniversalRegistry r={0};
    ExpandedUniversalFixture *f=NULL;
    ExpandedFixtureLedgerEntry *l=NULL;
    ExpandedScheduledEvent *e=NULL;
    const ExpandedUniversalFixture *due=NULL;
    int32_t first=0;
    uint32_t i;
    int ok=0;
    clock_t begin,end;
    const uint64_t registry_bytes=(uint64_t)n*(sizeof *f+sizeof *l+sizeof *e);
    REQUIRE(n>2u && ExpandedWorld_DateToIndex(start,&first));
    f=(ExpandedUniversalFixture *)calloc(n,sizeof *f);
    l=(ExpandedFixtureLedgerEntry *)calloc(n,sizeof *l);
    e=(ExpandedScheduledEvent *)calloc(n,sizeof *e);
    REQUIRE(f && l && e);
    REQUIRE(ExpandedUniversal_Init(&r,f,l,e,WORLD_2627,n,start)==EXP_UNIVERSAL_OK);
    for(i=0u;i<n;++i) {
        const uint32_t slot=i%per_day;
        const int32_t day=first+(int32_t)(i/per_day);
        f[i].key.edition.competition=(ExpandedCompetitionKey){WORLD_2627,1u+slot/10u};
        f[i].key.edition.start_day=first;
        f[i].key.stage=1u;
        f[i].key.tie=i+1u;
        f[i].home=(ExpandedClubKey){WORLD_2627,2u*slot+1u,EXP_PARTICIPANT_CLUB};
        f[i].away=(ExpandedClubKey){WORLD_2627,2u*slot+2u,EXP_PARTICIPANT_CLUB};
        f[i].event_id=(uint64_t)i+1u;
        f[i].day_index=day;
        l[i].key=f[i].key;
        l[i].state=EXP_FIXTURE_SCHEDULED;
        e[i]=(ExpandedScheduledEvent){f[i].event_id,0u,day,10u,EXP_EVENT_FIXTURE,EXP_EVENT_PENDING};
    }
    r.fixture_count=r.ledger.count=r.scheduler.count=n;
    r.fixtures_sorted_by_event=1u;
    begin=clock();
    REQUIRE(ExpandedUniversal_ValidateRestore(&r));
    end=clock();
    printf("REGISTRY_SCALE n=%lu registry_bytes=%llu validate_cpu_ms=%.3f\n",
           (unsigned long)n,(unsigned long long)registry_bytes,
           (begin==(clock_t)-1 || end==(clock_t)-1)?-1.0:
           (double)(end-begin)*1000.0/(double)CLOCKS_PER_SEC);
    REQUIRE(ExpandedUniversal_Peek(&r,first,&due)==EXP_UNIVERSAL_DUE);
    REQUIRE(due && due->event_id==1u && r.scheduler.clock.day_index==first);
    REQUIRE(ExpandedUniversal_NextForClub(&r,f[0].home,first,&due)==EXP_UNIVERSAL_DUE);
    REQUIRE(due && due->event_id==1u);
    if(negative) {
        ExpandedFixtureLedgerEntry saved=l[1],other=l[0];
        ExpandedUniversalFixture saved_fixture=f[1];
        ExpandedScheduledEvent saved_event=e[1];
        /* Legacy unpaired, valid canonical keys. */
        l[0]=saved;l[1]=other;
        REQUIRE(ExpandedUniversal_ValidateRestore(&r));
        l[0]=other;l[1]=saved;
        /* Duplicate fixture ID, duplicate canonical key, duplicate club/day. */
        f[1].event_id=f[0].event_id;
        REQUIRE(!ExpandedUniversal_ValidateRestore(&r));f[1]=saved_fixture;
        f[1].key=f[0].key;l[1].key=f[1].key;
        REQUIRE(!ExpandedUniversal_ValidateRestore(&r));f[1]=saved_fixture;l[1]=saved;
        f[1].home=f[0].home;
        REQUIRE(!ExpandedUniversal_ValidateRestore(&r));f[1]=saved_fixture;
        /* Wrong ledger/event pair and impossible future completion. */
        l[1].key=l[0].key;
        REQUIRE(!ExpandedUniversal_ValidateRestore(&r));l[1]=saved;
        e[1].state=EXP_EVENT_COMPLETE;
        REQUIRE(!ExpandedUniversal_ValidateRestore(&r));e[1]=saved_event;
        e[1].day_index+=1;
        REQUIRE(!ExpandedUniversal_ValidateRestore(&r));e[1]=saved_event;
        REQUIRE(ExpandedUniversal_ValidateRestore(&r));
        puts("REGISTRY_SCALE_NEGATIVE=PASS");
    }
    ok=1;
done:
    free(f);free(l);free(e);
    return ok;
}
int main(void)
{
    if(!scale(30000u,1) || !scale(100000u,0) ||
       !scale(300000u,0) || !scale(600000u,0) || !scale(1200000u,0))
        return 1;
    puts("REGISTRY_SCALE=PASS");
    puts("OG_SIMULATION_WINDOWS_GAMEPLAY_CAR=NOT_TESTED");
    return 0;
}
