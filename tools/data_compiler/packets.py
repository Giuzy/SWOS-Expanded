#!/usr/bin/env python3
"""Standard data packets shared by research, validation and publication.

One packet = one target (a competition edition family, a club, a player, a
player's stats) of ONE world and ONE season, with a verification state per
field. Research tools WRITE packets; the compiler only READS them (it never
searches the web). States are never promoted here: V, P, I, NA, ? are kept as
received.

  {
    "schema": "swos-packet-1",
    "domain": "competition" | "club" | "player" | "stats",
    "world": "2627" | "9697",
    "season": "2026-27",
    "identity": {...},                       # domain specific, see IDENTITY
    "fields": {"<name>": {"state": "V", "value": <any>, "sources": [{"url":..,"ref":..}]}},
    "provenance": {"producer": "...", "created": "YYYY-MM-DD"}
  }

A field is PUBLISHABLE only if its state is V, it has a value and at least
one source (or a documented reference), and every field it depends on is
publishable too (DEPENDS). P fields are never published without an explicit
user approval (approvedPartial list passed by the caller).
"""
import json
import re
from pathlib import Path

SCHEMA = 'swos-packet-1'
DOMAINS = ('competition', 'club', 'player', 'stats')
WORLDS = ('2627', '9697')
STATES = ('V', 'P', 'I', 'NA', '?')
IDENTITY = {
    # category: LEAGUE_DIVISION, NATIONAL_CUP, SUPER_CUP, CONTINENTAL_CLUB, INTERCONTINENTAL_CLUB,
    # NATIONAL_TEAM (finals, qualifiers, nations leagues), PLAYOFF
    'competition': ('key', 'category', 'confederation'),
    'club': ('key', 'country', 'name'),
    'player': ('key', 'name', 'birthDate', 'nationality'),
    'stats': ('playerKey', 'source', 'edition'),
}
FIELDS = {
    'competition': ('name', 'identity', 'participants', 'format', 'regulation', 'table', 'calendar',
                    'roundDates', 'competitionDays', 'movement', 'qualification', 'draw', 'july1',
                    'evolution', 'seasonChange', 'viewer'),
    'club': ('name', 'identity', 'league', 'stadium', 'kit', 'coach', 'tactics', 'roster'),
    'player': ('name', 'identity', 'club', 'position', 'shirt', 'birthDate', 'nationality', 'category'),
    'stats': ('attributes', 'overall', 'position', 'edition'),
}
# a field is usable only when these are usable too
DEPENDS = {
    'competition': {
        'participants': ('identity',),
        'format': ('identity', 'participants'),
        'table': ('format',),
        'regulation': ('format',),
        'calendar': ('format',),
        'roundDates': ('format',),
        'competitionDays': ('format', 'roundDates'),
        'movement': ('format', 'table'),
        'qualification': ('format',),
        'draw': ('format', 'participants'),
        'evolution': ('format',),
        'seasonChange': ('calendar',),
        'viewer': ('identity',),
    },
    'club': {'roster': ('identity',), 'league': ('identity',)},
    'player': {'club': ('identity',), 'position': ('identity',), 'shirt': ('club',)},
    'stats': {'attributes': ('edition',), 'overall': ('edition',), 'position': ('edition',)},
}
CATEGORIES = ('LEAGUE_DIVISION', 'NATIONAL_CUP', 'SUPER_CUP', 'CONTINENTAL_CLUB', 'INTERCONTINENTAL_CLUB',
              'NATIONAL_TEAM', 'PLAYOFF')
CONFEDERATIONS = ('UEFA', 'CONMEBOL', 'CONCACAF', 'CAF', 'AFC', 'OFC', 'FIFA', 'NATIONAL')


class PacketError(ValueError):
    pass


def need(ok, msg):
    if not ok:
        raise PacketError(msg)


