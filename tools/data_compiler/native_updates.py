"""Verified missing metadata for existing native clubs, staged by domain K.

Uses the existing stableClub/uuid binding vocabulary, coach registry and
TEAM writer. No source discovery, allocation, sport data or save changes.
"""
from collections import Counter
from copy import deepcopy
import json
import re
from pathlib import Path

import coaches
import native_clubs as nc
import verified_inputs


def bound(packet):
    value = packet['fields'].get('identity', {}).get('value')
    return isinstance(value, dict) and ('stableClub' in value or 'uuid' in value)


def missing_coach(name):
    return isinstance(name, str) and (not name.strip() or name.upper().startswith('COACH TBD '))


def update_coach(team, db, packet, raw):
    """Use a reviewed coach ID, not a name-based merge or a fabricated move."""
    field = packet['fields'].get('coach', {})
    if not verified_inputs.valid_v(field):
        return False, 'coach not verified'
    value = field['value']
    if not isinstance(value, dict):
        return False, 'invalid coach value'
    rec = next((c for c in db['coaches'] if c['id'] == value.get('coachId')), None)
    name = value.get('name')
    if not rec or not isinstance(name, str) or name != rec['name']['full'] or missing_coach(name):
        return False, 'coach identity unresolved'
    packed = nc.ascii_upper(name, 22)
    old = team.get('coach_name', '')
    if not packed or not (missing_coach(old) or old == packed):
        return False, 'existing real coach preserved'
    draft = packet['identity']['key']
    current = rec['current']
    if current.get('club') not in (None, raw, draft):
        return False, 'coach already linked to another club'
    others = [c for c in db['coaches'] if c is not rec and c['current'].get('club') in (raw, draft)]
    if any(not missing_coach(c['name']['full']) for c in others):
        return False, 'another real coach linked to club'
    if not missing_coach(old) and current.get('club') not in (raw, draft):
        return False, 'existing coach identity not linked'
    before = deepcopy(rec)
    changed = False
    sources = deepcopy(field['sources'])
    # The placeholders are not real people. Retain their records and history,
    # but no longer claim a current appointment to this club. No invented date.
    for placeholder in others:
        changed |= coaches.set_current(placeholder, None, None, sources, 'UNKNOWN', '?')
    if current.get('club') == draft:
        changed |= bool(coaches.rebind_club(db, draft, raw))
    coaches.set_current(rec, raw, None, sources, 'EMPLOYED', 'V')
    current = rec['current']
    current['state'] = 'V'
    for src in sources:
        if src not in current['sources']:
            current['sources'].append(src)
    team['coach_name'] = packed
    return changed or old != packed or rec != before, None


KIT_FIELDS = {'shirt_type': ('shirt_type', 3), 'stripes': ('stripes_color', 10),
              'basic': ('basic_color', 10), 'shorts': ('shorts_color', 10), 'socks': ('socks_color', 10)}


def update_kits(team, packet):
    field = packet['fields'].get('kit', {})
    if not verified_inputs.valid_v(field):
        return False, ['kit not verified']
    value = field['value']
    if not isinstance(value, dict):
        return False, ['invalid kit value']
    changed, notes = False, []
    for side in ('primary', 'secondary'):
        kit = value.get(side)
        if kit is None:
            continue
        if not isinstance(kit, dict) or any(type(kit.get(k)) is not int or not 0 <= kit[k] <= limit
                                           for k, (_, limit) in KIT_FIELDS.items()):
            notes.append(side + ' invalid kit value'); continue
        keys = {k: side + '_' + suffix for k, (suffix, _) in KIT_FIELDS.items()}
        old = {k: team.get(key) for k, key in keys.items()}
        expected = value.get('expectedProvisional', {})
        expected = expected.get(side) if isinstance(expected, dict) else None
        # A reviewed prior provisional kit may be replaced only on exact CAS.
        # Equal default-looking colours are not proof of provisional status.
        replace = isinstance(expected, dict) and verified_inputs.same_value(expected, old)
        if expected is not None and not replace and old != {k: kit[k] for k in keys}:
            notes.append(side + ' provisional value changed; review'); continue
        if not replace and any(old[k] is not None and old[k] != kit[k] for k in keys):
            notes.append(side + ' existing kit preserved; conflicting values'); continue
        for k, key in keys.items():
            if replace or old[k] is None:
                if old[k] != kit[k]:
                    team[key] = kit[k]
                    changed = True
    return changed, notes


