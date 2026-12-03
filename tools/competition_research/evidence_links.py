"""Explicit links between research dossiers and competition identities (any country, any category).

The research writes what it learns about a competition in two places: its own audit record and, later, sections of
cross-competition dossiers (CROSS_COMPETITION_DEPENDENCIES). This module joins them ONLY through an explicit sidecar
file, never by names:

  SWOS_Roster_Research/results_2627/evidence_links/<CC>.json
  {"schema": "SWOS_EVIDENCE_LINKS_1", "world": "2627", "country": "CAM", "links": [
     {"dossier": {"name": "...", "head": "..."}, "section": "league2", "target": "<identity key>", "season": "2026/27"},
     {..., "define": {"category": "SUPERCUP_OR_INTERCONTINENTAL", "name": "..."}}   # identity declared only in dossiers
  ]}

Rules:
  * the dossier is matched exactly (name + head) and must be unique; the section must exist;
  * a section naming another edition than the link's season is refused (no cross-edition transfer);
  * a section's own "fields" block is the researcher's LATER assessment of the target: applied in the dossiers' file
    order, so a newer assessment (higher or lower) replaces the earlier one and the change is kept in "history".
    Nothing else changes a state: evidence without an assessment is listed, never promoted;
  * every section key that speaks about a field is recorded as an evidence reference for that field.
The original dossiers are never edited or copied: only references (file, dossier, section, path) are kept.
"""
import json
import re
from pathlib import Path

SCHEMA = 'SWOS_EVIDENCE_LINKS_1'
FIELDS = ('name', 'identity', 'participants', 'format', 'regulation', 'movement',
          'qualification', 'july1', 'roundDates', 'competitionDays', 'evolution', 'seasonChange')
STATES = ('V', 'P', 'I', 'NA', '?')
# section keys (and dossier-level keys) -> the operational fields they are evidence for
EVIDENCE_KEYS = {
    'participants': ('participants',), 'registration': ('participants', 'regulation'), 'rosterLeads': ('participants',),
    'rosterEvidence': ('participants',), 'national': ('participants',), 'provincial': ('participants', 'format'),
    'format': ('format',), 'table': ('format', 'regulation'), 'ranking': ('format', 'regulation'),
    'regulation': ('regulation',), 'match': ('regulation',), 'discipline': ('regulation',), 'fairPlay': ('regulation',),
    'regulationLead': ('regulation',), 'withdrawal': ('regulation',), 'under22': ('regulation',),
    'movement': ('movement',), 'downwardRelegation': ('movement',), 'directPromotion': ('movement',),
    'playoff': ('movement',), 'qualification': ('qualification',), 'afc': ('qualification',),
    'preStartQualification': ('participants', 'qualification'),
    'calendar': ('roundDates', 'competitionDays'), 'matches': ('roundDates', 'competitionDays'),
    'weeks': ('roundDates',), 'dates': ('roundDates',), 'firstDate': ('roundDates',), 'lastPublishedDate': ('roundDates',),
    'firstEdition': ('participants', 'roundDates'), 'weekdays': ('competitionDays',), 'break': ('roundDates',),
    'regularStage': ('roundDates', 'competitionDays'), 'splitStage': ('roundDates', 'competitionDays'),
    'seasonChange': ('seasonChange',), 'history': ('evolution',),
}


def load(root, country):
    path = Path(root) / 'SWOS_Roster_Research/results_2627/evidence_links' / (country + '.json')
    if not path.is_file():
        return []
    doc = json.loads(path.read_text(encoding='utf-8'))
    if doc.get('schema') != SCHEMA or doc.get('world') != '2627' or doc.get('country') != country or \
            not isinstance(doc.get('links'), list):
        raise ValueError('invalid evidence link file: ' + country)
    return doc['links']


def _edition(value):
    return re.sub(r'\s', '', str(value or '')).replace('-', '/')