def validate(p):
    """Structural validation. Returns the packet; raises PacketError."""
    need(isinstance(p, dict) and p.get('schema') == SCHEMA, 'schema must be ' + SCHEMA)
    d = p.get('domain')
    need(d in DOMAINS, 'unknown domain')
    need(p.get('world') in WORLDS, 'unknown world')
    need(isinstance(p.get('season'), str) and re.fullmatch(r'\d{4}(-\d{2})?', p['season']), 'season must be YYYY or YYYY-YY')
    ident = p.get('identity')
    need(isinstance(ident, dict), 'identity missing')
    for k in IDENTITY[d]:
        need(k in ident and ident[k] not in (None, ''), 'identity.' + k + ' missing')
    if d == 'competition':
        need(ident['category'] in CATEGORIES, 'unknown competition category')
        need(ident['confederation'] in CONFEDERATIONS, 'unknown confederation')
    fields = p.get('fields')
    need(isinstance(fields, dict), 'fields missing')
    for name, f in fields.items():
        need(name in FIELDS[d], 'unknown field ' + name)
        need(isinstance(f, dict) and f.get('state') in STATES, 'field ' + name + ': bad state')
        if f['state'] == 'V':
            need('value' in f, 'field ' + name + ': V without value')
            need(isinstance(f.get('sources'), list) and f['sources'], 'field ' + name + ': V without sources')
    need(isinstance(p.get('provenance'), dict) and p['provenance'].get('producer'), 'provenance.producer missing')
    return p


def field_status(p, approved_partial=()):
    """Per field: PUBLISHABLE / PARTIAL_NOT_APPROVED / NOT_APPLICABLE / NO DATA /
    BLOCKED_BY:<dep>. Never changes a state."""
    d, fields = p['domain'], p['fields']
    out = {}

    def usable(name, seen=()):
        f = fields.get(name)
        if not f:
            return False
        if f['state'] == 'V' or (f['state'] == 'P' and name in approved_partial):
            return all(usable(x, seen + (name,)) for x in DEPENDS.get(d, {}).get(name, ()) if x not in seen)
        return False
    for name in FIELDS[d]:
        f = fields.get(name)
        if not f:
            out[name] = 'NO DATA'
        elif f['state'] == 'NA':
            out[name] = 'NOT APPLICABLE'
        elif f['state'] == 'P' and name not in approved_partial:
            out[name] = 'PARTIAL_NOT_APPROVED'
        elif f['state'] in ('I', '?'):
            out[name] = 'NO DATA'
        else:
            bad = [x for x in DEPENDS.get(d, {}).get(name, ()) if not usable(x)]
            out[name] = 'PUBLISHABLE' if not bad else 'BLOCKED_BY:' + ','.join(bad)
    return out


def load_dir(root):
    """All packets under root (recursive), validated; errors are returned, not raised."""
    ok, bad = [], []
    for path in sorted(Path(root).rglob('*.json')):
        try:
            ok.append((path, validate(json.loads(path.read_text(encoding='utf-8')))))
        except (OSError, ValueError) as e:
            bad.append((path, str(e)))
    return ok, bad


def selftest():
    src = [{'url': 'https://example.org/reg', 'ref': 'art. 1'}]
    p = {'schema': SCHEMA, 'domain': 'competition', 'world': '2627', 'season': '2026-27',
         'identity': {'key': '2627:XXX:CUP', 'category': 'NATIONAL_CUP', 'confederation': 'NATIONAL'},
         'fields': {'identity': {'state': 'V', 'value': {}, 'sources': src},
                    'participants': {'state': 'V', 'value': [], 'sources': src},
                    'format': {'state': 'V', 'value': {}, 'sources': src},
                    'table': {'state': 'P', 'value': {}, 'sources': src},
                    'movement': {'state': 'V', 'value': {}, 'sources': src},
                    'july1': {'state': 'NA'}},
         'provenance': {'producer': 'selftest'}}
    validate(p)
    st = field_status(p)
    assert st['format'] == 'PUBLISHABLE' and st['table'] == 'PARTIAL_NOT_APPROVED'
    assert st['movement'] == 'BLOCKED_BY:table' and st['july1'] == 'NOT APPLICABLE' and st['calendar'] == 'NO DATA'
    assert field_status(p, approved_partial=('table',))['movement'] == 'PUBLISHABLE'
    for bad in ({**p, 'schema': 'x'}, {**p, 'world': '1999'},
                {**p, 'fields': {'format': {'state': 'V', 'value': {}}}},
                {**p, 'fields': {'bogus': {'state': 'V', 'value': 1, 'sources': src}}}):
        try:
            validate(bad)
        except PacketError:
            continue
        raise AssertionError('invalid packet accepted')
    print('PASS packets schema / states kept / dependencies / P not published without approval')


if __name__ == '__main__':
    selftest()
