"""Register reviewed discovery identities in the canonical research matrix.

This is research intake, NOT a CE definition writer. Raw source observations
are not tournaments. Only explicit, edition-scoped reviewed identities enter;
existing rows and all evidence remain intact. Runtime IDs are not allocated.
"""
import hashlib
import json
import re
import unicodedata
from collections import defaultdict
from pathlib import Path

from matrix_storage import raw, read_matrix, plan_matrix, encode
from research_checkpoint import writer_lock, recover, publish
import evidence_links

FIELDS = ('name', 'identity', 'participants', 'format', 'regulation', 'movement',
          'qualification', 'july1', 'roundDates', 'competitionDays', 'evolution', 'seasonChange')
CATEGORIES = {'LEAGUE_DIVISION', 'NATIONAL_CUP', 'LEAGUE_CUP', 'SUPERCUP_OR_INTERCONTINENTAL',
              'PROMOTION_PLAYOFF', 'REGIONAL_STATE_LEAGUE'}
STATES = {'V', 'P', 'I', 'NA', '?'}
# a research audit says it is evidence, not an operational closure, in one of these two ways
RESEARCH_SCOPES = ('RESEARCH_ONLY_NOT_RUNTIME_OR_JULY1_MEMBERSHIP',)
EDITIONS_2627 = ('2026/27', '2026')      # split-year and calendar-year editions of World 2026-27


def research_scope(scope):
    scope = str(scope or '')
    return scope in RESEARCH_SCOPES or scope.endswith('NOT_CANONICAL_OPERATIONAL_CLOSURE')


def approved_slot(audit, dossier, mapping, decisions):
    """Recognize a distinct approved inventory slot, not a sporting approval.
    The original field states and native family route remain independent.
    """
    if not mapping or audit.get('legacyCanonicalIdentity'):
        return None
    specs=[s for s in mapping.get('competitions',[]) if s.get('label')==audit.get('legacyConversionId')
           and s.get('name')==audit.get('name') and s.get('category')==audit.get('category')
           and s.get('edition')==audit.get('season') and s.get('row') is None and s.get('catalogueSlot')]
    if len(specs)!=1:
        return None
    spec=specs[0]['catalogueSlot']
    decision=decisions.get(spec['decision'])
    if not decision or spec['field'] not in decision['fields'] or spec['decision'] not in specs[0].get('decisionKeys',[]):
        return None
    counts=dossier[decision['block']][spec['field']]
    count=counts.get(spec['key']) if isinstance(counts,dict) else None
    part=audit.get('participants') or {}
    names=part.get('names') if isinstance(part,dict) else None
    if (type(count) is not int or count<2 or not isinstance(names,list) or len(names)!=count
            or len({norm(n) for n in names})!=count or (audit.get('format') or {}).get('teams')!=count
            or audit.get('fields',{}).get('participants')!='V'):
        return None
    result={'decision':spec['decision'],'field':spec['field'],'key':spec['key'],'count':count}
    native=spec.get('nativeFamily')
    if native is not None:
        anchors=[x.get('technicalIdentity') or {} for x in mapping['competitions']]
        if (audit['category']!='LEAGUE_DIVISION' or not isinstance(native,dict)
                or set(native)!={'id','division'} or type(native['division']) is not int
                or not 1<=native['division']<16
                or not any(t.get('id')==native['id'] and t.get('detail')=='div1'
                           and t.get('country')==audit['country'] and t.get('world')=='2627'
                           and t.get('category')=='LEAGUE_DIVISION' for t in anchors)
                or sum((x.get('catalogueSlot') or {}).get('nativeFamily')==native
                       for x in mapping['competitions'])!=1):
            raise ValueError('Invalid native family target for reviewed catalogue slot')
        result['nativeFamily']=dict(native)
    return result


def catalogue_decisions(root, cc, dossier):
    import country_data
    source=root/'docs/competition_research/legacy_dossier_maps/2627'/(cc+'.json')
    mapping=raw(source) if source.is_file() else None
    return mapping,country_data.reviewed_dossier_decisions(dossier,mapping,cc,'2627') if mapping else {}


