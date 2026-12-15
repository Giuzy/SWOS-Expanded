"""Merge only explicitly reviewed native packet fields; never certify observations."""
from copy import deepcopy
from pathlib import Path
import re
import sys
import json
import hashlib

SEASON = '2026-27'
COUNTRY = re.compile(r'[A-Z]{3}')


def record_key(packet):
    ident = packet['identity']
    key = ident['key']
    if not isinstance(key, str) or not key.strip():
        raise ValueError('invalid native identity key')
    return packet['world'], packet['season'], packet['domain'], key


def valid_v(field):
    return (field.get('state') == 'V' and field.get('value') is not None
            and not field.get('unmapped') and isinstance(field.get('sources'), list)
            and bool(field['sources']) and all(
                isinstance(s, dict) and any(isinstance(s.get(k), str) and s[k].strip()
                                           for k in ('url', 'ref')) for s in field['sources']))


def same_value(a, b):
    # JSON's boolean/number distinction must not disappear under Python ==
    # (including inside proof dictionaries). Dictionary ordering is irrelevant.
    return json.dumps(a, sort_keys=True, ensure_ascii=False, separators=(',', ':')) == json.dumps(
        b, sort_keys=True, ensure_ascii=False, separators=(',', ':'))


def player_source_conflicts(records):
    """Provider ID claims in reviewed fields, before selecting a country/key.

    Incomplete P/I/? observations do not make a claim. Separate V fields
    may supply source and sourceId for the same stable identity, but only
    when each is unambiguous. No alias, transfer or name-based join.
    """
    folder = str(Path(__file__).resolve().parents[2] / 'SWOS_Roster_Research')
    if folder not in sys.path:
        sys.path.insert(0, folder)
    from roster_import_guards import source_key
    claims, parts = {}, {}
    for _, packet in records:
        if packet['domain'] != 'player':
            continue
        key = record_key(packet)
        sources, ids, pairs = parts.setdefault(key, (set(), set(), set()))
        for field in packet['fields'].values():
            value = field.get('value')
            if not valid_v(field) or not isinstance(value, dict):
                continue
            source, ident = value.get('source'), value.get('sourceId')
            if isinstance(source, str) and source.strip():
                sources.add(source)
            if isinstance(ident, (str, int)) and not isinstance(ident, bool) and str(ident).strip():
                ids.add(str(ident))
            pair = source_key(source, ident)
            if pair is not None:
                pairs.add(pair)
    for key, (sources, ids, pairs) in parts.items():
        if len(sources) == len(ids) == 1:
            pairs.add((next(iter(sources)), next(iter(ids))))
        for pair in pairs:
            claims.setdefault(pair, set()).add(key)
    blocked = {}
    for pair, keys in claims.items():
        if len(keys) > 1:
            for key in keys:
                blocked.setdefault(key, set()).add(pair)
    return blocked


def selected_record(packet, countries):
    cc = packet['identity'].get('country')
    return countries is None or cc is None or cc in countries


def reconcile(records, selected_keys, domain):
    """Combine all records for selected stable keys, including foreign peers."""
    conflicts = player_source_conflicts(records) if domain == 'player' else {}
    selected = [(path, p) for path, p in records if record_key(p) in selected_keys]
    merged, bad = combine(selected)
    ok = []
    for path, p in merged:
        key = record_key(p)
        if key in conflicts:
            bad.append((path, '%s: conflicting reviewed provider ID across stable keys: %s' %
                        (key[-1], ', '.join('%s:%s' % pair for pair in sorted(conflicts[key])))))
        else:
            ok.append((path, p))
    return ok, bad


