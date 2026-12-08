/* Initialize the ONE world on NEW CAREER -> START for both employed and
 * unemployed starts, BEFORE either team picker or unemployment modal.
 * Loading team files inside a modal callback would overwrite menu/team state.
 * Same five validated data files already used by club offer generation.
 * Never call this again on an accepted contract or team change.
 */
#include "expanded_world_live.h"
#include "expanded_start_perf.h" /* v00.13.376 START phase timing */
#include "world.h"
#include "game_types.h"
#include "teams.h"
#include "comp_identity.h"
#include "expanded_universal_world_catalog.h"
#include "world_manifest.h"
#include "expanded_ce_admin.h"
#include "team_pool.h"
#ifdef SWOS_SDL_BUILD
#include <stdio.h>
#include <string.h>
extern uint16_t _teamsLoaded, _skipLeagueNumbers;
extern uint8_t _teamFileBuffer[];
extern void *_competitionsTable[];
static ExpandedLiveImportAudit s_import_audit;
static ExpandedLiveImportRuntime s_import_runtime;
int ExpandedWorldLive_ImportRuntime(ExpandedLiveImportRuntime *out) {
    if(!out)return 0;
    *out=s_import_runtime;
    return 1;
}
static uint32_t s_import_reasons[4],s_import_rows_seen,s_import_files_loaded;
static uint32_t s_import_cup_records[4],s_import_country_samples_count;
static uint8_t s_import_country_samples[16];
static ExpandedLiveImportExclusion s_import_examples[4][12];
static uint32_t s_import_example_count[4];
uint32_t ExpandedWorldLive_ImportReasons(uint32_t out[4]) {
    if(!out)return 0;
    memcpy(out,s_import_reasons,sizeof s_import_reasons);
    return 4u;
}
uint32_t ExpandedWorldLive_ImportSamples(ExpandedLiveImportExclusion *out,
                                        uint32_t capacity) {
    if(!out)return 0;
    uint32_t result=0;
    for(unsigned reason=0;reason<4u && result<capacity;++reason) {
        uint32_t n=s_import_example_count[reason];
        if(n>5u)n=5u; /* at least one sample per existing reason */
        for(uint32_t i=0;i<n && result<capacity;++i)
            out[result++]=s_import_examples[reason][i];
    }
    return result;
}
uint32_t ExpandedWorldLive_ImportFilesLoaded(void){return s_import_files_loaded;}
uint32_t ExpandedWorldLive_ImportRowsSeen(void){return s_import_rows_seen;}
uint32_t ExpandedWorldLive_ImportCupRecords(uint32_t out[4]) {
    if(!out)return 0;
    memcpy(out,s_import_cup_records,sizeof s_import_cup_records);
    return 4u;
}
uint32_t ExpandedWorldLive_ImportSkippedCountries(uint8_t *out,uint32_t capacity) {
    uint32_t n=s_import_country_samples_count;
    if(n>capacity)n=capacity;
    if(n && out)memcpy(out,s_import_country_samples,n);
    return out?n:0u;
}
static void track_rejection(const TeamFileEx *team,uint8_t file,
                            uint8_t reason) {
    if(reason<1u||reason>4u)return;
    /* OUTSIDE_LEAGUE is an expected OG database category, not a failed
     * import. Keep its count and F10 samples, but avoid hundreds of
     * obsolete per-club warnings. Unexpected rejects retain full identity
     * in SWOS.log so they remain actionable. */
    if(reason!=LIVE_IMPORT_OUTSIDE) {
        static const char *const why[]={
            "OUTSIDE_LEAGUE","WRONG_FILE","UNSUPPORTED_DIVISION","LEDGER_REJECTED"
        };
        const uint16_t raw_id=(uint16_t)(((uint16_t)team->team.countryNumber<<8) |
                                         team->team.teamOrdinal);
        fprintf(stderr,
                "[world-import-exclusion] world=%s file=%u country=%u ordinal=%u "
                "raw-team-id=%04x division=%u reason=%s name=%.17s\n",
                World_Tag(),(unsigned)file,(unsigned)team->team.countryNumber,
                (unsigned)team->team.teamOrdinal,(unsigned)raw_id,
                (unsigned)team->team.league,why[reason-1u],team->team.teamName);
    }
    ++s_import_reasons[reason-1u];
    uint32_t group=(uint32_t)reason-1u;
    if(s_import_example_count[group]<12u) {
        ExpandedLiveImportExclusion *sample=
            &s_import_examples[group][s_import_example_count[group]++];
        sample->file=file;
        sample->club=(uint16_t)(((uint16_t)team->team.countryNumber<<8) |
                                 team->team.teamOrdinal);
        sample->division=team->team.league;
        sample->reason=reason;
        memcpy(sample->name,team->team.teamName,17);
        sample->name[17]=0;
    }
}
static void track_skipped_country(uint8_t country) {
    if(s_import_country_samples_count<sizeof s_import_country_samples)
        s_import_country_samples[s_import_country_samples_count++]=country;
}
static int s_native_mobility_prepared=0;
int ExpandedWorldLive_NativeMobilityPrepared(void) {
    return s_native_mobility_prepared;
}
int ExpandedWorldLive_ImportAudit(ExpandedLiveImportAudit *out) {
    if (!out) return 0;
    *out=s_import_audit;
    return 1;
}

