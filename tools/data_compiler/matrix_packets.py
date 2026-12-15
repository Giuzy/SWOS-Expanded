#!/usr/bin/env python3
"""Competition packets derived from the research matrix (read only).

Every non-league catalogue row (national and league cups, super cups,
continental and intercontinental club cups, national-team tournaments and
qualifiers, promotion playoffs, regional state leagues) becomes one packet,
so the inserter covers the WHOLE catalogue and reports, per competition and per
field, what is missing. Field states are copied from the matrix
(operationalFields, never promoted). Field VALUES come only from a reviewed,
normalized block in the row: 'ceDefinitionCompilerInput' = {field: value in
CE vocabulary, ..., 'sources': [...]} written by the research/verification
step. Without it, the packet carries the states only and the compiler reports
BLOCKED with the missing fields.
League divisions and the LEAGUE_*_SPEC rows stay on the league route.
"""
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'tools/competition_research'))
sys.path.insert(0, str(HERE))
import normalize  # noqa: E402
import packets  # noqa: E402

MATRIX = ROOT / 'docs/competition_research/closure/AUTOMATIC_INSERTION.json'
LEAGUE_ROUTE = ('LEAGUE_DIVISION', 'LEAGUE_PARALLEL_GROUPS_SPEC', 'LEAGUE_PLAYOFF_PLAYOUT_SPEC', 'LEAGUE_SPLIT_SPEC')
CATEGORY = {'NATIONAL_CUP': 'NATIONAL_CUP', 'LEAGUE_CUP': 'NATIONAL_CUP', 'CONTINENTAL_CLUB': 'CONTINENTAL_CLUB',
            'SUPERCUP_OR_INTERCONTINENTAL': 'INTERCONTINENTAL_CLUB', 'NATIONAL_TEAM_TOURNAMENT': 'NATIONAL_TEAM',
            'NATIONAL_TEAM_QUALIFIER_GROUP': 'NATIONAL_TEAM', 'PROMOTION_PLAYOFF': 'PLAYOFF',
            'REGIONAL_STATE_LEAGUE': 'NATIONAL_CUP'}
# Organizer named by the competition's own official name (CONMEBOL Libertadores/
# Sudamericana/Recopa, CAF Africa Cup of Nations); otherwise the name prefix.
NAMED = (('LIBERTADORES', 'CONMEBOL'), ('SUDAMERICANA', 'CONMEBOL'), ('COPA AM', 'CONMEBOL'),
         ('AFRICA CUP OF NATIONS', 'CAF'))


def confederation(row):
    if not row.get('country', '').startswith('GLOBAL') and \
            (row.get('technicalIdentity', {}).get('country') or '').upper() not in ('', 'GLOBAL_2627', 'GLOBAL_9697'):
        return 'NATIONAL'
    name = (row.get('name') or '').upper()
    for k, v in NAMED:
        if k in name:
            return v
    m = re.match(r'(UEFA|CONMEBOL|CONCACAF|CAF|AFC|OFC|FIFA)\b', name)
    return m.group(1) if m else 'FIFA'


def reviewed_cover(reviewed):
    """Matrix fields whose verified content the normalized values already carry."""
    cov = {}
    if 'calendar' in reviewed:
        cov.update(roundDates='calendar', competitionDays='calendar', seasonChange='calendar')
    if 'identity' in reviewed:
        cov['name'] = 'identity'
    return cov


def research_evidence(row, derived):
    """Keep source verification separate from executable CE field states.

    Only identical, explicitly assessed facts survive multiple audit records.
    Provenance is carried through, never used to promote operational states.
    """
    audits = row.get('pilotResearchAudits') or row.get('pilotResearchAudit') or []
    if isinstance(audits, dict):
        audits = [audits]
    if not isinstance(audits, list) or not audits or any(not isinstance(a, dict) for a in audits):
        return {}, {}
    from copy import deepcopy
    evidence = {}
    for field, value in derived.get('research', {}).items():
        states = [a.get('fields', {}).get(field, '?') for a in audits]
        if (len(set(states)) != 1 or states[0] not in packets.STATES
                or any(a.get(field) != value for a in audits)):
            continue
        evidence[field] = {
            'state': states[0], 'value': deepcopy(value),
            'sources': deepcopy(derived.get('sources', [])),
            'sourcePointers': [
                {k: deepcopy(v) for k, v in a.get('legacySourcePointers', {}).items()
                 if k == field or k.startswith(field + '.')}
                for a in audits
            ],
        }
    first = audits[0].get('legacyApprovedDecisionRefs', {})
    decisions = deepcopy(first) if all(a.get('legacyApprovedDecisionRefs', {}) == first for a in audits) else {}
    return evidence, decisions


