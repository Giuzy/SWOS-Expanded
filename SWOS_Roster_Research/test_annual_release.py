"""Synthetic replacement transaction, using the existing real isolated CE gate."""
from copy import deepcopy
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from annual_release import describe, release, catalogue, WORLD, INI, BAKED, CLOCK, BUILD
from annual_registration import SCHEMA, decision_directory
from season_config import installed_year
from verified_extra_batch import SKILLS, checksum


def run():
    with TemporaryDirectory(prefix='swos_release_test_') as td:
        root=Path(td)/'active'; delta=Path(td)/'prepared'
        def put(base, rel, data):
            p=base/rel;p.parent.mkdir(parents=True,exist_ok=True)
            p.write_text(json.dumps(data) if isinstance(data,dict) else data,encoding='utf-8')
        def club(uid, ordinal, label):
            players=[dict(uuid=f'{uid}-P{i}',player_name=f'PLAYER {ordinal} {i}',position=i%7,
                          shirt_number=i+1,nationality=8,price=1,**dict.fromkeys(SKILLS,0)) for i in range(16)]
            return dict(uuid=uid,team=dict(country_number=8,team_ordinal=ordinal,league=0,team_name=label),
                        players=players,checksum=checksum(players))
        old=[club(f'C{i}',i,f'CLUB {i}') for i in range(6)]
        new=[deepcopy(old[0]),deepcopy(old[5]),club('MERGED',6,'MERGED'),club('NEW',7,'NEW')]
        new[0]['team']['team_name']='RENAMED'
        def teams(rows):return dict(type='team',country=8,country_name='SYNTHETIC',teams=rows)
        team= WORLD+'teams/ENGLAND.json'
        put(root,team,teams(old));put(delta,team,teams(new))
        for base,year,n in ((root,2026,6),(delta,2027,4)):
            put(base,WORLD+'competitions/leagues.json',dict(type='league',count=1,leagues=[dict(id='_englishLeague',comp=dict(comp_id=46,type=0,team_number=8,begin_month=56,end_month=32,name_table_offset=33,reserved=0,team_list_offset=0,seed_reorder_flag=0),divisions_count=1,rounds=2,points_for_win=3,substitutes=3,max_subs=3,divisions=[dict(teams=n,promoted=0,promoted_po=0,relegated=0,relegated_po=0,qualifier_link_offset=0)],reserved1=0,name=['SYNTHETIC LEAGUE','SYNTHETIC LEAGUE'])]))
            fp=f'{year:016x}'
            put(base,INI,f'tag=2627\nname=World {year}-{(year+1)%100:02d}\nfingerprint={fp}\n')
            put(base,BAKED,f'case WORLD_2627: return "{fp}";\n')
        put(root,WORLD+'competitions/league_calendar.json',dict(schema=1,kind='SWOS_EXPANDED_CE_LEAGUE_CALENDAR',world='2627',owner='COMPETITION_ENGINE_DATE_PLANNER',count=1,leagues=[dict(id='_englishLeague',team_number=8,comp_id=46,first_match='08-01',last_match='05-31',last_match_year_offset=1,match_weekdays='SAT',extra_weekdays='WED',breaks=[],min_rest_days=2)]))
        put(root,WORLD+'competitions/team_files.json',dict(files=[],aliases=[]))
        put(root,WORLD+'competitions/ce_competitions.json',dict(schema=1,kind='SWOS_EXPANDED_CE_COMPETITIONS',world='2627',owner='COMPETITION_ENGINE',competitions=[]))
        put(root,'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json',dict(records=[dict(fifa='ENG',expanded=dict(nationality=8),source=dict(team_file=8))]))
        put(root,CLOCK,'static const uint16_t kFirstYear[WORLD_COUNT] = { 1996, 2026 };\n')
        put(root,BUILD,'#define SWOS_EXPANDED_VERSION "00.13.434"\n')
        put(root,'save/AUTO2627.CAR','old-career-bytes');put(root,'data_json/worlds/9697/untouched.json','legacy')
        def ident(row):return dict(clubKey=row['uuid'],source='TM',sourceId=row['uuid'],name=row['team']['team_name'])
        def event(kind,before,after):return dict(kind=kind,before=[ident(r) for r in before],after=[ident(r) for r in after],state='V',date='2027-06-20',sources=[dict(ref='synthetic')],evidence='synthetic',identityEvidence='synthetic')
        events=[event('RENAME',[old[0]],[new[0]]),event('MERGER',old[1:3],[new[2]]),event('REFOUNDATION',[old[3]],[new[3]]),event('DISSOLUTION',[old[4]],[])]
        doc=dict(schema=SCHEMA,country='ENG',researchYear=2027,approvedBy='synthetic',clubLifecycle=events)
        dp=decision_directory(root,2027)/'ENG.json'
        put(root,dp.relative_to(root).as_posix(),doc)
        review=describe(root,delta,2027)[0]|dict(state='V',approvedBy='synthetic',sources=[dict(ref='synthetic')],evidence='synthetic',version='00.13.435')
        unchanged=root/(WORLD+'competitions/league_calendar.json'); original=unchanged.read_bytes()
        report=release(root,delta,2027,review,apply=True)
        assert report['clubChanges']==dict(removed=4,added=2,renamed=1,moved=0),report
        assert report['gate']==dict(years=2,checks=24,restores=24),report
        assert installed_year(root)==2027 and unchanged.read_bytes()==original
        assert (root/'save/AUTO2627.CAR').read_text()=='old-career-bytes'
        assert (root/'data_json/worlds/9697/untouched.json').read_text()=='legacy'
        rows=json.loads((root/team).read_text())['teams'];assert rows[1]==old[5] and rows[0]['players']==old[0]['players']
        assert len(catalogue(root)[0])==4
        print('PASS annual replacement: real synthetic CE 24 checks/restores, lifecycle, continuing UUID/records, old CAR and 9697 unchanged')


if __name__=='__main__':run()