static unsigned import_file(uint8_t file, uint8_t country,
                            unsigned divisions, unsigned points,
                            uint8_t *catalog_complete) {
    unsigned imported=0,catalog_ok=0;
    _teamsLoaded=0;
    s_import_runtime.last_file=file;
    s_import_runtime.last_country=country;
    fprintf(stderr,"[world-import-file] BEGIN file=%u country=%u scope=league\n",
            (unsigned)file,(unsigned)country);
    if (LoadTeamFile(file)!=0) {
        ++s_import_runtime.failed_files;
        fprintf(stderr,"[world-import-error] stage=TEAM_FILE file=%u country=%u result=FAIL\n",
                (unsigned)file,(unsigned)country);
        return 0;
    }
    ++s_import_files_loaded;
    unsigned count=*(const uint16_t*)_teamFileBuffer;
    if (count>TEAM_FILE_MAX_TEAMS) {
        ++s_import_runtime.failed_files;
        fprintf(stderr,"[world-import-error] stage=ROW_COUNT file=%u country=%u count=%u max=%u result=FAIL\n",
                (unsigned)file,(unsigned)country,(unsigned)count,
                (unsigned)TEAM_FILE_MAX_TEAMS);
        return 0;
    }
    const TeamFileEx *teams=(const TeamFileEx*)(_teamFileBuffer+2);
    for(unsigned i=0;i<count;++i) {
        const TeamFileEx *t=&teams[i];
        ++s_import_rows_seen;
        ExpandedUniversalCatalog_ObserveNativeTeam(t);
        if(t->team.countryNumber!=file) {
            track_rejection(t,file,LIVE_IMPORT_WRONG_FILE);
            continue;
        }
        if(Team_IsOutsideLeague(&t->team)) {
            /* Verified real clubs with incomplete player coverage may sit
             * outside every league; register their real identities for cups.
             * The roster coverage metadata never authorizes a result. */
            const ExpandedClubKey tk={(uint16_t)WORLD_2627,
                ((uint32_t)World_FileCountry(file)<<16)|
                ((uint32_t)World_Slot(file,t->team.teamOrdinal)+1u),
                EXP_PARTICIPANT_CLUB};
            if(World_Current()==WORLD_2627 &&
               ExpCeAdmin_IsRealWithTestPlayers(tk)) {
                if(ExpandedUniversalCatalog_AddClub(t)) {
                    ++s_import_runtime.ce_only;++catalog_ok;
                }
                else {
                    ++s_import_runtime.ce_only_rejected;
                    fprintf(stderr,"[universal-catalog] TEST_CLUB_ROSTER_REJECTED "
                        "file=%u ordinal=%u\n",(unsigned)file,
                        (unsigned)t->team.teamOrdinal);
                }
                continue;
            }
            track_rejection(t,file,LIVE_IMPORT_OUTSIDE);
            continue;
        }
        if(t->team.league>=divisions || t->team.league>=16) {
            track_rejection(t,file,LIVE_IMPORT_UNSUPPORTED_DIVISION);
            continue;
        }
        unsigned total=0,valid=0;
        for(unsigned j=0;j<16;++j) {
            unsigned price=(uint8_t)t->players[j].price;
            if (price<=49u) { total+=price; valid++; }
        }
        unsigned rating=100u+(valid ? (total*8u)/valid : 0u);
        uint16_t id=(uint16_t)(((uint16_t)file<<8)|t->team.teamOrdinal);
        char name[18];
        memcpy(name,t->team.teamName,17); name[17]=0;
        if (ExpandedWorldLive_AddClub(country,t->team.league,id,
                                      (uint16_t)rating,name,(uint8_t)points)) {
            /* Copy the real writable TeamFileEx while the shared TEAM
             * buffer is still valid. No extra loader or country switch. */
            imported++;
            if(!ExpandedUniversalCatalog_AddClub(t)) {
                ++s_import_runtime.catalog_rejected;
                fprintf(stderr,"[universal-catalog] MISSING_ROSTER "
                               "file=%u ordinal=%u\n",(unsigned)file,
                        (unsigned)t->team.teamOrdinal);
            } else ++catalog_ok;
        } else track_rejection(t,file,LIVE_IMPORT_LWE_REJECTED);
    }
    /* Skip a manifest re-read only when every row is already accepted by
     * the catalog. Otherwise the existing manifest pass is still needed. */
    if(count && catalog_ok==count && WorldManifest_TeamFile(file))
        catalog_complete[file]=1u;
    fprintf(stderr,"[world-import-file] END file=%u rows=%u league=%u catalog=%u\n",
            (unsigned)file,count,imported,catalog_ok);
    return imported;
}
/* The world owns all installed domestic leagues, not the five countries
 * from the original prototype. Both OG and 26/27 use their existing
 * career-country list; only valid native league records are imported.
 * The manager's nationality is NOT an input to this function. */