def from_row(row, country):
    tid = row.get('technicalIdentity', {})
    cat = tid.get('category')
    if cat in LEAGUE_ROUTE or cat not in CATEGORY:
        return None
    states = dict(row.get('operationalFields', row.get('fields', {})) or {})
    import legacy_dossier
    row = legacy_dossier.operational_row(ROOT,row)
    states = dict(row.get('operationalFields', row.get('fields', {})) or {})
    d = normalize.derive(row)
    if row.get('legacyOperationalBlocker'):
        d['unmapped'].setdefault('format',[]).append(row['legacyOperationalBlocker'])
    reviewed, srcs, unmapped = d['values'], d['sources'], d['unmapped']
    evidence, decisions = research_evidence(row, d)
    import blocks
    for why in blocks.parity(reviewed):   # scripts and CE must agree: nothing the engine would not accept
        for name in ('format', 'participants'):
            if name in reviewed:
                unmapped.setdefault(name, []).append('script/CE parity: ' + why)
    # the packet 'calendar' is the matrix pair roundDates + competitionDays (both must agree)
    if 'calendar' in reviewed and 'calendar' not in states:
        pair = (states.get('roundDates'), states.get('competitionDays'))
        states['calendar'] = 'V' if pair == ('V', 'V') else ('P' if 'P' in pair or 'V' in pair else '?')
    fields = {}
    for name in packets.FIELDS['competition']:
        st = states.get(name)
        if st not in packets.STATES:
            continue
        f = {'state': st}
        if name in reviewed:
            f['value'] = reviewed[name]
            f['sources'] = srcs
            if name in unmapped and st == 'V':   # a mechanism the CE lacks: never published as complete
                f['state'] = 'P'
                f['matrixState'] = 'V'
            if name in unmapped:
                f['unmapped'] = unmapped[name]
        elif name in reviewed_cover(reviewed) and st == 'V':
            f['value'] = 'covered by field ' + reviewed_cover(reviewed)[name]   # text, never merged
            f['sources'] = srcs
        elif st == 'V':
            f['state'] = '?'   # V in the matrix but no normalized value: not compilable (kept as gap)
            f['matrixState'] = 'V'
            if name in unmapped:
                f['unmapped'] = unmapped[name]
        if name in unmapped:
            f['unmapped'] = unmapped[name]  # include incomplete research even when no normalized value exists
        fields[name] = f
    if 'identity' in reviewed and fields.get('identity'):
        # the matrix keeps identity P only because the numeric CE id is absent; the id is assigned
        # deterministically (ids.py) and the name field carries the verification
        if states.get('name') == 'V' and 'country' in reviewed['identity'] and 'identity' not in unmapped:
            fields['identity']['state'] = 'V'
            fields['identity']['identityBasis'] = 'name V; numeric id assigned by ids.py'
    # calendar is split in the matrix (roundDates/competitionDays); keep it explicit
    return {'schema': packets.SCHEMA, 'domain': 'competition', 'world': row['world'],
            'season': '2026-27' if row['world'] == '2627' else '1996-97',
            'identity': {'key': '%s:%s:%s' % (row['world'], country, row.get('row')), 'category': CATEGORY[cat],
                         'confederation': confederation(row), 'country': tid.get('country') or country,
                         'researchCategory': cat, 'row': row.get('row'),
                         'technicalKey': ':'.join(str(x) for x in (row['world'], tid.get('country'), cat, tid.get('id'), tid.get('detail') or ''))},
            'fields': fields, 'researchEvidence': evidence, 'researchDecisionRefs': decisions,
            'provenance': {'producer': 'matrix:' + str(row.get('inventoryPath'))},
            '_name': row.get('name')}


def embedded_packet(row, emb):
    tid = row.get('technicalIdentity', {})
    d = emb['definition']
    return {'schema': packets.SCHEMA, 'domain': 'competition', 'world': row['world'],
            'season': '2026-27' if row['world'] == '2627' else '1996-97',
            'identity': {'key': '%s:%s:EMB:%d' % (row['world'], tid.get('country'), d['id']), 'category': 'PLAYOFF',
                         'confederation': 'NATIONAL', 'country': tid.get('country'), 'researchCategory': 'EMBEDDED_FAMILY',
                         'row': row.get('row'), 'technicalKey': '%s:%s:EMB:%d' % (row['world'], tid.get('country'), d['id'])},
            'fields': normalize.embedded_fields(emb),
            'provenance': {'producer': 'matrix-embedded:' + str(row.get('inventoryPath'))},
            '_name': d.get('name'), '_wildcardName': emb['extra'].get('wildcardName'),
            '_upperDivision': emb['extra'].get('upperDivision')}