def combine(records):
    """Same stable key and scope; independently bound club metadata may be isolated."""
    groups, bad_keys = {}, []
    for origin, packet in records:
        try:
            key = record_key(packet)
        except (ValueError, KeyError, TypeError) as exc:
            bad_keys.append((origin, str(exc)))
            continue
        groups.setdefault(key, []).append((origin, packet))
    ok, bad = [], list(bad_keys)
    for key, items in groups.items():
        origin, first = items[0]
        merged = deepcopy(first)
        # Only an exact, consistently reviewed native club binding permits
        # isolating a metadata conflict. New clubs and player identities stay atomic.
        ids = [p['fields']['identity'] for _,p in items if 'identity' in p['fields']]
        isolated = (key[2]=='club' and bool(ids) and all(valid_v(f) for f in ids)
                    and isinstance(ids[0]['value'],dict)
                    and all(isinstance(ids[0]['value'].get(k),str) and ids[0]['value'][k]
                            for k in ('stableClub','uuid','country'))
                    and all(same_value(f['value'],ids[0]['value']) for f in ids))
        blocked_fields = set()
        try:
            for _, packet in items:
                if not same_value(packet['identity'], first['identity']):
                    raise ValueError('conflicting identity')
                for flag in ('homonym', 'distinctName', 'declaredNative'):
                    if not same_value(packet.get(flag), first.get(flag)):
                        raise ValueError('conflicting binding flag ' + flag)
                for name, field in packet['fields'].items():
                    if name in blocked_fields:
                        continue
                    if field['state'] == 'V':
                        if not valid_v(field):
                            raise ValueError('invalid V evidence ' + name)
                    old = merged['fields'].get(name)
                    if old is None or old['state'] != 'V' and field['state'] == 'V':
                        merged['fields'][name] = deepcopy(field)
                    elif old['state'] == field['state'] == 'V':
                        if not same_value(old['value'], field['value']):
                            if isolated and name in ('coach','kit','stadium'):
                                blocked_fields.add(name)
                                merged['fields'][name] = {'state':'?',
                                    'unmapped':['conflicting reviewed values; existing native value preserved']}
                                bad.append((origin,'%s: conflicting V values %s (field isolated)' % (key[-1],name)))
                                continue
                            raise ValueError('conflicting V values ' + name)
                        for source in field['sources']:
                            if source not in old['sources']:
                                old['sources'].append(deepcopy(source))
                    elif old['state'] != 'V' and old != field:
                        merged['fields'][name] = {'state': '?', 'unmapped': ['unresolved source disagreement']}
            ok.append((origin, merged))
        except ValueError as exc:
            bad.append((origin, '%s: %s' % (key[-1], exc)))
    return ok, bad


def value_digest(value):
    """Stable typed JSON fingerprint for a reviewed source value, not its file."""
    return hashlib.sha256(json.dumps(value, sort_keys=True, ensure_ascii=False,
                                    separators=(',', ':'), allow_nan=False).encode('utf-8')).hexdigest()


def resolve_reviewed_ref(ref, read_section, name):
    if (not isinstance(ref, dict) or set(ref) != {'section', 'path', 'sha256'}
            or ref['section'] not in ('dossier', 'rosterGaps', 'clubCandidates', 'extraCandidates', 'approval',
                                      'approvedExtraSquads', 'approvedClubSquads', 'localAssets')
            or not isinstance(ref['path'], list) or not ref['path']
            or ref['path'][0] == 'nativeImportPackets'):
        raise ValueError('invalid reviewed value reference ' + name)
    value = read_section(ref['section'])
    for part in ref['path']:
        if isinstance(value, dict) and isinstance(part, str) and part in value:
            value = value[part]
        elif isinstance(value, list) and type(part) is int and 0 <= part < len(value):
            value = value[part]
        else:
            raise ValueError('missing reviewed source value ' + name)
    if value is None or value_digest(value) != ref['sha256']:
        raise ValueError('reviewed source value changed ' + name)
    return deepcopy(value)