extern uint8_t _careerCompetitionIdRemapTable[];
void ExpandedWorldLive_LoadOfferCountries(void) {
    const uint32_t attempt=s_import_runtime.attempts+1u;
    const uint32_t oldClubs=ExpandedWorldLive_Clubs();
    const uint32_t oldMatches=ExpandedWorldLive_CupArchivedMatches()+
        ExpandedWorldLive_CupResidentMatches();
    const uint32_t oldTitles=ExpandedWorldLive_CupHistoricalTitles();
    if(World_Current()==WORLD_2627)
        (void)ExpCe_LoadTestClubs((uint16_t)WORLD_2627); /* before the import */
    memset(&s_import_runtime,0,sizeof s_import_runtime);
    s_import_runtime.attempts=attempt;
    s_import_runtime.status=1;
    s_import_runtime.cups_matches_before=oldMatches;
    s_import_runtime.cups_titles_before=oldTitles;
    fprintf(stderr,"[world-import-start] attempt=%lu first-year=%u old-clubs=%lu cup-matches=%lu historical-titles=%lu\n",
            (unsigned long)attempt,(unsigned)World_FirstYear(),
            (unsigned long)oldClubs,(unsigned long)oldMatches,(unsigned long)oldTitles);
    ExpStartPerf_Mark("world_import_begin");
    memset(&s_import_audit,0,sizeof s_import_audit);
    memset(s_import_reasons,0,sizeof s_import_reasons);
    memset(s_import_cup_records,0,sizeof s_import_cup_records);
    s_import_rows_seen=s_import_files_loaded=0;
    memset(s_import_example_count,0,sizeof s_import_example_count);
    s_import_country_samples_count=0;
    const uint8_t *countries=World_SeasonCountries();
    if (!countries) countries=_careerCompetitionIdRemapTable;
    if(!ExpandedUniversalCatalog_Begin())
        fprintf(stderr,"[universal-catalog] BEGIN_FAILED world=%s\n",
                World_Tag());
    if (!ExpandedWorldLive_Begin(World_FirstYear())) {
        s_import_runtime.status=3;
        fprintf(stderr,"[world-import-error] stage=WORLD_BEGIN attempt=%lu result=FAIL\n",
                (unsigned long)attempt);
        return;
    }
    uint16_t old_skip=_skipLeagueNumbers;
    _skipLeagueNumbers=1; /* raw divisions, not prior-season promotion offsets */
    unsigned imported_countries=0;
    uint8_t catalog_complete[256]={0};
    for(unsigned k=0;k<256u && countries[k]!=0xFFu;++k) {
        uint8_t country=countries[k];
        ++s_import_audit.candidate_countries;
        const void *const *table=(const void *const *)_competitionsTable[country];
        if (!table || !table[0] || (uintptr_t)table[0]==(uintptr_t)-1 ||
            (uintptr_t)table[0]==(uintptr_t)-2) {
            ++s_import_audit.skipped_country_records;
            track_skipped_country(country);
            continue;
        }
        const Competition *base=(const Competition *)table[0];
        if (base->type!=0 || comp_is_type0_cup(base->compId)) {
            ++s_import_audit.skipped_country_records;
            track_skipped_country(country);
            continue;
        }
        const CompetitionLeague *league=(const CompetitionLeague *)base;
        int divisions=league->header.divisionsCount;
        if (divisions<1 || divisions>16) {
            ++s_import_audit.skipped_country_records;
            track_skipped_country(country);
            continue;
        }
        ++s_import_audit.supported_countries;
        /* Native OG cup records in country slots 2/3, not LWE schedules. */
        for(unsigned cupSlot=2u;cupSlot<=3u;++cupSlot) {
            const uintptr_t ptr=(uintptr_t)table[cupSlot];
            if(!ptr || ptr==(uintptr_t)-1 || ptr==(uintptr_t)-2) {
                ++s_import_cup_records[2];
            } else if(((const Competition *)table[cupSlot])->type==1) {
                ++s_import_cup_records[cupSlot-2u];
                /* Definition only: unknown KO entrants are NOT fixtures. */
                (void)ExpandedUniversalCatalog_AddCup(
                    country,(uint8_t)((const Competition *)table[cupSlot])->compId,
                    1u);
                /* The summary [world-import]/[world-cup-load-audit]
                 * retains the coverage numbers. Native OG cup residency is
                 * audited separately; this repeated legacy row is obsolete. */
            } else {
                ++s_import_cup_records[3];
                /* A non-cup record is normal in some country slots.
                 * Preserve the category count in the import summary. */
            }
        }
        int points=league->header.pointsForWin;
        if (points!=2 && points!=3) points=3;
        ++s_import_audit.team_files_attempted;
        unsigned clubs=import_file(country,country,(unsigned)divisions,(unsigned)points,catalog_complete);
        if (clubs) {
            ++imported_countries;
            ++s_import_audit.team_files_with_clubs;
            s_import_audit.imported_clubs+=clubs;
        } else ++s_import_audit.team_files_without_clubs;
#if SWOS_WORLDS
        for (uint16_t seg=1; seg<=World_Segments(country); ++seg) {   /* capacity plan phase 2: every segment */
            const uint8_t second=World_SegFile(country,seg);
            if (second && second!=country) {
                ++s_import_audit.team_files_attempted;
                unsigned extra=import_file(second,country,(unsigned)divisions,(unsigned)points,catalog_complete);
                if (extra) {
                    ++s_import_audit.team_files_with_clubs;
                    s_import_audit.imported_clubs+=extra;
                } else ++s_import_audit.team_files_without_clubs;
            }
        }
#endif
        /* Import the official competition dates into each world division.
         * This is the same header native InitializeNewSeason reads; no
         * second independent Aug-to-May calendar is invented. */
        /* OpenSWOS's playEachTeam/rounds field decides whether the
         * source league has one, two or more meeting cycles. Do not
         * unconditionally assume every nation plays home and away. */
        int original_legs=(int)league->header.rounds;
        if (original_legs<0) original_legs=1;
        if (original_legs>=1 && original_legs<=4) {
            for (unsigned d=0;d<(unsigned)divisions;++d) {
                (void)ExpandedWorldLive_SetLeagueSchedule(
                    country,(uint8_t)d,
                    (uint8_t)base->beginMonth,(uint8_t)base->endMonth,
                    (uint8_t)original_legs);
                /* Normalize ALL countries into the same native-fixture
                 * input catalogue. No country-specific scheduling. */
                if(!ExpandedUniversalCatalog_AddLeague(
                       country,(uint8_t)base->compId,(uint8_t)d,
                       (uint8_t)base->beginMonth,(uint8_t)base->endMonth,
                       (uint8_t)original_legs))
                    fprintf(stderr,"[universal-catalog] LEAGUE_NOT_IMPORTED "
                                   "country=%u division=%u comp=%u\n",
                            (unsigned)country,d,(unsigned)base->compId);
                /* Read the ORIGINAL division's automatic promotions, relegations
                 * and playoff flags. Unsupported or grouped systems are logged;
                 * they are never replaced with fabricated rank cutoffs. */
                const Division *rule=&league->divisions[d];
                if(rule->promoted>=0 && rule->relegated>=0 &&
                   rule->promotedPo>=0 && rule->relegatedPo>=0) {
                    (void)ExpandedWorldLive_SetLeagueMovement(
                        country,(uint8_t)d,(uint8_t)rule->promoted,
                        (uint8_t)rule->relegated,(uint8_t)rule->promotedPo,
                        (uint8_t)rule->relegatedPo);
                } else fprintf(stderr,"[living-world] unsupported signed "
                       "promotion rules country=%u division=%u\n",
                       (unsigned)country,d);
            }
        } else {
            ++s_import_audit.unsupported_rounds;
            fprintf(stderr,"[living-world] unsupported native rounds=%d "
                           "for country %u\n",original_legs,(unsigned)country);
        }
    }
    _skipLeagueNumbers=old_skip;
    if(World_Current()==WORLD_2627) {
        /* v00.13.355: national teams (OG region files 80..85, world 2627
         * data) enter the catalog with their NATIONAL key so the CE can
         * schedule and OG can play national competitions (Nations League).
         * They are never part of the club world (LWE). */
        unsigned nat=0,natfail=0;
        for(uint8_t file=80u;file<=85u;++file) {
            unsigned count,i;
            _teamsLoaded=0;
            fprintf(stderr,"[world-import-file] BEGIN file=%u scope=national\n",(unsigned)file);
            if(LoadTeamFile(file)!=0){++natfail;continue;}
            count=*(const uint16_t*)_teamFileBuffer;
            if(count>TEAM_FILE_MAX_TEAMS){++natfail;continue;}
            for(i=0;i<count;++i) {
                const TeamFileEx *t=&((const TeamFileEx*)(_teamFileBuffer+2))[i];
                if(t->team.countryNumber!=file)continue;
                if(ExpandedUniversalCatalog_AddClub(t))++nat;else ++natfail;
            }
            fprintf(stderr,"[world-import-file] END file=%u rows=%u scope=national\n",(unsigned)file,count);
        }
        fprintf(stderr,"[universal-catalog] NATIONAL_TEAMS added=%u failed=%u\n",nat,natfail);
        ExpStartPerf_Mark("national_teams_loaded");
        {   /* capacity plan phase 3: the clubs of the world's manifest files (a country or segment new to the game)
             * enter the catalogue through the SAME team-file loader, as CE participants with a roster and a stable
             * key; they have no OG league record, so none of them joins the OG league world. */
            unsigned added=0,failed=0,dup=0,files=0,reused=0;
            for(unsigned file=0;file<256u;++file) {
                unsigned count,i;
                if(!WorldManifest_TeamFile((uint8_t)file))continue;
                ++files;
                if(catalog_complete[file]){++reused;continue;}
                _teamsLoaded=0;
                fprintf(stderr,"[world-import-file] BEGIN file=%u scope=manifest path=%s\n",file,WorldManifest_TeamFile((uint8_t)file));
                if(LoadTeamFile((uint8_t)file)!=0){++failed;continue;}
                count=*(const uint16_t*)_teamFileBuffer;
                if(count>TEAM_FILE_MAX_TEAMS){++failed;continue;}
                for(i=0;i<count;++i) {
                    const TeamFileEx *t=&((const TeamFileEx*)(_teamFileBuffer+2))[i];
                    if(t->team.countryNumber!=file){++failed;continue;}
                    ExpandedUniversalCatalog_ObserveNativeTeam(t);
                    if(ExpandedUniversalCatalog_AddClub(t))++added;else ++dup;
                }
                fprintf(stderr,"[world-import-file] END file=%u rows=%u scope=manifest\n",file,count);
            }
            if(files)fprintf(stderr,"[universal-catalog] MANIFEST_CLUBS files=%u added=%u rejected=%u wrong_file=%u reused=%u\n",
                files,added,dup,failed,reused);
            if(failed) {
                /* Do not begin a career with a missing registered file. */
                fprintf(stderr,"[world-import-error] stage=MANIFEST failed=%u no-CAR-write=1\n",failed);
                s_import_runtime.status=3;
                _teamsLoaded=0;
                ExpandedWorldLive_End();
                ExpandedUniversalCatalog_Reset();
                return;
            }
        }
    }
    /* The off-file pool clubs (team_pool.h, e.g. ITALY_POOL.json): the regional exchange can promote
     * them into a CE division, so their squads must be in the catalogue like any other club's. */
    if(World_Current()==WORLD_2627) {
        extern int DataJson_LoadWorldTeamFile(const char *,unsigned char *,int);
        int32_t npools=0;
        const TeamPool *pools=World_TeamPools(&npools);
        unsigned added=0,rejected=0;
        for(int32_t p=0;p<npools;++p) {
            _teamsLoaded=0;
            const int count=DataJson_LoadWorldTeamFile(pools[p].json,_teamFileBuffer,pools[p].count);
            if(count<=0){fprintf(stderr,"[universal-catalog] POOL_FILE_FAILED %s\n",pools[p].json);continue;}
            for(int i=0;i<count;++i) {
                const TeamFileEx *t=&((const TeamFileEx*)(_teamFileBuffer+2))[i];
                if(t->team.countryNumber==pools[p].file && ExpandedUniversalCatalog_AddClub(t))++added;
                else ++rejected;
            }
        }
        fprintf(stderr,"[universal-catalog] POOL_FILE_CLUBS added=%u rejected=%u\n",added,rejected);
    }
    _teamsLoaded=0;
    s_import_runtime.rows=s_import_rows_seen;
    s_import_runtime.accepted=s_import_audit.imported_clubs;
    for(unsigned r=0;r<4u;++r)
        s_import_runtime.excluded+=s_import_reasons[r];
    s_import_runtime.cups_registered=s_import_cup_records[0]+s_import_cup_records[1];
    s_import_runtime.rows_accounted=
        (uint8_t)ExpandedWorldLive_ImportRowsAccounted(&s_import_runtime);
    if (!ExpandedWorldLive_Seal()) {
        s_import_runtime.status=3;
        fprintf(stderr,"[world-import-error] stage=SEAL attempt=%lu result=FAIL\n",
                (unsigned long)attempt);
        ExpandedWorldLive_End();
    } else {
        /* One input catalogue after ALL countries/TEAM files. Do NOT
         * activate CAR while old OG Career is still the runtime writer. */
        const int catalog_sealed=ExpandedUniversalCatalog_Seal();
        if(!catalog_sealed)
            fprintf(stderr,"[universal-catalog] SEAL_FAILED world=%s\n",
                    World_Tag());
        ExpStartPerf_Mark("clubs_and_catalog_built");
        s_import_audit.scheduled_leagues=ExpandedWorldLive_NativeScheduleLeagues();
        s_import_runtime.status=ExpandedWorldLive_ImportComplete(&s_import_runtime,catalog_sealed)?2u:3u;
        s_import_runtime.cups_matches_after=
            ExpandedWorldLive_CupArchivedMatches()+ExpandedWorldLive_CupResidentMatches();
        s_import_runtime.cups_titles_after=ExpandedWorldLive_CupHistoricalTitles();
        fprintf(stderr,"[world-import-end] attempt=%lu status=%s rows=%lu accepted=%lu excluded=%lu failures=%lu last-file=%lu country=%lu ce-only=%lu ce-only-rejected=%lu catalog-rejected=%lu rows-accounted=%u catalog-sealed=%u\n",
                (unsigned long)attempt,s_import_runtime.status==2u?"COMPLETE":"ERROR",
                (unsigned long)s_import_runtime.rows,(unsigned long)s_import_runtime.accepted,
                (unsigned long)s_import_runtime.excluded,(unsigned long)s_import_runtime.failed_files,
                (unsigned long)s_import_runtime.last_file,(unsigned long)s_import_runtime.last_country,
                (unsigned long)s_import_runtime.ce_only,(unsigned long)s_import_runtime.ce_only_rejected,
                (unsigned long)s_import_runtime.catalog_rejected,(unsigned)s_import_runtime.rows_accounted,
                (unsigned)(catalog_sealed!=0));
        fprintf(stderr,"[world-cup-load-audit] attempt=%lu registered=%lu matches-before=%lu after=%lu titles-before=%lu after=%lu note=registered-not-simulated\n",
                (unsigned long)attempt,(unsigned long)s_import_runtime.cups_registered,
                (unsigned long)s_import_runtime.cups_matches_before,
                (unsigned long)s_import_runtime.cups_matches_after,
                (unsigned long)s_import_runtime.cups_titles_before,
                (unsigned long)s_import_runtime.cups_titles_after);
        fprintf(stderr,"[living-world] REAL TEAM-file coverage: countries=%lu/%lu "
            "skipped=%lu rounds-unsupported=%lu files-with-clubs=%lu/%lu "
            "imported-clubs=%lu scheduled-leagues=%lu\n",
            (unsigned long)s_import_audit.supported_countries,
            (unsigned long)s_import_audit.candidate_countries,
            (unsigned long)s_import_audit.skipped_country_records,
            (unsigned long)s_import_audit.unsupported_rounds,
            (unsigned long)s_import_audit.team_files_with_clubs,
            (unsigned long)s_import_audit.team_files_attempted,
            (unsigned long)s_import_audit.imported_clubs,
            (unsigned long)s_import_audit.scheduled_leagues);
        fprintf(stderr,"[world-import] rows-seen=%lu imported=%lu excluded outside=%lu wrong-file=%lu unsupported-division=%lu LWE-rejected=%lu; OG registered cup slots 2=%lu 3=%lu missing=%lu other=%lu\n",
            (unsigned long)s_import_rows_seen,
            (unsigned long)s_import_audit.imported_clubs,
            (unsigned long)s_import_reasons[0],
            (unsigned long)s_import_reasons[1],
            (unsigned long)s_import_reasons[2],
            (unsigned long)s_import_reasons[3],
            (unsigned long)s_import_cup_records[0],
            (unsigned long)s_import_cup_records[1],
            (unsigned long)s_import_cup_records[2],
            (unsigned long)s_import_cup_records[3]);
        fprintf(stderr,
            "[living-world] pilot ready: %u clubs, %u groups; start=%u, "
            "native SWOS league schedule groups=%lu; imported countries=%u\n",
            (unsigned)ExpandedWorldLive_Clubs(),
            (unsigned)ExpandedWorldLive_Leagues(),(unsigned)World_FirstYear(),
            (unsigned long)ExpandedWorldLive_NativeScheduleLeagues(),
            imported_countries);
    }
}