def semantic_signature(packet):
    """Compare executable claims, not duplicate source annotations or row origins."""
    from verified_inputs import value_digest
    identity=packet['identity']
    return value_digest({
        'world':packet['world'],'season':packet['season'],
        'identity':{k:identity.get(k) for k in ('key','category','confederation','country')},
        'fields':{k:{n:v[n] for n in ('state','value','unmapped','matrixState') if n in v}
                  for k,v in packet['fields'].items()},
        'approvedPartial':packet.get('approvedPartial',[]),
        'wildcard':packet.get('_wildcardName'),'upperDivision':packet.get('_upperDivision')})


def reconcile_packets(records):
    """One exact key. Conflicting claims remain a blocked record, never first/last wins."""
    from copy import deepcopy
    groups={}
    for origin,packet in records:
        groups.setdefault((packet['world'],packet['season'],packet['identity']['key']),[]).append((origin,packet))
    out=[]
    for items in groups.values():
        origin,packet=items[0]
        value=deepcopy(packet)
        sig=semantic_signature(value)
        conflict=[str(p) for p,q in items[1:] if semantic_signature(q)!=sig or q.get('_dependencyErrors')]
        if conflict:
            value.setdefault('_dependencyErrors',[]).append('conflicting exact CE packet claims: '+', '.join([str(origin)]+conflict))
        out.append((origin,value))
    return out


def all_packets(countries=None, row_overrides=None):
    from matrix_storage import raw, read_country
    m = raw(MATRIX)
    out = []
    seen=set()
    for country in m['rowShards']:
        if countries is not None and country not in countries:
            continue
        for row in read_country(MATRIX, country):
            row=(row_overrides or {}).get(row['row'],row)
            seen.add(row['row'])
            p = from_row(row, country)
            if p:
                out.append((str(country)+':'+str(row.get('row')),p))
            for emb in normalize.embedded_definitions(row):   # same definition in several rows: one packet
                ep = embedded_packet(row, emb)
                out.append((str(country)+':'+str(row.get('row')),ep))
    # Read-time candidates planned by the same registry may not yet be in
    # the persisted shard. Compile them exactly as an APPLY would.
    for rid,row in (row_overrides or {}).items():
        country=row.get('technicalIdentity',{}).get('country')
        if rid in seen or (countries is not None and country not in countries):
            continue
        p=from_row(row,country)
        if p:
            out.append((str(country)+':'+str(rid),p))
    return [p for _,p in reconcile_packets(out)]


def selftest():
    from copy import deepcopy
    p={'world':'2627','season':'2026-27','identity':{'key':'K','category':'PLAYOFF','country':'ITA','confederation':'NATIONAL'},
       'fields':{'format':{'state':'V','value':{'legs':2},'sources':[{'ref':'one'}]}}}
    q=deepcopy(p);q['fields']['format']['sources']=[{'ref':'two'}]
    assert len(reconcile_packets([('a',p),('b',q)]))==1 and not reconcile_packets([('a',p),('b',q)])[0][1].get('_dependencyErrors')
    q['fields']['format']['value']['legs']=1
    assert reconcile_packets([('a',p),('b',q)])[0][1]['_dependencyErrors']
    a = {'fields': {'participants':'V', 'format':'P'}, 'participants': {'names':['A','B']},
         'format': {'teams':2}, 'legacySourcePointers': {'participants.names': {'path':['source']}},
         'legacyApprovedDecisionRefs': {'cycle':{'sha256':'example'}}}
    d = {'research': {'participants':a['participants'], 'format':a['format']}, 'sources':[{'url':'https://example.org'}]}
    ev, decisions = research_evidence({'pilotResearchAudits':[a]}, d)
    assert ev['participants']['state'] == 'V' and ev['format']['state'] == 'P'
    assert ev['participants']['sourcePointers'][0]['participants.names']['path'] == ['source']
    assert decisions == a['legacyApprovedDecisionRefs']
    b = deepcopy(a); b['participants']['names'] = ['A','C']
    b['legacyApprovedDecisionRefs'] = {}
    ev, decisions = research_evidence({'pilotResearchAudits':[a,b]}, d)
    assert 'participants' not in ev and not decisions
    ps = all_packets()
    for p in ps:
        q = {k: v for k, v in p.items() if not k.startswith('_')}
        for f in q['fields'].values():   # validate tolerates the bookkeeping key
            f.pop('matrixState', None)
        packets.validate(q)
    cats = {}
    for p in ps:
        cats[p['identity']['category']] = cats.get(p['identity']['category'], 0) + 1
    print('PASS matrix packets=%d %s' % (len(ps), cats))
    return ps


if __name__ == '__main__':
    selftest()
