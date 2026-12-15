"""Synthetic, actual codecs/catalogue/annual storage stage; no live publication."""
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
import json
from annual_pool import digest, inventory, codec, bind_registration_inventory, stage as roster_stage
from annual_storage import WORLD,POOL,pack,unpack,stage,KIT_FIELDS
from annual_release import catalogue,reconcile,describe,INI,BAKED,CLOCK,BUILD
from annual_registration import SCHEMA, decision_directory
from verified_extra_batch import checksum
from native_identity_review import native_inventory
from squad_limit_profile import league_id
from native_clubs import encode


def run():
    parse,player_encode=codec(); parent=str(league_id((8,46,0))); pool_parent='POOL:'+parent
    def person(i, prefix='A'):
        raw=(bytes([8,3,i+1])+(f'{prefix} PLAYER {i}').encode().ljust(23,b'\0')+
             bytes([(0 if i==0 else 6)<<5,0,2,0x12,0x34,0x56,9,1,2,3,4,5]))
        assert len(raw)==38
        p=dict(parse(raw),uuid=f'{prefix}-P{i}',research={'source':'TM','source_id':f'{prefix}{i}',
               'full_name':f'{prefix} player {i}','membership_cutoff':'2026-07-01'},extraWitness={'slot':i})
        if i==20:
            p['nationality']=157;raw=bytes([157])+raw[1:]
        assert player_encode(p)==raw
        return p
    def club(uid,raw,name,players,division):
        file,slot=map(int,raw.split(':')); head=dict(country_number=file,team_ordinal=slot-1,global_team_number=slot-1,
            league=division,team_name=name,coach_name='COACH',tactics=2,player_numbers=list(range(16)),team_controls=0)
        for side in KIT_FIELDS:head.update(zip(side,[0,1,2,3,4]))
        t={'uuid':uid,'team':head,'players':deepcopy(players[:16]),'checksum':checksum(players[:16])}
        x={'uuid':uid,'team':{k:head[k] for k in ('country_number','team_ordinal','team_name')},
           'checksum':t['checksum'],'extra_players':deepcopy(players[16:])}
        return t,x
    def pool(pid,raw,name):
        f,s=map(int,raw.split(':'))
        return dict(pool_id=pid,key=raw,proposed_native_file=f,proposed_native_ordinal=s-1,country=8,name=name,
            native_name=name,home_pyramid_division=0,identity_status='REAL_NAME_TEST_PLAYERS',administrative_test=False,
            roster={'template':'TEST_ZERO','base_slots':16})
    def move(uid,origin,dest):
        return [{'field':'leagueTransitions','country':'ENG','decision':{'club':{'clubKey':uid},
                'from':{'competitionId':origin},'to':{'competitionId':dest}}}]
    def review(uid,pid,origin,dest,raw1,raw2,src,tgt,year):
        return dict(clubUuid=uid,poolId=pid,fromStorage=origin,toStorage=dest,fromRaw=raw1,toRaw=raw2,
            sourceSha256=digest(src),targetSha256=digest(tgt),state='V',cutoff=f'{year}-07-01',
            sources=[{'ref':'synthetic exact binding'}],identityEvidence='same society and UUID',membershipEvidence='reviewed movement')
    def blocked(fn,*args):
        try:fn(*args)
        except (ValueError,KeyError):return
        raise AssertionError('unsafe conversion accepted')
    def td(rows):return dict(type='team',country=8,country_name='SYNTHETIC',teams=rows)
    def xd(rows):return dict(type='squad_extras',world='2627',country=8,teams=rows)
    def pd(rows,n):return dict(schema=1,world='2627',clubs=rows,storage={'next_pool_id':n},countries=[])
    def write(root,files):
        for rel,b in files.items():
            p=root/rel;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(b)
    def read(b):return json.loads(b)
    team_path=WORLD+'teams/ENG.json';extra_path=WORLD+'squad_extras/ENG.json'
    with TemporaryDirectory(prefix='swos_storage_') as d:
        root=Path(d)/'active';prepared=Path(d)/'prepared'
        roster=[person(i) for i in range(22)];a,ax=club('A','8:1','CLUB A',roster,0)
        b,bx=club('B','8:2','CLUB B',[person(i,'B') for i in range(16)],0)
        # Other real TEAM remains, so the active catalogue never becomes empty.
        baseline={team_path:encode(td([a,b])),extra_path:encode(xd([ax,bx])),POOL:encode(pd([],1)),
            WORLD+'competitions/leagues.json':encode({'leagues':[{'comp':{'type':0,'team_number':8,'comp_id':46},'divisions':[{'teams':2}]}]}),
            WORLD+'competitions/team_files.json':encode({'files':[],'aliases':[]}),
            WORLD+'competitions/league_calendar.json':encode({}),WORLD+'competitions/ce_competitions.json':encode({}),
            'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json':encode({'records':[{'fifa':'ENG','expanded':{'nationality':8},'source':{'team_file':8}}]}),
            CLOCK:b'kFirstYear[WORLD_COUNT] = { 1996, 2026 };\n',INI:b'tag = 2627\nname = World 2026-27\nfingerprint = 0000000000000001\n',
            BAKED:b'case WORLD_2627: return "0000000000000001";\n',BUILD:b'#define SWOS_EXPANDED_VERSION "00.13.434"\n'}
        write(root,baseline);source={p:(root/p).read_bytes() for p in baseline};p=pool(1,'8:99','CLUB A')
        delta={team_path:encode(td([b])),extra_path:encode(xd([bx])),POOL:encode(pd([p],2))}
        review1=review('A',1,'TEAM','POOL','8:1','8:99',{'team':a,'extra':ax},p,2027)
        docs={'ENG':dict(schema=SCHEMA,country='ENG',researchYear=2027,approvedBy='synthetic',registrations=[],nativeClubStorage=[review1])}
        write(prepared,delta);dp=decision_directory(root,2027)/'ENG.json';dp.parent.mkdir(parents=True);dp.write_bytes(encode(docs['ENG']))
        desc,old,out=describe(root,prepared,2027)
        assert len(desc['storageConversions'])==1 and describe(root,prepared,2027)[2]==out
        assert all((root/k).read_bytes()==v for k,v in source.items())
        pool_row=read(out[POOL])['clubs'][0];nb=pool_row['roster']['nativeBinding'];assert nb['clubUuid']=='A'
        assert [x['metadata']['uuid'] for x in nb['players']]==[x['uuid'] for x in roster]
        demoted=Path(d)/'demoted';write(demoted,out)
        before,_=catalogue(root);after,ni=catalogue(demoted);assert after['A']['membership']==pool_parent
        assert reconcile(before,after,move('A',parent,pool_parent),desc['storageConversions'])==dict(removed=0,added=0,renamed=0,moved=1)
        blocked(reconcile,before,after,move('A',parent,pool_parent));blocked(reconcile,before,after,[],desc['storageConversions'])
        _,idx=inventory(demoted,ni);i=idx[1];assert not i['issues'];assert i['clubUuid']=='A'
        # A reviewed provider binding after demotion must keep the original UUID.
        bindings=[dict(sourceSlot=j,sha256=i['slots'][j]['sha256'],source='TM',sourceId=f'A{j}',fullName=f'A player {j}',
                   sources=[{'ref':'synthetic source'}],identityEvidence='same person',membershipEvidence='same club') for j in range(22)]
        binding_doc={'ENG':{'nativePoolBindings':[dict(poolId=1,poolKey='8:99',expectedRowSha256=i['expectedRowSha256'],state='V',
            cutoff='2027-07-01',sources=[{'ref':'synthetic'}],membershipEvidence='same club',players=bindings)]}}
        bound=bind_registration_inventory(ni,idx,binding_doc,base_year=2027)
        assert bound['clubs']['A']['players']==[x['uuid'] for x in roster]
        rs=dict(poolId=1,poolKey='8:99',expectedRowSha256=i['expectedRowSha256'],state='V',cutoff='2028-07-01',
                sources=[{'ref':'synthetic'}],membershipEvidence='same roster',slots=[dict(sourceSlot=j,sha256=i['slots'][j]['sha256'],shirt=j+1) for j in range(22)])
        unchanged,ids,_=roster_stage(read(out[POOL]),idx,{'ENG':{'nativePoolRosters':[rs]}},2028)
        assert ids==[1] and unchanged==read(out[POOL])
        changed_review=deepcopy(rs);changed_review['slots'][0]['shirt']=90
        changed,_,_=roster_stage(read(out[POOL]),idx,{'ENG':{'nativePoolRosters':[changed_review]}},2028)
        ch=changed['clubs'][0]['roster'];assert ch['nativeBinding']['players'][0]['metadata']==nb['players'][0]['metadata']
        assert ch['nativeBinding']['players'][0]['sha256']!=nb['players'][0]['sha256'] and bytes.fromhex(ch['real_players'][0]['record'])[2]==90
        # Promotion restores exact player data, UUIDs, research, shirts and non-storage team fields.
        test_players=[dict(person(j,'T'),player_name='TEST') for j in range(16)]
        target,_=club('A','8:3','CLUB A',test_players,0);target['team']['tactics']=0
        delta2={team_path:encode(td([b,target])),extra_path:encode(xd([bx])),POOL:encode(pd([],2))}
        review2=review('A',1,'POOL','TEAM','8:99','8:3',pool_row,{'team':target,'extra':None},2028)
        docs2={'ENG':{'nativeClubStorage':[review2]}}
        out2,proof=stage(demoted,out,out|delta2,2028,docs2)
        promoted=Path(d)/'promoted';write(promoted,out2)
        c,inv=catalogue(promoted)
        assert reconcile(after,c,move('A',pool_parent,parent),proof)==dict(removed=0,added=0,renamed=0,moved=1)
        t=next(r for r in read(out2[team_path])['teams'] if r['uuid']=='A');x=next(r for r in read(out2[extra_path])['teams'] if r['uuid']=='A')
        assert t['players']+x['extra_players']==roster and t['checksum']==a['checksum'] and t['team']['tactics']==a['team']['tactics']
        assert [player_encode(p) for p in t['players']+x['extra_players']]==[player_encode(p) for p in roster]
        assert all((demoted/k).read_bytes()==v for k,v in out.items())
        # Existing packed legacy pool: only explicit complete provider reviews may
        # create the already approved native technical UUID binding at promotion.
        legacy=deepcopy(pool_row);legacy['roster'].pop('nativeBinding')
        legacy_root=Path(d)/'legacy';legacy_files=out|{POOL:encode(pd([legacy],2))};write(legacy_root,legacy_files)
        legacy_cat,legacy_inv=catalogue(legacy_root);_,legacy_idx=inventory(legacy_root,legacy_inv)
        assert 'POOL:1' in legacy_cat and 'A' not in legacy_cat
        old_index=legacy_idx[1]
        legacy_review=deepcopy(binding_doc['ENG']['nativePoolBindings'][0]);legacy_review['expectedRowSha256']=old_index['expectedRowSha256']
        legacy_transition=review('A',1,'POOL','TEAM','8:99','8:3',legacy,{'team':target,'extra':None},2028)
        legacy_docs={'ENG':{'nativeClubStorage':[legacy_transition],'nativePoolBindings':[legacy_review]}}
        lo,lp=stage(legacy_root,legacy_files,legacy_files|delta2,2028,legacy_docs)
        legacy_promoted=Path(d)/'legacy_promoted';write(legacy_promoted,lo);lc,li=catalogue(legacy_promoted)
        assert reconcile(legacy_cat,lc,move('A',pool_parent,parent),lp)['moved']==1
        from annual_pool import pool_player_uuid
        assert set(li['clubs']['A']['players'])=={pool_player_uuid('TM',f'A{j}') for j in range(22)}
        assert [player_encode(p) for p in next(r for r in read(lo[team_path])['teams'] if r['uuid']=='A')['players']]==[player_encode(p) for p in roster[:16]]
        bad=deepcopy(legacy_docs);bad['ENG']['nativePoolBindings'][0]['players'].pop();blocked(stage,legacy_root,legacy_files,legacy_files|delta2,2028,bad)
        blocked(stage,legacy_root,legacy_files,legacy_files|delta2,2028,{'ENG':{'nativeClubStorage':[legacy_transition]}})
        print('PASS legacy SHARED_POOL -> TEAM: complete reviewed provider binding only; incomplete/missing binding blocked')
        # All unsafe replacements fail before returning any publishable delta.
        for bad in (dict(review1,sourceSha256='stale'),dict(review1,targetSha256='stale'),dict(review1,cutoff='2028-07-01'),dict(review1,state='P'),dict(review1,poolId=2)):
            blocked(stage,root,old,old|delta,2027,{'ENG':{'nativeClubStorage':[bad]}})
        blocked(stage,root,old,old|delta,2027,{'ENG':{'nativeClubStorage':[review1,review1]}})
        blocked(stage,root,old,old|{POOL:delta[POOL]},2027,docs)
        blocked(stage,demoted,out,out|{team_path:delta2[team_path]},2028,docs2)
        bad=deepcopy(p);bad['roster']['real_players']=[{'slot':0,'record':'00'*38}];blocked(pack,a,ax,bad)
        # Existing placeholders keep their exact bytes and UUIDs, not a new template.
        mixed=deepcopy(roster)
        for slot in (1,2,17,18):mixed[slot]['player_name']='TEST';mixed[slot].pop('research',None)
        mt,mx=club('A','8:1','CLUB A',mixed,0);mp=deepcopy(p);pack(mt,mx,mp)
        assert mp['identity_status']=='REAL_NAME_TEST_PLAYERS'
        mixed_root=Path(d)/'mixed';write(mixed_root,out|{POOL:encode(pd([mp],2))})
        _,mi=catalogue(mixed_root);_,midx=inventory(mixed_root,mi)
        assert midx[1]['placeholderSlots']==[1,2,17,18] and not midx[1]['issues']
        mtgt=deepcopy(target);mextra=unpack(mp,midx[1],mtgt,None)
        assert mtgt['players']+mextra['extra_players']==mixed
        assert [player_encode(p) for p in mtgt['players']+mextra['extra_players']]==[player_encode(p) for p in mixed]
        # Same display name with distinct existing UUIDs/slots and shirts is
        # not a merge or a new identity. A native coach may fill all 23 bytes.
        hom=deepcopy(roster);hom[1]['player_name']=hom[2]['player_name']
        ht,hx=club('A','8:1','CLUB A',hom,0)
        ht['team']['coach_name']='Pyatetskiy Korneev Niki'
        hp=deepcopy(p);pack(ht,hx,hp)
        hroot=Path(d)/'homonyms';write(hroot,out|{POOL:encode(pd([hp],2))})
        _,hi=catalogue(hroot);_,hidx=inventory(hroot,hi);assert not hidx[1]['issues']
        htarget=deepcopy(target);htarget['team']['coach_name']=ht['team']['coach_name']
        he=unpack(hp,hidx[1],htarget,None)
        assert htarget['players']+he['extra_players']==hom
        assert hp['roster']['coach']==ht['team']['coach_name'] and len(hp['roster']['coach'])==23
        bad=deepcopy(hp);bad['roster']['nativeBinding']['players'][1]['metadata']['uuid']=hom[2]['uuid'];blocked(unpack,bad,hidx[1],deepcopy(htarget),None)
        bad=deepcopy(ht);bad['team']['coach_name']+='X';blocked(pack,bad,hx,deepcopy(p))
        bad=deepcopy(a);bad['players'][1]['shirt_number']=bad['players'][2]['shirt_number'];bad['checksum']=checksum(bad['players']);blocked(pack,bad,None,deepcopy(p))
        print('PASS bound mixed roster: 22 exact records including four existing TEST, homonyms, 23-byte coach, duplicate UUID/shirt and long coach blocked')
        bad=deepcopy(pool_row);bad['roster']['nativeBinding']['players'][0]['sha256']='stale';blocked(unpack,bad,i,deepcopy(target),None)
        bad=deepcopy(target);bad['players'][0]=person(0,'C');blocked(unpack,pool_row,i,bad,None)
        print('PASS whole-club TEAM -> SHARED_POOL -> TEAM: 22 UUIDs, all 38-byte records, metadata, coach, kits, no active writes, reviewed movement, negative guards')


if __name__=='__main__':run()
