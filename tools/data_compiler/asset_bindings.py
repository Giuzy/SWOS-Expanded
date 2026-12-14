"""Derived local crest assets from explicit canonical decisions, never name joins.

No UI or sporting reader is changed. The manifest is a technical projection
for the future approved renderer; original source images remain untouched.
"""
import json
import sys
from pathlib import Path
from copy import deepcopy
from collections import Counter
import publish_files
import verified_inputs

ROOT=Path(__file__).resolve().parents[2]
DEST='assets/crests/2627'
SCHEMA='SWOS_NATIVE_CREST_BINDINGS_1'
REVIEW_SCHEMA='SWOS_CREST_BINDING_REVIEW_1'


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def native_targets(root,country,*,with_labels=False):
    """Existing active native identity only: no allocation or guest aliases."""
    folder=str(ROOT/'SWOS_Roster_Research')
    if folder not in sys.path:sys.path.insert(0,folder)
    from native_roster_scope import raw_key, active_rows, national_scope
    world=root/'data_json/worlds/2627'; base=world/'competitions'
    docs={p:read(p) for p in (world/'teams').glob('*.json')}
    manifest=read(base/'team_files.json') if (base/'team_files.json').is_file() else {}
    skipped=active_rows(docs,{},manifest)
    _,associations=national_scope(read(root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json')['records'],manifest)
    targets={}; labels={}; raw_claims=set()
    def add(key, identity, label):
        if key in targets:
            raise ValueError('duplicate native crest identity: '+key)
        targets[key]=identity
        labels[key]=label
    for doc in docs.values():
        for row in doc['teams']:
            raw=raw_key(row)
            if raw in skipped or associations.get(row['team']['country_number'])!={country}:continue
            if row['team']['country_number'] in range(80,86):continue
            if raw in raw_claims:raise ValueError('duplicate native club slot: '+raw)
            raw_claims.add(raw)
            add('club:'+row['uuid'],{'stableClub':raw,'uuid':row['uuid']},row['team']['team_name'])
    for row in read(base/'ce_competitions.json')['competitions']:
        if associations.get(row.get('country'))=={country} and isinstance(row.get('packet_key'),str):
            add('ce:'+str(row['id']),{'ceId':row['id'],'packetKey':row['packet_key']},row.get('name'))
    for row in read(base/'leagues.json')['leagues']:
        c=row['comp']
        if c.get('type')!=0 or associations.get(c['team_number'])!={country}:continue
        for d in range(len(row['divisions'])):
            key='league:%d:%d:%d'%(c['team_number'],c['comp_id'],d)
            add(key,{'leagueId':row['id'],'countryNumber':c['team_number'],'compId':c['comp_id'],'division':d},
                row['divisions'][d].get('name') or row.get('id'))
    for key in list(targets):
        if key.startswith(('ce:','league:')):
            add('trophy:'+key,deepcopy(targets[key]),labels[key])
    return (targets,labels) if with_labels else targets


def plan(root,country,bindings,targets,manifest,read_section):
    """Accept only V bindings to a known native target, without replacing valid assets."""
    from efem_assets import stored_crest, stored_competition_crest
    from country_data import ROSTER
    if manifest.get('schema')!=SCHEMA or manifest.get('world')!='2627' or not isinstance(manifest.get('bindings'),dict):
        raise ValueError('Invalid native crest manifest')
    result=deepcopy(manifest);docs={};lines=[]
    counts=Counter(b.get('key') for b in bindings if isinstance(b,dict) and isinstance(b.get('key'),str))
    for b in bindings:
        try:
            if not isinstance(b,dict) or not isinstance(b.get('key'),str):
                raise ValueError('invalid asset binding')
            key=b['key']
            if counts[key]!=1 or key not in targets:
                raise ValueError('ambiguous or unresolved native target')
            if not verified_inputs.same_value(b.get('identity'),targets[key]):
                raise ValueError('native target identity changed')
            field=verified_inputs.materialize({'fields':{'crest':b['crest']}},read_section)['fields']['crest']
            if not verified_inputs.valid_v(field):raise ValueError('crest not verified')
            value=field['value']; cid=value['sourceId']; rel=value['crestFile']; digest=value['crestSha256']
            if not isinstance(value.get('source'),str) or not value['source'].strip() or not isinstance(cid,str) or not cid.isdigit():
                raise ValueError('invalid source identity')
            kind=value.get('assetKind','trophy' if key.startswith('trophy:') else
                           'clubCrest' if key.startswith('club:') else 'competitionCrest')
            allowed=({'trophy','genericTrophy'} if key.startswith('trophy:') else
                     {'clubCrest'} if key.startswith('club:') else {'competitionCrest'})
            if kind not in allowed:raise ValueError('asset kind does not match native target')
            folder={'clubCrest':'crests','competitionCrest':'competition_crests','trophy':'trophies','genericTrophy':'generic_trophies'}[kind]
            if not stored_crest(root/ROSTER,rel,digest,country,cid,_folder=folder):
                raise ValueError('local source raster missing, wrong owner or corrupt')
            source=(root/ROSTER/rel).resolve()
            data=source.read_bytes()
            # Exact source bytes again after validating the file, not just its name.
            import hashlib
            if hashlib.sha256(data).hexdigest()!=digest:raise ValueError('local raster changed')
            destination=DEST+'/images/'+digest+source.suffix
            entry={'country':country,'identity':targets[key],'source':value['source'],'sourceId':cid,
                   'file':destination,'sha256':digest,'sources':deepcopy(field['sources'])}
            if key.startswith('trophy:'):entry['assetKind']=kind
            old=result['bindings'].get(key)
            if old is not None and not verified_inputs.same_value(old,entry):
                raise ValueError('existing asset binding differs; preserve and review')
            p=root/destination
            if p.exists() and p.read_bytes()!=data:raise ValueError('existing asset bytes differ; preserve')
            if not p.exists():docs[destination]=data
            result['bindings'][key]=entry
            lines.append(('ALREADY_CURRENT ' if old==entry and p.is_file() else 'READY ')+key)
        except (ValueError,TypeError,KeyError,OSError,AttributeError) as exc:
            lines.append('BLOCKED '+str(b.get('key','?') if isinstance(b,dict) else '?')+': '+str(exc))
    if result!=manifest:docs[DEST+'/manifest.json']=result
    return docs,lines


def reviewed_selections(doc, approval, targets, assets, request):
    """Build existing crestBindings from exact, explicitly selected asset/target IDs.

    Source labels never identify a native club or competition. Preserve any
    existing conflicting binding and refer to original raster facts by digest.
    """
    cc=doc['country']
    if (approval is None or not isinstance(request,dict) or
            (request.get('schema'),request.get('country'),request.get('world'))!=(REVIEW_SCHEMA,cc,'2627') or
            request.get('expectedApprovalSha256')!=verified_inputs.value_digest(approval) or
            not isinstance(request.get('reviewedBy'),str) or not request['reviewedBy'].strip() or
            not isinstance(request.get('selections'),list) or not request['selections']):
        raise ValueError('explicit scoped review, existing approval and current approval digest required')
    updated=deepcopy(approval)
    rows=updated.setdefault('crestBindings',[])
    if not isinstance(rows,list):raise ValueError('crestBindings must be a list')
    by_key={}
    for row in rows:
        if not isinstance(row,dict) or not isinstance(row.get('key'),str) or row['key'] in by_key:
            raise ValueError('existing crest bindings invalid or ambiguous')
        by_key[row['key']]=row
    seen=set(); selected=[]
    for choice in request['selections']:
        if not isinstance(choice,dict):raise ValueError('invalid crest selection')
        key=choice.get('key')
        if (not isinstance(key,str) or key not in targets or key in seen or
                not verified_inputs.same_value(choice.get('identity'),targets[key])):
            raise ValueError('duplicate or changed native crest target')
        seen.add(key)
        kind='trophy' if key.startswith('trophy:') else 'clubCrest' if key.startswith('club:') else 'competitionCrest'
        if choice.get('assetKind',kind)!=kind:
            if kind=='trophy' and choice['assetKind']=='genericTrophy':kind='genericTrophy'
            else:raise ValueError('asset kind does not match native target')
        matches=[a for a in assets if a['kind']==kind and a.get('source')==choice.get('source') and a.get('sourceId')==choice.get('sourceId')]
        if (len(matches)!=1 or matches[0]['state']!='LOCAL_VALID' or
                not isinstance(choice.get('sha256'),str) or matches[0].get('sha256')!=choice['sha256']):
            raise ValueError('exact selected local crest missing, changed or conflicting')
        asset=matches[0]; refs=asset.get('reviewValueRefs') or {}
        if set(refs)!={'crestFile','crestSha256'}:raise ValueError('missing original crest evidence references')
        field={'state':'V','value':{'source':asset['source'],'sourceId':asset['sourceId']},
               'valueRefs':deepcopy(refs),'sources':[{'ref':request['reviewedBy']}]}
        if key.startswith('trophy:'):field['value']['assetKind']=kind
        entry={'key':key,'identity':deepcopy(targets[key]),'crest':field}
        if key in by_key:
            # Never replace a different decision, including its provenance.
            if not verified_inputs.same_value(by_key[key],entry):
                raise ValueError('existing crest binding differs; preserve and review')
        else:
            rows.append(entry)
        selected.append(entry)
    return updated,selected


def review(root,country,*,request=None,apply=False):
    """Read-only inventory or explicit canonical review; image writer stays run()."""
    import country_operational
    import country_gaps
    from country_data import ROSTER
    root=Path(root).resolve()
    guard=publish_files.snapshot_guard(root,publish_files.CE_READ_SET+(
        ROSTER+'/crests/**/*.png',ROSTER+'/crests/**/*.jpg',ROSTER+'/crests/**/*.webp',
        ROSTER+'/competition_crests/**/*.png',ROSTER+'/competition_crests/**/*.jpg',ROSTER+'/competition_crests/**/*.webp',
        ROSTER+'/trophies/**/*.png',ROSTER+'/generic_trophies/**/*.png',DEST+'/manifest.json',
        DEST+'/images/*.png',DEST+'/images/*.jpg',DEST+'/images/*.webp')) if apply else None
    doc=country_operational.capture(root,country,'2627',include_bookmark=False)
    approval=country_operational.generate_approval(doc)
    assets=country_gaps.crest_inventory(root,doc)
    targets,labels=native_targets(root,country,with_labels=True)
    result={'schema':REVIEW_SCHEMA,'country':country,'world':'2627',
            'expectedApprovalSha256':verified_inputs.value_digest(approval),
            'status':'REVIEW_REQUIRED' if approval is not None else 'MISSING_EXISTING_APPROVAL',
            'assets':assets,'targets':[{'key':k,'identity':v,'label':labels[k]} for k,v in sorted(targets.items())]}
    if request is None:
        if apply:raise ValueError('apply requires explicit crest selections')
        return result
    updated,selected=reviewed_selections(doc,approval,targets,assets,request)
    mf=root/DEST/'manifest.json'
    manifest=read(mf) if mf.exists() else {'schema':SCHEMA,'world':'2627','bindings':{}}
    _,lines=plan(root,country,selected,targets,manifest,lambda name:doc['sections'][name]['data'])
    if any(line.startswith('BLOCKED ') for line in lines):
        raise ValueError('; '.join(lines))
    result.update(status='PREVIEW_REVIEWED_BINDINGS',selected=selected,validation=lines)
    if apply:
        guard()
        if country_operational.capture(root,country,'2627',include_bookmark=False)!=doc:
            raise ValueError('crest evidence changed during review')
        if updated!=approval:
            country_operational.refresh(root,country,new_approval=updated,expected_approval=approval)
        result['status']='SAVED_REVIEWED_BINDINGS' if updated!=approval else 'ALREADY_CURRENT'
        result['expectedApprovalSha256']=verified_inputs.value_digest(updated)
    return result


def run(root,country,apply,domains):
    import country_operational
    from country_data import ROSTER
    root=Path(root).resolve()
    # No approved source mapping => no asset publication, no empty manifest.
    approval=country_operational.approval(root,country) or {}
    if not approval.get('crestBindings'):return []
    guard=publish_files.snapshot_guard(root,publish_files.CE_READ_SET+(
        ROSTER+'/crests/**/*.png',ROSTER+'/crests/**/*.jpg',ROSTER+'/crests/**/*.webp',
        ROSTER+'/competition_crests/**/*.png',ROSTER+'/competition_crests/**/*.jpg',ROSTER+'/competition_crests/**/*.webp',
        ROSTER+'/trophies/**/*.png',ROSTER+'/generic_trophies/**/*.png',DEST+'/manifest.json',
        DEST+'/images/*.png',DEST+'/images/*.jpg',DEST+'/images/*.webp')) if apply else None
    approval=country_operational.approval(root,country) or {}
    bindings=approval.get('crestBindings',[])
    if not isinstance(bindings,list):raise ValueError('crestBindings must be a list')
    bindings=[b for b in bindings if not isinstance(b,dict) or
              (('K' in domains and str(b.get('key','')).startswith('club:')) or
               ('C' in domains and not str(b.get('key','')).startswith('club:')))]
    if not bindings:return []
    mf=root/DEST/'manifest.json'
    manifest=read(mf) if mf.exists() else {'schema':SCHEMA,'world':'2627','bindings':{}}
    docs,lines=plan(root,country,bindings,native_targets(root,country),manifest,
                    lambda section:country_operational.section(root,country,'2627',section)['data'])
    if any(line.startswith('BLOCKED ') for line in lines):
        docs={}  # no partial publication of a reviewed asset batch
    written=publish_files.publish(docs,root,guard=guard) if apply and docs else 0
    return ['CREST '+line for line in lines]+['RESULT CREST | files planned=%d | written=%d | renderer not connected'%(len(docs),written)]


def selftest():
    from tempfile import TemporaryDirectory
    from country_data import ROSTER
    from hashlib import sha256
    import struct,zlib
    def chunk(tag,raw):
        return struct.pack('>I',len(raw))+tag+raw+struct.pack('>I',zlib.crc32(tag+raw)&0xffffffff)
    png=b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',1,1,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(b'\0\0\0\0'))+chunk(b'IEND',b'')
    with TemporaryDirectory() as td:
        root=Path(td);digest=sha256(png).hexdigest();rel='crests/ECU/42/'+digest+'.png'
        p=root/ROSTER/rel;p.parent.mkdir(parents=True);p.write_bytes(png)
        targets={'club:a':{'stableClub':'50:1','uuid':'a'}}
        row={'key':'club:a','identity':deepcopy(targets['club:a']),'crest':{'state':'V','sources':[{'ref':'synthetic review'}],
             'value':{'source':'EFEM','sourceId':'42','crestFile':rel,'crestSha256':digest}}}
        mf={'schema':SCHEMA,'world':'2627','bindings':{}}
        docs,lines=plan(root,'ECU',[row],targets,mf,lambda _:None)
        assert len(docs)==2 and lines==['READY club:a'] and not mf['bindings']
        assert publish_files.publish(docs,root)==2
        docs,lines=plan(root,'ECU',[row],targets,read(root/DEST/'manifest.json'),lambda _:None)
        assert not docs and lines==['ALREADY_CURRENT club:a']
        bad=deepcopy(row);bad['identity']['uuid']='other'
        assert not plan(root,'ECU',[bad],targets,mf,lambda _:None)[0]
        assert not plan(root,'ITA',[row],targets,mf,lambda _:None)[0]
        assert not plan(root,'ECU',[row,row],targets,mf,lambda _:None)[0]
        # Explicit review selects exact provider ID, digest and native identity;
        # the canonical decision contains refs, not another raster path copy.
        source={'crestFile':rel,'crestSha256':digest}
        refs={k:{'section':'rosterGaps','path':[k],'sha256':verified_inputs.value_digest(v)} for k,v in source.items()}
        assets=[{'kind':'clubCrest','source':'EFEM','sourceId':'42','state':'LOCAL_VALID','sha256':digest,'reviewValueRefs':refs}]
        doc={'country':'ECU'};app={'competitions':{},'approvedBy':'synthetic approval'}
        req={'schema':REVIEW_SCHEMA,'country':'ECU','world':'2627','reviewedBy':'synthetic asset review',
             'expectedApprovalSha256':verified_inputs.value_digest(app),
             'selections':[{'key':'club:a','identity':targets['club:a'],'source':'EFEM','sourceId':'42','sha256':digest}]}
        updated,selected=reviewed_selections(doc,app,targets,assets,req)
        assert 'crestBindings' not in app and selected==updated['crestBindings']
        docs,lines=plan(root,'ECU',selected,targets,mf,lambda _:source)
        assert lines==['READY club:a'] and docs
        repeated=dict(req,expectedApprovalSha256=verified_inputs.value_digest(updated))
        assert reviewed_selections(doc,updated,targets,assets,repeated)[0]==updated
        for change in ({'sha256':'wrong'},{'sourceId':'43'},{'identity':{'uuid':'other'}}, {'source':'OTHER'}):
            bad=dict(req,selections=[dict(req['selections'][0],**change)])
            try:reviewed_selections(doc,app,targets,assets,bad)
            except ValueError:pass
            else:raise AssertionError('unverified crest selection accepted')
        try:reviewed_selections(doc,app,targets,assets+[assets[0]],req)
        except ValueError:pass
        else:raise AssertionError('ambiguous asset accepted')

    # Exercise the actual canonical decision writer and asset publication,
    # including the common read-set guard (staging .tmp files are not inputs).
    import country_data, country_operational
    with TemporaryDirectory() as td:
        root=Path(td);digest=sha256(png).hexdigest();rel='crests/ECU/42/'+digest+'.png'
        p=root/ROSTER/rel;p.parent.mkdir(parents=True);p.write_bytes(png)
        def put(relative,obj):
            target=root/relative;target.parent.mkdir(parents=True,exist_ok=True)
            target.write_text(json.dumps(obj),encoding='utf-8');return target
        put(country_data.MATRIX,{'rows':[],'ceOnlyEntries':[]})
        app={'schema':country_operational.APPROVAL,'country':'ECU','world':'2627','approvedBy':'synthetic approval','competitions':{}}
        legacy=put(country_data.section_path('ECU','2627','approval'),app)
        obs=lambda v:[{'source':'EFEM','value':v}]
        put(country_data.section_path('ECU','2627','rosterGaps'),{'country':'ECU','world':'2627',
            'efemResearch':{'clubs:42':{'kind':'clubs','id':'42','fields':{'name':obs('Example'),'crestFile':obs(rel),'crestSha256':obs(digest)}}}})
        base='data_json/worlds/2627/'
        put(base+'teams/ECU.json',{'teams':[{'uuid':'a','team':{'country_number':50,'team_ordinal':0,'team_name':'EXAMPLE'}}]})
        put(base+'competitions/team_files.json',{})
        put(base+'competitions/ce_competitions.json',{'competitions':[]})
        put(base+'competitions/leagues.json',{'leagues':[]})
        put('docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json',{'records':[{'fifa':'ECU','expanded':{'nationality':50},'source':{'team_file':50}}]})
        before=legacy.read_bytes()
        preview=review(root,'ECU');assert preview['assets'][0]['state']=='LOCAL_VALID'
        req={k:preview[k] for k in ('schema','country','world','expectedApprovalSha256')}
        req.update(reviewedBy='synthetic operator',selections=[{'key':'club:a','identity':preview['targets'][0]['identity'],
                   'source':preview['assets'][0]['source'],'sourceId':'42','sha256':digest}])
        assert review(root,'ECU',request=req)['status']=='PREVIEW_REVIEWED_BINDINGS'
        assert not country_operational.path(root,'ECU','2627').exists()
        assert review(root,'ECU',request=req,apply=True)['status']=='SAVED_REVIEWED_BINDINGS'
        assert legacy.read_bytes()==before and not (root/DEST).exists()
        assert 'written=2' in run(root,'ECU',True,{'K'})[-1]
        assert 'written=0' in run(root,'ECU',True,{'K'})[-1]
        assert (root/DEST/'images'/f'{digest}.png').read_bytes()==png
        assert p.read_bytes()==png and legacy.read_bytes()==before
        req['expectedApprovalSha256']=review(root,'ECU')['expectedApprovalSha256']
        assert review(root,'ECU',request=req,apply=True)['status']=='ALREADY_CURRENT'
        # Exercise specific competition trophy AND logo through the actual C writer.
        from local_asset_pack import Pack,index,stage,REVIEW_SCHEMA as PACK_REVIEW
        put(base+'competitions/ce_competitions.json',{'competitions':[{'id':7,'country':50,'packet_key':'fixture','name':'EXAMPLE CUP'}]})
        folder=root/'external_pack';folder.mkdir()
        (folder/'config.xml').write_text('<record><record from="42" to="graphics/pictures/comp/42/logo"/>'
            '<record from="cup" to="graphics/pictures/comp/42/trophy"/></record>')
        # Different intact raster content, not a reuse of the club logo.
        logo=png.replace(chunk(b'IDAT',zlib.compress(b'\0\0\0\0')),chunk(b'IDAT',zlib.compress(b'\0\1\0\0')))
        cup=png.replace(chunk(b'IDAT',zlib.compress(b'\0\0\0\0')),chunk(b'IDAT',zlib.compress(b'\0\0\1\0')))
        (folder/'42.png').write_bytes(logo);(folder/'cup.png').write_bytes(cup)
        pack=Pack(folder)
        try:
            sel=stage(root,pack,{'schema':PACK_REVIEW,'world':'2627','country':'ECU','pack':folder.name,
                                 'reviewedBy':'synthetic review','selections':index(pack)['assets']})
            assert stage(root,pack,sel,apply=True)['written']==3
        finally:pack.close()
        preview=review(root,'ECU');targets={x['key']:x['identity'] for x in preview['targets']}
        req={k:preview[k] for k in ('schema','country','world','expectedApprovalSha256')}
        req.update(reviewedBy='synthetic operator',selections=[{'key':k,'identity':targets[k],
                   'source':'FM_GRAPHICS','sourceId':'42','sha256':sha256(raw).hexdigest()}
                   for k,raw in (('ce:7',logo),('trophy:ce:7',cup))])
        assert review(root,'ECU',request=req)['status']=='PREVIEW_REVIEWED_BINDINGS'
        assert review(root,'ECU',request=req,apply=True)['status']=='SAVED_REVIEWED_BINDINGS'
        assert 'written=3' in run(root,'ECU',True,{'C'})[-1]
        assert 'written=0' in run(root,'ECU',True,{'C'})[-1]
        mf=read(root/DEST/'manifest.json')['bindings']
        assert set(mf)=={'club:a','ce:7','trophy:ce:7'} and mf['trophy:ce:7']['assetKind']=='trophy'
        assert (root/mf['ce:7']['file']).read_bytes()==logo and (root/mf['trophy:ce:7']['file']).read_bytes()==cup
        assert mf['ce:7']['file']!=mf['trophy:ce:7']['file'] and legacy.read_bytes()==before
    print('PASS native crest projection: exact identity, local bytes, no-op, wrong owner and duplicates')
