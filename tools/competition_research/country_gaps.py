"""Derived country gap worklist. No source, decision or native-data writer.

The legacy bookmark entities remain EFEM_RESEARCH_V1. Matrix review targets
are separate, because a browser observation is not a native identity proof.
"""
from collections import Counter
from pathlib import Path
import sys
import country_operational
from gap_fields import states, wanted

SCHEMA = 'SWOS_MATRIX_GAPS_1'
FIELDS = ('name','identity','participants','format','regulation','movement',
          'qualification','july1','roundDates','competitionDays','evolution','seasonChange')
REQUIRED = {'club': ('name','identity','kit','coach','roster'),
            'player': ('identity','club','name','position','shirt')}


def review_ref(section, path, value):
    """A pointer for review only, not a V field or a native binding."""
    folder = str(Path(__file__).resolve().parents[1]/'data_compiler')
    if folder not in sys.path:sys.path.insert(0,folder)
    from verified_inputs import value_digest
    return {'section':section,'path':path,'sha256':value_digest(value)}


def project(doc, reviewed=(), errors=()):
    """Use exact existing keys and field states. Never infer a missing rule."""
    cc, world = doc['country'], doc['world']
    entities = []
    for row in doc['matrix']['rows'] + doc['matrix']['ceOnlyEntries']:
        s = states(row)
        fields = wanted(row, FIELDS)
        if s.get('calendar') in ('I','P') and not all(s.get(k)=='V' for k in ('roundDates','competitionDays')):
            fields.append('calendar')
        unknown = ['july1'] if s.get('july1','?') == '?' else []
        if fields or unknown:
            entities.append({'kind':'competition','row':row.get('row'),'researchKey':row.get('researchKey'),
                'name':row.get('name'),'inventoryPath':row.get('inventoryPath'),
                'technicalIdentity':row.get('technicalIdentity'),
                'gaps':{k:s.get(k,'?') for k in fields},'unknownApplicability':unknown,
                'evidenceByField':{k:row.get('evidenceByField',{}).get(k) for k in fields},
                'scope':'MATRIX_RESEARCH_NOT_PUBLICATION'})
    sections = doc['sections']
    reviewed_keys = {(p['domain'],p['identity']['key']) for _,p in reviewed if p['identity'].get('country')==cc}
    candidate_reviews = {}
    if world == '2627':
        section = sections['clubCandidates']
        for i,club in enumerate((section['data'] or {}).get('clubs',[])):
            # Provider ID is a research identity, not a native club key.
            if club.get('source') and club.get('sourceId') is not None:
                entities.append({'kind':'clubCandidate','source':club['source'],'sourceId':club['sourceId'],
                    'name':club.get('name'),'sourcePath':section['path'],'status':club.get('status'),
                    'gaps':{'nativeBinding':'?'},'reviewValueRefs':{k:review_ref('clubCandidates',['clubs',i,k],club[k])
                    for k in ('name','source','sourceId') if club.get(k) is not None},'scope':'REVIEW_CANDIDATE_NOT_REQUIRED_NEW_CLUB'})
        section = sections['extraCandidates']
        for i,club in enumerate((section['data'] or {}).get('clubs',[])):
            for j,group in enumerate(club.get('groups') or []):
                if not club.get('clubKey') or not group.get('normalizedName'):
                    continue
                key = 'cand:%s:%s' % (club['clubKey'],group['normalizedName'])
                pos = group.get('positionCandidate') or {}
                path=['clubs',i,'groups',j]
                refs={'clubKey':review_ref('extraCandidates',['clubs',i,'clubKey'],club['clubKey'])}
                for field in ('association','file'):
                    if club.get(field) is not None:
                        refs[field]=review_ref('extraCandidates',['clubs',i,field],club[field])
                if group.get('name') is not None:refs['name']=review_ref('extraCandidates',path+['name'],group['name'])
                if pos.get('status')=='ROLE_CANDIDATE' and type(pos.get('swosCode')) is int:
                    refs['position']=review_ref('extraCandidates',path+['positionCandidate','swosCode'],pos['swosCode'])
                observations=[]
                for k,observation in enumerate(group.get('observations',[])):
                    if not observation.get('evidence'):
                        continue
                    item={'source':observation.get('source'),'sourceId':observation.get('sourceId'),
                          'url':observation.get('evidence'),'scope':'SOURCE_OBSERVATION_NOT_CUTOFF_PROOF'}
                    item['reviewValueRefs']={field:review_ref('extraCandidates',path+['observations',k,field],observation[field])
                                             for field in ('source','sourceId','clubSourceId','name','season','evidence')
                                             if observation.get(field) is not None}
                    observations.append(item)
                if ('player',key) in reviewed_keys:
                    candidate_reviews.setdefault(key,[]).append({'reviewValueRefs':refs,'observations':observations})
                    continue
                entities.append({'kind':'playerCandidate','key':key,'clubKey':club['clubKey'],
                    'name':group.get('name'),'sourcePath':section['path'],'status':group.get('status'),
                    'gaps':{'identity':'?','club':'?','name':'P','position':'P' if pos.get('status')=='ROLE_CANDIDATE' else '?','shirt':'?'},
                    'sources':observations,
                    'reviewValueRefs':refs,'scope':'REVIEW_CANDIDATE_NOT_REQUIRED_PLAYER'})
        section = sections['rosterGaps']
        for key,club in sorted((section['data'] or {}).get('existing_club_gaps',{}).items()):
            gap, tests = club.get('capacity_gap'), club.get('test_slots')
            if club.get('association') not in (None,cc):
                raise ValueError('Foreign roster gap in country source')
            if (type(gap) is int and gap>0) or (type(tests) is int and tests>0):
                entities.append({'kind':'roster','clubKey':key,'name':club.get('name'),
                    'sourcePath':section['path'],'capacityGapTo30':gap,'testSlots':tests,
                    'gaps':{'roster':'I'},'scope':'RESEARCH_SNAPSHOT_NOT_LIVE_CAPACITY'})
    # The existing native packet validator/proof builder remains authoritative.
    if reviewed:
        import packets
        import verified_inputs
        from rosters import PROOF_FIELDS
        for origin,p in reviewed:
            ident = p['identity']
            if ident.get('country')!=cc or p['world']!=world:
                continue
            domain = p['domain']; required = REQUIRED[domain]
            if domain=='club':
                import native_updates
                if native_updates.bound(p):
                    required=('identity',)+tuple(k for k in ('coach','kit','stadium') if k in p['fields'])
            status = packets.field_status(p)
            gaps = {k:p['fields'].get(k,{}).get('state','?') for k in required
                    if status.get(k)!='PUBLISHABLE' or not verified_inputs.valid_v(p['fields'].get(k,{}))}
            reasons = {k:(status[k] if status[k]!='PUBLISHABLE' else 'INVALID_V_EVIDENCE') for k in gaps}
            if domain=='player' and not gaps:
                try:
                    proof = verified_inputs.proof_values(p,required)
                    reasons.update({k:'MISSING_PROOF_FIELD' for k in PROOF_FIELDS if k not in proof})
                except ValueError as exc:
                    reasons['proof'] = str(exc)
            if gaps or reasons:
                entities.append({'kind':'reviewedNative','domain':domain,'key':ident['key'],
                    'name':ident.get('name'),'sourcePath':str(origin),'gaps':gaps,'reasons':reasons,
                    'candidateReview':candidate_reviews.get(ident['key'],[]) if domain=='player' else [],
                    'scope':'PACKET_REVIEW_NOT_NATIVE_GATE'})
    return {'schema':SCHEMA,'country':cc,'world':world,'scope':'ONLY_GAPS_AND_REVIEW_TARGETS_NOT_SPORT_CERTIFICATION',
            'coachRegistry':doc['coachRegistry'],'sections':{k:v['state'] for k,v in sections.items() if k!='bookmarkWorklist'},
            'entities':entities,'counts':dict(Counter(e['kind'] for e in entities)),
            'errors':list(errors),'unscopedNativePacketsNotAssigned':sum(p['identity'].get('country') is None for _,p in reviewed)}


