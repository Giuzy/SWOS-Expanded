"""Read-only K catalogue projection, sharing the bookmark scope and identity matcher.
No new database, no promotion of observations, no native writer."""
from collections import Counter, defaultdict
from copy import deepcopy
from pathlib import Path
from types import SimpleNamespace
import json
import re

REQUIRED = ('name', 'identity', 'kit', 'coach', 'roster')


def packet_index(records):
    from fm_roster_source import norm
    by_name = defaultdict(list)
    for _, packet in records:
        if (packet.get('domain'), packet.get('world'), packet.get('season')) != ('club','2627','2026-27'):
            continue
        ident = packet['identity']
        by_name[(ident.get('country'), norm(ident.get('name')))].append(packet)
    return by_name


def observed_field_names(row, raw=None):
    """Report source observations, not converted native fields or approval."""
    from efem_roster_source import present, selected
    fields = {k for k in row.get('fields',{}) if present(selected(row,k))} if raw is None else set()
    if raw is not None:
        for obj in raw:
            fields.update(k for k in ('homeKitColours','awayKitColours','homeKitPattern','awayKitPattern',
                'stadium','stadiumCapacity','tactics','crestUrl','ca','pa','reputation',
                'trainingFacilities','youthFacilities','youthCoaching','youthRecruitment',
                'squadValue','transferBudget','wageBudget','coachObservation')
                if obj.get(k) is not None and obj.get(k)!='' and
                   (not isinstance(obj[k],str) or present(obj[k])))
    return sorted(fields)


def source_map(cp, code, target, aliases):
    """Reuse the existing conservative 1:1 matcher; retain provider separation."""
    from efem_bookmark import allowed_clubs, matches_name
    from efem_roster_source import VERSION, present, selected, uid
    from bookmark_formats import FM_SCHEMA, fm_route
    from fm_roster_source import norm
    own = cp.data.get('efemResearch', {}).get(code, {})
    clubs = {}
    efem_observations = {}
    for key, row in own.items():
        cid = str(row.get('id', ''))
        name = selected(row, 'name')
        if (row.get('kind') == 'clubs' and row.get('version') == VERSION and
                key == 'clubs:' + cid and present(name)):
            urls = [v.get('url') for v in row.get('fields', {}).get('name', [])
                    if isinstance(v, dict) and v.get('source') == 'EFEM'
                    and uid(v.get('url',''), 'clubs') == cid]
            if urls:
                clubs[cid] = (urls[0], name, observed_field_names(row))
                efem_observations[cid] = deepcopy(row.get('fields', {}))
    efem = allowed_clubs(cp, code, target, clubs, aliases)
    fm, conflict = {}, set()
    fm_fields = defaultdict(set)
    fm_observations = defaultdict(list)
    for url, snapshots in cp.data.get('fmResearch', {}).get(code, {}).items():
        for snapshot_key, record in snapshots.items():
            ev = record.get('bookmarkEvidence') or {}
            cid, name = str(record.get('id','')), record.get('name')
            if (ev.get('schema') != FM_SCHEMA or not fm_route(url, 'clubs', cid)
                    or not present(name) or norm(record.get('sourceNation','')) != norm(target['name'])):
                continue
            if cid in fm and not matches_name(fm[cid][1], name, code):
                conflict.add(cid)
            raw = ev.get('club') or {}
            profile = raw.get('profile') or {}
            observed = [raw]
            if (str(profile.get('uid'))==cid and fm_route(profile.get('url'),'clubs',cid)
                    and norm(profile.get('sourceTitle',''))==norm(name)):
                observed.append(profile)
            staff_rows = [staff for staff in ev.get('staff',[]) if isinstance(staff,dict)
                          and str(staff.get('clubUid'))==cid and staff.get('kind')=='coach'
                          and present(staff.get('name'))]
            if staff_rows:
                observed.append({'coachObservation':True})
            # Preserve exact club observations, not merely the field names.
            # Squad/player records remain in the existing R source store.
            source_ref = ['fmResearch',code,url,snapshot_key]
            for obj in observed:
                # The raw club and separately validated profile carry every
                # observed club field; R owns player and squad material.
                fields = {k:deepcopy(v) for k,v in obj.items()
                          if k not in ('profile','players','squad','coachObservation')}
                if fields:
                    fm_observations[cid].append({'url':url,'sourceRef':source_ref,'fields':fields})
            if staff_rows:
                fm_observations[cid].append({'url':url,'sourceRef':source_ref,'staff':deepcopy(staff_rows)})
            fm_fields[cid].update(observed_field_names(record,observed))
            fm[cid] = (url, name, sorted(fm_fields[cid]))
    fm = {cid: v for cid, v in fm.items() if cid not in conflict}
    fma = allowed_clubs(cp, code, target, fm, aliases)
    result = defaultdict(dict)
    for provider, allowed, records in (('EFEM',efem,clubs),('FM',fma,fm)):
        for cid, labels in allowed.items():
            for label in labels:
                result[label][provider] = {'id':cid, 'name':records[cid][1], 'url':records[cid][0],
                    'observedFields':records[cid][2],
                    'observations':deepcopy(efem_observations[cid] if provider=='EFEM' else fm_observations[cid])}
    return result