def exact_legacy_e6(value):
    """Legacy decimal text, only if exactly representable in integer microdegrees."""
    if not isinstance(value, str):
        return None
    m = re.fullmatch(r'([+-]?)([0-9]{1,3})(?:\.([0-9]{1,6}))?', value)
    if not m:
        return None
    result = int(m[2])*1000000+int((m[3] or '').ljust(6,'0'))
    return -result if m[1]=='-' else result


def update_location(root, team, packet, raw, staged, *, approved_archive=False):
    """Use the existing CE geographic file; preserve every existing location.

    A legacy decimal coordinate can acquire verified fields only from a new
    reviewed, exactly matching observation; do not move a club or guess its basis.
    Stadium name/capacity stay in the reviewed source.
    """
    field = packet['fields'].get('stadium',{})
    if not verified_inputs.valid_v(field):
        return False,'stadium not verified'
    value = field['value']
    if not isinstance(value,dict):
        return False,'stadium retained in research; no native coordinates'
    lat,lon = value.get('lat_e6'),value.get('lon_e6')
    if (type(lat) is not int or type(lon) is not int or not -90000000<=lat<=90000000 or
            not -180000000<=lon<=180000000 or value.get('basis') not in (('club','venue-or-headquarters','stadium','town') if approved_archive else ('club','venue-or-headquarters','stadium'))):
        return False,'stadium retained in research; missing verified native coordinates/basis'
    path = root/'data_json/worlds/2627/competitions/club_locations.json'
    doc = json.loads(staged[path]) if path in staged else (json.loads(path.read_bytes()) if path.is_file() else
          {'schema':1,'world':'2627','clubs':[]})
    if doc.get('schema')!=1 or doc.get('world','2627')!='2627' or not isinstance(doc.get('clubs'),list):
        return False,'invalid native locations document'
    source = next((x.get(k) for x in field['sources'] for k in ('url','ref')
                   if isinstance(x.get(k),str) and x[k].strip()),None)
    if not source:
        return False,'stadium retained in research; missing verified source reference'
    matches = [r for r in doc['clubs'] if r.get('club')==raw]
    if matches:
        if len(matches)!=1:
            return False,'existing geographic row preserved; duplicate identity'
        old = matches[0]
        if (old.get('state')=='V' and type(old.get('lat_e6')) is int and
                type(old.get('lon_e6')) is int and old['lat_e6']==lat and old['lon_e6']==lon):
            return False,None
        # Same exact native identity and same physical point, not a town/venue
        # substitution. Retain every legacy field (town, division, decimal text).
        if (old.get('name')==team['team_name'] and
                not {'state','lat_e6','lon_e6','basis','source'}.intersection(old) and
                exact_legacy_e6(old.get('lat'))==lat and exact_legacy_e6(old.get('lon'))==lon):
            old.update(state='V',lat_e6=lat,lon_e6=lon,basis=value['basis'],source=source)
        else:
            return False,'existing geographic row preserved; conflict or legacy format'
    else:
        doc['clubs'].append({'club':raw,'name':team['team_name'],'state':'V','lat_e6':lat,'lon_e6':lon,
                             'basis':value['basis'],'source':source})
    import locations
    staged[path] = locations.encode(doc)
    return True,None


def coach_claim_counts(packets):
    return Counter(p['fields']['coach']['value'].get('coachId') for _, p in packets
                   if verified_inputs.valid_v(p['fields'].get('coach', {}))
                   and isinstance(p['fields']['coach']['value'], dict)
                   and isinstance(p['fields']['coach']['value'].get('coachId'), str))


