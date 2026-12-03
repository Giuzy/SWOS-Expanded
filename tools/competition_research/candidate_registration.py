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

FIELDS = ('name', 'identity', 'participants', 'format', 'regulation', 'movement',
          'qualification', 'july1', 'roundDates', 'competitionDays', 'evolution', 'seasonChange')
CATEGORIES = {'LEAGUE_DIVISION', 'NATIONAL_CUP', 'LEAGUE_CUP', 'SUPERCUP_OR_INTERCONTINENTAL',
              'PROMOTION_PLAYOFF', 'REGIONAL_STATE_LEAGUE'}
STATES = {'V', 'P', 'I', 'NA', '?'}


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


def reviewed(root, match, country=None):
    base = root / 'SWOS_Roster_Research/results_2627/competition_candidates'
    if country is not None and not re.fullmatch('[A-Z]{3}', country):
        raise ValueError('Invalid reviewed candidate country')
    paths = [base / (country + '.json')] if country else sorted(base.glob('*.json'))
    found = defaultdict(list)
    aliases = defaultdict(dict)
    for path in paths:
        if not path.is_file():
            continue
        cc = path.stem
        if not re.fullmatch('[A-Z]{3}', cc):
            continue
        d = raw(path)
        if d.get('country') != cc:
            raise ValueError('candidate country mismatch: ' + cc)
        eligible = {}
        for a in d.get('pilotResearchAudits', []):
            name, cat, st = a.get('name'), a.get('category'), a.get('fields')
            if (a.get('world') != '2627' or a.get('country') != cc or a.get('season') != '2026/27' or
                    cat not in CATEGORIES or not isinstance(name, str) or not norm(name) or
                    not isinstance(st, dict) or st.get('name') != 'V' or st.get('identity') != 'V' or
                    not str(a.get('scope', '')).endswith('NOT_CANONICAL_OPERATIONAL_CLOSURE') or
                    any(st.get(k, '?') not in STATES for k in FIELDS)):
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
        result.append({'key': key, 'country': cc, 'category': cat, 'name': name,
                       'fields': st, 'sourcePath': path.relative_to(root).as_posix(),
                       'auditSha256': refs,
                       'sources': sorted({u for _, _, urls in items for u in urls}),
                       'auditPayloads': [a for _, a, _ in items],
                       'sourceAliases': source_aliases,
                       'evidenceState': summary['state'],
                       'evidenceStatus': summary['label'],
                       'operationalStatus': summary['operationalStatus']})
    return result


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
    return {'row': rid, 'world': '2627', 'name': e['name'], 'status': status, 'fields': legacy,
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


def register(root, match, apply=False):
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
        return classify(reviewed(root, match), read_matrix(mp)), 0
    with writer_lock(cache / 'publication.lock'):
        recover(root, journal)
        matrix, index, coverage = read_matrix(mp), raw(ip), raw(cp)
        plan = classify(reviewed(root, match), matrix)
        additions = [e for e in plan if e['status'] == 'REGISTERABLE']
        if not additions:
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
    print('PASS reviewed candidate intake / edition / no alias guessing / additive checkpoint / idempotence')
