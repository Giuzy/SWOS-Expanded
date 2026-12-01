#!/usr/bin/env python3
"""Single data inserter menu (AVVIA_INSERIMENTO_COMPETIZIONI.bat).

Domains, separately or together:  C = competitions, R = rosters, S = EA stats.
Modes:  1 = insert everything verified (V + dependencies), 2 = select by
country / confederation / international competition, 3 = verify only
(report of gaps, nothing written).

Competitions use two routes of the SAME compiler architecture:
  * league divisions: the reviewed league publisher (definition_publish.py,
    unchanged behaviour) through definition_preview.run_target;
  * every other competition class (national cups, super cups, continental and
    intercontinental club cups, national-team competitions, playoffs): CE
    definitions compiled from standard packets (compile_ce.py), checked against
    the CE capability contract and the REAL CE gate before writing.
Rosters and stats: packets prepared from the research output (rosters.py,
stats.py); EA stats are NEVER applied to SWOS skills (conversion suspended).

No web access, no CAR or save written; data files written atomically with
backups (rollback) and only in modes 1/2.
"""
import argparse
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT / 'tools/competition_research'))

import ce_contract  # noqa: E402
import compile_ce  # noqa: E402
import gate  # noqa: E402
import packets  # noqa: E402
import review  # noqa: E402

PACKETS = ROOT / 'docs/competition_research/packets'


def prompt(msg):
    print(msg, flush=True)
    return input().strip()


def choose_domains(text):
    t = text.upper().replace(' ', '').replace(',', '')
    if t in ('', 'TUTTO', 'ALL'):
        return ('C', 'R', 'S')
    if not t or any(c not in 'CRS' for c in t):
        raise ValueError('Domini: C, R, S o combinazioni (es. CR)')
    return tuple(dict.fromkeys(t))


def selection(mode):
    """Returns a predicate on (world, country, confederation, competition key)."""
    if mode in ('1', '3'):
        return lambda **k: True, 'tutto'
    kind = prompt('Selezione: 1 - paese (codice FIFA)  2 - confederazione  3 - competizione internazionale (chiave o nome)')
    if kind == '1':
        c = prompt('Codice paese (es. ITA):').upper()
        return (lambda **k: k.get('country') == c), 'paese ' + c
    if kind == '2':
        c = prompt('Confederazione (' + ', '.join(packets.CONFEDERATIONS) + '):').upper()
        if c not in packets.CONFEDERATIONS:
            raise ValueError('Confederazione non valida')
        return (lambda **k: k.get('confederation') == c), 'confederazione ' + c
    if kind == '3':
        q = prompt('Chiave o parte del nome:').upper()
        return (lambda **k: q in (k.get('key') or '').upper() or q in (k.get('name') or '').upper()), 'competizione ' + q
    raise ValueError('Scelta non valida')


# ------------------------------------------------------------- competitions
def ce_packets(match):
    ok, bad = packets.load_dir(PACKETS) if PACKETS.is_dir() else ([], [])
    # whole catalogue: every non-league matrix row is a packet too (states only
    # unless the row carries a reviewed ceDefinitionCompilerInput); an explicit
    # packet file with the same key takes precedence
    import matrix_packets
    have = {p['identity']['key'] for _, p in ok}
    for mp in matrix_packets.all_packets():
        if mp['identity']['key'] not in have:
            for f in mp['fields'].values():
                f.pop('matrixState', None)
            ok.append((matrix_packets.MATRIX, mp))
    chosen = []
    for path, p in ok:
        if p['domain'] != 'competition' or p['identity']['category'] == 'LEAGUE_DIVISION':
            continue
        ident = p['identity']
        name = ((p['fields'].get('identity') or {}).get('value') or {}).get('name') or p.get('_name')
        if match(world=p['world'], country=ident.get('country'), confederation=ident['confederation'],
                 key=ident['key'], name=name):
            chosen.append((path, p))
    return chosen, bad