def materialize(packet, read_section):
    """Resolve explicitly reviewed scalar/object references, without promotion.

    valueRefs maps destination object keys to exact source references; literal
    keys may coexist only if disjoint. Each reference has its own typed digest.
    """
    packet = deepcopy(packet)
    for name, field in packet['fields'].items():
        single, multiple = 'valueRef' in field, 'valueRefs' in field
        if not (single or multiple):
            continue
        if field.get('state') != 'V' or (single and multiple):
            raise ValueError('invalid reviewed value reference ' + name)
        if single:
            if 'value' in field:
                raise ValueError('ambiguous reviewed value ' + name)
            field['value'] = resolve_reviewed_ref(field.pop('valueRef'), read_section, name)
        else:
            refs = field.pop('valueRefs')
            literal = field.get('value', {})
            if (not isinstance(refs, dict) or not refs or not isinstance(literal, dict)
                    or any(not isinstance(k, str) or not k.strip() for k in refs)
                    or set(literal) & set(refs)):
                raise ValueError('invalid reviewed object references ' + name)
            value = deepcopy(literal)
            for key, ref in refs.items():
                value[key] = resolve_reviewed_ref(ref, read_section, name + '.' + key)
            field['value'] = value
        if not valid_v(field):
            raise ValueError('invalid referenced V evidence ' + name)
    return packet


def load(root, domain, *, countries=None):
    """Read explicit native packets; player source claims are world-global.

    With a country filter, skip the foreign dossier scan when there is no
    local reviewed packet. Otherwise compare all valid reviewed player
    claims before returning selected keys. No persisted index or web access.
    An unreadable packet/dossier makes the global player audit incomplete;
    do not return a publishable R plan until that input is repaired.
    """
    import packets
    import country_data
    import country_operational
    root = Path(root)
    if domain not in ('club', 'player'):
        raise ValueError('native packet domain required')
    if countries is not None and any(not isinstance(c, str) or not COUNTRY.fullmatch(c) for c in countries):
        raise ValueError('invalid country scope')
    directory = root / 'docs/competition_research/packets/2627' / (domain + 's')
    legacy, bad = packets.load_dir(directory) if directory.is_dir() else ([], [])
    records = []
    for path, p in legacy:
        if p['domain'] != domain or p['world'] != '2627' or p['season'] != SEASON:
            continue
        try:
            record_key(p)
            cc = p['identity'].get('country')
            if cc is not None and (not isinstance(cc, str) or not COUNTRY.fullmatch(cc)):
                raise ValueError('invalid native packet country')
            if domain == 'player' or selected_record(p, countries):
                records.append((path, p))
        except (ValueError, KeyError, TypeError) as exc:
            bad.append((path, str(exc)))
    dossiers = root / country_data.ROSTER / 'competition_candidates'
    codes = {p.stem for p in dossiers.glob('*.json') if COUNTRY.fullmatch(p.stem)}
    codes.update(country_operational.approved_countries(root))
    if domain == 'club':
        matrix_dir = root / country_operational.DIRECTORY / '2627'
        matrix_codes = {p.stem for p in matrix_dir.glob('*.json') if COUNTRY.fullmatch(p.stem)}
        for cc in sorted(matrix_codes if countries is None else matrix_codes & set(countries)):
            origin=country_operational.path(root,cc,'2627')
            try:
                valid=[]
                for p in country_operational.catalogue_bindings(root,cc).values():
                    packets.validate(p)
                    record_key(p)
                    if not valid_v(p['fields']['identity']) or not valid_v(p['fields']['name']):
                        raise ValueError('Invalid technical catalogue proof')
                    valid.append((origin,p))
                records.extend(valid)
            except (ValueError, KeyError, TypeError, OSError, AttributeError) as exc:
                bad.append((origin,str(exc)))
    paths = [dossiers / (cc + '.json') for cc in sorted(codes)]

    def read_dossiers(paths_to_read):
        for path in paths_to_read:
            cc = path.stem
            cache = {}
            def read_section(name):
                if name not in cache:
                    cache[name] = country_operational.section(root, cc, '2627', name)
                return cache[name]['data']
            for name in ('dossier', 'approval'):
                origin = path
                try:
                    section = read_section(name)
                    if section is None:
                        continue
                    origin = root / cache[name]['path']
                    if not isinstance(section, dict):
                        raise ValueError('dossier or decision source invalid')
                    embedded = section.get('nativeImportPackets', [])
                    if not isinstance(embedded, list):
                        raise ValueError('nativeImportPackets must be a list')
                    valid = []
                    for p in embedded:
                        if not isinstance(p, dict):
                            raise ValueError('invalid nativeImportPackets member')
                        if p.get('domain') != domain:
                            continue
                        p = materialize(p, read_section)
                        packets.validate(p)
                        record_key(p)
                        if p['world'] != '2627' or p['season'] != SEASON or p['identity'].get('country') != cc:
                            raise ValueError('embedded packet scope mismatch')
                        if p.get('declaredNative'):
                            raise ValueError('embedded packet cannot bypass native identity checks')
                        valid.append((origin, p))
                    records.extend(valid)
                except (ValueError, KeyError, TypeError, OSError, AttributeError) as exc:
                    bad.append((origin, str(exc)))

    read_dossiers(p for p in paths if countries is None or p.stem in countries)
    selected_keys = {record_key(p) for _, p in records if selected_record(p, countries)}
    if not selected_keys:
        return [], bad
    if domain == 'player' and countries is not None:
        read_dossiers(p for p in paths if p.stem not in countries)
    if domain == 'player' and bad:
        return [], bad + [(directory, 'GLOBAL_REVIEW_INCOMPLETE: repair invalid reviewed inputs before R')]
    merged, conflicts = reconcile(records, selected_keys, domain)
    return merged, bad + conflicts


