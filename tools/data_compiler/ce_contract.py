#!/usr/bin/env python3
"""CE capability contract, generated from the Competition Engine source.

The data compiler never guesses what the engine can read: this module scans
the C readers of the CE (sorgenti/src/expanded_ce_*.c and the league loader)
and records, per reader function, every JSON path it consumes, and which data
file feeds each reader. The contract is regenerated on every run, so a new CE
capability added by anyone (e.g. ChatGPT working on sporting rules) becomes
usable by the compiler automatically; a field the compiler wants to write but
no reader consumes is reported as NOT CONNECTED instead of being written.

Output: docs/competition_research/CE_CAPABILITIES.json (derived, regenerated).
Read-only on the engine; no game data is modified.
"""
import hashlib
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / 'sorgenti' / 'src'
OUT = ROOT / 'docs' / 'competition_research' / 'CE_CAPABILITIES.json'
SOURCES = ('expanded_ce_engine.c', 'expanded_ce_rules.c', 'expanded_ce_draw.c', 'expanded_ce_table.c',
           'expanded_ce_definitions.c', 'expanded_ce_admin.c', 'expanded_universal_json_leagues.c',
           'expanded_ce_discipline.c', 'expanded_ce_player_discipline.c', 'expanded_international_windows.c',
           'expanded_fifa_ranking.c', 'expanded_edition_archive.c')
PATH_RE = re.compile(r'"\$((?:\.[A-Za-z_][A-Za-z0-9_]*(?:\[\d+\])?)+)"')
FUNC_RE = re.compile(r'^(?:static\s+)?(?:inline\s+)?[A-Za-z_][A-Za-z0-9_ \*]*?\b([A-Za-z_][A-Za-z0-9_]*)\s*\(([^;{}]*)\)\s*\{', re.M)
# Which data file feeds which loader (from expanded_ce_definitions.c / json_leagues.c).
FEEDS = {
    'ce_competitions.json': ('ExpCe_LoadJsonDefinitions', 'parse_phase', 'parse_window', 'parse_calendar_rules',
                             'parse_gspec', 'parse_pdisc', 'parse_alloc', 'parse_ranked_playoff'),
    'league_calendar.json': ('ExpCe_LoadLeagueFinals', 'ExpCe_LoadParallelLevels', 'ExpCe_LoadLeaguePlayouts',
                             'ExpCe_LoadLeaguePools', 'ExpCe_LoadLeagueExchanges', 'ExpCe_LoadLeagueMatchOverrides',
                             'ExpCe_LoadLeagueTableOverrides', 'ExpCe_LoadLeagueSquadLimits', 'ExpCe_LoadRegionalExchanges',
                             'ExpCe_LoadLeaguePostseasons'),
}


def functions(text):
    """Yield (name, body) for every top-level C function (brace matched)."""
    for m in FUNC_RE.finditer(text):
        name = m.group(1)
        if name in ('if', 'for', 'while', 'switch', 'return', 'sizeof'):
            continue
        i, depth = m.end() - 1, 0
        for j in range(i, len(text)):
            c = text[j]
            if c == '{':
                depth += 1
            elif c == '}':
                depth -= 1
                if depth == 0:
                    yield name, text[i:j + 1]
                    break