def rejection(a, cc, slot=None):
    """Why a competition audit is not a reviewed identity (None: it is)."""
    st = a.get('fields')
    if a.get('world') != '2627' or a.get('country') != cc:
        return 'mondo/paese non coerenti con il file'
    if a.get('season') not in EDITIONS_2627:
        return 'edizione assente o diversa da 2026/27 e 2026: %s' % a.get('season')
    if not isinstance(a.get('name'), str) or not norm(a['name']):
        return 'nome mancante'
    if not isinstance(st, dict) or any(st.get(k, '?') not in STATES for k in FIELDS):
        return 'stati dei campi mancanti o non validi'
    if st.get('name') != 'V' or (st.get('identity') != 'V' and slot is None):
        return 'nome=%s identita=%s: servono entrambi V' % (st.get('name', '?'), st.get('identity', '?'))
    if not research_scope(a.get('scope')):
        return 'ambito dell\'audit non riconosciuto: %s' % a.get('scope')
    return None


def unrecognized(root, country=None, *, frozen=None):
    """[(country, name, category, reason)] of competition audits that are NOT reviewed identities: never silent."""
    base = Path(root) / 'SWOS_Roster_Research/results_2627/competition_candidates'
    out = []
    for path in ([base / (country + '.json')] if country else sorted(base.glob('*.json'))):
        if frozen is not None:
            if country is None or path.stem!=country or not isinstance(frozen.get('dossier'),dict):
                raise ValueError('Frozen unrecognized scope mismatch')
            dossier=frozen['dossier']
        elif path.is_file():
            dossier=raw(path)
        else:
            continue
        mapping,decisions=catalogue_decisions(Path(root),path.stem,dossier)
        for a in dossier.get('pilotResearchAudits', []):
            if a.get('category') in CATEGORIES:
                why = rejection(a, path.stem, approved_slot(a,dossier,mapping,decisions))
                if why:
                    out.append((path.stem, a.get('name'), a.get('category'), why))
    return out


def norm(name):
    return ' '.join(unicodedata.normalize('NFKC', name).casefold().split())


def digest(obj):
    return hashlib.sha256(json.dumps(obj, ensure_ascii=False, sort_keys=True,
                                     separators=(',', ':')).encode()).hexdigest()


def source_urls(obj):
    if isinstance(obj, dict):
        for val in obj.values():
            yield from source_urls(val)
    elif isinstance(obj, list):
        for val in obj:
            yield from source_urls(val)
    elif isinstance(obj, str) and obj.startswith(('https://', 'http://')) and not any(c.isspace() for c in obj):
        yield obj


def conservative(values):
    vals = set(values)
    if len(vals) == 1:
        return next(iter(vals))
    if 'NA' in vals or '?' in vals:
        return '?'
    return 'I' if 'I' in vals else 'P'


def aggregate_state(values):
    values = list(values)
    if not values or any(v not in STATES for v in values):
        raise ValueError('Invalid competition evidence state')
    if all(v in ('V', 'NA') for v in values):
        return 'V'
    if any(v in ('I', '?') for v in values):
        return 'I'
    return 'P'


def summarize_fields(fields):
    state = aggregate_state(fields.get(k, '?') for k in FIELDS)
    return {
        'state': state,
        'label': {'V': 'COMPLETA', 'P': 'PARZIALE', 'I': 'INCOMPLETA'}[state],
        'operationalStatus': {
            'V': 'COMPLETA_VERIFICATA',
            'P': 'PARZIALE_RESEARCH_ADVANCED',
            'I': 'INCOMPLETA_RESEARCH_ADVANCED',
        }[state],
    }


def identity_key(country, category, name):
    return '2627:%s:%s:%s' % (country, category, norm(name))


