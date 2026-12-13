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


def from_row(row, country):
    tid = row.get('technicalIdentity', {})
    cat = tid.get('category')
    if cat in LEAGUE_ROUTE or cat not in CATEGORY:
        return None
    states = dict(row.get('operationalFields', row.get('fields', {})) or {})
    d = normalize.derive(row)
    reviewed, srcs, unmapped = d['values'], d['sources'], d['unmapped']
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
            'fields': fields, 'provenance': {'producer': 'matrix:' + str(row.get('inventoryPath'))},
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


def all_packets(countries=None):
    from matrix_storage import raw, read_country
    m = raw(MATRIX)
    out = []
    seen = set()
    for country in m['rowShards']:
        if countries is not None and country not in countries:
            continue
        for row in read_country(MATRIX, country):
            p = from_row(row, country)
            if p:
                out.append(p)
            for emb in normalize.embedded_definitions(row):   # same definition in several rows: one packet
                ep = embedded_packet(row, emb)
                if ep['identity']['key'] not in seen:
                    seen.add(ep['identity']['key'])
                    out.append(ep)
    return out


def selftest():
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