def project(code, target, sources, packets_by_name, match):
    """Every selected catalogue key survives even without a source or K packet.
    Names associate packets for review only; the native writer resolves IDs."""
    from fm_roster_source import norm
    import packets
    labels = Counter(norm(t['name']) for t in target['targets'].values())
    rows = []
    for key, t in sorted(target['targets'].items()):
        name = t['name']
        matches = packets_by_name.get((code,norm(name)), [])
        if not (match(world='2627',country=code,confederation=None,key=key,name=name)
                or any(match(world='2627',country=code,confederation=None,
                             key=p['identity']['key'],name=p['identity']['name']) for p in matches)):
            continue
        present = key.startswith(('native:','pool:'))
        observed = sources.get(name, {}) if labels[norm(name)] == 1 else {}
        attached = matches[0] if labels[norm(name)] == 1 and len(matches) == 1 else None
        status = packets.field_status(attached) if attached is not None else {}
        gaps = [k for k in REQUIRED if status.get(k) != 'PUBLISHABLE']
        if present:
            state = 'GIA_PRESENTE'
        elif labels[norm(name)] != 1 or len(matches) > 1:
            state = 'IDENTITA_AMBIGUA'
        elif attached is not None:
            state = 'PACCHETTO_DA_VALIDARE' if not gaps else 'PACCHETTO_INCOMPLETO'
        elif observed:
            state = 'EVIDENZA_SENZA_PACCHETTO'
        else:
            state = 'IDENTITA_FONTE_DA_RICONCILIARE'
        rows.append({'country':code,'key':key,'name':name,'state':state,
                     'sources':observed,'researchRefs':deepcopy(t.get('researchRefs',[])),
                     'packetKey':attached['identity']['key'] if attached else None,
                     'requiredK':{k:status.get(k,'NO REVIEWED PACKET') for k in REQUIRED},
                     'unreviewedFields':gaps if not present else []})
    return rows