def normalize_player_fact(name, value):
    """Normalize only exact, already verified facts into existing R vocabulary."""
    if name == 'position':
        if isinstance(value, str):
            sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'SWOS_Roster_Research'))
            from player_roles import projection, position_evidence
            value = projection(position_evidence(value, 'REVIEWED', 'VERIFIED_FIELD'))['swosCode']
        if type(value) is not int or not 0 <= value <= 7:
            raise ValueError('invalid verified scalar position')
    elif name == 'shirt':
        if isinstance(value, str) and re.fullmatch(r'[0-9]{1,2}', value.strip()):
            value = int(value.strip())
        if type(value) is not int or not 1 <= value <= 99:
            raise ValueError('invalid verified scalar shirt')
    elif name == 'sourceId':
        if isinstance(value, bool) or not isinstance(value, (str, int)) or not str(value).strip():
            raise ValueError('invalid verified provider ID')
        value = str(value)
    elif name == 'clubKey':
        if not isinstance(value, str) or not value.strip():
            raise ValueError('invalid verified club UUID')
    elif name == 'fifa':
        if not isinstance(value, str) or not COUNTRY.fullmatch(value):
            raise ValueError('invalid verified nationality code')
    return value


def proof_values(packet, required):
    """No last-field-wins proof assembly. Return only non-conflicting verified values."""
    import packets
    status = packets.field_status(packet)
    if any(status.get(k) != 'PUBLISHABLE' for k in required):
        raise ValueError('required fields: ' + ', '.join('%s=%s' % (k, status.get(k)) for k in required))
    proof, urls = {}, set()
    fields = list(required)
    if (packet['domain'] == 'player' and 'nationality' not in fields
            and packet['fields'].get('nationality', {}).get('state') == 'V'):
        fields.append('nationality')
    for k in fields:
        field = packet['fields'][k]
        if not valid_v(field):
            raise ValueError('invalid V evidence ' + k)
        value = field['value']
        if isinstance(value, dict):
            items = value.items()
        elif packet['domain'] == 'player' and k in ('position', 'shirt', 'nationality', 'name', 'club'):
            dest = {'nationality':'fifa', 'name':'fullName', 'club':'clubKey'}.get(k, k)
            if k == 'club':
                import uuid
                try:
                    if not isinstance(value, str) or str(uuid.UUID(value)) != value:
                        raise ValueError('not canonical UUID')
                except (ValueError, AttributeError) as exc:
                    raise ValueError('verified scalar club must be an exact native UUID') from exc
            if k == 'name' and (not isinstance(value, str) or not value.strip()):
                raise ValueError('invalid verified player name')
            items = [(dest, value)]
        else:
            items = ()
        for name, v in items:
            if packet['domain'] == 'player':
                v = normalize_player_fact(name, v)
            if name in proof and not same_value(proof[name], v):
                raise ValueError('conflicting proof field ' + name)
            proof[name] = deepcopy(v)
        urls.update(s['url'] for s in field['sources'] if isinstance(s.get('url'), str) and s['url'].startswith('https://'))
    if not urls:
        raise ValueError('missing HTTPS proof sources')
    if packet['domain'] == 'player' and isinstance(proof.get('fullName'), str) and proof['fullName'].strip():
        from native_clubs import ascii_upper
        # Packed name is a representation, not a new identity. The existing
        # planner still rejects name collisions and candidate-name mismatch.
        proof.setdefault('gameName', ascii_upper(proof['fullName'], 22))
        proof.setdefault('candidateName', proof['fullName'])
    proof['sources'] = sorted(urls)
    return proof