def crest_inventory(root, doc):
    """Existing saved assets only. Provider UID is not a native identity."""
    if doc['world'] != '2627':
        return []
    from country_data import ROSTER
    folder = str(Path(__file__).resolve().parents[2]/'SWOS_Roster_Research')
    if folder not in sys.path:sys.path.insert(0,folder)
    from efem_assets import stored_crest
    from efem_roster_source import selected
    cc=doc['country'];out=Path(root)/ROSTER
    data=doc['sections']['rosterGaps']['data'] or {}
    assets=[]
    for key,row in sorted(data.get('efemResearch',{}).items()):
        if row.get('kind')!='clubs' or key!='clubs:'+str(row.get('id')):
            continue
        cid=str(row['id']);url=selected(row,'crest')
        rel=selected(row,'crestFile');sha=selected(row,'crestSha256')
        if not (url or rel or sha):continue
        valid=stored_crest(out,rel,sha,cc,cid)
        asset={'kind':'clubCrest','source':'EFEM/FM','sourceId':cid,'name':selected(row,'name'),
               'url':url,'state':'LOCAL_VALID' if valid else ('LOCAL_INVALID' if rel or sha else 'URL_ONLY'),
               'scope':'SOURCE_ASSET_NOT_NATIVE_BINDING'}
        if valid:
            asset.update(file=rel,sha256=sha,reviewValueRefs={})
            for k,value in (('crestFile',rel),('crestSha256',sha)):
                for i,obs in enumerate(row['fields'].get(k,[])):
                    if obs.get('value')==value:
                        asset['reviewValueRefs'][k]=review_ref('rosterGaps',['efemResearch',key,'fields',k,i,'value'],value)
        assets.append(asset)
    from bookmark_formats import FM_SCHEMA, SORT_SCHEMA
    from fm_roster_source import entity, provider, safe
    from sortitoutsi_bookmark import route
    from efem_assets import stored_competition_crest
    candidates={}
    for source_url,records in sorted(data.get('fmResearch',{}).items()):
        if not isinstance(records,dict):continue
        for digest,snapshot in sorted(records.items()):
            ev=snapshot.get('bookmarkEvidence') or {}
            schema=ev.get('schema')
            if schema not in (FM_SCHEMA,SORT_SCHEMA):continue
            for kind,field in (('competitionCrest','competition'),('clubCrest','club')):
                row=ev.get(field) or {}
                uid,url=row.get('uid'),row.get('crestUrl')
                if not isinstance(uid,str) or not uid.isdigit() or not isinstance(url,str) or not url:
                    continue
                route_kind='competitions' if kind=='competitionCrest' else 'clubs'
                if schema==FM_SCHEMA:
                    from bookmark_formats import fm_route
                    if not fm_route(source_url,route_kind,uid):continue
                    if kind=='competitionCrest' and row.get('nation')!=cc:continue
                    if kind=='clubCrest' and not snapshot.get('sourceNation'):continue
                else:
                    if not route(source_url,route_kind,uid) or not str(ev.get('nationUid','')).isdigit():continue
                key=(kind,provider(source_url),uid)
                item=candidates.setdefault(key,{'names':set(),'urls':set(),'local':{},'invalid':False})
                if isinstance(row.get('name'),str):item['names'].add(row['name'])
                item['urls'].add(url)
                rel,sha=row.get('crestFile'),row.get('crestSha256')
                if rel or sha:
                    validator=stored_competition_crest if kind=='competitionCrest' else stored_crest
                    if validator(out,rel,sha,cc,uid):
                        item['local'][sha]={'file':rel,'sha256':sha,'reviewValueRefs':{
                            'crestFile':review_ref('rosterGaps',['fmResearch',source_url,digest,'bookmarkEvidence',field,'crestFile'],rel),
                            'crestSha256':review_ref('rosterGaps',['fmResearch',source_url,digest,'bookmarkEvidence',field,'crestSha256'],sha)}}
                    else:item['invalid']=True
    for (kind,source,uid),item in sorted(candidates.items()):
        asset={'kind':kind,'source':source,'sourceId':uid,'names':sorted(item['names']),
               'urls':sorted(item['urls']),'scope':'SOURCE_ASSET_NOT_NATIVE_BINDING'}
        local=item['local']
        asset['state']=('LOCAL_CONFLICT' if len(local)>1 else 'LOCAL_INVALID' if item['invalid']
                        else 'LOCAL_VALID' if local else 'URL_ONLY' if len(item['urls'])==1 else 'URL_CONFLICT')
        if len(local)==1 and not item['invalid']:asset.update(next(iter(local.values())))
        assets.append(asset)
    # Explicit pack source selections are separate from EFEM/FM web evidence.
    folders={'clubCrest':'crests','competitionCrest':'competition_crests','trophy':'trophies','genericTrophy':'generic_trophies'}
    local=(doc['sections'].get('localAssets',{}).get('data') or {}).get('assets',{})
    for key,row in sorted(local.items()):
        kind,uid=row.get('kind'),row.get('sourceId')
        if kind not in folders or key!=kind+':'+str(uid) or row.get('source')!='FM_GRAPHICS':
            raise ValueError('invalid local pack asset identity: '+key)
        rel,digest=row.get('crestFile'),row.get('crestSha256')
        valid=stored_crest(out,rel,digest,cc,uid,_folder=folders[kind])
        asset={'kind':kind,'source':'FM_GRAPHICS','sourceId':uid,'state':'LOCAL_VALID' if valid else 'LOCAL_INVALID',
               'scope':'SOURCE_ASSET_NOT_NATIVE_BINDING','pack':row.get('pack'),'member':row.get('member')}
        if valid:
            asset.update(file=rel,sha256=digest,reviewValueRefs={k:review_ref('localAssets',['assets',key,k],row[k])
                         for k in ('crestFile','crestSha256')})
        assets.append(asset)
    return assets