def load(root, match, records, country_scope=None):
    """Rebuild from the existing current catalogue and published research shards.
    No archive ingestion, SQLite mutation, network request or snapshot write."""
    from collect_names import existing_index
    from fm_roster_source import plan, norm
    from efem_bookmark import scoped_target
    from efem_roster_source import target_aliases
    import country_operational
    from roster_storage import SCHEMA
    root = Path(root)
    out = root/'SWOS_Roster_Research/results_2627'
    national = json.loads((root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json').read_text(encoding='utf-8-sig'))['records']
    countries = plan(root,out,national,existing_index(root),only=country_scope)
    aliases = target_aliases(root)
    manifest = out/'candidates.json'
    meta = json.loads(manifest.read_text(encoding='utf-8-sig')) if manifest.is_file() else {}
    if meta.get('researchYear',2026)!=2026 or meta.get('storage') not in (None,SCHEMA):
        raise ValueError('Invalid 2627 research manifest')
    queries = meta.get('efemQueryStatus',{})
    if not isinstance(queries,dict):
        raise ValueError('Invalid EFEM query metadata')
    by_name = packet_index(records)
    result = []
    codes = [country_scope] if country_scope else sorted(countries)
    for code in codes:
        if code not in countries:
            continue
        target = scoped_target(countries[code],publication=True)
        # Reuse the already registered UUID and complete name on subsequent
        # imports, even when the OG display name has been shortened.
        for binding in country_operational.catalogue_bindings(root,code).values():
            value=binding['fields']['identity']['value']
            native='native:'+value['uuid']
            targets=target['targets']
            if native not in targets:
                continue
            label=binding['identity']['name']
            matches=[k for k,t in targets.items() if k.startswith('research:') and norm(t['name'])==norm(label)]
            if len(matches)==1:
                previous=targets.pop(matches[0])
                targets[native]=dict(targets[native],name=label,
                    researchRefs=previous.get('researchRefs',[]),
                    researchPriority=previous.get('researchPriority',0))
            elif not matches:
                targets[native]=dict(targets[native],name=label)
        if not any(match(world='2627',country=code,confederation=None,key=k,name=t['name'])
                   or any(match(world='2627',country=code,confederation=None,
                               key=p['identity']['key'],name=p['identity']['name'])
                          for p in by_name.get((code,norm(t['name'])),[]))
                   for k,t in target['targets'].items()):
            continue
        shard = country_operational.section(root,code,'2627','rosterGaps')['data'] or {}
        cp = SimpleNamespace(data={'efemQueryStatus':queries,
            'efemResearch':{code:shard.get('efemResearch',{}) if meta.get('storage')==SCHEMA else meta.get('efemResearch',{}).get(code,shard.get('efemResearch',{}))},
            'fmResearch':{code:shard.get('fmResearch',{}) if meta.get('storage')==SCHEMA else meta.get('fmResearch',{}).get(code,shard.get('fmResearch',{}))}})
        sources = source_map(cp,code,target,aliases)
        projected=project(code,target,sources,by_name,match)
        import gap_exchange
        from legacy_dossier import norm as dossier_norm
        witnesses=gap_exchange.nominal_club_witnesses(root,code)
        for row in projected:
            # A source-confirmed nominal club list is sufficient for real
            # identity registration. The research target must point to the
            # exact same list; ambiguity and existing packets stay untouched.
            if row['state']!='IDENTITA_FONTE_DA_RICONCILIARE':
                continue
            hits=[w for w in witnesses.get(dossier_norm(row['name']),[])
                  if w['name']==row['name'] and any(
                      r.get('file')==w['file'] and r.get('path')==w['path'] and r.get('name')==w['name']
                      for r in row.get('researchRefs',[]))]
            if len(hits)==1:
                row['catalogueMembershipEvidence']=hits[0]
                row['state']='EVIDENZA_SENZA_PACCHETTO'
        result.extend(projected)
    return result


def coach_observation(sources):
    """Preserve coach names as P drafts; never select a conflicting appointment."""
    from fm_roster_source import norm
    names, refs = {}, []
    for provider, source in sources.items():
        observations = source.get('observations', {})
        if provider == 'EFEM' and isinstance(observations,dict):
            candidates = [(o.get('value'),o.get('url') or source['url'])
                          for o in observations.get('manager',[]) if isinstance(o,dict)]
        elif provider == 'FM' and isinstance(observations,list):
            candidates = [(staff.get('name'),obs.get('url') or source['url'])
                          for obs in observations for staff in obs.get('staff',[]) if isinstance(staff,dict)]
        else:
            candidates = []
        for name,url in candidates:
            if isinstance(name,str) and norm(name) and name.strip().casefold() not in ('unknown','n/a','-','none','not available'):
                names.setdefault(norm(name),name.strip())
                ref={'url':url,'ref':provider+':club:'+source['id']+':coach observation'}
                if ref not in refs:refs.append(ref)
    if len(names)==1:
        return {'state':'P','value':{'name':next(iter(names.values())),'coachId':None},'sources':refs}
    if names:
        return {'state':'?','unmapped':['conflicting coach observations; appointment not selected'],
                'sources':refs}
    return None


def observed_value(sources, keys):
    """One typed source observation, or explicit conflict, without choosing a provider."""
    from verified_inputs import same_value
    values, refs = [], []
    def add(value,url,provider,cid,key):
        if value is None or value=='' or (isinstance(value,str) and value.strip().casefold() in
                ('unknown','n/a','-','none','not available','not disclosed')):
            return
        if not any(same_value(value,old) for old in values):
            values.append(deepcopy(value))
        ref={'url':url,'ref':provider+':club:'+cid+':'+key}
        if ref not in refs:refs.append(ref)
    for provider,s in sources.items():
        obs=s.get('observations',{})
        if provider=='EFEM' and isinstance(obs,dict):
            for key in keys:
                for o in obs.get(key,[]):
                    if isinstance(o,dict):add(o.get('value'),o.get('url') or s['url'],provider,s['id'],key)
        elif provider=='FM' and isinstance(obs,list):
            for o in obs:
                for key in keys:
                    add(o.get('fields',{}).get(key),o.get('url') or s['url'],provider,s['id'],key)
    return (values[0] if len(values)==1 else None),refs,len(values)>1


def normalized_observations(sources):
    """Map available metadata into K's existing field vocabulary; source P stays P."""
    import club_drafts
    fields={}
    coach=coach_observation(sources)
    if coach is not None:fields['coach']=coach
    kit,refs,gaps={},[],[]
    for side,prefix in (('primary','home'),('secondary','away')):
        colour,cr,cc=observed_value(sources,(prefix+'KitColours',))
        pattern,pr,pc=observed_value(sources,(prefix+'KitPattern',))
        refs+=cr+pr
        if cc or pc:
            gaps.append(side+': conflicting source colours/pattern')
            continue
        if colour is None and pattern is None:
            continue
        # An unordered list of colours does not establish primary/secondary;
        # use the existing native palette only for an explicit solid shirt.
        label=colour.strip().casefold() if isinstance(colour,str) else ''
        index=club_drafts.WORD.get(label)
        if label in ('light blue','sky blue'):index=7
        rgb=club_drafts.hex_rgb(colour) if isinstance(colour,str) else None
        if rgb is not None:index=club_drafts.nearest(rgb)[0]
        if index is None or not isinstance(pattern,str) or pattern.strip().casefold() not in ('plain','solid','single colour','single color'):
            gaps.append(side+': source present; explicit main colour/representable shirt pattern unresolved')
            continue
        kit[side]={'shirt_type':0,'basic':index,'stripes':index,'shorts':index,'socks':index}
    if refs:
        fields['kit']={'state':'P' if kit else '?','value':kit,'sources':refs}
        if gaps:fields['kit']['unmapped']=gaps
    name,nr,nc=observed_value(sources,('stadium',))
    capacity,ar,ac=observed_value(sources,('stadiumCapacity',))
    stadium={}
    if isinstance(name,str) and name.strip():stadium['name']=name
    if isinstance(capacity,str) and re.fullmatch(r'[0-9]+',capacity.strip()):capacity=int(capacity)
    if type(capacity) is int and capacity>0:stadium['capacity']=capacity
    if nr or ar:
        fields['stadium']={'state':'P' if stadium else '?','value':stadium,'sources':nr+ar}
        if nc or ac:fields['stadium']['unmapped']=['conflicting source stadium fields']
    formation,fr,fc=observed_value(sources,('tactics','tactic'))
    if fr:
        f=formation.strip().replace('–','-') if isinstance(formation,str) else ''
        if f in club_drafts.TACTICS and not fc:
            fields['tactics']={'state':'P','value':{'tactics':club_drafts.TACTICS[f],'basis':'explicit source formation'},'sources':fr}
        else:
            fields['tactics']={'state':'?','unmapped':['conflicting or non-equivalent formation'],'sources':fr}
    return fields


def recognize(rows, records):
    """Project exact scoped provider associations into incomplete K packets.

    Only the nominal name is recognized as V. The source identity is not a
    native UUID, and no eligibility, kit, coach or player is invented. Existing
    reviewed packets take precedence; ambiguous keys do not become packets.
    Callers must use the existing new-only path (no guest/pool migration).
    """
    from copy import deepcopy
    from native_clubs import file_stem
    import packets
    rows = deepcopy(rows)
    def key(row):
        return '2627:%s:CLUB:%s' % (row['country'], file_stem(row['name']))
    claims = Counter(key(row) for row in rows)
    occupied = {p['identity']['key'] for _, p in records}
    result = []
    for row in rows:
        k = key(row)
        witness=row.get('catalogueMembershipEvidence')
        if (row['state'] != 'EVIDENZA_SENZA_PACCHETTO' or not (row['sources'] or witness)
                or claims[k] != 1 or k in occupied):
            continue
        src = [{'url': s['url'], 'ref': provider + ':club:' + s['id']}
               for provider, s in sorted(row['sources'].items())]
        if witness:
            src.extend({'url':url,'ref':witness['file']+'#/'+'/'.join(witness['path'])}
                       for url in witness['sources'])
        src.append({'ref': 'research catalogue:' + row['key']})
        p = packets.validate({'schema': packets.SCHEMA, 'domain': 'club',
            'world': '2627', 'season': '2026-27',
            'identity': {'country': row['country'], 'name': row['name'], 'key': k},
            'fields': {'name': {'state': 'V', 'value': row['name'], 'sources': src},
                       'identity': {'state': 'P', 'value': {'country': row['country'], 'name': row['name']},
                                    'sources': src}},
            'researchEvidence': deepcopy(row['sources']),
            'researchTargetRefs': deepcopy(row.get('researchRefs',[])),
            'provenance': {'producer': 'club_catalogue:scoped_source_association'}})
        if witness:
            p['catalogueMembershipEvidence']=deepcopy(witness)
        p['fields'].update(normalized_observations(row['sources']))
        packets.validate(p)
        status = packets.field_status(p)
        row.update(state='PACCHETTO_INCOMPLETO', packetKey=k,
                   requiredK={n: status[n] for n in REQUIRED},
                   unreviewedFields=[n for n in REQUIRED if status[n] != 'PUBLISHABLE'])
        result.append(p)
    return rows, result


def details(row):
    lines = ['K CATALOGO %s %s [%s]: %s' %
             (row['country'],row['name'],row['key'],row['state'])]
    for ref in row.get('researchRefs',[]):
        lines.append('  TARGET DOSSIER: '+ref['file']+'#/'+ '/'.join(ref['path'])+' | '+ref['scope'])
    for provider, source in sorted(row['sources'].items()):
        lines.append('  EVIDENZA %s %s %s (%s)' % (provider,source['id'],source['name'],source['url']))
        lines.append('  CAMPI OSSERVATI %s (NON CONVERTITI IN V K): %s' %
                     (provider,', '.join(source.get('observedFields',[])) or 'solo identita'))
    # Show normalized available fields for existing clubs too, not just ADD drafts.
    fields=normalized_observations(row['sources'])
    if fields:
        lines.append('  VALORI K NORMALIZZATI (stato fonte, non V): '+json.dumps(fields,ensure_ascii=False,sort_keys=True))
    if row['state']!='GIA_PRESENTE':
        lines.append('  CAMPI K: '+', '.join(k+'='+v for k,v in row['requiredK'].items()))
        if row['sources'] and row['unreviewedFields']:
            observed = {k for src in row['sources'].values() for k in src.get('observedFields',[])}
            if 'kit' in row['unreviewedFields'] and not {'homeKitColours','awayKitColours'} <= observed:
                lines.append('  DIVISE: colori casa/trasferta non entrambi documentati nei campi FM strutturati; verificare altre evidenze gia raccolte.')
            if 'coach' in row['unreviewedFields'] and not {'manager','coachObservation'} & observed:
                lines.append('  ALLENATORE: nessuna osservazione manager nei record associati.')
            if 'roster' in row['unreviewedFields']:
                lines.append('  ROSA: verifica o policy TEST fino26 nel pacchetto approvato; non richiede nuova ricerca giocatori.')
    if row['packetKey']:
        lines.append('  PACCHETTO ASSOCIATO PER REVISIONE: '+row['packetKey'])
    return lines


def report(rows):
    counts = Counter(r['state'] for r in rows)
    lines = ['RESULT CATALOGO K | CLUB=%d | GIA PRESENTI=%d | CON PACCHETTO=%d | EVIDENZA SENZA PACCHETTO=%d | IDENTITA DA RICONCILIARE=%d' %
             (len(rows),counts['GIA_PRESENTE'],counts['PACCHETTO_DA_VALIDARE']+counts['PACCHETTO_INCOMPLETO'],
              counts['EVIDENZA_SENZA_PACCHETTO'],counts['IDENTITA_FONTE_DA_RICONCILIARE']+counts['IDENTITA_AMBIGUA'])]
    blockers = Counter()
    for row in rows:
        lines.extend(details(row))
        if row['state'] in ('EVIDENZA_SENZA_PACCHETTO','IDENTITA_FONTE_DA_RICONCILIARE','IDENTITA_AMBIGUA'):
            blockers[row['country']] += 1
    issues = ['K %s: %d club del catalogo senza pacchetto K univoco; dettagli nel log' % (cc,n)
              for cc,n in sorted(blockers.items())]
    incomplete = Counter(r['country'] for r in rows if r['state']=='PACCHETTO_INCOMPLETO')
    issues.extend('K %s: %d pacchetti incompleti; verificare i soli campi non pubblicabili' % (cc,n) for cc,n in sorted(incomplete.items()))
    return lines,issues


def selftest():
    from copy import deepcopy
    target = {'targets':{'native:u':{'name':'Native'},'pool:1':{'name':'Pool'},
                         'research:a':{'name':'Alpha'},'research:b':{'name':'Beta'},
                         'research:c':{'name':'Gamma'},'research:d':{'name':'Delta'}}}
    evidence = {'Alpha':{'EFEM':{'id':'42','name':'Alpha','url':'https://efem.club/clubs/42-alpha'}}}
    packet = {'domain':'club','world':'2627','season':'2026-27','identity':{'country':'PAR','name':'Gamma','key':'G'},
              'fields':{'name':{'state':'P','value':'Gamma'}}}
    before = deepcopy((target,evidence,packet))
    selected = lambda **kw: kw['country']=='PAR'
    rows = project('PAR',target,evidence,packet_index([(None,packet)]),selected)
    assert len(rows)==6
    states={r['name']:r['state'] for r in rows}
    assert states=={'Native':'GIA_PRESENTE','Pool':'GIA_PRESENTE','Alpha':'EVIDENZA_SENZA_PACCHETTO',
                    'Beta':'IDENTITA_FONTE_DA_RICONCILIARE','Gamma':'PACCHETTO_INCOMPLETO','Delta':'IDENTITA_FONTE_DA_RICONCILIARE'}
    assert len(project('ITA',target,evidence,{},selected))==0
    assert (target,evidence,packet)==before
    lines,issues=report(rows)
    assert 'CLUB=6' in lines[0] and 'GIA PRESENTI=2' in lines[0]
    assert 'EVIDENZA SENZA PACCHETTO=1' in lines[0] and 'IDENTITA DA RICONCILIARE=2' in lines[0]
    assert len(issues)==2 and '3 club' in issues[0] and '1 pacchetti incompleti' in issues[1]
    foreign = project('PAR',target,evidence,packet_index([(None,dict(packet,world='9697'))]),selected)
    assert next(r for r in foreign if r['name']=='Gamma')['state']=='IDENTITA_FONTE_DA_RICONCILIARE'
    bykey = project('PAR',target,evidence,packet_index([(None,packet)]),lambda **kw:kw['key']=='G')
    assert len(bykey)==1 and bykey[0]['name']=='Gamma'
    duplicate = deepcopy(target)
    duplicate['targets']['research:a2']={'name':'Alpha'}
    dup = project('PAR',duplicate,evidence,{},selected)
    assert len([r for r in dup if r['state']=='IDENTITA_AMBIGUA'])==2
    recognized, projected = recognize(rows, [(None, packet)])
    assert len(projected) == 1 and projected[0]['identity']['name'] == 'Alpha'
    assert projected[0]['fields']['identity']['state'] == 'P'
    alpha = next(r for r in recognized if r['name'] == 'Alpha')
    assert alpha['requiredK']['name'] == 'PUBLISHABLE' and alpha['requiredK']['kit'] == 'NO DATA'
    assert not recognize(dup, [])[1]
    # A mapped verified league list is a real nominal identity without a
    # provider UID. It cannot confer sporting membership or native identity.
    nominal=deepcopy(next(r for r in rows if r['name']=='Beta'))
    witness={'country':'PAR','world':'2627','season':'2026','name':'Beta',
             'file':'SWOS_Roster_Research/results_2627/competition_candidates/PAR.json',
             'target':'league','path':['league','names'],'sha256':'a'*64,
             'valueSha256':'b'*64,'sources':['https://example.org/league']}
    nominal.update(state='EVIDENZA_SENZA_PACCHETTO',catalogueMembershipEvidence=witness)
    p=recognize([nominal],[])[1][0]
    assert p['researchEvidence']=={} and p['catalogueMembershipEvidence']==witness
    assert p['fields']['name']['state']=='V' and p['fields']['identity']['state']=='P'
    assert not recognize([nominal,nominal],[])[1]
    observed = deepcopy(evidence['Alpha'])
    observed['EFEM']['observations']={'manager':[{'value':'Jane Coach','url':'https://efem.club/clubs/42-alpha'}]}
    observed['FM']={'id':'42','url':'https://example.org','name':'Alpha',
                    'observations':[{'staff':[{'name':'Jane Coach'}]}]}
    assert coach_observation(observed)['value']['name']=='Jane Coach'
    assert coach_observation(observed)['state']=='P'
    observed['FM']['observations'].append({'fields':{'homeKitColours':'red','homeKitPattern':'plain',
        'stadium':'Example Ground','stadiumCapacity':'2500','tactics':'4-4-2'}})
    typed=normalized_observations(observed)
    assert typed['kit']['value']['primary']['basic']==4 and 'secondary' not in typed['kit']['value']
    assert typed['stadium']['value']=={'name':'Example Ground','capacity':2500}
    assert all(f['state']!='V' for f in typed.values())
    observed['FM']['observations'].append({'fields':{'homeKitColours':'blue'}})
    assert normalized_observations(observed)['kit']['state']=='?'
    observed['FM']['observations'].pop()
    observed['FM']['observations'][0]['staff'][0]['name']='Other Coach'
    assert coach_observation(observed)['state']=='?'
    assert (target,evidence,packet)==before
    print('PASS K catalogue: native/pool, nominal targets, scoped source packets, review and immutability')