def run_competitions(mode, match, apply, approved_partial, years, out):
    contract = ce_contract.build()
    ce_contract.write(contract)
    chosen, bad = ce_packets(match)
    for path, err in bad:
        out.append('PACCHETTO NON VALIDO %s: %s' % (path.relative_to(ROOT), err))
    results = [compile_ce.compile_packet(p, contract, approved_partial) for _, p in chosen]
    names = {p['identity']['key']: (((p['fields'].get('identity') or {}).get('value') or {}).get('name') or p.get('_name') or '')
             for _, p in chosen}
    doc = json.loads(compile_ce.CE_FILE.read_text(encoding='utf-8'))
    new_doc, actions = compile_ce.merge_into(doc, results)
    changed = new_doc != doc
    semantic = any(a in ('ADDED', 'UPDATED') for a in actions.values())   # ADOPTED = same definition + packet_key only
    gate_rep = None
    raw_old = compile_ce.CE_FILE.read_bytes()
    by_id = {r['definition']['id']: (actions[r['key']], r['definition']) for r in results
             if r['status'] == 'READY' and actions.get(r['key']) in ('ADOPTED', 'UPDATED', 'ADDED')}
    patched = compile_ce.patch_text(raw_old, new_doc, by_id) if by_id else raw_old
    if apply and changed and not semantic:
        bak = compile_ce.publish(patched)
        out.append('ADOZIONE: %d definizioni ora sotto il compilatore (stesso contenuto, aggiunto packet_key; backup: %s)' %
                   (sum(a == 'ADOPTED' for a in actions.values()), bak.relative_to(ROOT) if bak else '-'))
        changed = False
    if apply and changed:
        out.append('Cancello CE reale (%d anni, dati temporanei)...' % years)
        gate_rep = gate.run({'competitions/ce_competitions.json': patched}, years=years)
    for r in results:
        line = '=== %s | %s | %s' % (r['key'], names.get(r['key'], ''), r['status'])
        if r.get('reason'):
            line += ' | ' + r['reason']
        if r['notConnected']:
            line += ' | NOT CONNECTED: ' + ', '.join(r['notConnected'][:8])
        if r.get('viewer'):
            line += ' | menu: ' + r['viewer']
        if r['key'] in actions:
            line += ' | ' + actions[r['key']]
        if gate_rep is not None and r['status'] == 'READY':
            line += ' | gate ' + gate.verdict(gate_rep, r['definition']['id'], years)
        out.append(line)
        out.append('    campi: ' + ', '.join('%s=%s' % kv for kv in r['fields'].items()))
    published = 0
    if apply and changed:
        changed_ids = {r['definition']['id'] for r in results if r['status'] == 'READY'
                       and actions.get(r['key']) in ('ADDED', 'UPDATED')}
        base = gate.baseline(years)
        failing = gate.regressions(base, gate_rep, changed_ids, years) if gate_rep and gate_rep.get('ok') and base.get('ok') else []
        if not gate_rep or not gate_rep.get('ok') or not base.get('ok') or failing:
            out.append('NON PUBBLICATO: il cancello CE non è superato (%s)' %
                       ((gate_rep or {}).get('error') or base.get('error') or
                        ', '.join('%s %s' % x for x in failing)))
        else:
            bak = compile_ce.publish(patched)
            published = sum(a in ('ADDED', 'UPDATED') for a in actions.values())
            out.append('PUBBLICATO ce_competitions.json (backup: %s)' % (bak.relative_to(ROOT) if bak else 'nessuna modifica'))
    # league divisions: the reviewed league route, same selection
    league = run_leagues(mode, match, apply, out)
    league += ' | ' + run_pools(match, apply, years, out)
    out.append('RESULT COMPETIZIONI | pacchetti CE=%d | ready=%d | bloccati=%d | not connected=%d | pubblicati=%d | %s'
               % (len(results), sum(r['status'] == 'READY' for r in results),
                  sum(r['status'] == 'BLOCKED' for r in results), sum(r['status'] == 'NOT_CONNECTED' for r in results),
                  published, league))


def run_leagues(mode, match, apply, out):
    try:
        import definition_preview as dp
        from definition_publish import publish
        from matrix_storage import raw, read_row
    except ImportError as e:
        out.append('Campionati: percorso non disponibile (%s)' % e)
        return 'campionati=NON DISPONIBILE'
    manifest = raw(dp.MATRIX)
    if mode == '1':
        targets = dp.verified_targets(manifest)
    else:
        targets = [t for c in dp.catalogue_countries(manifest) for t in dp.country_targets(c, manifest)]
    import matrix_packets
    non_league = {(mp['world'], str(mp['identity']['row'])) for mp in matrix_packets.all_packets()}
    targets = [t for t in targets if t.get('kind') == 'row' and (t.get('world'), str(t.get('row'))) not in non_league and
               match(world=t.get('world'), country=t.get('country'), confederation=None,
                     key=str(t.get('row')), name=t.get('label'))]
    results, packets_rows = [], []
    for t in targets:
        try:
            r = dp.run_target(t, manifest)
            if r['status'] == 'CALENDAR_PACKET_REVIEWED':
                packets_rows.append(read_row(dp.MATRIX, t['row']))
        except (ValueError, KeyError, TypeError, IndexError, OSError, AttributeError) as exc:
            r = {'target': t, 'status': 'BLOCKED', 'reason': str(exc), 'published': False}
        results.append(r)
    if packets_rows:
        compiled = {x['row']: x for x in publish(ROOT, packets_rows, apply=apply)}
        for r in results:
            if r['status'] == 'CALENDAR_PACKET_REVIEWED':
                c = compiled[r['target']['row']]
                r.update(status=c['status'], published=c['published'], compilerResult=c)
    routes = dp.static_routes(ROOT)
    for r in results:
        if r['status'] not in ('BLOCKED',) or mode != '1':
            out.append(dp.compact_report(r, routes))
    pub = sum(bool(x.get('published')) for x in results)
    return 'campionati selezionati=%d pubblicati=%d' % (len(results), pub)