def reviewed(root, match, country=None, *, frozen=None):
    """An explicit single-country frozen input never reopens dossier or link files."""
    root = Path(root)
    base = root / 'SWOS_Roster_Research/results_2627/competition_candidates'
    if country is not None and not re.fullmatch('[A-Z]{3}', country):
        raise ValueError('Invalid reviewed candidate country')
    if frozen is not None and (country is None or not isinstance(frozen, dict)
            or set(frozen) != {'dossier', 'links'} or not isinstance(frozen['links'], list)):
        raise ValueError('Frozen reviewed input requires one exact country')
    paths = [base / (country + '.json')] if country else sorted(base.glob('*.json'))
    found = defaultdict(list)
    aliases = defaultdict(dict)
    snapshots = {}
    for path in paths:
        cc = path.stem
        if not re.fullmatch('[A-Z]{3}', cc):
            continue
        d = frozen['dossier'] if frozen is not None else (raw(path) if path.is_file() else None)
        if d is None:
            if frozen is not None and frozen['links']:
                raise ValueError('Evidence links without a country dossier: ' + cc)
            continue
        snapshots[cc] = (d, frozen['links'] if frozen is not None else evidence_links.load(root, cc))
        if d.get('country') != cc:
            raise ValueError('candidate country mismatch: ' + cc)
        eligible = {}
        mapping,decisions=catalogue_decisions(root,cc,d)
        for a in d.get('pilotResearchAudits', []):
            name, cat, st = a.get('name'), a.get('category'), a.get('fields')
            slot=approved_slot(a,d,mapping,decisions)
            if cat not in CATEGORIES or rejection(a, cc, slot):
                continue
            key = identity_key(cc, cat, name)
            meta = (cat, a['season'])
            if key in eligible and eligible[key] != meta:
                raise ValueError('reviewed identity key collision: ' + key)
            eligible[key] = meta
            urls = sorted(set(source_urls(a)))
            if urls and match(world='2627', country=cc, confederation='NATIONAL', key=key, name=name):
                found[key].append((path, a, urls))
        for index, obs in enumerate(d.get('observations', [])):
            key = obs.get('reviewedIdentityKey')
            if key is None:
                continue
            if not isinstance(key, str) or not key:
                raise ValueError('Invalid reviewed identity crosswalk')
            meta = eligible.get(key)
            if meta is None:
                raise ValueError('Unresolved reviewed identity crosswalk: ' + key)
            cat, season = meta
            if obs.get('country') != cc or obs.get('kind') != cat:
                raise ValueError('Reviewed identity crosswalk category/country mismatch: ' + key)
            scope = obs.get('reviewedIdentityScope')
            if scope == 'EDITION':
                if obs.get('season') != season:
                    raise ValueError('Reviewed edition crosswalk season mismatch: ' + key)
            elif scope == 'COMPETITION_IDENTITY':
                if obs.get('season') not in (None, ''):
                    raise ValueError('Competition-identity crosswalk cannot claim an edition: ' + key)
            else:
                raise ValueError('Invalid reviewed identity crosswalk scope: ' + key)
            for field in ('source', 'name'):
                if not isinstance(obs.get(field), str) or not obs[field].strip():
                    raise ValueError('Incomplete reviewed source alias: ' + key)
            source_id = obs.get('sourceId')
            if isinstance(source_id, bool) or not isinstance(source_id, (str, int)) or not str(source_id).strip():
                raise ValueError('Invalid reviewed source ID: ' + key)
            alias_key = (obs['source'], obs['sourceId'], obs['kind'], scope, obs.get('season'), obs['name'])
            item = aliases[key].get(alias_key)
            if item is None:
                item = {'source': obs['source'], 'sourceId': obs['sourceId'], 'name': obs['name'],
                        'kind': obs['kind'], 'reviewedIdentityScope': scope,
                        'season': obs.get('season'), 'observationIndexes': []}
                aliases[key][alias_key] = item
            item['observationIndexes'].append(index)
    result = []
    for key, items in sorted(found.items()):
        path, first, _ = items[0]
        cc, cat, name = first['country'], first['category'], first['name']
        st = {k: conservative(a['fields'].get(k, '?') for _, a, _ in items) for k in FIELDS}
        refs = sorted({digest(a) for _, a, _ in items})
        source_aliases = list(aliases.get(key, {}).values())
        source_aliases.sort(key=lambda a: (a['source'].casefold(), str(a['sourceId']).casefold(),
                                           a['reviewedIdentityScope'], a['name'].casefold()))
        for alias in source_aliases:
            alias['observationIndexes'] = sorted(alias['observationIndexes'])
        summary = summarize_fields(st)
        dossier,_=snapshots[cc]
        mapping,decisions=catalogue_decisions(root,cc,dossier)
        slots=[approved_slot(a,dossier,mapping,decisions) for _,a,_ in items]
        slot=slots[0] if slots and slots[0] and all(x==slots[0] for x in slots) else None
        result.append({'catalogueSlot':slot,'key': key, 'season': first['season'], 'evidence': {}, 'history': [], 'country': cc, 'category': cat, 'name': name,
                       'fields': st, 'sourcePath': path.relative_to(root).as_posix(),
                       'auditSha256': refs,
                       'sources': sorted({u for _, _, urls in items for u in urls}),
                       'auditPayloads': [a for _, a, _ in items], 'linkedPayloads': [],
                       'sourceAliases': source_aliases,
                       'evidenceState': summary['state'],
                       'evidenceStatus': summary['label'],
                       'operationalStatus': summary['operationalStatus']})
    return _link(root, match, paths, result, snapshots)