def selftest():
    def packet(fields):
        return {'world':'2627','season':SEASON,'domain':'player','identity':{'key':'P1'},'fields':fields}
    def v(value, ref='a'):
        return {'state':'V','value':value,'sources':[{'ref':ref}]}
    a = packet({'name':v('One'), 'club':{'state':'P','value':'X'}})
    b = packet({'club':v('X'), 'name':v('One','b')})
    got, bad = combine([('a',a),('b',b)])
    assert not bad and got[0][1]['fields']['club']['state']=='V'
    assert len(got[0][1]['fields']['name']['sources'])==2 and len(a['fields']['name']['sources'])==1
    assert combine([('a',a),('b',packet({'name':v('Other')}))])[1]
    binding=v({'stableClub':'8:1','uuid':'native-uuid','country':'ENG'})
    c={'world':'2627','season':SEASON,'domain':'club','identity':{'key':'C1','country':'ENG','name':'Club'},
       'fields':{'identity':binding,'kit':v({'primary':1}),'coach':v({'name':'Coach'})}}
    d=deepcopy(c);d['fields']['kit']=v({'primary':2});d['fields']['stadium']=v({'lat_e6':1,'lon_e6':2})
    e=deepcopy(c)
    for inputs in ([('a',c),('b',d),('c',e)],[('b',d),('a',c),('c',e)]):
        ok,bad=combine(inputs)
        assert len(ok)==1 and len(bad)==1
        fields=ok[0][1]['fields']
        assert fields['kit']['state']=='?' and fields['coach']['state']==fields['stadium']['state']=='V'
    bad_binding=deepcopy(d);bad_binding['fields']['identity']['value']['uuid']='other'
    assert not combine([('a',c),('b',bad_binding)])[0]
    assert combine([('a',packet({'name':{'state':'V','value':'One','sources':[{}]}}))])[1]
    assert combine([('a',packet({'name':dict(v('One'),unmapped=['missing'])}))])[1]
    assert combine([('a',a),('b',dict(b,identity={'key':'P1','other':'X'}))])[1]
    assert combine([('a',packet({'position':v({'position':True})})),
                    ('b',packet({'position':v({'position':1})}))])[1]
    # A claim split across two V fields is still a global claim; incomplete
    # or unverified observations cannot create a duplicate-source blocker.
    p1 = packet({'identity':v({'source':'EFEM'}), 'club':v({'sourceId':'12'})})
    p2 = dict(packet({'identity':v({'source':'EFEM','sourceId':'12'})}), identity={'key':'P2','country':'ITA'})
    p3 = dict(packet({'identity':v({'source':'EFEM','sourceId':'13'})}), identity={'key':'P3'})
    p4 = dict(packet({'identity':{'state':'P','value':{'source':'EFEM','sourceId':'13'}}}), identity={'key':'P4'})
    records = [('a',p1),('b',p2),('c',p3),('d',p4)]
    before = deepcopy(records)
    assert set(player_source_conflicts(records)) == {record_key(p1),record_key(p2)}
    for rows in (records, list(reversed(records))):
        ok, bad = reconcile(rows, {record_key(p1),record_key(p3)}, 'player')
        assert [p['identity']['key'] for _,p in ok] == ['P3']
        assert len(bad)==1 and 'EFEM:12' in bad[0][1]
    assert records == before
    assert combine([('bad',dict(p1,identity={'key':[]})),('c',p3)])[1]
    import packets
    src = [{'url':'https://example.invalid/review'}]
    def fact(value):
        return {'state':'V','value':value,'sources':src}
    full = {'schema':packets.SCHEMA,'domain':'player','world':'2627','season':SEASON,
            'identity':{'key':'P1','name':'One','birthDate':'?','nationality':'ENG'},
            'fields':{'identity':fact({'source':'EFEM','sourceId':'12'}),
                      'club':fact({'clubKey':'club'}),'name':fact({'fullName':'One'}),
                      'position':fact(6),'shirt':fact(12)},'provenance':{'producer':'test'}}
    required = ('identity','club','name','position','shirt')
    packets.validate(full)
    proof = proof_values(full,required)
    assert proof['position']==6 and proof['shirt']==12 and proof['sourceId']=='12'
    typed = deepcopy(full)
    typed['fields'].update(name=fact('José Example'),position=fact('Right-Back'),shirt=fact('07'),nationality=fact('ENG'))
    typed['fields']['identity']['value']['position']=1
    before=deepcopy(typed)
    pv=proof_values(typed,required)
    assert pv['position']==1 and pv['shirt']==7 and pv['fifa']=='ENG'
    assert pv['fullName']==pv['candidateName']=='José Example' and pv['gameName']=='JOSE EXAMPLE'
    assert typed==before
    for label in ('DF','MF','Winger','Right-Back / Left-Back'):
        typed['fields']['position']=fact(label)
        try:proof_values(typed,required)
        except ValueError:pass
        else:raise AssertionError('ambiguous verified role accepted')
    direct=deepcopy(full)
    direct['fields']['club']=fact('12345678-1234-1234-1234-123456789abc')
    direct['fields']['identity']['value']['sourceId']=12
    direct['fields']['name']['value']['sourceId']='12'
    assert proof_values(direct,required)['clubKey']=='12345678-1234-1234-1234-123456789abc'
    assert proof_values(direct,required)['sourceId']=='12'
    direct['fields']['club']=fact('Club name')
    try:proof_values(direct,required)
    except ValueError:pass
    else:raise AssertionError('scalar name used as club binding')
    typed=deepcopy(full);typed['fields']['nationality']={'state':'P','value':'ITA','sources':src}
    assert 'fifa' not in proof_values(typed,required)
    conflict = deepcopy(full)
    conflict['fields']['identity']['value']['shirt']=13
    try:
        proof_values(conflict,required)
    except ValueError as exc:
        assert 'conflicting proof field shirt' in str(exc)
    else:
        raise AssertionError('scalar conflict accepted')
    invalid = deepcopy(full)
    invalid['fields']['position']['value']=True
    try:
        proof_values(invalid,required)
    except ValueError as exc:
        assert 'invalid verified scalar position' in str(exc)
    else:
        raise AssertionError('boolean role accepted')
    print('PASS verified input merge / global reviewed claims / scalar facts / conflict / no mutation')
    load_selftest()