def plan(root, world, packets, db, staged, files=None, manifest_file=None, coach_claims=None):
    """Stage updates in the existing K transaction; bind against original TEAM.

    Other K operations may already have staged a changed TEAM file. Merge
    metadata into that document, never overwrite its newly added clubs.
    """
    if not packets:
        return []
    if world != '2627':
        raise ValueError('native metadata world not supported')
    import sys
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'SWOS_Roster_Research'))
    from native_roster_scope import raw_key, active_rows, national_scope
    root = Path(root)
    base = root / 'data_json/worlds' / world
    paths = sorted(set((base / 'teams').glob('*.json')) | {Path(f) for f in (files or {}).values() if Path(f).is_file()})
    docs = {p: json.loads(p.read_text(encoding='utf-8-sig')) for p in paths}
    registry = nc.read_manifest(world, manifest_file)
    _, associations = national_scope(json.loads((root / 'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json').read_text(encoding='utf-8-sig'))['records'], registry)
    skipped = active_rows(docs, {}, registry)
    index = {raw_key(row): (path, row) for path, doc in docs.items() for row in doc['teams']
             if raw_key(row) not in skipped and row['team']['country_number'] not in range(80, 86)}
    claims = Counter(p['fields']['identity']['value'].get('stableClub') for _, p in packets
                     if isinstance(p['fields']['identity']['value'].get('stableClub'), str))
    if coach_claims is None:
        coach_claims = coach_claim_counts(packets)
    lines = []
    for _, packet in packets:
        f = packet['fields']; ident = packet['identity']; name = ident['name']
        value = f['identity']['value']; raw = value.get('stableClub')
        if (packet['world'] != world or packet['season'] != '2026-27' or not verified_inputs.valid_v(f['identity'])
                or not isinstance(raw, str) or claims[raw] != 1 or raw not in index):
            lines.append('BLOCKED %s: unresolved or ambiguous exact native binding' % name); continue
        path, original = index[raw]
        if (value.get('uuid') != original['uuid'] or value.get('country') != ident['country']
                or associations.get(original['team']['country_number']) != {ident['country']}):
            lines.append('BLOCKED %s: native UUID or association mismatch' % name); continue
        doc = json.loads(staged[path]) if path in staged else deepcopy(docs[path])
        row = next((r for r in doc['teams'] if raw_key(r) == raw and r['uuid'] == original['uuid']), None)
        if row is None:
            raise ValueError('native binding changed during K plan')
        team = row['team']
        changed = False
        if 'coach' in f:
            cv = f['coach'].get('value')
            cid = cv.get('coachId') if isinstance(cv, dict) else None
            if isinstance(cid, str) and coach_claims[cid] > 1:
                lines.append('BLOCKED %s: coach claimed by multiple native updates' % name)
            else:
                done, why = update_coach(team, db, packet, raw)
                changed |= done
                if why:lines.append('BLOCKED %s: %s' % (name, why))
        if 'kit' in f:
            # Generated technical binding preserves the exact original provisional
            # colours, so subsequent reviewed JSON needs no manual CAS copy.
            import country_operational
            bp=nc.catalogue_binding_path(root,ident['key'],ident['country'])
            update=packet
            binding=country_operational.catalogue_bindings(root,ident['country']).get(ident['key'])
            conflict=False
            if bp.is_file():
                legacy=json.loads(bp.read_bytes())
                if binding is not None and binding!=legacy:
                    conflict=True
                elif binding is None:
                    binding=legacy
            if binding is not None and not conflict:
                if (binding.get('provenance',{}).get('producer')=='native_clubs:catalogue_registration'
                        and binding.get('identity')==ident and binding.get('fields',{}).get('identity',{}).get('value')==value
                        and isinstance(f['kit'].get('value'),dict)):
                    update=deepcopy(packet)
                    update['fields']['kit']['value'].setdefault('expectedProvisional',binding.get('provisionalKit',{}))
            done, notes = (False,['conflicting legacy and matrix catalogue binding']) if conflict else update_kits(team, update)
            changed |= done
            lines.extend('BLOCKED %s: %s' % (name, why) for why in notes)
        located = False
        if 'stadium' in f:
            located,why = update_location(root,team,packet,raw,staged)
            if why:lines.append('BLOCKED %s: %s' % (name,why))
            if located:lines.append('WOULD UPDATE %s: verified club geographic location' % name)
        if changed:
            staged[path] = nc.encode(doc)
            lines.append('WOULD UPDATE %s: verified coach/kit metadata (identity and roster kept)' % name)
        elif not located and not any(l.startswith('BLOCKED '+name+':') for l in lines):
            lines.append('SKIP %s: already native' % name)
    return lines