def _link(root, match, paths, result, snapshots):
    """Join the cross-competition dossiers to the identities, only through the explicit link files."""
    by_key = {e['key']: e for e in result}
    for path in paths:
        cc = path.stem
        if cc not in snapshots:
            continue
        dossier, links = snapshots[cc]
        if not links:
            continue
        audits = dossier.get('pilotResearchAudits', [])
        resolved = evidence_links.resolve(cc, audits, links)
        known = {identity_key(cc, a['category'], a['name']) for a in audits
                 if a.get('category') in CATEGORIES and not rejection(a, cc)}
        defined = {}
        for _, link, _, _ in resolved:
            d = link.get('define')
            if d:
                if d.get('category') not in CATEGORIES or identity_key(cc, d['category'], d.get('name') or '') != link['target']:
                    raise ValueError('invalid identity definition in evidence links: ' + link['target'])
                defined[link['target']] = (d, link['season'])
        for _, link, _, _ in resolved:
            if link['target'] not in known and link['target'] not in defined:
                raise ValueError('evidence link to an unknown identity: ' + link['target'])
        rel = path.relative_to(root).as_posix()
        for key, (d, season) in defined.items():
            if key in known or not match(world='2627', country=cc, confederation='NATIONAL', key=key, name=d['name']):
                continue
            fields, _, _ = evidence_links.apply(key, {k: '?' for k in FIELDS}, resolved, path.name)
            if fields['name'] != 'V' or fields['identity'] != 'V':
                continue
            sections = [v for _, l, _, v in resolved if l['target'] == key]
            by_key[key] = {'key': key, 'season': season, 'country': cc, 'category': d['category'], 'name': d['name'],
                           'fields': {k: '?' for k in FIELDS}, 'sourcePath': rel,
                           'auditSha256': sorted({digest(v) for v in sections}),
                           'sources': sorted(set(source_urls(sections))), 'auditPayloads': [], 'sourceAliases': [],
                           'evidence': {}, 'history': []}
        for key, e in by_key.items():
            if e['country'] != cc:
                continue
            if any(l['target'] == key and l['season'].replace('-', '/') != e['season'] for _, l, _, _ in resolved):
                raise ValueError('evidence link crosses editions: ' + key)
            e['fields'], e['evidence'], e['history'] = evidence_links.apply(key, e['fields'], resolved, path.name)
            e['linkedPayloads'] = [v for _, l, _, v in resolved if l['target'] == key]
            summary = summarize_fields(e['fields'])
            e.update(evidenceState=summary['state'], evidenceStatus=summary['label'],
                     operationalStatus=summary['operationalStatus'])
    return [by_key[k] for k in sorted(by_key)]


def classify(entries, matrix):
    """No fuzzy alias merge: only a new category inventory or a known registration.

    If an existing native catalogue already has this category, a new label
    may be an alias or another level. An explicit crosswalk is required.
    """
    modern = [r for r in matrix['rows'] if r['world'] == '2627']
    rows = defaultdict(list)
    for r in modern:
        t = r.get('technicalIdentity', {})
        rows[(t.get('country'), t.get('category'))].append(r)
    ce_only = {r.get('country') for r in matrix.get('ceOnlyEntries', []) if r.get('world') == '2627'}
    out = []
    for e in entries:
        previous = rows[(e['country'], e['category'])]
        exact = [r for r in previous if (r.get('candidateRegistration') or {}).get('key') == e['key']]
        if len(exact) > 1:
            raise ValueError('duplicate registered identity ' + e['key'])
        if exact:
            status, row = 'ALREADY_REGISTERED', exact[0]['row']
        elif any(norm(str(r.get('name') or '')) == norm(e['name']) for r in previous):
            status, row = 'CANONICAL_LABEL_REVIEW', None
        elif e.get('catalogueSlot') and not any(
                r.get('country')==e['country'] and r.get('world')=='2627'
                and norm(str(r.get('name') or ''))==norm(e['name']) for r in matrix.get('ceOnlyEntries',[])):
            status, row = 'REGISTERABLE', None
        elif any(not r.get('candidateRegistration') for r in previous) or e['country'] in ce_only:
            status, row = 'CANONICAL_CROSSWALK_REQUIRED', None
        else:
            status, row = 'REGISTERABLE', None
        out.append(dict(e, status=status, row=row))
    return out