def load_selftest():
    from tempfile import TemporaryDirectory
    folder = str(Path(__file__).resolve().parents[2] / 'tools/competition_research')
    if folder not in sys.path:
        sys.path.insert(0, folder)
    import packets
    import country_data
    def player(key, cc, sid):
        return {'schema':packets.SCHEMA,'domain':'player','world':'2627','season':SEASON,
                'identity':{'key':key,'country':cc,'name':key,'birthDate':'?','nationality':cc},
                'fields':{'identity':{'state':'V','value':{'source':'EFEM','sourceId':sid},
                                      'sources':[{'url':'https://example.invalid/review'}]}},
                'provenance':{'producer':'test'}}
    with TemporaryDirectory() as d:
        root = Path(d)
        folder = root / country_data.ROSTER / 'competition_candidates'
        folder.mkdir(parents=True)
        def put(cc, ps):
            path = folder / (cc+'.json')
            path.write_text(json.dumps({'country':cc,'world':'2627','nativeImportPackets':ps}), encoding='utf-8')
            return path
        put('ENG',[player('E1','ENG','1'),player('E2','ENG','2')])
        foreign = put('ITA',[player('I1','ITA','1')])
        put('FRA',[])
        (folder/'CONMEBOL.json').write_text('not a country dossier',encoding='utf-8')
        before = {p:p.read_bytes() for p in folder.glob('*.json')}
        ok,bad = load(root,'player',countries={'ENG'})
        assert [p['identity']['key'] for _,p in ok]==['E2'] and len(bad)==1 and 'EFEM:1' in bad[0][1]
        ok,bad = load(root,'player',countries={'ITA'})
        assert not ok and len(bad)==1 and 'EFEM:1' in bad[0][1]
        assert load(root,'player',countries={'FRA'})==([],[])
        assert before=={p:p.read_bytes() for p in folder.glob('*.json')}
        foreign.write_text('broken',encoding='utf-8')
        ok,bad = load(root,'player',countries={'ENG'})
        assert not ok and any('GLOBAL_REVIEW_INCOMPLETE' in e for _,e in bad)
        assert load(root,'player',countries={'FRA'})==([],[])
        assert load(root,'club',countries={'ENG'})==([],[])
        foreign.write_text(json.dumps({'country':'ITA','world':'2627','nativeImportPackets':[]}))
        club = {'schema':packets.SCHEMA,'domain':'club','world':'2627','season':SEASON,
                'identity':{'key':'K1','country':'ECU','name':'Example'},
                'fields':{'name':{'state':'V','sources':[{'ref':'reviewed source'}],
                                  'valueRef':{'section':'dossier','path':['facts','name'],'sha256':value_digest('Example')}}},
                'provenance':{'producer':'test'}}
        dossier=put('ECU',[])
        dossier.write_text(json.dumps({'country':'ECU','world':'2627','facts':{'name':'Example'}}))
        approval=root/'docs/competition_research/approvals/2627/ECU.json'
        approval.parent.mkdir(parents=True)
        approval.write_text(json.dumps({'schema':'SWOS_USER_APPROVALS_1','country':'ECU','world':'2627',
                                        'approvedBy':'synthetic review','competitions':{},'nativeImportPackets':[club]}))
        original=approval.read_bytes()
        ok,bad=load(root,'club',countries={'ECU'})
        assert not bad and ok[0][1]['fields']['name']['value']=='Example'
        assert approval.read_bytes()==original and 'value' not in club['fields']['name']
        dossier.write_text(json.dumps({'country':'ECU','world':'2627','facts':{'name':'Changed'}}))
        ok,bad=load(root,'club',countries={'ECU'})
        assert not ok and 'source value changed' in bad[0][1]
        archive = root/'docs/competition_research/squads/2627/ECU_extras.json'
        archive.parent.mkdir(parents=True)
        archive.write_text(json.dumps({'clubs':[{'club':'Example','players':[]}]}), encoding='utf-8')
        app=json.loads(original)
        app['extraSquads']='squads/2627/ECU_extras.json'
        club['fields']['name']['valueRef']={'section':'approvedExtraSquads',
            'path':['clubs',0,'club'],'sha256':value_digest('Example')}
        app['nativeImportPackets']=[club]
        approval.write_text(json.dumps(app),encoding='utf-8')
        ok,bad=load(root,'club',countries={'ECU'})
        assert not bad and ok[0][1]['fields']['name']['value']=='Example'
        archive.write_text('{"clubs":[]}',encoding='utf-8')
        assert not load(root,'club',countries={'ECU'})[0]
        wrong=deepcopy(club);wrong['fields']['name']['state']='P'
        try:materialize(wrong,lambda _: {'facts':{'name':'Example'}})
        except ValueError:pass
        else:raise AssertionError('P reference promoted')
    print('PASS reviewed direct value references, country scope, global claims, source changes and no writes')


if __name__ == '__main__':
    selftest()