def build(root, country, world='2627'):
    root = Path(root).resolve()
    # A generated worklist is an output, never a dependency of its replacement.
    doc = country_operational.capture(root,country,world,include_bookmark=False)
    reviewed, errors = [], []
    if world=='2627':
        folder = str(Path(__file__).resolve().parents[1]/'data_compiler')
        if folder not in sys.path:
            sys.path.insert(0,folder)
        import verified_inputs
        for domain in REQUIRED:
            ok,bad = verified_inputs.load(root,domain,countries={country})
            reviewed.extend((str(p.relative_to(root)),packet) for p,packet in ok)
            errors.extend({'domain':domain,'path':str(p.relative_to(root)),'reason':e} for p,e in bad)
    result=project(doc,reviewed,errors)
    result['crestAssets']=crest_inventory(root,doc)
    if world=='2627':
        roster_folder=str(root/'SWOS_Roster_Research')
        if roster_folder not in sys.path:sys.path.insert(0,roster_folder)
        from native_identity_review import native_inventory, binding_leads
        result['identityBindingCandidates']=binding_leads(native_inventory(root),country,doc['sections']['rosterGaps']['data'] or {})
    return result


def selftest():
    roster_folder=str(Path(__file__).resolve().parents[2]/'SWOS_Roster_Research')
    if roster_folder not in sys.path:sys.path.insert(0,roster_folder)
    row={'row':1,'name':'A','fields':{'name':'V','identity':'V','format':'P','movement':'NA','july1':'?'}}
    old={'row':2,'fields':{'july1':'NA','movement':'V'}}
    empty={'state':'MISSING_FILE','path':None,'data':None}
    doc={'country':'ECU','world':'2627','matrix':{'rows':[row],'ceOnlyEntries':[]},'coachRegistry':{'path':'global'},
         'sections':{'clubCandidates':empty,'extraCandidates':{'state':'PRESENT','path':'extras','data':{'clubs':[{'clubKey':'c','groups':[{'normalizedName':'p','name':'P','status':'NOMINAL_CANDIDATE'}]}]}},
                     'rosterGaps':{'state':'PRESENT','path':'gaps','data':{'existing_club_gaps':{'c':{'association':'ECU','capacity_gap':0,'test_slots':2}}}},
                     'bookmarkWorklist':empty}}
    import copy
    before=copy.deepcopy(doc)
    result=project(doc)
    assert doc==before and result['counts']=={'competition':1,'playerCandidate':1,'roster':1}
    c=result['entities'][0]
    assert c['gaps']['format']=='P' and not {'name','identity','movement','july1'} & c['gaps'].keys()
    assert c['unknownApplicability']==['july1']
    assert result['entities'][1]['key']=='cand:c:p' and result['entities'][2]['testSlots']==2
    from verified_inputs import materialize
    ref=result['entities'][1]['reviewValueRefs']['name']
    reviewed={'fields':{'name':{'state':'V','sources':[{'ref':'synthetic review'}],'valueRef':ref}}}
    assert materialize(reviewed,lambda name:doc['sections'][name]['data'])['fields']['name']['value']=='P' 
    doc['sections']['extraCandidates']['data']['clubs'][0]['groups'][0]['observations']=[
        {'source':'TM','sourceId':'123','evidence':'https://example.org','season':'2026/27'}]
    result=project(doc)
    observation=result['entities'][1]['sources'][0]
    assert observation['scope']=='SOURCE_OBSERVATION_NOT_CUTOFF_PROOF'
    assert observation['reviewValueRefs']['sourceId']['path'][-1]=='sourceId'
    assert result['entities'][1]['reviewValueRefs']['clubKey']==review_ref('extraCandidates',['clubs',0,'clubKey'],'c')
    incomplete={'domain':'player','world':'2627','season':'2026-27',
                'identity':{'key':'cand:c:p','country':'ECU','name':'P'},'fields':{}}
    result=project(doc,[('test',incomplete)])
    assert 'playerCandidate' not in result['counts']
    item=next(e for e in result['entities'] if e['kind']=='reviewedNative')
    assert item['candidateReview'][0]['observations'][0]['sourceId']=='123'
    assert item['candidateReview'][0]['reviewValueRefs']['name']==ref
    assert item['candidateReview'][0]['reviewValueRefs']['clubKey']['path']==['clubs',0,'clubKey']
    doc['world']='9697';doc['matrix']['rows']=[old]
    result=project(doc)
    assert result['counts']=={'competition':1} and 'july1' not in result['entities'][0]['gaps']
    from tempfile import TemporaryDirectory
    from hashlib import sha256
    import struct,zlib
    def chunk(tag,raw):
        return struct.pack('>I',len(raw))+tag+raw+struct.pack('>I',zlib.crc32(tag+raw)&0xffffffff)
    png=b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',1,1,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(b'\0\0\0\0'))+chunk(b'IEND',b'')
    with TemporaryDirectory() as td:
        from country_data import ROSTER
        root=Path(td);digest=sha256(png).hexdigest();rel=f'crests/ECU/12/{digest}.png'
        asset=root/ROSTER/rel;asset.parent.mkdir(parents=True);asset.write_bytes(png)
        obs=lambda v:[{'source':'EFEM','value':v}]
        row={'kind':'clubs','id':'12','fields':{'name':obs('Example'),'crestFile':obs(rel),'crestSha256':obs(digest)}}
        from bookmark_formats import FM_SCHEMA
        url='https://www.footballmanagerblog.org/database/fm27/competitions/56-cup'
        comp={'uid':'56','nation':'ECU','name':'Cup','crestUrl':'https://example.org/cup.png'}
        doc['world']='2627';doc['sections']['rosterGaps']['data']={'efemResearch':{'clubs:12':row},
            'fmResearch':{url:{'one':{'bookmarkEvidence':{'schema':FM_SCHEMA,'competition':comp}},'two':{'bookmarkEvidence':{'schema':FM_SCHEMA,'competition':comp}}}}}
        assets=crest_inventory(root,doc)
        assert [a['state'] for a in assets]==['LOCAL_VALID','URL_ONLY']
        assert len(assets[0]['reviewValueRefs'])==2
        crel=f'competition_crests/ECU/56/{digest}.png'
        casset=root/ROSTER/crel;casset.parent.mkdir(parents=True);casset.write_bytes(png)
        comp.update(crestFile=crel,crestSha256=digest)
        assert crest_inventory(root,doc)[1]['state']=='LOCAL_VALID'
        casset.write_bytes(b'wrong');assert crest_inventory(root,doc)[1]['state']=='LOCAL_INVALID'
        asset.write_bytes(b'wrong');assert crest_inventory(root,doc)[0]['state']=='LOCAL_INVALID'
    print('PASS matrix gap worklist: exact scope, verified and NA excluded, unknown applicability, candidate separation')