def new_row(e, rid):
    cc, cat = e['country'], e['category']
    op = dict(e['fields'])
    legacy = {k: op[k] for k in ('name', 'identity', 'participants', 'format', 'regulation',
                                  'movement', 'qualification', 'july1', 'evolution')}
    legacy['calendar'] = conservative([op['roundDates'], op['competitionDays']])
    status = aggregate_state(legacy.values())
    summary = summarize_fields(op)
    ident = {'world': '2627', 'country': cc, 'category': cat,
             'id': 'reviewed:' + digest(e['key']), 'detail': ''}
    inv = 'reviewed_candidates/%s/2627/%d.json' % (cc, rid)
    reg = {k: e[k] for k in ('key', 'sourcePath', 'auditSha256', 'sources')}
    reg['sourceAliases'] = e.get('sourceAliases', [])
    if e.get('catalogueSlot'):
        reg['catalogueSlot']=e['catalogueSlot']
    from copy import deepcopy
    payloads=list({digest(a):deepcopy(a) for a in e.get('auditPayloads') or []}.values())
    # Newly registered rows must feed the compiler, not lose their source
    # audit between the registration and matrix packet stages.
    if e.get('catalogueSlot') and len(payloads)==1:
        payloads[0]['legacyCanonicalIdentity']=deepcopy(ident)
    return {'pilotResearchAudits':payloads,'row': rid, 'world': '2627', 'name': e['name'], 'status': status, 'fields': legacy,
            'operationalFields': op, 'operationalStatus': summary['operationalStatus'],
            'technicalIdentity': ident, 'inventoryPath': inv,
            'gaps': [k for k, v in legacy.items() if v not in ('V', 'NA')], 'conflicts': [],
            'evidenceRefs': {'inventory': inv, 'reviewedCandidate': reg},
            'candidateRegistration': reg,
            'operationalLimits': ['Research-field completion is separate from CE readiness; native slot, normalized values, participant binding and CE gate are still required.']}


def inventory_record(row):
    t = row['technicalIdentity']
    return [{'row': row['row'], 'world': row['world'], 'id': t['id'], 'detail': t['detail'],
             'country': t['country'], 'technicalCategory': t['category'], 'researchCategory': t['category'],
             'coverage': 'REVIEWED_CANDIDATE_RESEARCH_ONLY', 'competitionNaming': {
                 'candidateName': row['name'], 'startEdition': '2026/27', 'status': 'REVIEWED_IDENTITY'},
             'candidateRegistration': row['candidateRegistration']}]


def register(root, match, apply=False, country=None, *, frozen=None, row_overrides=None):
    """Return the same plan in verification and apply; apply changes only research.

    The matrix and INDEX are updated in the existing recoverable checkpoint.
    No new source content is copied, no P field promoted, no active CE files.
    """
    docs = root / 'docs/competition_research'
    mp = docs / 'closure/AUTOMATIC_INSERTION.json'
    ip, cp = docs / 'INDEX.json', docs / 'COVERAGE.json'
    cache = root / 'tools/competition_research/cache/strict_online'
    journal = cache / 'publication_pending.json'
    if not apply:
        matrix=read_matrix(mp)
        plan=classify(reviewed(root, match, country=country, frozen=frozen),matrix)
        if row_overrides is not None:
            index=raw(ip)
            used={int(x) for x in index['rowPath']} | {r['row'] for r in matrix['rows']+matrix.get('excludedRows',[])}
            rid=max(used,default=0)
            for e in plan:
                if e['status']=='REGISTERABLE':
                    rid+=1
                    row_overrides[rid]=new_row(e,rid)
                    e['row']=rid
                elif e['status']=='ALREADY_REGISTERED':
                    old=next(r for r in matrix['rows'] if r['row']==e['row'])
                    old=(row_overrides.get(e['row']) or old)
                    if not old.get('pilotResearchAudit'):
                        fresh=new_row(e,e['row'])
                        fresh['conflicts']=old.get('conflicts',[])
                        row_overrides[e['row']]=dict(old,**fresh)
        return plan,0
    if frozen is not None:
        raise ValueError('Frozen preview is not an apply transaction')
    with writer_lock(cache / 'publication.lock'):
        recover(root, journal)
        matrix, index, coverage = read_matrix(mp), raw(ip), raw(cp)
        plan = classify(reviewed(root, match, country=country), matrix)
        additions = [e for e in plan if e['status'] == 'REGISTERABLE']
        # a registered identity whose evidence moved on (new assessments, new links) is refreshed in place: same row id
        stale = []
        for e in plan:
            if e['status'] != 'ALREADY_REGISTERED':
                continue
            row = next(x for x in matrix['rows'] if x['row'] == e['row'])
            fresh = new_row(e, row['row'])
            fresh['conflicts']=row.get('conflicts',[])
            if row.get('pilotResearchAudit'):
                fresh.pop('pilotResearchAudits',None)
            if any(row.get(k) != v for k, v in fresh.items()):
                row.update(fresh)
                e['status'] = 'UPDATED_RESEARCH'
                stale.append(row['row'])
        if not additions and not stale:
            return plan, 0
        old_index, old_coverage = ip.read_bytes(), cp.read_bytes()
        used = {int(x) for x in index['rowPath']} | {r['row'] for r in matrix['rows'] + matrix.get('excludedRows', [])}
        rid = max(used, default=0)
        new_ids, pending = set(), {}
        for e in additions:
            rid += 1
            row = new_row(e, rid)
            inv = docs / row['inventoryPath']
            if inv.exists() or str(rid) in index['rowPath']:
                raise ValueError('candidate inventory collision')
            matrix['rows'].append(row)
            index['rowPath'][str(rid)] = row['inventoryPath']
            new_ids.add(rid)
            pending[inv] = (None, encode(inventory_record(row)))
            e.update(status='REGISTERED_RESEARCH', row=rid)
        index['rowCount'] = len(index['rowPath'])
        # Old historical audit counts remain snapshots, not recomputed evidence.
        summary = matrix['summary']
        summary['denominator'] = len(matrix['rows'])
        summary['inventory'] = len(index['rowPath'])
        summary['registeredResearchRows'] = sum(bool(r.get('candidateRegistration')) for r in matrix['rows'])
        summary['scope'] = 'Canonical matrix: assessed rows include reviewed discovery identities; historical audit metrics remain at their original scope, not sporting certification.'
        coverage['automaticInsertion'] = dict(summary)
        coverage['reviewedCandidateIntake'] = {'assessedRows': len(matrix['rows']), 'registeredResearchRows': summary['registeredResearchRows'],
                                             'scope': 'Research-only; legacy coverage counters retain original denominator.'}
        pending[ip] = (old_index, encode(index))
        pending[cp] = (old_coverage, encode(coverage))
        for path, data in plan_matrix(mp, matrix, additions=new_ids).items():
            pending[path] = (path.read_bytes() if path.exists() else None, data)
        publish(root, journal, pending)
        return plan, len(additions)