def run_pools(match, apply, years, out):
    """Bottom-division TEST pools (user decision 01/12/2026), gated by the real CE."""
    import pools
    import publish_files
    lg, cal, bp, codes, rows = pools.load()
    new_cal, new_bp, rep = pools.plan(lg, cal, bp, codes, rows, ROOT / 'docs/competition_research')
    sel = [r for r in rep if match(world='2627', country=codes.get(
        next((l['comp']['team_number'] for l in lg['leagues'] if l['id'] == r[0].split(' ')[0]), None)),
        confederation=None, key=r[0], name=r[0])]
    for r in sel:
        if r[2] != 'NO DATA' or len(sel) <= 40:
            out.append('POOL %s R=%s %s %s' % r)
    planned = [r for r in sel if r[2] == 'PLANNED']
    nodata = sum(r[2] == 'NO DATA' for r in sel)
    if not (apply and planned):
        return 'pool: pianificabili=%d senza dati=%d' % (len(planned), nodata)
    if len(planned) != sum(r[2] == 'PLANNED' for r in rep):
        return 'pool: selezione parziale non pubblicata (il piano dei pool è globale: usare modo 1)'
    files = {'competitions/league_calendar.json': publish_files.encode(new_cal),
             'competitions/bottom_pools.json': publish_files.encode(new_bp)}
    rep_g = gate.run(files, years=years)
    base = gate.baseline(years)
    worse = gate.regressions(base, rep_g, set(), years) if rep_g.get('ok') and base.get('ok') else []
    if not rep_g.get('ok') or not base.get('ok') or worse:
        out.append('POOL NON PUBBLICATI: cancello CE (%s)' % (rep_g.get('error') or base.get('error') or
                                                             ', '.join('%s %s' % x for x in worse)))
        return 'pool: pubblicati=0 (cancello CE)'
    n = publish_files.publish({'data_json/worlds/2627/competitions/league_calendar.json': new_cal,
                               'data_json/worlds/2627/competitions/bottom_pools.json': new_bp})
    return 'pool: divisioni=%d file scritti=%d' % (len(planned), n)


# ------------------------------------------------------------- rosters / stats
def run_rosters(mode, match, apply, out):
    import rosters
    out.extend(rosters.report(match, apply))


def run_stats(mode, match, apply, out):
    import stats
    out.extend(stats.report(match))


def main():
    for stream in (sys.stdout, sys.stderr):   # Windows console / BAT log: never fail on a name
        try:
            stream.reconfigure(encoding='utf-8', errors='replace')
        except (AttributeError, ValueError):
            pass
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--menu', action='store_true')
    ap.add_argument('--review', action='store_true', help='Rivedi bozze: P -> V solo con conferma')
    ap.add_argument('--self-test', action='store_true')
    ap.add_argument('--years', type=int, default=5, help='CE gate horizon in seasons (default 5; about 40 s per 2 seasons)')
    ap.add_argument('--approve-partial', default='', help='comma separated P fields approved by the user')
    a = ap.parse_args()
    packets.selftest()
    compile_ce.selftest()
    gate.selftest()
    review.selftest()
    if a.self_test:
        print('PASS inserter self-test')
        return 0
    if a.review:
        return 0 if review.run(PACKETS) >= 0 else 1
    if prompt('0 - Inserimento dati   1 - Rivedi bozze (conferma P -> V)') == '1':
        review.run(PACKETS)
        return 0
    domains = choose_domains(prompt('Cosa inserire? C = competizioni, R = rose, S = statistiche EA (es. C, CR, CRS; invio = tutto)'))
    mode = prompt('1 - Inserisci tutto il verificato\n2 - Seleziona per paese / confederazione / competizione internazionale\n3 - Solo verifica e lacune (nessuna scrittura)\n0 - Esci')
    if mode == '0':
        return 0
    if mode not in ('1', '2', '3'):
        raise ValueError('Scelta non valida')
    match, label = selection(mode)
    apply = mode in ('1', '2')
    approved = tuple(x for x in a.approve_partial.split(',') if x)
    out = ['INSERIMENTO domini=%s modo=%s selezione=%s scrittura=%s' % (''.join(domains), mode, label, 'SI' if apply else 'NO')]
    if 'C' in domains:
        run_competitions(mode, match, apply, approved, max(1, min(a.years, 70)), out)
    if 'R' in domains:
        run_rosters(mode, match, apply, out)
    if 'S' in domains:
        run_stats(mode, match, apply, out)
    for line in out:
        print(line)
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (ValueError, KeyError, TypeError, OSError, EOFError) as exc:
        print('ERROR INSERIMENTO:', exc)
        raise SystemExit(2)