def selftest():
    from tempfile import TemporaryDirectory
    from copy import deepcopy
    import uuid
    src = [{'ref': 'synthetic verified fact'}]
    V = lambda value: {'state': 'V', 'value': value, 'sources': src}
    kit = {'shirt_type': 1, 'stripes': 2, 'basic': 3, 'shorts': 3, 'socks': 3}
    oldkit = dict(kit, basic=0, shorts=0, socks=0)
    with TemporaryDirectory() as td:
        root = Path(td)
        folder = root / 'data_json/worlds/2627/teams'; folder.mkdir(parents=True)
        path = folder / 'EXAMPLE.json'
        (root/'docs').mkdir()
        (root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json').write_text(json.dumps({'records':[
            {'fifa':'ENG','expanded':{'nationality':8},'source':{'team_file':8}},
            {'fifa':'ITA','expanded':{'nationality':9},'source':{'team_file':9}}]}))
        mf = root/'manifest.json'; mf.write_text('{"files":[],"aliases":[]}')
        uid = str(uuid.uuid4())
        row = {'uuid':uid,'checksum':'unchanged','players':[{'uuid':'player','player_name':'REAL PLAYER'}],
               'team':{'country_number':8,'team_ordinal':0,'team_name':'EXAMPLE','coach_name':'COACH TBD EXAMPLE','league':2}}
        for side in ('primary','secondary'):
            row['team'].update({side+'_'+suffix:oldkit[k] for k,(suffix,_) in KIT_FIELDS.items()})
        document = {'type':'team','country':8,'country_name':'ENGLAND','count':1,'teams':[row]}
        path.write_bytes(nc.encode(document))
        db = coaches.empty('2627')
        placeholder, _ = coaches.ensure(db,'COACH TBD EXAMPLE',club_key='8:1')
        coaches.set_current(placeholder,'8:1',None,src,'EMPLOYED','P')
        rec,_ = coaches.ensure(db,'Real Coach',birth='1970-01-01')
        packet = {'world':'2627','season':'2026-27','domain':'club','identity':{'key':'draft','name':'Example','country':'ENG'},
                  'fields':{'identity':V({'stableClub':'8:1','uuid':uid,'country':'ENG'}),
                            'coach':V({'coachId':rec['id'],'name':'Real Coach'}),
                            'kit':V({'primary':kit,'expectedProvisional':{'primary':oldkit}})}}
        original = path.read_bytes(); db0 = deepcopy(db)
        bad = deepcopy(packet); bad['fields']['identity']['value']['uuid'] = 'wrong'
        staged = {}
        assert 'BLOCKED' in plan(root,'2627',[(path,bad)],db,staged,manifest_file=mf)[0]
        assert not staged and db == db0
        bad = deepcopy(packet); bad['identity']['country']='ITA'; bad['fields']['identity']['value']['country']='ITA'
        assert 'BLOCKED' in plan(root,'2627',[(path,bad)],db,staged,manifest_file=mf)[0] and not staged
        assert all('BLOCKED' in l for l in plan(root,'2627',[(path,packet),(path,packet)],db,staged,manifest_file=mf)) and not staged
        # Already-staged ADD in the same file must be retained.
        extra = deepcopy(row); extra['uuid']=str(uuid.uuid4()); extra['team']['team_ordinal']=1
        staged[path] = nc.encode(dict(document,count=2,teams=[row,extra]))
        lines = plan(root,'2627',[(path,packet)],db,staged,manifest_file=mf)
        assert any(l.startswith('WOULD UPDATE') for l in lines)
        output = json.loads(staged[path]); updated = output['teams'][0]
        assert output['teams'][1]==extra and output['count']==2
        assert updated['players']==row['players'] and updated['checksum']==row['checksum'] and updated['uuid']==uid
        assert updated['team']['league']==2 and updated['team']['coach_name']=='REAL COACH'
        assert updated['team']['primary_basic_color']==3 and updated['team']['secondary_basic_color']==0
        assert placeholder['current']['status']=='UNKNOWN' and rec['current']['club']=='8:1'
        coaches.validate(db,'2627'); assert path.read_bytes()==original
        path.write_bytes(staged[path]); stage2={}; before=deepcopy(db)
        assert plan(root,'2627',[(path,packet)],db,stage2,manifest_file=mf)==['SKIP Example: already native']
        assert not stage2 and db==before
        bad=deepcopy(packet); bad['fields']['kit']['value']={'secondary':kit}
        assert any('existing kit preserved' in l for l in plan(root,'2627',[(path,bad)],db,stage2,manifest_file=mf)) and not stage2
        team=deepcopy(row['team']); team['coach_name']='OTHER COACH'
        assert not update_coach(team,db,packet,'8:1')[0] and team['coach_name']=='OTHER COACH'
        team=deepcopy(row['team']); rec['current']['club']='9:1'
        assert not update_coach(team,db,packet,'8:1')[0] and team==row['team']
        # Fill a genuinely missing field only when existing values agree.
        team=deepcopy(row['team']); team['primary_basic_color']=None
        missing=deepcopy(packet); missing['fields']['kit']['value']={'primary':oldkit}
        assert update_kits(team,missing)[0] and team['primary_basic_color']==0
        location=deepcopy(packet); location['fields']={'identity':packet['fields']['identity'],
            'stadium':V({'name':'Example Stadium','lat_e6':51000000,'lon_e6':-1000000,'basis':'stadium'})}
        local={}; lines=plan(root,'2627',[(path,location)],db,local,manifest_file=mf)
        loc=root/'data_json/worlds/2627/competitions/club_locations.json'
        assert set(local)=={loc} and any('geographic location' in line for line in lines)
        assert json.loads(local[loc])['clubs'][0]['club']=='8:1'
        loc.parent.mkdir(parents=True,exist_ok=True);loc.write_bytes(local[loc]);again={}
        assert plan(root,'2627',[(path,location)],db,again,manifest_file=mf)==['SKIP Example: already native'] and not again
        location['fields']['stadium']['value']['lat_e6']=52000000
        assert any('existing geographic row preserved' in line for line in plan(root,'2627',[(path,location)],db,again,manifest_file=mf)) and not again
        location['fields']['stadium']['value']['lat_e6']=True
        assert any('missing verified' in line for line in plan(root,'2627',[(path,location)],db,again,manifest_file=mf)) and not again
        # Existing decimal-text row: promote only on explicit matching evidence.
        legacy={'club':'8:1','name':row['team']['team_name'],'lat':'51.000000','lon':'-1.0','town':'Example','division':0}
        loc.write_text(json.dumps({'schema':1,'clubs':[legacy]}),encoding='utf-8')
        location['fields']['stadium']['value']['lat_e6']=51000000
        again={}
        assert any('geographic location' in line for line in plan(root,'2627',[(path,location)],db,again,manifest_file=mf))
        upgraded=json.loads(again[loc])['clubs'][0]
        assert all(upgraded[k]==v for k,v in legacy.items()) and upgraded['state']=='V' and upgraded['basis']=='stadium'
        loc.write_bytes(again[loc]);again={}
        assert plan(root,'2627',[(path,location)],db,again,manifest_file=mf)==['SKIP Example: already native'] and not again
        for changes in ({'lat':'51.0000001'},{'lat':'50.9'},{'name':'OTHER'},{'state':'P'},{'source':'prior evidence'}):
            loc.write_text(json.dumps({'schema':1,'clubs':[dict(legacy,**changes)]}),encoding='utf-8')
            assert any('existing geographic row preserved' in line for line in plan(root,'2627',[(path,location)],db,again,manifest_file=mf)) and not again
        assert exact_legacy_e6('-0.000001')==-1 and exact_legacy_e6('180')==180000000
        assert all(exact_legacy_e6(x) is None for x in (True,1.0,'NaN','1e1','1.0000001'))
    print('PASS native metadata: exact binding, coach registry, kit CAS, staged merge, preserved roster and no-op')