/* Recover the CURRENT world league roster into the original OG career
 * division-offset tables BEFORE InitializeNewSeason builds the brackets.
 * Every member keeps its original immutable TEAM id/globalTeamNumber.
 * Two-pass validation prevents half-applied promotion state. Native OG
 * competition creation then resolves members with its existing loader,
 * including domestic cup entries and unmodified match callbacks.
 *
 * Scope: ordinary already-imported domestic clubs. National-only pools,
 * country-specific special playoffs and cup brackets outside the user's
 * country are not manufactured here. */
extern uint8_t _diyLeagueSeasonStateTable[];
extern uint8_t _diyLeagueScratchBuffer[];
int ExpandedWorldLive_StageNativeMobility(void) {
    s_native_mobility_prepared=0;
    if (!ExpandedWorldLive_Clubs()) return 0;
    static uint8_t seen[GLOBAL_TEAM_CAPACITY];    /* by global number: up to the int16 ABI ceiling (capacity plan phase 1) */
    static int8_t delta[GLOBAL_TEAM_CAPACITY];
    uint8_t source_files[256]={0};
    memset(seen,0,sizeof seen);memset(delta,0,sizeof delta);
    uint8_t season_division[65536];
    memset(season_division,255,sizeof season_division);
    const uint32_t world_leagues=ExpandedWorldLive_Leagues();
    for(uint32_t l=0;l<world_leagues;++l) {
        uint8_t country=0,division=0,clubs=0,scheduled=0;
        ExpandedLiveRow rows[32];
        uint32_t found=0;
        if(!ExpandedWorldLive_DivisionStatus(l,&country,&division,
                                              &clubs,&scheduled)) return 0;
        if(!scheduled) continue;
        if(!ExpandedWorldLive_Table(country,division,rows,32u,&found) ||
           found!=clubs) {
            fprintf(stderr,"[world-native-roster] no complete season roster "
                           "country=%u div=%u year=%u\n",
                    (unsigned)country,(unsigned)division,
                    (unsigned)ExpandedWorldLive_SeasonYear());
            return 0;
        }
        for(uint32_t j=0;j<found;++j) {
            if(season_division[rows[j].club]!=255u) return 0;
            season_division[rows[j].club]=division;
        }
    }
    uint32_t files=ExpandedWorldLive_ClubFiles(source_files,256u);
    if (!files) return 0;
    const uint16_t prev_skip=_skipLeagueNumbers;
    const uint16_t prev_loaded=_teamsLoaded;
    uint32_t mapped=0,changed=0;
    int valid=1;
    for(uint32_t i=0;i<files && valid;++i) {
        const uint8_t file=source_files[i];
        _skipLeagueNumbers=1;
        _teamsLoaded=0;
        if(LoadTeamFile(file)!=0) {valid=0;break;}
        uint16_t count=*(const uint16_t *)_teamFileBuffer;
        if(count>TEAM_FILE_MAX_TEAMS) {valid=0;break;}
        const TeamFileEx *teams=(const TeamFileEx *)(_teamFileBuffer+2);
        for(uint16_t j=0;j<count;++j) {
            const TeamFileEx *t=&teams[j];
            const uint16_t id=(uint16_t)(((uint16_t)t->team.countryNumber<<8)|
                                          t->team.teamOrdinal);
            const uint8_t division=season_division[id];
            if(division==255u) continue; /* Not a scheduled domestic club. */
            const unsigned global=(unsigned)t->team.globalTeamNumber;
            const int diff=(int)division-(int)(int8_t)t->team.league;
            if(global>=GLOBAL_TEAM_CAPACITY || division>=16u ||
               diff < -127 || diff > 127 ||
               (seen[global] && delta[global]!=diff)) {
                fprintf(stderr,"[world-native-roster] invalid mapping "
                               "team=%04x global=%u initial=%d current=%u\n",
                        (unsigned)id,global,(int)(int8_t)t->team.league,
                        (unsigned)division);
                valid=0;break;
            }
            seen[global]=1u;
            delta[global]=(int8_t)diff;
            ++mapped;
            if(diff) ++changed;
        }
    }
    _skipLeagueNumbers=prev_skip;
    /* LoadTeamFile replaced the shared team buffer; always force the next
     * native consumer to reload its own file (like the world importer). */
    _teamsLoaded=0;
    (void)prev_loaded;
    if(!valid) {
        fprintf(stderr,"[world-native-roster] rejected; original OG state "
                       "preserved, NOT a successful multi-year join\n");
        return 0;
    }
    for(unsigned g=0;g<GLOBAL_TEAM_CAPACITY;++g) {
        if(!seen[g]) continue;
        _diyLeagueSeasonStateTable[g]=(uint8_t)delta[g];
        _diyLeagueScratchBuffer[g]=(uint8_t)delta[g];
    }
    fprintf(stderr,"[world-native-roster] world year=%u native mapped=%lu "
                   "changed division=%lu source files=%lu\n",
            (unsigned)ExpandedWorldLive_SeasonYear(),
            (unsigned long)mapped,(unsigned long)changed,
            (unsigned long)files);
    s_native_mobility_prepared=mapped!=0u;
    return s_native_mobility_prepared;
}

#else
int ExpandedWorldLive_ImportAudit(ExpandedLiveImportAudit *out) {
    if (!out) return 0;
    *out=(ExpandedLiveImportAudit){0};
    return 1;
}
void ExpandedWorldLive_LoadOfferCountries(void) {}
int ExpandedWorldLive_StageNativeMobility(void) {return 0;}
int ExpandedWorldLive_NativeMobilityPrepared(void) {return 0;}
#endif