def selftest():
    from tempfile import TemporaryDirectory
    with TemporaryDirectory() as td:
        root = Path(td)
        base = root / 'SWOS_Roster_Research/results_2627/competition_candidates'
        base.mkdir(parents=True)
        a = {'country': 'AAA', 'world': '2627', 'season': '2026/27', 'category': 'LEAGUE_DIVISION',
             'name': 'Premier League', 'scope': 'REVIEWED_EVIDENCE_NOT_CANONICAL_OPERATIONAL_CLOSURE',
             'fields': {'name':'V', 'identity':'V', 'participants':'P', 'july1':'NA'},
             'sources': {'official':'https://example.org/rules'}}
        alias_key = identity_key('AAA', 'LEAGUE_DIVISION', 'Premier League')
        obs = [
            {'country':'AAA','source':'TM','sourceId':'KHM1','name':'Premier League','kind':'LEAGUE_DIVISION',
             'season':'2026/27','reviewedIdentityKey':alias_key,'reviewedIdentityScope':'EDITION'},
            {'country':'AAA','source':'Wiki','sourceId':'Premier League','name':'Premier League','kind':'LEAGUE_DIVISION',
             'reviewedIdentityKey':alias_key,'reviewedIdentityScope':'COMPETITION_IDENTITY'},
            {'country':'AAA','source':'Wiki','sourceId':'Premier League','name':'Premier League','kind':'LEAGUE_DIVISION',
             'reviewedIdentityKey':alias_key,'reviewedIdentityScope':'COMPETITION_IDENTITY'},
            {'country':'AAA','source':'Numeric','sourceId':81614,'name':'Premier League numeric ID','kind':'LEAGUE_DIVISION',
             'reviewedIdentityKey':alias_key,'reviewedIdentityScope':'COMPETITION_IDENTITY'},
            {'country':'AAA','source':'Other','sourceId':'unmapped','name':'Premier League','kind':'LEAGUE_DIVISION',
             'season':'2026/27'}]
        d = {'country':'AAA', 'observations':obs, 'pilotResearchAudits': [a, dict(a), dict(a, season='2025/26'), dict(a, name='Unverified', fields={'name':'P','identity':'V'})]}
        (base / 'AAA.json').write_bytes(encode(d))
        matches = lambda **kw: kw['country'] == 'AAA'
        entries = reviewed(root, matches)
        assert len(entries) == 1 and len(entries[0]['auditSha256']) == 1 and entries[0]['fields']['participants'] == 'P'
        assert entries[0]['evidenceStatus'] == 'INCOMPLETA'  # absent audit fields remain ?
        assert len(entries[0]['sourceAliases']) == 3
        assert {str(x['sourceId']) for x in entries[0]['sourceAliases']} == {'KHM1', 'Premier League', '81614'}
        assert any(isinstance(x['sourceId'], int) and x['sourceId'] == 81614 for x in entries[0]['sourceAliases'])
        wiki = next(x for x in entries[0]['sourceAliases'] if x['source'] == 'Wiki')
        assert wiki['observationIndexes'] == [1, 2]
        assert entries[0]['sources'] == ['https://example.org/rules']  # alias URLs are not copied into the matrix
        assert reviewed(root, matches, 'AAA') == entries
        # Same exact input and existing resolver; after capture neither source
        # may be reopened, even when the file is replaced or deleted.
        from copy import deepcopy
        frozen = {'dossier': deepcopy(d), 'links': []}
        assert reviewed(root, matches, 'AAA', frozen=frozen) == entries
        link = {'target': alias_key, 'season': '2026/27',
                'dossier': {'name':'D1','head':'h1'}, 'section':'league'}
        frozen['dossier']['pilotResearchAudits'].append({'name':'D1','head':'h1',
            'league':{'fields':{'participants':'V'}}})
        frozen['links'] = [link]
        (base / 'AAA.json').unlink()
        linked_entry = reviewed(root, matches, 'AAA', frozen=frozen)[0]
        assert linked_entry['fields']['participants'] == 'V'
        assert linked_entry['linkedPayloads'] == [{'fields':{'participants':'V'}}]
        assert not reviewed(root, matches, 'AAA')
        for country in (None, 'BBB'):
            try: reviewed(root, matches, country, frozen=frozen)
            except ValueError: pass
            else: raise AssertionError('Foreign or unscoped frozen dossier accepted')
        (base / 'AAA.json').write_bytes(encode(d))
        assert not reviewed(root, lambda **kw: False)
        m = {'rows': [], 'ceOnlyEntries': []}
        plan = classify(entries, m)
        r = new_row(plan[0], 9)
        assert len(r['candidateRegistration']['sourceAliases']) == 3
        assert r['operationalFields']['july1'] == 'NA' and r['operationalFields']['participants'] == 'P'
        assert r['status'] == 'I' and r['operationalStatus'] == 'INCOMPLETA_RESEARCH_ADVANCED'
        complete_fields = {k: 'V' for k in FIELDS}
        complete_fields['july1'] = 'NA'
        assert summarize_fields(complete_fields) == {
            'state':'V', 'label':'COMPLETA', 'operationalStatus':'COMPLETA_VERIFICATA'}
        complete_row = new_row(dict(plan[0], fields=complete_fields), 10)
        assert complete_row['status'] == 'V'
        assert complete_row['operationalStatus'] == 'COMPLETA_VERIFICATA'
        partial_fields = dict(complete_fields, format='P')
        assert summarize_fields(partial_fields)['operationalStatus'] == 'PARZIALE_RESEARCH_ADVANCED'
        incomplete_fields = dict(complete_fields, regulation='I')
        assert summarize_fields(incomplete_fields)['operationalStatus'] == 'INCOMPLETA_RESEARCH_ADVANCED'
        unknown_fields = dict(complete_fields, regulation='?')
        assert summarize_fields(unknown_fields)['state'] == 'I'
        bad = dict(d)
        bad['observations'] = [dict(x) for x in obs]
        bad['observations'][0]['reviewedIdentityKey'] = alias_key + ':unknown'
        (base / 'AAA.json').write_bytes(encode(bad))
        try: reviewed(root, matches)
        except ValueError: pass
        else: raise AssertionError('unresolved crosswalk accepted')
        bad['observations'][0]['reviewedIdentityKey'] = alias_key
        bad['observations'][0]['season'] = '2025/26'
        (base / 'AAA.json').write_bytes(encode(bad))
        try: reviewed(root, matches)
        except ValueError: pass
        else: raise AssertionError('wrong edition crosswalk accepted')
        bad['observations'][0]['season'] = '2026/27'
        bad['observations'][0]['reviewedIdentityScope'] = 'COMPETITION_IDENTITY'
        (base / 'AAA.json').write_bytes(encode(bad))
        try: reviewed(root, matches)
        except ValueError: pass
        else: raise AssertionError('edition with identity scope accepted')
        (base / 'AAA.json').write_bytes(encode(d))
        assert classify(entries, {'rows':[r]})[0]['status'] == 'ALREADY_REGISTERED'
        other = dict(r, name='Other', candidateRegistration=None)
        assert classify(entries, {'rows':[other]})[0]['status'] == 'CANONICAL_CROSSWALK_REQUIRED'
        scoped=dict(entries[0],catalogueSlot={'decision':'scope','field':'slots','key':'second','count':2})
        assert classify([scoped],{'rows':[other]})[0]['status']=='REGISTERABLE'
        assert classify([scoped],{'rows':[dict(other,name=scoped['name'])]})[0]['status']=='CANONICAL_LABEL_REVIEW'
        new=new_row(scoped,11)
        assert new['pilotResearchAudits'][0]['legacyCanonicalIdentity']==new['technicalIdentity']
        assert new['candidateRegistration']['catalogueSlot']['key']=='second'
        claimed={'legacyConversionId':'Second','name':'Second','category':'LEAGUE_DIVISION','season':'2026',
                 'participants':{'names':['One','Two']},'format':{'teams':2},
                 'fields':{'participants':'V','name':'V','identity':'P'}}
        cfg={'competitions':[{'label':'Second','name':'Second','category':'LEAGUE_DIVISION','edition':'2026',
                              'decisionKeys':['scope'],'catalogueSlot':scoped['catalogueSlot']}]}
        ds={'scope':{'slots':{'second':2}}}
        refs={'scope':{'block':'scope','fields':{'slots':'checked'}}}
        assert approved_slot(claimed,ds,cfg,refs)['count']==2
        assert rejection(dict(claimed,world='2627',country='AAA',scope=RESEARCH_SCOPES[0]),'AAA',approved_slot(claimed,ds,cfg,refs)) is None
        assert approved_slot(dict(claimed,participants={'names':['One']}),ds,cfg,refs) is None
        assert not reviewed(root, lambda **kw: False)
        assert conservative(['NA','V']) == '?' and conservative(['V','P']) == 'P'
        # Full additive transaction using the real matrix writer and journal.
        docs = root / 'docs/competition_research'; mp = docs / 'closure/AUTOMATIC_INSERTION.json'
        mp.parent.mkdir(parents=True)
        mp.write_bytes(encode({'matrixStorage':'COMPETITION_SHARDS_V2','rowShards':{},'rowLookup':{},
                               'metadataShards':{},'summary':{},'excludedRows':[],'ceOnlyEntries':[]}))
        (docs/'INDEX.json').write_bytes(encode({'rowPath':{},'rowCount':0}))
        (docs/'COVERAGE.json').write_bytes(encode({}))
        before = mp.read_bytes()
        assert register(root, matches, False)[1] == 0 and mp.read_bytes() == before
        plan, n = register(root, matches, True)
        assert n == 1 and plan[0]['status'] == 'REGISTERED_RESEARCH'
        assert read_matrix(mp)['rows'][0]['operationalFields']['participants'] == 'P'
        assert raw(docs/'INDEX.json')['rowCount'] == 1
        before = mp.read_bytes()
        assert register(root, matches, True)[1] == 0 and mp.read_bytes() == before
        # new evidence for a registered identity refreshes its row (same id); a research-only scope and a calendar-year
        # edition are recognised too; an audit whose identity is not V is listed with its reason, never silent
        more = dict(a, fields=dict(a['fields'], participants='V'))
        other = dict(a, name='Calendar Cup', category='NATIONAL_CUP', season='2026',
                     scope='RESEARCH_ONLY_NOT_RUNTIME_OR_JULY1_MEMBERSHIP')
        weak = dict(a, name='Weak', fields={'name': 'P', 'identity': 'V'})
        (base / 'AAA.json').write_bytes(encode({'country': 'AAA', 'observations': [], 'pilotResearchAudits': [more, other, weak]}))
        plan, n = register(root, matches, True)
        rows = {x['name']: x for x in read_matrix(mp)['rows']}
        assert n == 1 and rows['Premier League']['operationalFields']['participants'] == 'V' and 'Calendar Cup' in rows
        assert [e['status'] for e in plan if e['name'] == 'Premier League'] == ['UPDATED_RESEARCH']
        assert [(u[1], u[3][:6]) for u in unrecognized(root, 'AAA')] == [('Weak', 'nome=P')]
    print('PASS reviewed candidate intake / edition / no alias guessing / additive checkpoint / idempotence')