def build():
    readers, bodies, digest = {}, {}, hashlib.sha256()
    for name in SOURCES:
        p = SRC / name
        if not p.is_file():
            continue
        text = p.read_text(encoding='utf-8', errors='replace')
        digest.update(name.encode() + b'\0' + text.encode('utf-8', 'replace'))
        for fn, body in functions(text):
            paths = sorted({'$' + x for x in PATH_RE.findall(body)})
            if fn=='ExpCe_LoadLeagueSquadLimits':
                # Its static optional-minima table is outside the function.
                minima=re.search(r's_squad_minima\[\d+\]\s*=\s*\{([^}]+)\}',text)
                if minima:paths=sorted(set(paths)|{'$'+x for x in PATH_RE.findall(minima[1])})
            bodies[fn] = body
            if paths:
                readers.setdefault(fn, {'file': name, 'paths': []})
                readers[fn]['paths'] = sorted(set(readers[fn]['paths']) | set(paths))
    # transitive: a feed function also consumes what the readers it calls consume
    calls = {fn: {g for g in readers if g != fn and re.search(r'\b' + re.escape(g) + r'\s*\(', body)}
             for fn, body in bodies.items()}
    def reach(fn, seen):
        for g in calls.get(fn, ()):
            if g not in seen:
                seen.add(g)
                reach(g, seen)
        return seen
    files = {}
    for data_file, fns in FEEDS.items():
        files[data_file] = {}
        for fn in fns:
            if fn not in readers and fn not in bodies:
                continue
            for g in sorted({fn} | reach(fn, set())):
                if g in readers:
                    files[data_file][g] = readers[g]['paths']
    all_paths = sorted({p for r in readers.values() for p in r['paths']})
    return {'schema': 'ce-capabilities-1',
            'generatedFrom': 'sorgenti/src (' + ', '.join(SOURCES) + ')',
            'sourceSha256': digest.hexdigest(),
            'note': 'Derived from the CE readers. A path not listed here is NOT CONNECTED: the compiler must not write it.',
            'dataFiles': files, 'readers': readers, 'allPaths': all_paths}


def known_leaves(contract, data_file):
    """Every last path segment a reader of data_file consumes (structure-agnostic check)."""
    leaves = set()
    for paths in contract['dataFiles'].get(data_file, {}).values():
        for p in paths:
            leaves.update(re.sub(r'\[[0-9]+\]', '', p).split('.')[1:])
    return leaves


def unconnected_keys(obj, leaves, prefix=''):
    """Keys of a candidate JSON object that no CE reader consumes (notes/sources excluded)."""
    out = []
    if isinstance(obj, dict):
        for k, v in obj.items():
            if k.startswith(('note', 'source', 'authentic_', 'og_reference', 'rules_source', 'placements_check',
                             'final_ranking_note', 'evidence', 'provenance_note', 'status')) or k.endswith('_status'):
                continue
            if k not in leaves:
                out.append(prefix + k)
            out += unconnected_keys(v, leaves, prefix + k + '.')
    elif isinstance(obj, list):
        for i, v in enumerate(obj):
            out += unconnected_keys(v, leaves, prefix + '[%d].' % i)
    return out


def write(contract):
    OUT.parent.mkdir(parents=True, exist_ok=True)
    data = json.dumps(contract, indent=1, ensure_ascii=False) + '\n'
    if OUT.is_file() and OUT.read_text(encoding='utf-8') == data:
        return False
    tmp = OUT.with_suffix('.tmp')
    tmp.write_text(data, encoding='utf-8')
    tmp.replace(OUT)
    return True


def selftest():
    c = build()
    assert c['readers'], 'no CE reader found'
    defs = c['dataFiles']['ce_competitions.json']
    assert 'ExpCe_LoadJsonDefinitions' in defs and 'parse_phase' in defs, 'definition readers missing'
    leaves = known_leaves(c, 'ce_competitions.json')
    for k in ('phases', 'legs', 'groups', 'pots', 'tiebreak', 'qualify'):
        assert k in leaves, 'expected CE field missing: ' + k
    # every key of the shipped definitions is either read by the CE or documentation
    shipped = json.loads((ROOT / 'data_json/worlds/2627/competitions/ce_competitions.json').read_text(encoding='utf-8'))
    bad = [(x.get('name'), k) for x in shipped['competitions'] for k in unconnected_keys(x, leaves)]
    return c, bad


if __name__ == '__main__':
    contract, unknown = selftest()
    changed = write(contract)
    print(f"CE_CONTRACT readers={len(contract['readers'])} paths={len(contract['allPaths'])} "
          f"sha={contract['sourceSha256'][:12]} written={'yes' if changed else 'unchanged'}")
    agg = sorted({(name, re.sub(r'[.]?[[][0-9]+[]]', '', key)) for name, key in unknown})
    for name, key in agg:
        print(f'SHIPPED_KEY_NOT_READ {name}: {key}')
    print(f'SHIPPED_DEFINITION_KEYS_NOT_READ unique={len(agg)} occurrences={len(unknown)}')
    sys.exit(0)
