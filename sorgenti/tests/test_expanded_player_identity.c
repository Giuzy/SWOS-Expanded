/* v00.13.360 shared player identity club/national (pure module) + its
 * persistence inside the player-discipline CAR section. Isolated C test:
 * no OG, no Windows, no gameplay. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "expanded_player_identity.h"
#include "expanded_cpu_training.h"
#include "expanded_ce_player_discipline.h"
#include "expanded_recent_set.h"
int main(void)
{
    uint32_t a,g,pa,pb,pc,pd,pid[4];
    uint8_t kind[4]={EXP_PID_KIND_NATIONAL,EXP_PID_KIND_NATIONAL,EXP_PID_KIND_CLUB,EXP_PID_KIND_CLUB},
            app[4]={1,1,1,1},goals[4]={2,0,1,0};
    char *t,*t2;
    ExpPid_BuildBegin();
    assert(ExpPid_AddNational(0x5017,0,"ROSSI PAOLO",23));      /* one club record */
    assert(ExpPid_AddNational(0x5017,1,"BIANCHI LUCA",23));     /* no club in the game */
    assert(ExpPid_AddNational(0x5017,2,"VERDI MARCO",23));      /* homonyms in two clubs */
    assert(ExpPid_AddNational(0x5017,3,"NERI ANDREA",23));
    assert(ExpPid_AddNational(0x5021,3,"NERI ANDREA",23));      /* same fingerprint twice: doubtful */
    ExpPid_AddClub(0x1203,5,"ROSSI PAOLO",23);
    ExpPid_AddClub(0x1203,6,"ROSSI PAOLO",12);                  /* other nationality: another person */
    ExpPid_AddClub(0x1204,1,"VERDI MARCO",23);
    ExpPid_AddClub(0x1305,9,"VERDI MARCO",23);
    ExpPid_AddClub(0x1305,2,"NERI ANDREA",23);
    ExpPid_BuildEnd();
    pa=ExpPid_ForNational(0x5017,0);pb=ExpPid_ForNational(0x5017,1);
    pc=ExpPid_ForNational(0x5017,2);pd=ExpPid_ForNational(0x5017,3);
    assert(ExpPid_Get(pa)->status==EXP_PID_LINKED && ExpPid_Get(pa)->club_team==0x1203 && ExpPid_Get(pa)->club_idx==5);
    assert(ExpPid_Get(pb)->status==EXP_PID_NATIONAL_ONLY);
    assert(ExpPid_Get(pc)->status==EXP_PID_TO_VERIFY && ExpPid_Get(pd)->status==EXP_PID_TO_VERIFY);
    assert(ExpPid_CountStatus(EXP_PID_LINKED)==1u && ExpPid_CountStatus(EXP_PID_TO_VERIFY)==3u);
    /* the club record found again after a transfer / loan: same person */
    assert(ExpPid_ForClub(0x2201,11,"ROSSI PAOLO",23)==pa && ExpPid_Get(pa)->club_team==0x2201);
    assert(!ExpPid_ForClub(0x1204,1,"VERDI MARCO",23));          /* doubtful: never linked */
    assert(!ExpPid_ForClub(0x1203,6,"ROSSI PAOLO",12));
    char legacyCondition[64];
    snprintf(legacyCondition,sizeof(legacyCondition),"PC01;1;%lu,62,54,48000;",(unsigned long)pa);
    assert(ExpPid_ConditionDecode(legacyCondition));
    assert(ExpPid_GetMorale(pa)==62 && ExpPid_GetStamina(pa)==54);
    assert(ExpPid_TrainingValue(pa,0,6)==0 && ExpPid_TrainingValue(pa,1,7)==0);
    ExpPid_SetTrainingValue(pa,0,6,150);
    ExpPid_SetTrainingValue(pa,1,7,37);
    assert(!ExpPid_TrainAfterMatch());
    ExpPid_ToggleTrainAfterMatch();
    ExpPid_RecordTraining(48000,2,0);
    ExpPid_RecordTraining(48000,0,UINT32_C(1)<<11);
    ExpandedCpuTraining *cpu=ExpPid_CpuTraining(0x2201);
    *cpu=ExpandedCpuTraining_Start(48000);
    cpu->training=3;
    cpu->fitness=3;
    ExpandedCpuTraining_Advance(cpu,48000,0x2201,3,3);
    ExpandedCpuTraining_Result(cpu,48000,0,0.5f);
    ExpandedCpuTraining_Advance(cpu,48003,0x2201,3,3);
    ExpandedCpuTraining_Result(cpu,48003,0,0.5f);
    ExpandedCpuTraining_Advance(cpu,48006,0x2201,3,3);
    assert(cpu->fatigue>8 && ExpandedCpuTraining_Effect(cpu)<0);
    ExpandedCpuTraining_Result(cpu,48006,0.5f,0.5f);
    ExpandedCpuTraining_Advance(cpu,48017,0x2201,3,3);
    assert(cpu->fatigue<10);
    ExpandedCpuTraining extreme=*cpu;
    extreme.form=77;
    extreme.morale=70;
    extreme.fatigue=100;
    int8_t matchForm;
    uint8_t matchMorale,matchStamina;
    ExpandedCpuTraining_Inputs(&extreme,&matchForm,&matchMorale,&matchStamina);
    int mapped=(100+matchForm/4)*(100+((int)matchMorale-65)/3)*(100+((int)matchStamina-65)/3);
    assert(mapped>690000 && mapped<710000);
    t=ExpPid_ConditionEncode();
    assert(t && ExpPid_ConditionValidate(t));
    assert(!ExpPid_ConditionValidate("PC01;1;1,62,54,48000,1;"));
    assert(ExpPid_ConditionDecode("PC01;0;"));
    assert(ExpPid_TrainingValue(pa,0,6)==0 && ExpPid_GetStamina(pa)==65);
    assert(!ExpPid_TrainAfterMatch());
    assert(ExpPid_ConditionDecode(t));
    assert(ExpPid_TrainAfterMatch());
    assert(cpu->active && cpu->day==48017 && cpu->training==3 && cpu->fitness==3);
    unsigned daily,weekly;
    uint32_t rest;
    ExpPid_TrainingUsage(48000,&daily,&weekly,&rest);
    assert(daily==2 && weekly==2 && rest==(UINT32_C(1)<<11));
    ExpPid_TrainingUsage(48001,&daily,&weekly,&rest);
    assert(daily==0 && weekly==2 && rest==0);
    ExpPid_TrainingUsage(48007,&daily,&weekly,&rest);
    assert(daily==0 && weekly==0 && rest==0);
    assert(ExpPid_TrainingValue(pa,0,6)==150 && ExpPid_TrainingValue(pa,1,7)==37);
    assert(ExpPid_GetMorale(pa)==62 && ExpPid_GetStamina(pa)==54);
    ExpPid_ConditionDailyRecover(48000,0x2201,3);
    ExpPid_ConditionDailyRecover(48001,0x2201,3);
    assert(ExpPid_GetStamina(pa)==58);
    ExpPid_ConditionDailyRecover(48001,0x2201,3);
    assert(ExpPid_GetStamina(pa)==58);
    assert(ExpPid_ConditionDecode(t));
    free(t);
    /* statistics: one person, national and club, per competition; once per event */
    pid[0]=pa;pid[1]=pb;pid[2]=pa;pid[3]=0;
    assert(ExpPid_RecordMatch(1001,13185026u,2,pid,kind,app,goals));
    assert(!ExpPid_RecordMatch(1001,13185026u,2,pid,kind,app,goals));   /* no double update */
    assert(ExpPid_RecordMatch(1002,0x01010101u,1,pid+2,kind+2,app+2,goals+2));
    ExpPid_Stats(pa,0,EXP_PID_KIND_ANY,&a,&g);assert(a==2 && g==3);
    ExpPid_Stats(pa,0,EXP_PID_KIND_NATIONAL,&a,&g);assert(a==1 && g==2);
    ExpPid_Stats(pa,0x01010101u,EXP_PID_KIND_ANY,&a,&g);assert(a==1 && g==1);
    assert(ExpPid_RecordMatch(1003,0x01010101u,1,pid+2,kind+2,app+2,goals+2));
    ExpPid_UndoEvent(1003);                                       /* durable save failed */
    ExpPid_Stats(pa,0,EXP_PID_KIND_CLUB,&a,&g);assert(a==1 && g==1);
    /* persistence: PD01 + PI01 in one text, keys by person id */
    {   const ExpPdRules q={.nthr=2,.thr={3,5},.each_after=5,.red_matches=1};
        ExpPdCard y={0,0x80000000u|pa,1,0};
        uint8_t ya,sy,sr;
        ExpPd_Reset();
        assert(ExpPd_RecordCards(13185026u,48000,0,2001,20503u,&y,1,0,&q));
        t=ExpPd_Encode();assert(t && strstr(t,"PD01;") && strstr(t,"PI01;") && ExpPd_Validate(t));
        ExpPd_Reset();ExpPid_Reset();
        assert(ExpPd_Decode(t) && ExpPid_Count()==5u && ExpPid_Ready());
        assert(ExpPd_Get(13185026u,48000,0,20503u,0x80000000u|pa,&ya,&sy,&sr) && ya==1);
        ExpPid_Stats(pa,0,EXP_PID_KIND_ANY,&a,&g);assert(a==2 && g==3);
        assert(ExpPid_Get(pa)->club_team==0x2201 && ExpPid_Get(pc)->status==EXP_PID_TO_VERIFY);
        assert(ExpPid_TrainAfterMatch());
        t2=ExpPd_Encode();assert(t2 && !strcmp(t,t2));
        free(t);free(t2);
        assert(!ExpPd_Validate("PD01;0;PI01;1;0;broken"));
    }
    {   /* v00.13.376 O(1) recent set: newest RS_CAP kept, older forgotten, removal exact */
        static RecentSet rs;uint64_t e;
        rs_reset(&rs);
        for(e=1;e<=10000u;++e)rs_add(&rs,e,(uint32_t)(e%7u),(uint8_t)(e%3u));
        for(e=1;e<=10000u;++e)assert(rs_has(&rs,e,(uint32_t)(e%7u),(uint8_t)(e%3u))==(e>10000u-RS_CAP));
        for(e=6000;e<=10000u;e+=3u)rs_remove_event(&rs,e);
        for(e=10000u-RS_CAP+1u;e<=10000u;++e)assert(rs_has(&rs,e,(uint32_t)(e%7u),(uint8_t)(e%3u))==((e-6000u)%3u!=0u || e<6000u));
        /* journal overflow: 20000 events recorded, the last one undone exactly */
        for(e=0;e<20000u;++e){uint32_t pp=pa;uint8_t kk=EXP_PID_KIND_CLUB,ap=1,go=0;
            assert(ExpPid_RecordMatch(500000u+e,7u,1,&pp,&kk,&ap,&go));}
        ExpPid_Stats(pa,7u,EXP_PID_KIND_ANY,&a,&g);assert(a==20000u);
        ExpPid_UndoEvent(500000u+19999u);
        ExpPid_Stats(pa,7u,EXP_PID_KIND_ANY,&a,&g);assert(a==19999u);
        assert(!ExpPid_RecordMatch(500000u+19998u,7u,1,pid,kind,app,goals));   /* recent: no double update */
    }
    {   /* PI01 cannot claim an edition; PI02 exact key and rollback. */
        ExpandedEditionKey e={{WORLD_2627,7u},48000,0u},e2=e,e3=e,e4=e;
        uint32_t pp=pa;uint8_t k=EXP_PID_KIND_CLUB,ap=0u,go=2u;
        e2.start_day+=365;e3.sequence=1u;e4.competition.world=WORLD_9697;
        assert(!ExpPid_EditionStats(pa,e,k,&a,&g) && a==0u && g==0u);
        assert(ExpPid_RecordEditionMatch(900001u,e,1u,&pp,&k,&ap,&go));
        assert(!ExpPid_RecordEditionMatch(900001u,e,1u,&pp,&k,&ap,&go));
        assert(ExpPid_RecordEditionMatch(900002u,e2,1u,&pp,&k,&ap,&go));
        assert(ExpPid_RecordEditionMatch(900003u,e3,1u,&pp,&k,&ap,&go));
        assert(ExpPid_RecordEditionMatch(900004u,e4,1u,&pp,&k,&ap,&go));
        assert(ExpPid_EditionStats(pa,e,k,&a,&g) && a==0u && g==2u);
        assert(ExpPid_EditionStats(pa,e2,k,&a,&g) && g==2u);
        assert(ExpPid_EditionStats(pa,e3,k,&a,&g) && g==2u);
        assert(ExpPid_EditionStats(pa,e4,k,&a,&g) && g==2u);
        ExpPid_UndoEvent(900004u);
        assert(!ExpPid_EditionStats(pa,e4,k,&a,&g) && g==0u);
        {
            ExpPidScorer out[3];
            uint32_t p2[3]={pb,pc,pd};
            uint8_t ks[3]={k,k,k},gs[3]={2u,255u,0u},one=50u;
            assert(ExpPid_RecordEditionMatch(900005u,e,3u,p2,ks,NULL,gs));
            assert(ExpPid_RecordEditionMatch(900006u,e,1u,p2+1,ks,NULL,&one));
            char *before=ExpPid_Encode();assert(before);
            assert(ExpPid_EditionTopScorers(e,k,out,3u)==3u);
            assert(out[0].pid==pc && out[0].goals==305u);
            assert(out[1].pid==pb && out[1].goals==2u);
            assert(out[2].pid==pa && out[2].goals==2u);
            assert(ExpPid_EditionTopScorers(e,k,out,1u)==1u && out[0].pid==pc);
            assert(ExpPid_EditionTopScorers(e2,k,out,3u)==1u && out[0].pid==pa);
            assert(ExpPid_EditionTopScorers(e4,k,out,3u)==0u);
            assert(ExpPid_EditionTopScorers(e,EXP_PID_KIND_NATIONAL,out,3u)==0u);
            assert(!ExpPid_EditionTopScorers(e,k,NULL,3u));
            assert(!ExpPid_EditionTopScorers(e,k,out,0u));
            char *after=ExpPid_Encode();assert(after && !strcmp(before,after));
            free(before);free(after);
        }
        t=ExpPd_Encode();assert(t && strstr(t,"PI02;") && ExpPd_Validate(t));
        ExpPid_Reset();ExpPd_Reset();
        assert(ExpPd_Decode(t));
        assert(ExpPid_EditionStats(pa,e,k,&a,&g) && g==2u);
        assert(ExpPid_EditionStats(pa,e2,k,&a,&g) && g==2u);
        assert(ExpPid_EditionStats(pa,e3,k,&a,&g) && g==2u);
        assert(!ExpPid_EditionStats(pa,e4,k,&a,&g));
        {ExpPidScorer out[3];assert(ExpPid_EditionTopScorers(e,k,out,3u)==3u &&
            out[0].pid==pc && out[0].goals==305u && out[1].pid==pb && out[2].pid==pa);}
        t2=ExpPd_Encode();assert(t2 && !strcmp(t,t2));free(t);free(t2);
        assert(!ExpPd_Validate("PD01;0;PI02;1;0;broken"));
    }
    {   /* Unlinked club scorers, exact OG slots, and complete witnesses. */
        ExpandedEditionKey e={{WORLD_2627,81u},48100,0u},other=e;
        uint8_t k[2]={EXP_PID_KIND_CLUB,EXP_PID_KIND_CLUB},g2[2]={3u,1u};
        uint32_t p2[2];other.sequence=1u;
        p2[0]=ExpPid_ForClubScorer(0x1204,17,"CLUB ONLY",23);
        p2[1]=ExpPid_ForClubScorer(0x1205,17,"CLUB ONLY",23);
        assert(p2[0] && p2[1] && p2[0]!=p2[1]);
        assert(ExpPid_ForClubScorer(0x1204,17,"CLUB ONLY",23)==p2[0]);
        {uint32_t p3=ExpPid_ForClubScorer(0x1204,18,"CLUB ONLY",23);assert(p3 && p3!=p2[0] && p3!=p2[1]);}
        assert(!ExpPid_ForClub(0x1204,17,"CLUB ONLY",23));
        assert(ExpPid_RecordEditionWitness(990001u,e,2u,p2,k,NULL,g2,1));
        assert(!ExpPid_RecordEditionWitness(990001u,e,2u,p2,k,NULL,g2,1));
        assert(ExpPid_RecordEditionWitness(990002u,e,0u,NULL,NULL,NULL,NULL,1));
        assert(ExpPid_EditionCoverage(e)==2u);
        ExpPid_UndoEvent(990002u);assert(ExpPid_EditionCoverage(e)==1u);
        assert(ExpPid_RecordEditionWitness(990003u,other,1u,p2,k,NULL,g2,0));
        assert(ExpPid_EditionCoverage(other)==0u);
        {ExpPidScorer out[2];assert(ExpPid_EditionTopScorers(e,k[0],out,2u)==2u &&
             out[0].pid==p2[0] && out[0].goals==3u && out[1].pid==p2[1]);}
        t=ExpPd_Encode();assert(t && ExpPd_Validate(t));
        ExpPid_Reset();ExpPd_Reset();assert(ExpPd_Decode(t));free(t);
        assert(ExpPid_EditionCoverage(e)==1u && ExpPid_EditionCoverage(other)==0u);
        assert(ExpPid_ForClubScorer(0x1204,17,"CLUB ONLY",23)==p2[0]);
        ExpPid_PruneEdition(e);assert(ExpPid_EditionCoverage(e)==0u);
        assert(!ExpPid_EditionStats(p2[0],e,k[0],&a,&g));
        assert(ExpPid_EditionStats(p2[0],other,k[0],&a,&g) && g==3u);
        assert(ExpPid_Validate("PI02;0;1;0,81,0,1,0,1,48100,0;"));
        assert(!ExpPid_Validate("PI02;0;1;0,81,0,1,1,1,48100,0;"));
        assert(!ExpPid_Validate("PI01;0;1;0,81,0,1,0;"));
        assert(!ExpPid_Validate("PI02;200001;0;"));
    }
    ExpPid_BuildBegin();
    assert(ExpPid_AddNational(0x5017, 0, "RETIRING INTERNATIONAL", 23));
    ExpPid_AddClub(0x1203, 5, "RETIRING INTERNATIONAL", 23);
    ExpPid_BuildEnd();
    pa = ExpPid_ForNational(0x5017, 0);
    assert(pa && ExpPid_Get(pa)->status == EXP_PID_LINKED);
    ExpPid_DetachNational(pa);
    ExpPid_SetClubLocation(pa, UINT16_MAX, UINT8_MAX);
    assert(!ExpPid_ForNational(0x5017, 0));
    t = ExpPd_Encode();
    assert(t && ExpPd_Validate(t));
    ExpPid_Reset();
    assert(ExpPd_Decode(t));
    assert(!ExpPid_ForNational(0x5017, 0));
    assert(ExpPid_Get(pa)->club_team == UINT16_MAX);
    free(t);
    puts("PLAYER_IDENTITY_EDITION_KEY_LEGACY_UNDO_PI02_ROUNDTRIP=PASS");
    puts("PLAYER_IDENTITY_LINK_HOMONYMS_TRANSFER_STATS_ONCE_UNDO_PD01_PI01_ROUNDTRIP=PASS");
    puts("OG_INJURY_SYNC_WINDOWS_GAMEPLAY=NOT_TESTED");
    return 0;
}
