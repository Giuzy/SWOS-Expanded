#!/usr/bin/env python3
"""Adoption of the hand-written CE definitions as packets (no behaviour change).

Each definition of ce_competitions.json without a packet_key is split into the
standard packet fields (identity, viewer, participants, format, regulation,
table, calendar, qualification, ...). The compiler, given that packet, must
reproduce EXACTLY the same definition (compared without the documentation
keys packet_key/source); only then the definition is marked with its
packet_key (ADOPTED) and from then on is owned by the compiler.

State of the adopted fields: 'P' with the packet-level `approvedPartial` list.
These definitions are already active in the game by owner approval (their own
`missing` / provenance notes are kept untouched in the definition); the
packet records that approval, it does not upgrade the research state to V.
"""
import json
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
import ce_contract  # noqa: E402
import compile_ce  # noqa: E402
import packets  # noqa: E402

OUT = ROOT / 'docs/competition_research/packets/2627/adopted'
GROUPS = {
    'identity': ('id', 'name', 'country', 'type'),
    'viewer': ('viewer_button', 'viewer_native_comp_id', 'viewer_region', 'viewer_region_slot'),
    'participants': ('first_edition', 'next_entrants', 'participants', 'last_year', 'start_year_offset', 'family',
                     'cycle_years', 'ct_gate', 'historical', 'note_successor', 'note_final_tournament'),
    'qualification': ('allocation', 'final_ranking', 'final_ranking_note', 'interim', 'placements_check'),
    'regulation': ('match', 'authentic_regulation', 'og_reference', 'player_discipline'),
    'table': ('table',),
    'calendar': ('expiry',),
    'evolution': ('missing', 'rules_source', 'source'),
}
PHASE_CAL = ('window', 'first_edition_days', 'first_edition_tie_days', 'first_edition_group_days',
             'first_edition_match_days', 'first_edition_draw', 'status_days', 'calendar')
CATEGORY = {0: 'LEAGUE_DIVISION', 1: 'NATIONAL_CUP', 2: 'NATIONAL_CUP'}


def category(d):
    n = d['name'].upper()
    if any(x in n for x in ('LIBERTADORES', 'CHAMPIONS', 'CONFERENCE')):
        return 'CONTINENTAL_CLUB'
    if any(x in n for x in ('NATIONS LEAGUE', 'EURO', 'WORLD CUP')):
        return 'NATIONAL_TEAM'
    if 'SUPERCOPPA' in n:
        return 'SUPER_CUP'
    return 'NATIONAL_CUP'


def confederation(d):
    n = d['name'].upper()
    if 'LIBERTADORES' in n:
        return 'CONMEBOL'
    for k in ('UEFA', 'FIFA'):
        if n.startswith(k) or k in n.split():
            return k
    if 'WORLD CUP' in n:
        return 'FIFA'
    return 'NATIONAL'


def split(defn):
    """Definition -> packet field values (lossless: every key is placed)."""
    placed, vals = set(), {}
    for f, keys in GROUPS.items():
        v = {k: defn[k] for k in keys if k in defn}
        if v:
            vals[f] = v
            placed.update(v)
    ph = defn.get('phases', [])
    cal, fmt = {}, []
    for i, p in enumerate(ph):
        c = {k: p[k] for k in PHASE_CAL if k in p}
        if c:
            cal[str(i)] = c
        fmt.append({k: v for k, v in p.items() if k not in PHASE_CAL})
    vals['format'] = {'phases': fmt}
    placed.add('phases')
    if cal:
        vals.setdefault('calendar', {})['phases'] = cal
    rest = {k: v for k, v in defn.items() if k not in placed}
    if rest:
        vals.setdefault('evolution', {}).update(rest)
    return vals


def packet_for(defn):
    vals = split(defn)
    src = [{'ref': 'ce_competitions.json hand-written definition id %d (active, owner-approved)' % defn['id']}]
    fields = {k: {'state': 'P', 'value': v, 'sources': src} for k, v in vals.items()}
    return {'schema': packets.SCHEMA, 'domain': 'competition', 'world': '2627', 'season': '2026-27',
            'identity': {'key': '2627:ADOPTED:%d' % defn['id'], 'category': category(defn),
                         'confederation': confederation(defn), 'country': str(defn.get('country'))},
            'fields': fields, 'approvedPartial': sorted(fields),
            'provenance': {'producer': 'tools/data_compiler/adopt.py',
                           'note': 'adoption of an active hand-written definition; states are P, approval = already active'}}


def strip(d):
    return {k: v for k, v in d.items() if k not in ('packet_key',)}


def run(write=False):
    """Returns [(id, name, ok, detail)]; writes the packets when write=True."""
    contract = ce_contract.build()
    doc = json.loads(compile_ce.CE_FILE.read_text(encoding='utf-8'))
    out = []
    for d in doc['competitions']:
        if d.get('packet_key'):
            continue
        p = packet_for(d)
        try:
            r = compile_ce.compile_packet(p, contract, tuple(p['approvedPartial']))
        except (ValueError, KeyError) as e:
            out.append((d['id'], d['name'], False, 'packet error: %s' % e))
            continue
        if r['status'] != 'READY':
            out.append((d['id'], d['name'], False, '%s %s %s' % (r['status'], r.get('reason', ''), r['notConnected'][:3])))
            continue
        got = strip(r['definition'])
        got.pop('packet_key', None)
        if got != strip(d):
            diff = sorted(set(got) ^ set(strip(d)) | {k for k in got if k in d and got[k] != d[k]})
            out.append((d['id'], d['name'], False, 'round trip differs in %s' % diff))
            continue
        if write:
            OUT.mkdir(parents=True, exist_ok=True)
            slug = re.sub(r'[^a-z0-9]+', '_', d['name'].lower()).strip('_')
            (OUT / ('%d_%s.json' % (d['id'], slug))).write_text(json.dumps(p, indent=1, ensure_ascii=False) + '\n', encoding='utf-8')
        out.append((d['id'], d['name'], True, 'round trip identical'))
    return out


def selftest():
    res = run(False)
    for r in res:
        print('ADOPT', 'OK  ' if r[2] else 'FAIL', r[0], r[1], '-', r[3])
    return res


if __name__ == '__main__':
    res = selftest()
    sys.exit(0 if all(r[2] for r in res) else 1)