def resolve(country, audits, links):
    """-> [(order, link, dossier, section value)] for one country; raises on anything not exact."""
    out, seen = [], set()
    for link in links:
        ref, section = link.get('dossier') or {}, link.get('section')
        target, season = link.get('target'), link.get('season')
        if not (isinstance(target, str) and target.startswith('2627:%s:' % country) and season and section):
            raise ValueError('incomplete evidence link in %s' % country)
        hits = [i for i, a in enumerate(audits)
                if a.get('name') == ref.get('name') and a.get('head') == ref.get('head')]
        if len(hits) != 1:
            raise ValueError('evidence link dossier not unique or missing: %s' % ref.get('name'))
        value = audits[hits[0]].get(section)
        if not isinstance(value, dict):
            raise ValueError('evidence link section missing: %s.%s' % (ref.get('name'), section))
        if value.get('edition') and _edition(value['edition']) != _edition(season):
            raise ValueError('evidence link crosses editions: %s.%s is %s, link says %s' % (
                ref.get('name'), section, value['edition'], season))
        key = (hits[0], section, target)
        if key in seen:
            raise ValueError('duplicate evidence link: %s.%s' % (ref.get('name'), section))
        seen.add(key)
        out.append((hits[0], link, audits[hits[0]], value))
    out.sort(key=lambda x: x[0])      # the dossiers' file order = the order the research recorded them
    return out


def apply(target, base_fields, resolved, file_name):
    """-> (effective fields, {field: [reference]}, history) of one identity."""
    fields, evidence, history = dict(base_fields), {}, []
    for order, link, dossier, section in resolved:
        if link['target'] != target:
            continue
        ref = '%s#%d %s | %s' % (file_name, order, dossier.get('name'), link['section'])
        direct = ('movement',) if link['section'] == 'movement' else ()
        for field in direct:
            evidence.setdefault(field, []).append(ref)
        for key, value in section.items():
            if value in (None, '', [], {}):
                continue
            for field in EVIDENCE_KEYS.get(key, ()):
                evidence.setdefault(field, []).append(ref + '.' + key)
        states = section.get('fields')
        if isinstance(states, dict):
            for field, state in states.items():
                if field not in FIELDS or state not in STATES:
                    raise ValueError('invalid assessment in %s: %s=%s' % (ref, field, state))
                if fields.get(field, '?') != state:
                    history.append({'field': field, 'from': fields.get(field, '?'), 'to': state, 'ref': ref})
                    fields[field] = state
    return fields, evidence, history


def selftest():
    audits = [
        {'category': 'LEAGUE_DIVISION', 'name': 'A League', 'head': 'h1'},
        {'category': 'CROSS_COMPETITION_DEPENDENCIES', 'name': 'D1', 'head': 'h1',
         'second': {'fields': {'format': 'V', 'regulation': 'P'}, 'calendar': {'x': 1}},
         'oldCup': {'edition': '2023', 'format': {'x': 1}}},
        {'category': 'CROSS_COMPETITION_DEPENDENCIES', 'name': 'D2', 'head': 'h2', 'second': {'fields': {'format': 'P'}}},
    ]
    key = '2627:AAA:LEAGUE_DIVISION:b'

    def link(d, h, s, season='2026/27', target=key):
        return {'dossier': {'name': d, 'head': h}, 'section': s, 'target': target, 'season': season}

    r = resolve('AAA', audits, [link('D2', 'h2', 'second'), link('D1', 'h1', 'second')])
    assert [x[0] for x in r] == [1, 2]
    f, ev, hist = apply(key, {'format': 'I', 'regulation': '?', 'movement': 'P'}, r, 'AAA.json')
    assert f == {'format': 'P', 'regulation': 'P', 'movement': 'P'}           # later assessment wins, also downwards
    assert [h['to'] for h in hist if h['field'] == 'format'] == ['V', 'P'] and ev['roundDates'] and ev['competitionDays']
    assert apply('2627:AAA:LEAGUE_DIVISION:other', {'format': 'I'}, r, 'AAA.json') == ({'format': 'I'}, {}, [])   # no spill
    for bad in ([link('D1', 'h1', 'oldCup')], [link('D1', 'hX', 'second')], [link('D1', 'h1', 'missing')],
                [link('D1', 'h1', 'second'), link('D1', 'h1', 'second')], [link('D1', 'h1', 'second', target='2627:BBB:x:y')]):
        try:
            resolve('AAA', audits, bad)
        except ValueError:
            pass
        else:
            raise AssertionError('bad link accepted: %r' % bad)
    print('PASS evidence_links: exact dossier/section, edition guard, ordered assessments with history, no spill')


if __name__ == '__main__':
    selftest()
