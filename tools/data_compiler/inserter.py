#!/usr/bin/env python3
"""Single data inserter menu (AVVIA_IMPORTATORE.bat, choice 2).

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
import os
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT / 'SWOS_Roster_Research'))  # shared HTTP/research modules, same root as strict_online
sys.path.insert(0, str(ROOT / 'tools/competition_research'))

import ce_contract  # noqa: E402
import compile_ce  # noqa: E402
import gate  # noqa: E402
import ids  # noqa: E402
import packets  # noqa: E402
import review  # noqa: E402
import roster_dependencies
import rosters
from operator_ui import ui, heading, ask, choose_country, choose_fields, progress, result_line
import operator_session
import operator_blockers
import candidate_registration
import bindings
import evidence_ce
import evidence_ask
import evidence_publish
import country_operational
import verified_inputs
import evidence_links

PACKETS = ROOT / 'docs/competition_research/packets'


def prompt(msg):
    return ask(msg)


def choose_domains(text):
    t = text.upper().replace(' ', '').replace(',', '')
    if t in ('', 'TUTTO', 'ALL'):
        return ('C',)
    if not t or any(c not in 'CRSK' for c in t):
        raise ValueError('Domini: C, R, S, K o combinazioni (es. CK)')
    return tuple(dict.fromkeys(t))


def selection(mode):
    """Returns a predicate on (world, country, confederation, competition key)."""
    if mode == '1':
        return lambda **k: True, 'tutto'
    heading('SELEZIONE')
    kind = prompt('1 - PAESE\n2 - CONFEDERAZIONE\n3 - COMPETIZIONE INTERNAZIONALE\nT - TUTTO\n0 - INDIETRO').upper()
    if kind == '0':
        return None, ''
    if kind == 'T':
        return lambda **k: True, 'tutto'
    if kind == '1':
        c = choose_country(ROOT)
        if c is None:
            return None, ''
        return (lambda **k: (k.get('country') or 'GLOBAL_' + str(k.get('world'))) == c), 'paese ' + c
    if kind == '2':
        c = prompt('Confederazione (' + ', '.join(packets.CONFEDERATIONS) + '):').upper()
        if c not in packets.CONFEDERATIONS:
            raise ValueError('Confederazione non valida')
        return (lambda **k: k.get('confederation') == c), 'confederazione ' + c
    if kind == '3':
        # Generic international submenu: current catalogue rows, club and national.
        import matrix_packets
        packs = matrix_packets.all_packets({'GLOBAL_2627'})
        seen=set(); items=[]
        for p in packs:
            ident=p.get('identity') or {}
            cat=ident.get('category')
            if cat not in ('CONTINENTAL_CLUB','INTERCONTINENTAL_CLUB','NATIONAL_TEAM'):
                continue
            name=((p.get('fields') or {}).get('identity') or {}).get('value',{}).get('name') or p.get('_name') or ident.get('key')
            key=(p.get('world'),name)
            if key in seen: continue
            seen.add(key); items.append((name,ident.get('key') or ''))
        items.sort(key=lambda x:(str(x[0]).upper(),str(x[1])))
        if not items:
            ui('NESSUNA COMPETIZIONE INTERNAZIONALE IN CATALOGO.')
            return None, ''
        lines=['0 - INDIETRO','T - TUTTE LE INTERNAZIONALI']
        for i,(n,k) in enumerate(items,1):
            lines.append('%d - %s' % (i,n))
        choice=prompt('\n'.join(lines)).strip().upper()
        if choice in ('0',''):
            return None, ''
        if choice=='T':
            return (lambda **k: (k.get('country') or '').startswith('GLOBAL')), 'internazionali'
        if choice.isdigit() and 1<=int(choice)<=len(items):
            name=items[int(choice)-1][0]
            return (lambda **k: (k.get('name') or '').upper()==str(name).upper()), 'competizione ' + str(name)
        ui('SCELTA NON VALIDA.')
        return None, ''
    raise ValueError('Scelta non valida')


# ------------------------------------------------------------- competitions
def ce_packets(match, country_scope=None, row_overrides=None):
    ok, bad = packets.load_dir(PACKETS) if PACKETS.is_dir() else ([], [])
    # Reconcile exact keys with derived canonical matrix packets; an
    # incompatible legacy file must not silently override reviewed claims.
    import matrix_packets
    records=[(path,p) for path,p in ok if p['domain']=='competition']
    records.extend((matrix_packets.MATRIX,mp) for mp in matrix_packets.all_packets({country_scope} if country_scope else None, row_overrides))
    ok=matrix_packets.reconcile_packets(records)
    chosen = []
    for path, p in ok:
        if p['domain'] != 'competition' or p['identity']['category'] == 'LEAGUE_DIVISION':
            continue
        ident = p['identity']
        name = ((p['fields'].get('identity') or {}).get('value') or {}).get('name') or p.get('_name')
        if match(world=p['world'], country=ident.get('country'), confederation=ident['confederation'],
                 key=ident['key'], name=name):
            chosen.append((path, p))
    assign_ids(chosen)
    resolve_packet_refs(chosen)
    resolve_wildcards(chosen, ids.existing_definitions())
    return chosen, bad


NEW_IDS = {}   # key -> id assigned in this run (saved to the ledger only when published)


def assign_ids(chosen):
    """Deterministic CE ids for packets whose identity has name/country/type but no id."""
    led = ids.load_ledger()
    defs = ids.existing_definitions()
    before = dict(led.get('ids', {}))
    for _, p in chosen:
        if p.get('_dependencyErrors'):
            continue
        f = p['fields'].get('identity')
        v = (f or {}).get('value')
        if not isinstance(v, dict) or 'id' in v or not v.get('name') or v.get('country') is None:
            continue
        key = p['identity'].get('technicalKey') or p['identity']['key']
        try:
            v['id'], how = ids.assign(key, v['name'], p['identity']['confederation'], v['country'], led, defs)
        except ValueError as e:
            f['state'] = '?'
            f['idError'] = str(e)
            continue
        f['idBasis'] = how
        if led['ids'].get(key) != before.get(key):
            NEW_IDS[key] = v['id']


def resolve_wildcards(chosen, defs):
    """ranked_playoff.wildcard.competition given by NAME (the cup whose winner is the wildcard) -> its CE id,
    from the definitions of this run and the existing ones; unresolved = the field stays P with the reason."""
    by = {}
    for did, dcountry, dname in defs:
        by.setdefault((dcountry, ids.norm(dname)), set()).add(did)
    for _, p in chosen:
        v = (p['fields'].get('identity') or {}).get('value')
        if isinstance(v, dict) and 'id' in v:
            by.setdefault((v.get('country'), ids.norm(v.get('name'))), set()).add(v['id'])
    for _, p in chosen:
        wn = p.get('_wildcardName')
        rp = ((p['fields'].get('format') or {}).get('value') or {}).get('ranked_playoff')
        if not wn or not isinstance(rp, dict) or not isinstance(rp.get('wildcard'), dict):
            continue
        country = ((p['fields'].get('identity') or {}).get('value') or {}).get('country')
        matches = by.get((country, ids.norm(wn)), set())
        if len(matches) == 1:
            rp['wildcard']['competition'] = next(iter(matches))
        else:
            f = p['fields']['format']
            f['state'] = 'P' if f.get('state') == 'V' else f.get('state')
            f.setdefault('unmapped', []).append(
                'wildcard competition %r: %s' %
                (wn, 'ambiguous CE identity' if matches else 'no CE definition yet'))


def resolve_packet_refs(chosen, active=None):
    """Resolve the same exact successor references in every executable field.
    No name match or alternate simulator; identical claims stay identical.
    """
    if active is None:
        active = json.loads(compile_ce.CE_FILE.read_text(encoding='utf-8'))['competitions']
    keys = {}
    for d in active:
        if d.get('packet_key') and type(d.get('id')) is int:
            keys.setdefault(d['packet_key'], set()).add(d['id'])
    for _, p in chosen:
        v = (p['fields'].get('identity') or {}).get('value') or {}
        if type(v.get('id')) is int:
            keys.setdefault(p['identity']['key'], set()).add(v['id'])
    selected = {p['identity']['key'] for _, p in chosen}
    for _, p in chosen:
        ident = (p['fields'].get('identity') or {}).get('value') or {}
        def error(message):
            errors=p.setdefault('_dependencyErrors',[])
            if message not in errors:errors.append(message)
        for field in ('participants','qualification','movement'):
            f=p['fields'].get(field) or {}
            v=f.get('value')
            if not isinstance(v,dict) or 'next_entrants' not in v:
                continue
            routes=v['next_entrants']
            if not isinstance(routes,list) or any(not isinstance(s,dict) for s in routes):
                error('invalid successor routes in '+field)
                continue
            for src in routes:
                if src.get('competition') == 'SELF':
                    if 'competition_ref' in src or type(ident.get('id')) is not int:
                        error('invalid SELF successor reference')
                    else:
                        src['competition']=ident['id']
                if 'competition_ref' not in src:
                    continue
                ref = src['competition_ref']
                matches = keys.get(ref, set()) if isinstance(ref, str) else set()
                if (not isinstance(ref, str) or not ref.startswith(p['world'] + ':') or
                        ref == p['identity']['key'] or len(matches) != 1 or 'competition' in src):
                    error('unresolved exact packet reference %r' % ref)
                    continue
                src['competition'] = next(iter(matches))
                del src['competition_ref']
                if ref in selected:
                    deps=p.setdefault('_dependencyRefs',[])
                    if ref not in deps:deps.append(ref)


def block_unready_refs(chosen, results, actions=None, post_keys=()):
    """Propagate selected dependency failures before publication (including
    merge conflicts). Mutual references are permitted if both definitions are ready;
    the CE gate still checks actual sporting-year dependencies."""
    by = {r['key']: r for r in results}
    changed = False
    while True:
        step = False
        for (_, p), r in zip(chosen, results):
            if r['status'] != 'READY':
                continue
            for ref in p.get('_dependencyRefs', []):
                dep = by.get(ref)
                if (dep is None or dep['status'] != 'READY' or
                        (actions is not None and ref not in post_keys and
                         actions.get(ref) not in ('ADDED', 'UPDATED', 'ADOPTED', 'ALREADY_CURRENT'))):
                    r.update(status='BLOCKED', reason='packet dependency not ready: ' + ref)
                    step = changed = True
                    break
        if not step:
            return changed


def packet_ref_selftest():
    def pk(key, ident, refs=()):
        return {'world': '2627', 'identity': {'key': key}, 'fields': {
            'identity': {'value': {'id': ident}},
            'participants': {'value': {'next_entrants': [{'competition_ref': x} for x in refs]}}}}
    a, b = pk('2627:X:1', 1, ['2627:X:2']), pk('2627:X:2', 2)
    a['fields']['qualification']={'value':{'next_entrants':[{'competition_ref':'2627:X:2'}]}}
    a['fields']['movement']={'value':{'next_entrants':[{'competition_ref':'2627:X:2'}]}}
    chosen = [(None, a), (None, b)]
    resolve_packet_refs(chosen, [])
    assert a['fields']['qualification']['value']==a['fields']['participants']['value']==a['fields']['movement']['value']
    self_ref=pk('2627:X:5',5)
    self_ref['fields']['qualification']={'value':{'next_entrants':[{'competition':'SELF'}]}}
    resolve_packet_refs([(None,self_ref)],[])
    assert self_ref['fields']['qualification']['value']['next_entrants']==[{'competition':5}]
    assert a['fields']['participants']['value']['next_entrants'] == [{'competition': 2}]
    assert a['_dependencyRefs'] == ['2627:X:2']
    rs = [{'key': '2627:X:1', 'status': 'READY'}, {'key': '2627:X:2', 'status': 'BLOCKED'}]
    assert block_unready_refs(chosen, rs) and rs[0]['status'] == 'BLOCKED'
    c = pk('2627:X:3', 3, ['9697:X:2', '2627:X:4'])
    resolve_packet_refs([(None, c)], [])
    assert len(c['_dependencyErrors']) == 2
    w = {'fields': {'identity': {'value': {'country': 20}},
                    'format': {'state': 'V', 'value': {'ranked_playoff': {'wildcard': {}}}}},
         '_wildcardName': 'Same cup'}
    resolve_wildcards([(None, w)], [(1, 20, 'Same Cup'), (2, 20, 'SAME CUP')])
    assert w['fields']['format']['state'] == 'P'
    assert 'competition' not in w['fields']['format']['value']['ranked_playoff']['wildcard']
    print('PASS exact packet references / missing or cross-world refusal / dependency propagation')


def classify(p, r):
    """Why a competition is not published, in the user's six classes (first matching cause)."""
    if r['status'] == 'READY':
        return 'PRONTA'
    if r['status'] == 'NOT_CONNECTED' or (r.get('reason') or '').startswith('9697 CE definition file'):
        return 'CAPACITA CE MANCANTE'
    if (r.get('reason') or '').startswith('rose/club prima attivazione:'):
        return 'CLUB / ROSE MANCANTI'
    if p.get('_dependencyErrors') or (r.get('reason') or '').startswith('packet dependency'):
        return 'IDENTITA O DIPENDENZE IRRISOLTE'
    f = p['fields']
    st = r['fields']
    if any(v.get('idError') for v in f.values()):
        return 'IDENTITA O DIPENDENZE IRRISOLTE'
    # An unmapped research value alone is not evidence that the C engine
    # lacks a capability: it may be a missing native ID, source or adapter.
    if any(v.get('matrixState') == 'V' and (st.get(k) != 'PUBLISHABLE' or v.get('unmapped'))
           for k, v in f.items()):
        return 'DATI DA NORMALIZZARE'
    missing = [n for n in ('participants', 'format') if st.get(n) == 'NO DATA']
    if missing:
        evidence = p.get('researchEvidence', {})
        if all(evidence.get(n, {}).get('state') == 'V' and evidence[n].get('value') is not None
               for n in missing):
            return 'DATI DA NORMALIZZARE'
        return 'DATI MANCANTI'
    if st.get('identity') not in (None, 'PUBLISHABLE'):
        return 'IDENTITA O DIPENDENZE IRRISOLTE'
    if any(v.get('unmapped') for v in f.values()):
        return 'DATI DA NORMALIZZARE' if any(v.get('state') == 'V' and v.get('unmapped') for v in f.values()) else 'DATI MANCANTI'
    if r.get('regionNeeded'):
        return 'COLLEGAMENTO MENU MANCANTE'
    return 'DATI MANCANTI'


def classification_selftest():
    def check(field, state, expected, **extra):
        p = {'fields': {'identity': {'state':'V'}, field: state}}
        r = {'status':'BLOCKED','fields':{'identity':'PUBLISHABLE',field:'NO DATA'}, **extra}
        assert classify(p,r) == expected, (p,r,classify(p,r))
    check('qualification', {'state':'?', 'matrixState':'V'}, 'DATI DA NORMALIZZARE')
    check('format', {'state':'P','unmapped':['format research incomplete']}, 'DATI MANCANTI')
    check('qualification', {'state':'?', 'matrixState':'V'}, 'CAPACITA CE MANCANTE', status='NOT_CONNECTED')
    p = {'fields': {'participants': {'state':'I'}, 'format': {'state':'I'}},
         'researchEvidence': {'participants': {'state':'V', 'value':{'count':12}},
                              'format': {'state':'V', 'value':{'teams':12}}}}
    r = {'status':'BLOCKED','fields':{'participants':'NO DATA','format':'NO DATA'}}
    assert classify(p,r) == 'DATI DA NORMALIZZARE'
    p['researchEvidence']['format']['state'] = 'P'
    assert classify(p,r) == 'DATI MANCANTI'
    print('PASS CE classification distinguishes V normalization, missing evidence and verified contract failure')


def evidence_report(e):
    """One reviewed identity: state of every field, what is missing and where the evidence already is."""
    gaps = [(k, e['fields'].get(k, '?')) for k in candidate_registration.FIELDS if e['fields'].get(k, '?') not in ('V', 'NA')]
    lines = ['    %s | %s | %s | %s | EVIDENZA=%s | CE=NON REGISTRATA | campi chiusi %d/%d' % (
        e['country'], e['name'], e.get('season', '?'), e['status'], e.get('evidenceStatus', 'NON CLASSIFICATA'),
        len(candidate_registration.FIELDS) - len(gaps), len(candidate_registration.FIELDS))]
    for field, state in gaps:
        refs = e.get('evidence', {}).get(field, [])
        where = ('; '.join(refs[-2:]) + (' (+%d)' % (len(refs) - 2) if len(refs) > 2 else '')) if refs else (
            e.get('sourcePath', '?') + ' (solo scheda della competizione: nessun dossier collegato per questo campo)')
        lines.append('        MANCA %s [%s] -> prove: %s' % (field, state, where))
    for h in e.get('history', []):
        lines.append('        STATO AGGIORNATO %s: %s -> %s (valutazione successiva in %s)' % (h['field'], h['from'], h['to'], h['ref']))
    return lines


def conversion_report(e, approved=()):
    """Dry conversion of a reviewed league to a CE definition: ready, or exactly what is missing. Publishes nothing."""
    linked = e['linkedPayloads']
    comp = bindings.load(e['country'], root=ROOT)['competitions'].get(e['key']) or {}
    entrants = [c['stableClub'] for c in comp.get('clubs', [])] if comp.get('season') == e.get('season') else []
    if not entrants and not comp.get('clubs'):
        # No manual assignment is required for a complete, verified exact
        # dossier membership. Keep the existing manual route authoritative.
        import legacy_dossier
        audits=[a for a in e.get('auditPayloads',[]) if
                a.get('country')==e['country'] and a.get('world')=='2627' and
                a.get('season')==e.get('season') and
                legacy_dossier._refs(a,'participants') and
                isinstance(a.get('participants'),dict) and
                isinstance(a['participants'].get('names'),list)]
        if len(audits)==1:
            try:
                absent=[]
                _, members=legacy_dossier._members(ROOT,e['country'],audits[0]['participants'],coverage=absent)
                if absent:
                    return ['        CONVERSIONE CE, MANCA: club '+label for label in absent]
                entrants=[p['club'] for p,_ in members]
            except (ValueError,KeyError,TypeError,OSError) as exc:
                return ['        CONVERSIONE CE, MANCA: '+str(exc)]
    definition, missing = evidence_ce.convert(e, entrants, 0, linked, approved)
    if definition:
        return ['        CONVERSIONE CE: definizione costruibile (non pubblicata: manca la verifica nel motore)']
    return ['        CONVERSIONE CE, MANCA: ' + m for m in missing]


def write_international_gaps(comp_rows):
    """Write the gap TXT for international selections (no country scope).
    Same role as gap_exchange.gap_log for countries: lines for the user/researcher.
    Returns the relative paths written. Never writes data JSON."""
    LOG = ROOT / 'diagnostica/LOG/LACUNE'
    ANS = 'docs/competition_research/gap_answers/2627'
    groups = {}
    for p, r, action, post in comp_rows:
        if p.get('world') != '2627':
            continue
        if r['status'] == 'READY':
            continue
        conf = (p.get('identity') or {}).get('confederation') or 'INTERNAZIONALI'
        groups.setdefault(conf, []).append((p, r))
    written = []
    import matrix_packets
    ansmap = matrix_packets._international_answers()
    def gap_kind(u, st, has_value):
        tu = str(u).upper()
        if tu.startswith('MODULE_UNSUPPORTED') or 'module/approval needed' in tu or 'module needed' in tu or 'not expressible' in tu or 'cannot be expressed' in tu or 'ce mechanism' in tu or 'reallocate rule' in tu:
            return 'MODULE_UNSUPPORTED'
        if ('missing' in tu or 'no ce' in tu or 'no verified' in tu) and not tu.startswith('CONVERSION'):
            return 'DATA_MISSING_OR_UNKNOWN'
        return 'CONVERSION_OR_VALIDATION'
    for conf, items in sorted(groups.items()):
        path = LOG / conf / 'LACUNE_COMPETIZIONI.txt'
        path.parent.mkdir(parents=True, exist_ok=True)
        # Read updated answers from the existing LOG file (if JSON lines were
        # pasted there), keep them in the canonical answers file, then write
        # the new gaps back to the SAME LOG file (country loop convention).
        ans_lines = []
        if path.exists():
            try:
                for ln in path.read_text(encoding='utf-8-sig').splitlines():
                    t = ln.strip()
                    if t.startswith('{'):
                        try:
                            if isinstance(json.loads(t), dict):
                                ans_lines.append(t)
                        except ValueError:
                            pass
            except OSError:
                pass
        if ans_lines:
            apath = ROOT / ANS / (conf + '.txt')
            apath.parent.mkdir(parents=True, exist_ok=True)
            old_ans = apath.read_text(encoding='utf-8-sig') if apath.exists() else ''
            merged = {}
            order = []
            for x in old_ans.splitlines():
                xs = x.strip()
                if not xs.startswith('{'):
                    continue
                try: d = json.loads(xs)
                except ValueError: continue
                rn = d.get('row_number')
                if not isinstance(rn, int):
                    rid = str(d.get('row_id', '')).split(':')[-1]
                    rn = int(rid) if rid.isdigit() else None
                if isinstance(rn, int):
                    if rn not in merged: order.append(rn)
                    merged[rn] = xs
            for xs in ans_lines:
                try: d = json.loads(xs)
                except ValueError: continue
                rn = d.get('row_number')
                if not isinstance(rn, int):
                    rid = str(d.get('row_id', '')).split(':')[-1]
                    rn = int(rid) if rid.isdigit() else None
                if isinstance(rn, int):
                    if rn not in merged: order.append(rn)
                    merged[rn] = xs
            apath.write_text('\n'.join(merged[k] for k in order) + '\n', encoding='utf-8')
        target = path
        lines = [
            'SWOS EXPANDED - LACUNE COMPETIZIONI INTERNAZIONALI ' + conf,
            '# generato da tools/data_compiler/inserter.py (anteprima importatore); nessun file dati scritto',
            '# risposte JSON per riga nel file ' + ANS + '/' + conf + '.txt',
            '# DATA_MISSING_OR_UNKNOWN = dato da reperire; CONVERSION_OR_VALIDATION = dato presente da normalizzare o verificare; MODULE_UNSUPPORTED = modulo CE/importatore mancante',
        ]
        for p, r in items:
            ident = p.get('identity') or {}
            flds = p.get('fields') or {}
            rid = ident.get('row')
            ad = ansmap.get(rid) if isinstance(rid, int) else None
            lines.append('')
            lines.append('=== %s | %s | riga %s | %s: %s' % (
                ident.get('key'), p.get('_name') or '', rid, r['status'], r.get('reason') or ''))
            if isinstance(ad, dict):
                lines.append('# RISPOSTE LETTE: %s | status=%s' % (ad.get('_file'), ad.get('status')))
                if ad.get('status') == 'ALIAS_OF_321':
                    lines.append('# 2627:GLOBAL_2627:423 | ALIAS_OF_321 | non pubblicare duplicato; usare la riga canonica 321')
                    continue
            if r.get('notConnected'):
                lines.append('# MODULE_UNSUPPORTED | chiavi non lette dal CE: ' + ', '.join(r['notConnected'][:20]))
            summary = ', '.join('%s=%s' % (k, (r.get('fields') or {}).get(k, '?'))
                                for k in ('name', 'identity', 'participants', 'format', 'regulation',
                                          'table', 'calendar', 'roundDates', 'competitionDays',
                                          'movement', 'qualification', 'july1', 'evolution', 'seasonChange'))
            lines.append('# campi: ' + summary)
            for name, f in flds.items():
                if not isinstance(f, dict):
                    continue
                if name == 'evolution' and isinstance(ad, dict) and isinstance((ad.get('answers') or {}).get('evolution'), dict):
                    continue  # approved human summary, not a CE field
                st = f.get('state', '?')
                ms = f.get('matrixState')
                if f.get('unmapped'):
                    for u in f['unmapped']:
                        kind = gap_kind(u, st, 'value' in f)
                        lines.append('# %s | %s | %s%s | %s | %s' % (
                            ident.get('key'), name, st, (' (matrix ' + str(ms) + ')') if ms else '',
                            kind, u))
                elif st in ('V', 'P', 'I', '?') and name in packets.FIELDS['competition'] and st != 'V' and 'value' not in f:
                    lines.append('# %s | %s | %s | DATA_MISSING_OR_UNKNOWN | valore CE assente' % (
                        ident.get('key'), name, st))
                elif st in ('P', 'I', '?') and 'value' in f:
                    lines.append('# %s | %s | %s | CONVERSION_OR_VALIDATION | valore CE presente; stato non ancora pubblicabile' % (
                        ident.get('key'), name, st))
        target.write_text('\n'.join(lines) + '\n', encoding='utf-8')
        written.append(str(target.relative_to(ROOT)).replace('\\', '/'))
    return written


def run_competitions(mode, match, apply, approved_partial, years, out, league_audit=None, audit=None, country_scope=None, source_audit=None, row_overrides=None, frozen=None):
    import source_coverage
    source_lines, assessments = source_coverage.report(ROOT,match,'C',country_scope)
    out.extend(source_lines)
    if source_audit is not None:
        source_audit.extend(assessments)
    NEW_IDS.clear()  # a session can verify/apply different selections; never retain uncommitted IDs
    plan, registered = candidate_registration.register(ROOT, match, apply=apply, country=country_scope if country_scope and re.fullmatch('[A-Z]{3}',country_scope) else None, frozen=frozen if not apply else None, row_overrides=row_overrides)
    out.append('RESULT CATALOGO | identita revisionate=%d | registrate nella ricerca=%d | da registrare=%d | crosswalk da verificare=%d' %
               (len(plan), registered, sum(e['status']=='REGISTERABLE' for e in plan),
                sum(e['status'] in ('CANONICAL_LABEL_REVIEW','CANONICAL_CROSSWALK_REQUIRED') for e in plan)))
    clubs_index = bindings.team_index(root=ROOT)
    for e in plan:
        out.append('CATALOGO REGISTRO %s | %s | riga=%s' % (e['name'],e['status'],e.get('row')))
        out.extend(evidence_report(e))
        out.append('        ' + bindings.status(e, ROOT, clubs_index))
        if e['category'] == 'LEAGUE_DIVISION':
            out.extend(conversion_report(e, approved_partial))
    import promotion_modules
    out.extend(promotion_modules.report(ROOT, match))
    countries = {e['country'] for e in plan}
    for cc, name, cat, why in candidate_registration.unrecognized(ROOT, country=country_scope if country_scope and re.fullmatch('[A-Z]{3}',country_scope) else None, frozen=frozen if not apply else None):
        if match(world='2627', country=cc, confederation='NATIONAL',
                 key=candidate_registration.identity_key(cc, cat, name or '?'), name=name):
            out.append('    NON RICONOSCIUTA %s | %s | %s' % (cc, name, why))
            countries.add(cc)
    # countries the user approved (approvals/2627/<CC>.json): clubs, squads, participants and competitions from the
    # research, built in a copy, verified by the CE gate, then written; unchanged data = nothing happens
    # one country selected for insertion: whatever is missing is asked, one question at a time (evidence_ask)
    asked = set()
    if apply and mode == '2' and os.environ.get('SWOS_INSERT_UI') == '1':
        named = sorted(c for c in countries if c and len(c) == 3)
        if len(named) == 1:
            if evidence_ask.run(named[0], match):
                asked.add(named[0])
        elif named:
            ui('PER INSERIRE RISPONDENDO ALLE DOMANDE SCEGLI UN SOLO PAESE O UNA SOLA COMPETIZIONE.')
    blocked_countries = set()
    for country in country_operational.approved_countries(ROOT):
        if country in asked or match(world='2627', country=country, confederation='NATIONAL',
                                     key='2627:%s:APPROVED' % country, name=country):
            outcome = {}
            try:
                if not evidence_publish.load_approval(country, ROOT):
                    continue
                ui()
                ui('DATI APPROVATI %s: COSTRUZIONE E VERIFICA NEL MOTORE...' % country)
                lines = evidence_publish.run(country, apply=apply, years=max(2, years), outcome=outcome)
            except (ValueError, KeyError, TypeError, OSError) as exc:
                lines = ['ESITO %s: BLOCCATO (%s); controllare eventuale fase precedente nel log' % (country, exc)]
            if not outcome.get('ok'):
                blocked_countries.add(country)
            out.extend('    ' + l for l in lines)
            if country in asked:                      # the outcome, readable on screen
                ui()
                for line in lines:
                    if line.startswith(('COMPETIZIONE', 'BLOCCAT', 'BLOCKED', 'PROMOZIONE', 'ESITO', 'VERIFICA', 'NON GIOCATA', 'QUALIFICAZIONI')):
                        ui('  ' + line[:200])
                        ui()
    if blocked_countries:
        original_match = match
        match = lambda **kw: kw.get('country') not in blocked_countries and original_match(**kw)
        out.append('PAESI BLOCCATI DAL GATE: ' + ', '.join(sorted(blocked_countries)))
    if (country_scope and country_scope not in blocked_countries and re.fullmatch('[A-Z]{3}',country_scope)
            and any((entry.get('catalogueSlot') or {}).get('nativeFamily') for entry in plan)):
        from matrix_storage import read_country
        import country_data
        # Apply uses the committed registration; preview uses its exact overlay.
        family_rows={r['row']:r for r in read_country(ROOT/country_data.MATRIX,country_scope)}
        family_rows.update(row_overrides or {})
        try:
            family_success=[]
            lines=evidence_publish.run_compiled_family(country_scope,list(family_rows.values()),
                        apply=apply,years=max(2,years),root=ROOT,success=family_success)
            out.extend(lines)
            if lines and not family_success and audit is not None:
                audit.append('native family: CE gate not accepted')
        except (ValueError, KeyError, TypeError, OSError, AttributeError) as exc:
            out.append('FAMIGLIA NATIVA NON PUBBLICATA: '+str(exc))
            if audit is not None:
                audit.append('native family: '+str(exc))
    guard = None
    if apply:
        import publish_files
        # Country approval passes above may legitimately change game files.
        # Freeze the generic CE read set only after those passes.
        guard = publish_files.snapshot_guard(ROOT, publish_files.CE_READ_SET)
    contract = ce_contract.build()
    if apply:
        ce_contract.write(contract)
    ui('ANALISI PACCHETTI CE...')
    # Registered audited candidates carry exact source payloads in the existing plan.
    from matrix_storage import read_row
    import matrix_packets
    row_overrides=dict(row_overrides or {})
    for entry in plan:
        rid=entry.get('row')
        if rid is None or rid in row_overrides or not entry.get('auditPayloads'):
            continue
        candidate=read_row(matrix_packets.MATRIX,rid)
        if candidate.get('candidateRegistration',{}).get('key')==entry.get('key'):
            # The registered row already carries the canonicalized source payload.
            # Never replace its checked technical identity with the raw audit.
            if not candidate.get('pilotResearchAudits') and not candidate.get('pilotResearchAudit'):
                candidate['pilotResearchAudits']=entry['auditPayloads']
            row_overrides[rid]=candidate
    chosen, bad = ce_packets(match, country_scope=country_scope, row_overrides=row_overrides)
    for path, err in bad:
        out.append('PACCHETTO NON VALIDO %s: %s' % (path.relative_to(ROOT), err))
    results = []
    for n, (_, p) in enumerate(chosen, 1):
        results.append(compile_ce.compile_packet(p, contract, approved_partial))
        progress('PACCHETTI CE', n, len(chosen))
    # A new competition cannot publish a synthetic/absent first-edition club roster.
    # Existing native club attributes are preserved; verified EXTRA are staged with CE.
    active = json.loads(compile_ce.CE_FILE.read_text(encoding='utf-8'))['competitions']
    active_by_id = {d['id']: d for d in active}
    all_defs = dict(active_by_id)
    all_defs.update({r['definition']['id']: r['definition'] for r in results if r['status'] == 'READY'})
    roster_index = None
    for r in results:
        if r['status'] != 'READY':
            continue
        d = r['definition']
        old = active_by_id.get(d['id'])
        # Only a genuinely new definition (or a changed entrant set) needs the first activation check.
        if old is not None and old.get('first_edition') == d.get('first_edition') and old.get('next_entrants') == d.get('next_entrants'):
            continue
        try:
            if roster_index is None:
                roster_index = roster_dependencies.NativeRosters(compile_ce.CE_FILE.parent.parent)
            r['_rosterClubs'] = roster_index.first_rosters(d, all_defs)
        except (ValueError, KeyError, TypeError, OSError) as exc:
            r.update(status='BLOCKED', reason='rose/club prima attivazione: ' + str(exc))
    block_unready_refs(chosen, results)
    names = {p['identity']['key']: (((p['fields'].get('identity') or {}).get('value') or {}).get('name') or p.get('_name') or '')
             for _, p in chosen}
    # postseasons (id = league id + 1) are written to league_calendar.json TOGETHER with the promotion link of
    # the upper division, never to ce_competitions.json (the CE refuses either half alone)
    cal_path = compile_ce.CE_FILE.parent / 'league_calendar.json'
    cal_old = cal_bytes = cal_path.read_bytes()
    posts = []
    for (_, p), r in zip(chosen, results):
        if r['status'] == 'READY' and compile_ce.is_postseason(r['definition']):
            try:
                if p.get('_upperDivision') is None:
                    raise ValueError('the family does not name the upper (promoting) division')
                cal_bytes = compile_ce.postseason_calendar(cal_bytes, r['definition'], p['_upperDivision'])
                posts.append(r)
            except (ValueError, KeyError) as e:
                r.update(status='BLOCKED', reason='postseason route: %s' % e)
    post_keys = {r['key'] for r in posts}
    doc = json.loads(compile_ce.CE_FILE.read_text(encoding='utf-8'))
    new_doc, actions = compile_ce.merge_into(doc, [r for r in results if r['key'] not in post_keys])
    # A rejected source cannot be bypassed by publishing a dependent candidate.
    if block_unready_refs(chosen, results, actions, post_keys):
        cal_bytes = cal_old
        posts = []
        for (_, p), r in zip(chosen, results):
            if r['status'] == 'READY' and r['key'] in post_keys:
                cal_bytes = compile_ce.postseason_calendar(cal_bytes, r['definition'], p['_upperDivision'])
                posts.append(r)
        post_keys = {r['key'] for r in posts}
        new_doc, actions = compile_ce.merge_into(doc, [r for r in results if r['key'] not in post_keys])
    changed = new_doc != doc or cal_bytes != cal_old
    semantic = any(a in ('ADDED', 'UPDATED') for a in actions.values()) or bool(posts)   # ADOPTED = same definition + packet_key only
    gate_rep = None
    raw_old = compile_ce.CE_FILE.read_bytes()
    by_id = {r['definition']['id']: (actions[r['key']], r['definition']) for r in results
             if r['status'] == 'READY' and actions.get(r['key']) in ('ADOPTED', 'UPDATED', 'ADDED')}
    patched = compile_ce.patch_text(raw_old, new_doc, by_id) if by_id else raw_old
    ledger_docs = {}
    if apply and changed and NEW_IDS:
        accepted = {}
        for (_, p), r in zip(chosen, results):
            if r['status'] != 'READY' or (r['key'] not in post_keys and
                    actions.get(r['key']) not in ('ADDED', 'UPDATED', 'ADOPTED', 'ALREADY_CURRENT')):
                continue
            key = p['identity'].get('technicalKey') or p['identity']['key']
            value = r['definition']['id']
            if key in accepted and accepted[key] != value:
                raise ValueError('conflicting accepted CE ledger identity: ' + key)
            accepted[key] = value
        led = ids.load_ledger()
        new_led = ids.planned_updates(led, NEW_IDS, accepted)
        if new_led != led:
            ledger_docs[ids.LEDGER.relative_to(ROOT).as_posix()] = (
                json.dumps(new_led, ensure_ascii=False, indent=1, sort_keys=True) + '\n').encode('utf-8')
    if apply and changed and not semantic:
        if ledger_docs:
            import publish_files
            files = {'data_json/worlds/2627/competitions/ce_competitions.json': patched, **ledger_docs}
            publish_files.publish(files, guard=guard)
            bak = None
        else:
            bak = compile_ce.publish(patched, guard=guard)
        out.append('ADOZIONE: %d definizioni ora sotto il compilatore (stesso contenuto, aggiunto packet_key; backup: %s)' %
                   (sum(a == 'ADOPTED' for a in actions.values()), bak.relative_to(ROOT) if bak else '-'))
        snap_ok, snap_note = gate.write_definitions_snapshot(ROOT)
        out.append('SNAPSHOT DEFINIZIONI: ' + ('aggiornato - ' + snap_note if snap_ok else 'NON AGGIORNATO - ' + snap_note))
        changed = False
    roster_docs = {}
    if changed and semantic:
        club_keys = set()
        for r in results:
            if r['status'] == 'READY' and (actions.get(r['key']) in ('ADDED', 'UPDATED') or r['key'] in post_keys):
                club_keys.update(r.get('_rosterClubs', set()))
        roster_docs = rosters.prepare_for_clubs(club_keys, out)
    if apply and changed:
        ui('CANCELLO CE REALE: %d ANNI (DATI TEMPORANEI)...' % years)
        out.append('Cancello CE reale (%d anni, dati temporanei)...' % years)
        gate_files = {'competitions/ce_competitions.json': patched}
        if cal_bytes != cal_old:
            gate_files['competitions/league_calendar.json'] = cal_bytes
        world_prefix = 'data_json/worlds/2627/'
        for path, data in roster_docs.items():
            if not path.startswith((world_prefix + 'squad_extras/', world_prefix + 'teams/')):
                raise ValueError('invalid contextual roster path ' + path)
            gate_files[path[len(world_prefix):]] = data
        gate_rep = gate.run(gate_files, years=years)
    summary_at = len(out)   # the summary is placed BEFORE the per-competition detail
    for (_, p), r in zip(chosen, results):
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
        out.append(line + ' | classe: ' + classify(p, r))
        out.append('    campi: ' + ', '.join('%s=%s' % kv for kv in r['fields'].items()))
        for name, f in p['fields'].items():
            for reason in f.get('unmapped') or []:
                out.append('    lacuna %s: %s' % (name, reason))
    cls = {}
    for (_, p), r in zip(chosen, results):
        cls.setdefault(classify(p, r), []).append(r['key'])
    out.append('CLASSIFICAZIONE: ' + ' | '.join('%s=%d' % (k, len(v)) for k, v in sorted(cls.items())))
    for k, v in sorted(cls.items()):
        if k != 'PRONTA':
            out.append('    %s: %s' % (k, ', '.join(v[:12]) + (' ...' if len(v) > 12 else '')))
    # compact summary at the top of the competitions block: what is ready, what blocks, the most common reasons
    why = {}
    for (_, p), r in zip(chosen, results):
        if r['status'] != 'READY':
            key = (classify(p, r) + ': ' + (r.get('reason') or ', '.join(r['notConnected'][:2]) or '?'))[:110]
            why[key] = why.get(key, 0) + 1
    head = ['RIEPILOGO COMPETIZIONI: %d pacchetti | %s' % (len(results), ' | '.join('%s=%d' % (k, len(v)) for k, v in sorted(cls.items())))]
    modern = {}
    og = 0
    for (_, p), r in zip(chosen, results):
        if p['world'] == '2627':
            key = classify(p, r)
            modern[key] = modern.get(key, 0) + 1
        else:
            og += 1
    head += ['RIEPILOGO OPERATIVO 2627: %d pacchetti | %s' % (sum(modern.values()), ' | '.join('%s=%d' % kv for kv in sorted(modern.items()))),
             'OG 9697 (fuori priorita corrente): %d pacchetti; dati conservati' % og]
    head += ['    %3d  %s' % (n, k) for k, n in sorted(why.items(), key=lambda kv: -kv[1])[:8]]
    out[summary_at:summary_at] = head
    published = 0
    if apply and changed:
        changed_ids = {r['definition']['id'] for r in results if r['status'] == 'READY'
                       and (actions.get(r['key']) in ('ADDED', 'UPDATED') or r['key'] in post_keys)}
        base = gate.baseline(years)
        failing = gate.regressions(base, gate_rep, changed_ids, years) if gate_rep and gate_rep.get('ok') and base.get('ok') else []
        if not gate_rep or not gate_rep.get('ok') or not base.get('ok') or failing:
            out.append('NON PUBBLICATO: il cancello CE non è superato (%s)' %
                       ((gate_rep or {}).get('error') or base.get('error') or
                        ', '.join('%s %s' % x for x in failing)))
        else:
            if cal_bytes != cal_old or roster_docs or ledger_docs:   # CE + ledger/EXTRA/postseason in one rollback batch
                import publish_files
                files = dict(roster_docs)
                files.update(ledger_docs)
                files['data_json/worlds/2627/competitions/ce_competitions.json'] = patched
                if cal_bytes != cal_old:
                    files['data_json/worlds/2627/competitions/league_calendar.json'] = cal_bytes
                publish_files.publish(files, guard=guard)
                out.append('RESULT ROSE CONTESTUALI PUBBLICAZIONE | file EXTRA=%d' % len(roster_docs))
                bak = None
            else:
                bak = compile_ce.publish(patched, guard=guard)
            published = sum(a in ('ADDED', 'UPDATED') for a in actions.values()) + len(posts)
            out.append('PUBBLICATO ce_competitions.json (backup: %s)' % (bak.relative_to(ROOT) if bak else 'nessuna modifica'))
            snap_ok, snap_note = gate.write_definitions_snapshot(ROOT)
            out.append('SNAPSHOT DEFINIZIONI: ' + ('aggiornato - ' + snap_note if snap_ok else 'NON AGGIORNATO - ' + snap_note))
    # league divisions: the reviewed league route, same selection
    ui('VERIFICA CAMPIONATI E CLUB...')
    run_new_country_clubs(match, out)
    league_checks = league_audit if league_audit is not None else []
    league = run_leagues(mode, match, apply, out, years, audit=league_checks, country_scope=country_scope, row_overrides=row_overrides)
    league += ' | ' + run_pools(match, apply, years, out, audit=audit, country_scope=country_scope, row_overrides=row_overrides)
    if audit is not None:
        audit.extend('country gate: ' + cc for cc in sorted(blocked_countries))
        audit.extend('%s: %s' % (r['key'], r.get('reason') or actions.get(r['key']) or r['status'])
                     for r in results if r['status'] != 'READY' or (r['key'] not in post_keys and
                     actions.get(r['key']) not in ('ADDED', 'UPDATED', 'ADOPTED', 'ALREADY_CURRENT')))
        audit.extend('league: %s' % x.get('reason', x['status']) for x in league_checks
                     if x['status'] not in ('READY','ALREADY_CURRENT','PUBLISHED_FIELDS','PUBLISHED_CALENDAR_FIELDS'))
        audit.extend(l for l in out if l.startswith(('NON PUBBLICATO:', 'PACCHETTO NON VALIDO', 'Campionati: percorso non disponibile')))
    out.append('RESULT COMPETIZIONI | pacchetti CE=%d | ready=%d | bloccati=%d | not connected=%d | pubblicati=%d | %s'
               % (len(results), sum(r['status'] == 'READY' for r in results),
                  sum(r['status'] == 'BLOCKED' for r in results), sum(r['status'] == 'NOT_CONNECTED' for r in results),
                  published, league))
    return [(p, r, actions.get(r['key']), r['key'] in post_keys) for (_, p), r in zip(chosen, results)]


def native_club_names():
    """Normalized names of every club already in the native team files (never duplicated)."""
    names = {}
    for f in (ROOT / 'data_json/worlds/2627/teams').glob('*.json'):
        try:
            d = json.loads(f.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            continue
        for t in d.get('teams', []):
            n = (t.get('team') or {}).get('team_name')
            if n:
                names.setdefault(ids.norm(n), []).append(f.stem)
    return names


def run_new_country_clubs(match, out):
    """Clubs of the league candidates (countries not in the league files): which are already native,
    which would be new. Club records need kit colours, tactics and coach, which research does not
    verify: nothing is created here (no invented attributes)."""
    cand = ROOT / 'SWOS_Roster_Research/results_2627/competition_candidates'
    native = native_club_names()
    rows = []
    for f in sorted(cand.glob('*.json')):
        try:
            d = json.loads(f.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            continue
        if not match(world='2627', country=d.get('country'), confederation=None, key=d.get('country'), name=d.get('country')):
            continue
        for o in d.get('observations', []):
            if o.get('kind') != 'LEAGUE_DIVISION' or not o.get('participants'):
                continue
            have, similar, new = [], [], []
            for p in o['participants']:
                k = ids.norm(p['name'])
                if k in native:
                    have.append(p['name'])
                elif len(k) >= 6 and any(k in n or (len(n) >= 6 and n in k) for n in native):
                    similar.append(p['name'])     # e.g. sponsor prefix: reviewed by a person, never duplicated or merged here
                else:
                    new.append(p['name'])
            rows.append('%s %s: %d clubs | nativi %d (%s) | nome simile da verificare %d (%s) | nuovi %d' % (
                d['country'], o['name'], len(o['participants']), len(have), ', '.join(have[:3]),
                len(similar), ', '.join(similar[:3]), len(new)))
    out.append('NUOVI CLUB (osservazioni di fonte, non competizioni distinte): %d liste; creazione nativa NON eseguita: servono identita, divisa, allenatore e rosa verificati' % len(rows))
    out.extend('    ' + r for r in rows[:12])
    folder = PACKETS / '2627' / 'clubs'
    draft_packets, _ = packets.load_dir(folder) if folder.is_dir() else ([], [])
    drafts = [p for _,p in draft_packets if p['domain']=='club' and
              match(world=p['world'],country=p['identity'].get('country'),confederation=None,
                    key=p['identity']['key'],name=p['identity'].get('name'))]
    out.append('    bozze club nella selezione: %d; P resta non pubblicabile senza verifica documentata' % len(drafts))


def league_targets(targets, match):
    from matrix_packets import LEAGUE_ROUTE
    # Embedded cup/playoff packets may share a source row with a league.
    # Route the source row by its own technical category, never by row overlap.
    return [t for t in targets if t.get('kind') == 'row' and t.get('category') in LEAGUE_ROUTE and
            match(world=t.get('world'), country=t.get('country'), confederation=t.get('confederation'),
                  key=str(t.get('row')), name=t.get('label'))]


def league_target_selftest():
    rows = [dict(kind='row', row=188, world='2627', country='ITA', category='LEAGUE_DIVISION'),
            dict(kind='row', row=322, world='2627', country='ITA', category='CUP_NATIONAL'),
            dict(kind='candidate', row=188, world='2627', country='ITA', category='LEAGUE_DIVISION')]
    assert league_targets(rows, lambda **k: k['country']=='ITA') == rows[:1]
    assert not league_targets(rows, lambda **k: k['country']=='CAM')


def run_leagues(mode, match, apply, out, years=5, audit=None, country_scope=None, row_overrides=None):
    try:
        import definition_preview as dp
        from definition_publish import publish
        from matrix_storage import raw, read_row
    except ImportError as e:
        out.append('Campionati: percorso non disponibile (%s)' % e)
        return 'campionati=NON DISPONIBILE'
    import publish_files
    guard = publish_files.snapshot_guard(ROOT, publish_files.CE_READ_SET + ('docs/competition_research/**/*.json', 'sorgenti/src/expanded_ce_engine.c')) if apply else None
    manifest = raw(dp.MATRIX)
    if mode == '1' and not country_scope:
        targets = dp.verified_targets(manifest, country=country_scope)
    else:
        codes = [country_scope] if country_scope else dp.catalogue_countries(manifest)
        targets = [t for c in codes for t in dp.country_targets(c, manifest)]
    # Include newly projected calendar packets in mode 1 without mutating preview files.
    if row_overrides:
        seen={t.get('row') for t in targets if t.get('kind')=='row'}
        targets += [dp.row_target(r) for rid,r in row_overrides.items() if rid not in seen and
                    r['technicalIdentity'].get('category')=='LEAGUE_DIVISION']
    targets = league_targets(targets, match)
    results, packets_rows = [], []
    for n, t in enumerate(targets, 1):
        progress('CAMPIONATI ' + str(t.get('country') or ''), n, len(targets))
        try:
            if t['kind']=='row':
                import legacy_dossier
                source=(row_overrides or {}).get(t['row']) or read_row(dp.MATRIX,t['row'])
                projected=legacy_dossier.operational_row(ROOT,source)
                r=dp.run_target(t,manifest,projected_row=projected)
                for why in projected.get('legacySportBlockers',[]):
                    out.append('CAMPI SPORTIVI DIFFERITI %s: %s'%(t['row'],why))
                    if audit is not None:audit.append('league field %s: %s'%(t['row'],why))
                if r['status']=='CALENDAR_PACKET_REVIEWED':
                    packets_rows.append(projected)
            else:
                r=dp.run_target(t,manifest)
        except (ValueError, KeyError, TypeError, IndexError, OSError, AttributeError) as exc:
            r = {'target': t, 'status': 'BLOCKED', 'reason': str(exc), 'published': False}
        results.append(r)
    if packets_rows:
        def league_gate(files):
            rep = gate.run(files, years=years)
            base = gate.baseline(years)
            changed_ids = gate.league_changed_ids(ROOT, files)
            worse = gate.regressions(base, rep, changed_ids, years) if rep.get('ok') and base.get('ok') else []
            if not rep.get('ok') or not base.get('ok') or worse:
                return False, rep.get('error') or base.get('error') or ', '.join('%s %s' % x for x in worse)
            return True, 'ok'
        def contextual_rosters(rows):
            roster_index = roster_dependencies.NativeRosters(ROOT / 'data_json/worlds/2627')
            keys = set()
            for row in rows:
                keys.update(roster_index.exact_uuids(row['calendarCompilerInput']['participantUuids']))
            return rosters.prepare_for_clubs(keys, out)
        compiled = {x['row']: x for x in publish(ROOT, packets_rows, apply=apply,
                                                 gate_fn=league_gate if apply else None,
                                                 companion_fn=contextual_rosters, guard=guard)}
        for r in results:
            if r['status'] == 'CALENDAR_PACKET_REVIEWED':
                c = compiled[r['target']['row']]
                r.update(status=c['status'], published=c['published'], compilerResult=c)
    routes = dp.static_routes(ROOT)
    for r in results:
        if r['status'] not in ('BLOCKED',) or mode != '1':
            out.append(dp.compact_report(r, routes))
    if audit is not None:
        audit.extend(results)
    pub = sum(bool(x.get('published')) for x in results)
    return 'campionati selezionati=%d pubblicati=%d' % (len(results), pub)


def run_pools(match, apply, years, out, audit=None, country_scope=None, row_overrides=None):
    """Bottom-division TEST pools (user decision 01/12/2026), gated by the real CE."""
    import pools
    import publish_files
    guard = publish_files.snapshot_guard(ROOT, publish_files.CE_READ_SET + ('docs/competition_research/**/*.json',)) if apply else None
    lg, cal, bp, codes, rows = pools.load(countries={country_scope} if country_scope else None, row_overrides=row_overrides)
    native_index = roster_dependencies.NativeRosters(ROOT / 'data_json/worlds/2627')
    new_cal, new_bp, sel = pools.plan(lg, cal, bp, codes, rows, ROOT / 'docs/competition_research',
        select=lambda number, tag: match(world='2627', country=codes.get(number),
                                         confederation=None, key=tag, name=tag), native_index=native_index)
    if audit is not None:
        audit.extend('pool %s: %s' % (r[0], r[3]) for r in sel if r[2] not in ('PLANNED','ALREADY_CURRENT','NOT_APPLICABLE'))
    for r in sel:
        if r[2] != 'NO DATA' or len(sel) <= 40:
            out.append('POOL %s R=%s %s %s' % r)
    planned = [r for r in sel if r[2] == 'PLANNED']
    nodata = sum(r[2] == 'NO DATA' for r in sel)
    if not (apply and planned):
        return 'pool: pianificabili=%d senza dati=%d' % (len(planned), nodata)
    files = {'competitions/league_calendar.json': publish_files.encode(new_cal),
             'competitions/bottom_pools.json': publish_files.encode(new_bp)}
    rep_g = gate.run(files, years=years)
    base = gate.baseline(years)
    worse = gate.regressions(base, rep_g, set(), years) if rep_g.get('ok') and base.get('ok') else []
    if not rep_g.get('ok') or not base.get('ok') or worse:
        out.append('POOL NON PUBBLICATI: cancello CE (%s)' % (rep_g.get('error') or base.get('error') or
                                                             ', '.join('%s %s' % x for x in worse)))
        if audit is not None:
            audit.append('pool gate failed')
        return 'pool: pubblicati=0 (cancello CE)'
    n = publish_files.publish({'data_json/worlds/2627/competitions/league_calendar.json': new_cal,
                               'data_json/worlds/2627/competitions/bottom_pools.json': new_bp}, guard=guard)
    return 'pool: divisioni=%d file scritti=%d' % (len(planned), n)


# ------------------------------------------------------------- rosters / stats
def run_new_clubs(mode, match, apply, out, club_dir=None, coach_path=None, files=None, audit=None, country_scope=None, years=2):
    """Domain K: confirmed new clubs, migrations and explicitly bound native metadata.
    Existing native clubs are never duplicated; the staged path completes only verified fields."""
    import coaches
    import native_clubs
    guard = None
    if apply and files is None and coach_path is None and club_dir is None:
        import publish_files
        guard = publish_files.snapshot_guard(ROOT, publish_files.CE_READ_SET + (
            'sorgenti/include/game_types.h', 'sorgenti/include/swos_types.h', 'sorgenti/include/world.h'))
    cdir = Path(club_dir or PACKETS / '2627' / 'clubs')
    ok, bad = (packets.load_dir(cdir) if cdir.is_dir() else ([], [])) if club_dir else verified_inputs.load(ROOT, 'club', countries={country_scope} if country_scope else None)
    chosen = [(pth, p) for pth, p in ok if p['domain'] == 'club' and
              p['world'] == '2627' and p['season'] == '2026-27' and
              match(world=p['world'], country=p['identity'].get('country'), confederation=None,
                    key=p['identity']['key'], name=p['identity'].get('name'))]
    for pth, err in bad:
        out.append('PACCHETTO CLUB NON VALIDO %s: %s' % (pth, err))
        if audit is not None:
            audit.append('invalid club packet: %s: %s' % (pth, err))
    db = coaches.load('2627', coach_path)
    if files is not None or coach_path is not None:
        # Explicit test overrides retain the existing isolated path.
        lines, written = native_clubs.plan_and_apply('2627', chosen, db, apply and mode in ('1', '2'), files=files)
        if apply and written:
            coaches.validate(db, '2627')
            coaches.save(db, coach_path)
    else:
        import publish_files
        staged = {}
        approved_keys = set()
        new_only_keys = set()
        approval_notes = []
        source_catalogue_keys = set()
        if club_dir is None:
            derived, approval_notes, conflicts = evidence_publish.standalone_approved_clubs(ROOT, db, match, country_scope, chosen)
            chosen = [(path, p) for path, p in chosen
                      if (p['identity']['country'], native_clubs.file_stem(p['identity']['name'])) not in conflicts]
            chosen.extend(derived)
            new_only_keys = {p['identity']['key'] for _, p in derived}
            approved_keys = {p['identity']['key'] for _, p in derived
                             if str((p['fields'].get('coach', {}).get('value') or {}).get('name', '')).startswith('COACH TBD ')}
        if club_dir is None:
            import club_catalogue
            catalogue = club_catalogue.load(ROOT,match,chosen,country_scope)
            catalogue, projected = club_catalogue.recognize(catalogue, chosen)
            chosen.extend((Path(country_operational.path(ROOT,p['identity']['country'],'2627')),p) for p in projected)
            new_only_keys.update(p['identity']['key'] for p in projected)
            source_catalogue_keys.update(p['identity']['key'] for p in projected)
            out.append('K CLUB REALI DA REGISTRARE CON DATI PROVVISORI AUTORIZZATI: %d' % len(projected))
            catalogue_lines, catalogue_issues = club_catalogue.report(catalogue)
            out.extend(catalogue_lines)
            if audit is not None:
                audit.extend(catalogue_issues)
        lines, _ = native_clubs.plan_and_apply('2627', chosen, db, False, planned=staged,
                                              approved_placeholder_keys=approved_keys, new_only_keys=new_only_keys,
                                              source_catalogue_keys=source_catalogue_keys)
        lines = approval_notes + lines
        if club_dir is None and country_scope:
            lines.extend(evidence_publish.standalone_approved_locations(ROOT,country_scope,staged,chosen))
        written = 0
        if staged:
            coaches.validate(db, '2627')
            staged[coaches.path('2627')] = coaches.encode(db)
            docs = {path.relative_to(ROOT).as_posix(): data for path, data in staged.items()}
            if apply:
                loc = 'data_json/worlds/2627/competitions/club_locations.json'
                if loc in docs:
                    prefix = 'data_json/worlds/2627/'
                    candidate = {k[len(prefix):]:v for k,v in docs.items() if k.startswith(prefix)}
                    report, baseline = gate.run(candidate,years=years),gate.baseline(years)
                    worse = gate.regressions(baseline,report,set(),years) if report.get('ok') and baseline.get('ok') else []
                    if not report.get('ok') or not baseline.get('ok') or worse:
                        lines.append('BLOCKED K: geographic CE gate '+str(report.get('error') or baseline.get('error') or worse))
                        docs = {}
                if docs:
                    publish_files.publish(docs, guard=guard)
                    written = sum(k.startswith('data_json/worlds/2627/teams/') for k in docs)
            lines.append('PIANO K: %d file TEAM/EXTRA/manifest/coach/location/matrice; %s' % (len(docs), 'pubblicazione comune' if apply else 'sola lettura'))
    out.append('RESULT CLUB K | club pianificati=%d | file TEAM scritti=%d' %
               (sum(l.startswith(('WOULD ADD','ADD ')) for l in lines),written))
    out.append('CLUB NUOVI (dominio K): pacchetti=%d | scritti file=%d | %s' % (
        len(chosen), written, 'modo scrittura' if apply else 'sola verifica'))
    out.extend('    ' + l for l in lines)
    if audit is not None:
        audit.extend(l for l in lines if l.startswith('BLOCKED') or l.startswith('SKIP') and not l.endswith('already native'))
    miss = {}                                # what is MISSING, counted by reason (the lines above name each club / player)
    for l in lines:
        m = re.match(r'(BLOCKED|SKIP) [^:]*: (.*)', l)
        if m:
            why = re.sub(r'\d+', '#', m.group(2))[:60]
            if 'nationality' in why:
                why = 'nazionalita senza indice nativo'
            miss[(m.group(1), why)] = miss.get((m.group(1), why), 0) + 1
    if miss:
        out.append('    MANCANTI/ESCLUSI: ' + '; '.join('%s x%d: %s' % (k[0], v, k[1]) for k, v in sorted(miss.items(), key=lambda kv: -kv[1])))


def run_rosters(mode, match, apply, out, audit=None, country_scope=None, years=2):
    import source_coverage
    out.extend(source_coverage.report(ROOT,match,'R',country_scope)[0])
    import rosters
    out.extend(rosters.report(match, apply, audit=audit, country_scope=country_scope, years=years))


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
    ap.add_argument('--batch-countries', help='Acquire existing offline archives, then K/R/C preview for catalogued 2627 country codes; no native publication')
    ap.add_argument('--apply-verified', action='store_true', help='Explicitly authorized publication of verified batch data after preview; requires --batch-countries')
    ap.add_argument('--years', type=int, default=2, help='CE gate horizon in seasons (default 2)')
    ap.add_argument('--engine-check', nargs='?', const='HEAD', help='One engine run of the current data against a git ref (default HEAD); do it once, after all insertions')
    ap.add_argument('--check-each-step', action='store_true', help='Run the engine at every publication instead of once at the end')
    ap.add_argument('--approve-partial', default='', help='comma separated P fields approved by the user')
    ap.add_argument('--players', help='Real players from the favourite files into the TEST places of a country (preview; add --apply-verified)')
    ap.add_argument('--check-definitions', help='Fast check of the definition files, no engine (country codes or ALL)')
    ap.add_argument('--state-check', help='One engine run, result of every competition of a country in clear words (use --years 3 for pyramids)')
    ap.add_argument('--quick', action='store_true', help='Con --state-check: controllo rapido di 1 sola stagione (12 mesi) per lo sviluppo')
    ap.add_argument('--export-definitions', action='store_true', help='Write one definition file per country from the competitions now in the game')
    ap.add_argument('--verify-definitions', action='store_true', help='Rebuild every competition of the game from the definitions, on a copy, and compare')
    ap.add_argument('--build-definitions', help='Publish what the definition files have and the game lacks (country codes, comma separated; CE gate applies)')
    a = ap.parse_args()
    if a.engine_check:
        bad, error = gate.engine_check(a.engine_check, years=a.years)
        print('\n'.join('REGRESSIONE id %d: %s' % x for x in bad) or '')
        print('CONTROLLO MOTORE: %s' % (error or ('%d regressioni' % len(bad) if bad else 'superato')))
        return 2 if error or bad else 0
    if a.state_check:
        if a.quick:
            os.environ['SWOS_CE_RESTORE_EVERY'] = '99'   # sviluppo: nessun SAVE/CONTINUE nel giro rapido
            os.environ['SWOS_CE_QUICK'] = '1'            # desarrollo: salta la costruzione viewer (controllo completo resta default)
            os.environ.setdefault('SWOS_CE_QUICK_MONTHS', '3')  # 3 mesi: agosto-ottobre, ~20 s; il controllo completo resta default
        return state_check(a.state_check.upper(), 1 if a.quick else a.years)
    if a.check_definitions:
        import adopt
        import recipes
        codes = a.check_definitions.upper().split(',')
        if codes == ['ALL']:
            codes = sorted(p.stem for p in adopt.structure_path('X', ROOT).parent.glob('*.json'))
        found = 0
        for code in codes:
            s = adopt._load(adopt.structure_path(code, ROOT))
            number = s.get('number')
            try:
                own = adopt.competitions_dir(ROOT) / 'leagues.json'
                rows = adopt._load(own).get('leagues', []) if own.is_file() else []
                s = recipes.expand(s, existing=next((r for r in rows if r['comp']['team_number'] == number), None),
                                   dossier=adopt.country_dossier(ROOT, code))
                clubs = adopt.country_clubs(ROOT, number)
                # clubs confirmed by the user and built by the insertion that follows are known already
                sys.path.insert(0, str(ROOT / 'tools/competition_research'))
                import country_operational as decisions_file
                pending = []
                if len(code) == 3 and code.isalpha():          # continental numbers have no decisions file
                    pending = (decisions_file.approval(ROOT, code, '2627') or {}).get('testClubs') or []
                for i, name in enumerate(n for n in pending if n not in clubs):
                    clubs[name] = 'new:%d' % i
                unknown = set()
                adopt.resolve_club_names(s['parts'], clubs, s.get('clubAliases') or {}, unknown)
                problems = ['nomi di club sconosciuti: ' + ', '.join(sorted(unknown))] if unknown else []
                problems += [] if pending else recipes.check(s['parts'].get('ce_competitions.json') or [],
                                                             set(clubs.values()), number)
            except (ValueError, KeyError) as exc:
                problems = ['ricetta: %s' % exc]
            found += len(problems)
            for line in problems:
                print('%s: %s' % (code, line))
        print('CONTROLLO DEFINIZIONI: %d Stati, %d problemi' % (len(codes), found))
        return 2 if found else 0
    if a.players:
        import adopt
        import bookmark_players
        for code in a.players.upper().split(','):
            print('\n'.join(bookmark_players.publish(ROOT, code, adopt.definition_number(code, ROOT), apply=a.apply_verified)))
        return 0
    if (a.batch_countries or a.build_definitions) and not a.check_each_step:
        os.environ['SWOS_GATE_DEFER'] = '1'
    if a.export_definitions or a.verify_definitions or a.build_definitions:
        import adopt
        if a.export_definitions:
            print('DEFINIZIONI SCRITTE:', ', '.join(adopt.export_definitions()) or 'nessuna modifica')
        if a.build_definitions:
            import evidence_publish as publisher
            done = True
            for code in a.build_definitions.upper().split(','):
                ok = []
                print('\n'.join(publisher.structure_run(code, apply=True, years=a.years, success=ok)
                                or ['ESITO %s: nessuna definizione' % code]))
                done = done and bool(ok)
            return 0 if done else 2
        if a.verify_definitions:
            problems = adopt.verify_definitions()
            print('\n'.join(problems[:50]))
            print('DEFINIZIONI: %s' % ('riproducono il gioco' if not problems else '%d differenze' % len(problems)))
            return 2 if problems else 0
        return 0
    if a.apply_verified and not (a.batch_countries or a.players):
        ap.error('--apply-verified requires --batch-countries')
    if a.batch_countries is not None and (a.menu or a.review or a.self_test):
        ap.error('--batch-countries cannot be combined with menu/review/self-test')
    if a.self_test:
        packets.selftest()
        import normalize
        normalize.selftest()
        packet_ref_selftest()
        classification_selftest()
        compile_ce.selftest()
        gate.selftest()
        review.selftest()
        import operator_ui
        operator_ui.selftest()
        operator_session.selftest()
        operator_blockers.selftest()
        candidate_registration.selftest()
        evidence_links.selftest()
        evidence_ce.selftest()
        evidence_ask.selftest()
        evidence_publish.selftest()
        country_operational.selftest()
        import country_batch
        country_batch.selftest()
        import bookmark_players
        bookmark_players.selftest()
        import recipes
        recipes.selftest()
        verified_inputs.selftest()
        import club_catalogue
        club_catalogue.selftest()
        rosters.selftest()
        import bookmark_candidate_projection
        bookmark_candidate_projection.selftest()
        import source_coverage
        source_coverage.selftest()
        import gap_exchange
        gap_exchange.selftest()
        import stats
        stats.selftest()
        catalogue_selection_selftest()
        bindings.selftest()
        import promotion_modules
        promotion_modules.selftest()
        import pools
        pools.selftest()
        league_target_selftest()
        roster_dependencies.selftest()
        sys.path.insert(0, str(ROOT / 'SWOS_Roster_Research'))
        import verified_extra_batch
        verified_extra_batch.selftest()
        import native_roster_scope
        native_roster_scope.selftest()
        import coach_research, club_drafts, coaches   # coaches database: structure, identity, the real files load and validate
        coaches.selftest()
        coach_research.selftest()
        club_drafts.selftest()
        import native_clubs
        native_clubs.selftest()
        import native_updates
        native_updates.selftest()
        bookmark_native_selftest()
        archive_batch_selftest()
        for w in coaches.WORLDS:
            if coaches.path(w).exists():
                coaches.load(w)
    if a.self_test:
        import publish_files, roster_storage, annual_delta, annual_native, efem_assets
        import country_data, country_gaps, asset_bindings, local_asset_pack
        asset_bindings.selftest()
        local_asset_pack.selftest()
        publish_files.selftest()
        roster_storage.selftest()
        annual_delta.selftest()
        annual_native.selftest()
        import test_annual_storage
        test_annual_storage.run()
        import adopt, definition_publish
        adopt.test_squad_limits_validation()
        adopt.odd_programme_selftest()
        definition_publish.selftest()
        efem_assets.selftest()
        country_data.selftest()
        country_gaps.selftest()
        print('PASS importer publication, annual isolation, matrix and crest integration')
        print('PASS inserter self-test')
        return 0
    if a.batch_countries is not None:
        return batch_workflow(a, raw=a.batch_countries)
    if a.review:
        return 0 if review.run(PACKETS) >= 0 else 1
    return operator_session.session(prompt, select_operation,
                                    lambda mode, choice: execute_operation(mode, choice, a),
                                    targeted_research,
                                    lambda choice=None: operator_blockers.show(
                                        ROOT, PACKETS, selection, choice, run_competitions, run_new_clubs),
                                    lambda: bookmark_workflow(a),
                                    lambda: batch_workflow(a))


def state_report(number, definitions, report):
    """-> (lines, problems) for the competitions of logical country `number`."""
    names = {d['id']: d for d in definitions}
    lines, problems = [], 0
    for c in report:
        own = names.get(c['id'])
        league = c['id'] >> 24 == number + 1
        if not league and (not own or own.get('country') != number):
            continue
        name = own['name'] if own else 'CAMPIONATO, divisione %d' % (((c['id'] >> 8) & 0xFF))
        if c.get('blocked'):
            problems += 1
            lines.append('NO  %s: bloccata - %s' % (name, c.get('why') or 'motivo non indicato'))
        elif not c.get('editions'):
            if own and (own.get('on_demand') or own.get('register_only')):
                lines.append('--  %s: si gioca solo quando serve' % name)
            else:
                problems += 1
                lines.append('NO  %s: nessuna edizione avviata' % name)
        else:
            lines.append('OK  %s: %d edizioni, %d finite' % (name, c['editions'], c['completed']))
    return lines, problems


def state_check(code, years):
    import adopt
    import gate
    number = adopt.definition_number(code, ROOT)
    if number is None:
        print('STATO SCONOSCIUTO: ' + code)
        return 2
    snap_ok, snap_note = gate.write_definitions_snapshot(ROOT)
    if not snap_ok:
        print('ATTENZIONE snapshot definizioni: ' + snap_note[:400])
    report = gate.run({}, years=years)
    if not report.get('ok'):
        print('PROVA NON RIUSCITA: %s' % str(report.get('error'))[-1200:])
        return 2
    definitions = adopt._load(ROOT / 'data_json/worlds/2627/competitions/ce_competitions.json')['competitions']
    lines, problems = state_report(number, definitions, report['competitions'])
    import re as _re
    for w in report.get('waits') or []:        # a family whose rollover waits (no decider for a tie): a real stop in the game
        m = _re.search(r'def=(\d+)', w)
        if m and int(m.group(1)) >> 24 == number + 1:
            problems += 1
            lines.append('NO  rinnovo fermo: ' + w[:260])
    print('\n'.join(lines))
    print('SNAPSHOT definizioni: ' + snap_note[:200])
    print('PROVA %s su %d anni: %d competizioni, %d problemi' % (code, years, len(lines), problems))
    return 2 if problems else 0


def fetch_downloaded_exports(root, downloads=None):
    """Copy the new favourites' exports (SWOS_GIOCATORI_*, SWOS_CLUB_*) from the Downloads folder next to the other
    archives; a file already there with the same content is left alone, originals are never moved."""
    import shutil
    # the project's exchange folder first (a browser can be set to save there), then the browser's Downloads
    folders = [Path(downloads)] if downloads else [root / 'docs/swos rose/scambio', Path.home() / 'Downloads']
    target = root / 'docs/swos rose'
    copied = []
    found = []
    for downloads in folders:
        if downloads.is_dir():
            found += list(downloads.glob('SWOS_GIOCATORI_*.json*')) + list(downloads.glob('SWOS_CLUB_*.json*'))
            for src in downloads.glob('SWOS_DOMANDE_*_ALBO.txt'):       # honours roll from the dedicated favourite
                dst = root / 'docs/swos rose/scambio' / src.name
                if src.parent != dst.parent and not (dst.is_file() and dst.read_bytes() == src.read_bytes()):
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(src, dst)
                    copied.append(src.name)
    for src in sorted(found):
        if not src.is_file() or not src.name.lower().endswith(('.json', '.json.gz')):
            continue
        dst = target / src.name
        if dst.is_file() and dst.read_bytes() == src.read_bytes():
            continue
        n = 2
        while dst.exists():
            dst = target / ('%d_%s' % (n, src.name))
            n += 1
        target.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dst)
        copied.append(dst.name)
    return copied


def game_data_signature(root):
    return {str(p): p.stat().st_mtime_ns for p in (root / 'data_json/worlds/2627').rglob('*.json')}


def batch_workflow(a, raw=None):
    import country_batch
    from matrix_storage import read_matrix
    from operator_ui import group
    matrix = read_matrix(ROOT / 'docs/competition_research/closure/AUTOMATIC_INSERTION.json')
    valid = {group(r) for r in matrix['rows'] + matrix.get('ceOnlyEntries', []) if r['world'] == '2627'}
    valid = {c for c in valid if c and re.fullmatch(r'[A-Z]{3}',c)}
    heading('LOTTO PAESI 2627 - SOLO DATI GIA VERIFICATI')
    ui('SIGLE: '+', '.join(sorted(valid)))
    cli = raw is not None
    if not cli:
        raw = prompt('SIGLE SEPARATE DA VIRGOLA / T = TUTTI / 0 = INDIETRO')
    if raw.strip() == '0' and not cli:
        return 0
    try:
        codes = country_batch.countries(raw, valid)
    except ValueError as exc:
        ui(str(exc))
        return 2
    if not cli:                       # files saved by the favourites: no manual moving
        for name in fetch_downloaded_exports(ROOT):
            ui('FILE DEL PREFERITO COPIATO DA DOWNLOAD: ' + name)
    def execute(mode, choice):
        audit = []
        rc = execute_operation(mode, choice, a, audit=audit)
        return {'rc':rc,'issues':audit}
    # Acquire the same original archives as option 6 BEFORE freezing the
    # native preview inputs. This is offline research intake, never apply K/R/C.
    heading('ACQUISIZIONE ARCHIVI ESISTENTI - LOTTO')
    failures = acquire_batch_archives(codes, acquire_bookmark_country,
        lambda country: country_operational.refresh(ROOT, country), ui)
    if failures:
        ui('ACQUISIZIONE INCOMPLETA PER: '+', '.join(failures)+'; gli altri paesi proseguono.')
    import publish_files
    guard = publish_files.snapshot_guard(ROOT, publish_files.BATCH_READ_SET)
    preview = country_batch.run([cc for cc in codes if cc not in failures], execute, notify=ui)
    for cc in failures:
        preview[cc] = 'ERRORE_ACQUISIZIONE_ARCHIVI'
    applicable = country_batch.applicable_countries(preview)
    try:
        guard()
    except OSError as exc:
        ui('ANTEPRIMA LOTTO NON PIU VALIDA: '+str(exc))
        return 2
    ui('Anteprima: nessuna certificazione di pubblicazione; controllare blocchi nel log.')
    if cli:
        if not a.apply_verified:
            return 0 if country_batch.preview_ok(preview) else 2
        ui('PUBBLICAZIONE ESPLICITAMENTE AUTORIZZATA DA --apply-verified.')
    elif applicable and prompt('APPLICARE I DATI UTILIZZABILI? (S/N)').strip().upper() != 'S':
        return 0
    if not applicable:
        ui('NESSUN PAESE CON ANTEPRIMA ESEGUITA CORRETTAMENTE; nessuna pubblicazione.')
        return 2
    # Residual gaps/conflicts are handled at the existing field/packet/family
    # writers. Only a hard acquisition or preview error excludes its country.
    if raw is None:                 # from the menu: confirm which competitions each country must end up with
        import state_insert
        for cc in applicable:
            state_insert.ask_scope(ROOT, cc, read=prompt, write=ui)
    ui('APPLICA VERIFICATO: '+', '.join(applicable))
    try:
        guard()
    except OSError as exc:
        ui('ANTEPRIMA LOTTO NON PIU VALIDA: nessuna pubblicazione. '+str(exc))
        return 2
    before = game_data_signature(ROOT)
    result = country_batch.run(applicable, execute, apply=True, notify=ui)
    import adopt
    adopt.refresh_offer_levels(ROOT)          # new leagues-less countries can offer jobs too
    import bookmark_players
    for cc in applicable:          # the state being implemented also gets its collected players
        number = adopt.definition_number(cc, ROOT)
        if number is not None:
            for line in bookmark_players.publish(ROOT, cc, number, apply=True):
                ui(line)
    for cc in codes:
        if cc not in result:
            result[cc] = preview[cc]
    tried = True
    if game_data_signature(ROOT) != before and not os.environ.get('SWOS_SKIP_GAME_CHECK'):
        import game_check                # only now, with the data written: career, match, menus, save
        for cc in applicable:
            ui('PROVA NEL GIOCO %s (alcuni minuti)...' % cc)
            try:
                tried = game_check.check(cc) == 0 and tried
            except (OSError, SystemExit, ValueError) as exc:
                tried = False
                ui('PROVA NEL GIOCO %s NON ESEGUITA: %s' % (cc, exc))
    ui('QA COMPLETA NON ESEGUITA: avviare diagnostica/TEST_OG_WORLD.bat solo al termine.')
    ui('LOTTO: '+str(result))
    return 0 if tried and all(v=='ELABORATO_CONTROLLARE_LOG' for v in result.values()) and result else 2


def bookmark_native_step(country, a, execute, confirm, refresh, notify, guard=None):
    """Use the official K/R writers; report residual blockers, not false PASS.

    Preview and apply are independent plans. A failure during apply can leave
    an already committed K operation; do not imply a cross-domain rollback.
    """
    def match(**k):
        return k.get('world') == '2627' and k.get('country') == country
    choice = (('K','R'), match, 'paese '+country)
    preview = []
    try:
        rc = execute('3', choice, a, audit=preview)
        if guard is not None:
            guard()
    except (ValueError, KeyError, TypeError, OSError) as exc:
        notify('ANTEPRIMA K/R NON RIUSCITA: '+str(exc))
        return 2
    if rc not in (0, None):
        notify('ANTEPRIMA K/R NON RIUSCITA: esito '+str(rc))
        return 2
    notify('ANTEPRIMA K/R: blocchi segnalati=%d' % len(preview))
    for issue in preview:
        notify(str(issue))
    if not confirm():
        notify('NESSUNA PUBBLICAZIONE NATIVA.')
        return 0
    applied = []
    try:
        if guard is not None:
            guard()
    except (ValueError, KeyError, TypeError, OSError) as exc:
        notify('ANTEPRIMA NON PIU VALIDA: nessuna pubblicazione. '+str(exc))
        return 2
    try:
        rc = execute('2', choice, a, audit=applied)
    except (ValueError, KeyError, TypeError, OSError) as exc:
        notify('ERRORE K/R: possibili operazioni gia pubblicate; controllare log. '+str(exc))
        return 2
    for issue in applied:
        notify(str(issue))
    try:
        refresh()
    except (ValueError, KeyError, TypeError, OSError) as exc:
        notify('REFRESH MATRICE NON RIUSCITO DOPO K/R: pubblicazione non annullata. '+str(exc))
        return 2
    if rc not in (0, None) or applied:
        notify('K/R NON COMPLETO: esito=%s; blocchi=%d. Controllare log.' % (rc, len(applied)))
        return 2
    notify('K/R ELABORATO: nessun blocco segnalato dal piano; non e un collaudo CE.')
    return 0


def bookmark_native_selftest():
    seen = []
    log = []
    def exercise(preview_rc=0, apply_rc=0, preview_issues=(), apply_issues=(), accept=True,
                 fail_apply=False, fail_refresh=False, stale=False):
        seen.clear(); log.clear()
        def execute(mode, choice, a, audit):
            domains, match, label = choice
            assert domains == ('K','R') and label == 'paese ECU'
            assert match(world='2627',country='ECU') and not match(world='9697',country='ECU')
            assert not match(world='2627',country='ITA')
            seen.append(mode)
            if mode == '2' and fail_apply:
                raise ValueError('synthetic writer failure')
            audit.extend(preview_issues if mode == '3' else apply_issues)
            return preview_rc if mode == '3' else apply_rc
        def confirm():
            seen.append('confirm')
            return accept
        def refresh():
            seen.append('refresh')
            if fail_refresh:
                raise OSError('synthetic refresh failure')
        def guard():
            if stale and 'confirm' in seen:
                raise OSError('source changed after preview')
        return bookmark_native_step('ECU', None, execute, confirm, refresh, log.append, guard=guard)
    assert exercise(preview_rc=2)==2 and seen==['3']
    assert exercise(accept=False)==0 and seen==['3','confirm']
    assert exercise(preview_issues=['preview gap'])==0 and seen==['3','confirm','2','refresh']
    assert exercise(apply_issues=['residual gap'])==2 and 'residual gap' in log
    assert exercise(apply_rc=3)==2 and seen[-1]=='refresh'
    assert exercise(stale=True)==2 and seen==['3','confirm'] and any('NON PIU VALIDA' in l for l in log)
    assert exercise(fail_apply=True)==2 and seen==['3','confirm','2']
    assert exercise(fail_refresh=True)==2 and any('non annullata' in l for l in log)
    print('PASS bookmark K/R scope, confirmation, residual blockers and partial failure status')


def acquire_bookmark_country(country, call=None):
    """The existing offline collector, with exactly the option-6 arguments."""
    import subprocess
    if not re.fullmatch(r'[A-Z]{3}',country):
        raise ValueError('Invalid country archive scope')
    cmd=[sys.executable,'-u',str(ROOT/'SWOS_Roster_Research/collect_names.py'),
         '--bookmark-gaps','--country',country,'--restart-from-json']
    # the same archives already ingested for this country: nothing new to read (saves about 25 s)
    remembered = ROOT / 'tools/data_compiler/.cache/archives_ingested.json'
    key = None
    if call is None:
        try:
            sys.path.insert(0, str(ROOT / 'SWOS_Roster_Research'))
            import bookmark_discovery
            key = country + '|' + '|'.join('%s:%d:%d' % (p.name, p.stat().st_size, p.stat().st_mtime_ns)
                                           for p in bookmark_discovery.archive_paths(ROOT))
            if json.loads(remembered.read_text(encoding='utf-8')).get(country) == key:
                return 0
        except (OSError, ValueError, ImportError):
            pass
    rc = (call or subprocess.call)(cmd,cwd=ROOT)
    if rc == 0 and key:
        try:
            done = json.loads(remembered.read_text(encoding='utf-8')) if remembered.is_file() else {}
            done[country] = key
            remembered.parent.mkdir(parents=True, exist_ok=True)
            remembered.write_text(json.dumps(done), encoding='utf-8')
        except (OSError, ValueError):
            pass
    return rc


def acquire_batch_archives(codes, acquire, refresh, notify):
    """Ingest existing observations; retain all errors, do not publish native data."""
    failed = []
    for country in codes:
        try:
            rc = acquire(country)
            if rc != 0:
                raise ValueError('archivi exit '+str(rc))
            refresh(country)
            notify('ARCHIVI E MATRICE '+country+': ACQUISITI (NON CERTIFICAZIONE SPORTIVA)')
        except (OSError,ValueError,TypeError,KeyError) as exc:
            failed.append(country)
            notify('ARCHIVI '+country+': BLOCCATO '+str(exc))
    return failed


def archive_batch_selftest():
    seen=[]
    def fake_call(cmd,cwd):
        assert cwd==ROOT
        assert cmd==[sys.executable,'-u',str(ROOT/'SWOS_Roster_Research/collect_names.py'),
                     '--bookmark-gaps','--country','PAR','--restart-from-json']
        return 0
    assert acquire_bookmark_country('PAR',fake_call)==0
    try:
        acquire_bookmark_country('bad',fake_call)
    except ValueError:
        pass
    else:
        raise AssertionError('invalid archive scope')
    def fake_acquire(c):
        seen.append(('acquire',c))
        return 2 if c=='PAR' else 0
    def fake_refresh(c):
        seen.append(('refresh',c))
    assert acquire_batch_archives(['PAR','ECU'],fake_acquire,fake_refresh,lambda _:None)==['PAR']
    assert seen==[('acquire','PAR'),('acquire','ECU'),('refresh','ECU')]
    assert acquire_batch_archives(['ECU'],fake_acquire,fake_refresh,lambda _:None)==[]
    print('PASS batch archive acquisition: option-6 command, scope, failure isolation and matrix refresh')


def bookmark_workflow(a=None):
    """Offline intake followed by read-only K/R preview and explicit apply."""
    country=choose_country(ROOT)
    if country is None:
        return 0
    if not re.fullmatch(r'[A-Z]{3}',country):
        ui('SCEGLI UNO STATO DEL CATALOGO 2627, NON INTERNAZIONALI.')
        return 0
    heading('PREFERITI / LACUNE - '+country)
    ui('Solo club del catalogo selezionato. Originali JSON/GZIP conservati.')
    ui('Ricerca automatica archivi JSON/GZIP: docs/swos rose (priorita), poi resto del repository.')
    ui('EFEM, FM Blog e altri formati supportati riconosciuti per schema e paese, non per nome.')
    heading('IMPORTAZIONE OFFLINE E LACUNE '+country)
    rc=acquire_bookmark_country(country)
    path=ROOT/'SWOS_Roster_Research/results_2627/sources/bookmark_gaps'/(country+'.json')
    if path.is_file():
        try:
            report=json.loads(path.read_text(encoding='utf-8-sig'))
            entities=report.get('entities',[])
            ui('FILE LACUNE: '+str(path))
            ui('CLUB CATALOGO: %d | RECORD CON LACUNE: %d | CAMPI: %d' %
               (len(report.get('catalogueTargets',[])),len(entities),sum(len(e.get('gaps',[])) for e in entities)))
        except (OSError,ValueError,TypeError):
            ui('FILE LACUNE NON LEGGIBILE: '+str(path))
    if rc == 0:
        document, changed = country_operational.refresh(ROOT, country)
        ui('MATRICE OPERATIVA: ' + str(country_operational.path(ROOT, country, '2627')))
        ui('RIGHE COMPETIZIONI: %d | DECISIONI DOSSIER: %d | APPROVAL OPERATIVA: %s | %s' %
           (len(document['matrix']['rows']), len(document.get('reviewedDossierDecisions', {})),
            'SI' if document['decisions'] is not None else 'NO',
            'AGGIORNATA' if changed else 'INVARIATA'))
        ui('I dati dei preferiti non verificati per il gioco restano evidenze.')
        if a is not None:
            heading('ANTEPRIMA CLUB E ROSE - '+country)
            import publish_files
            guard = publish_files.snapshot_guard(ROOT, publish_files.CE_READ_SET + (
                'SWOS_Roster_Research/results_2627/sources/bookmark_gaps/*.json',
                'SWOS_Roster_Research/results_2627/crests/**/*',
                'SWOS_Roster_Research/results_2627/competition_crests/**/*',
                'assets/crests/2627/**/*'))
            rc = bookmark_native_step(country, a, execute_operation,
                lambda: prompt('PUBBLICARE SOLO CLUB E ROSE VERIFICATI? (S/N)').strip().upper() == 'S',
                lambda: country_operational.refresh(ROOT, country), ui, guard=guard)
    ui('ESITO %d. Dati validi conservati; dettagli nel log.' % rc)
    return rc


def targeted_research():
    import subprocess
    country = None
    while True:
        scope = prompt('1 - TUTTI I PAESI\n2 - SCEGLI PAESE\n0 - INDIETRO')
        if scope in ('0','1','2'):
            break
        ui('SCELTA NON VALIDA.')
    if scope == '0':
        return 0
    if scope == '2':
        country = choose_country(ROOT)
        if country is None:
            return 0
    # Research mode may register reviewed identities, never active sport data.
    plan, registered = candidate_registration.register(ROOT, lambda **k: not country or k.get('country')==country, apply=True)
    if registered:
        ui('CATALOGO RICERCA: %d NUOVE IDENTITA REGISTRATE; NESSUNA PUBBLICAZIONE SPORTIVA.' % registered)
    fields = choose_fields(ROOT, country)
    if not fields:
        return 0
    heading('RICERCA MIRATA IN CORSO')
    ui('SOLO EVIDENZE E LACUNE SELEZIONATE. NESSUNA PUBBLICAZIONE AUTOMATICA.')
    cmd = [sys.executable, '-u', str(ROOT / 'tools/competition_research/strict_online.py'), '--fields', ','.join(fields)]
    if country:
        cmd += ['--country', country]
    rc = subprocess.call(cmd, cwd=ROOT)
    ui('RICERCA TERMINATA - ESITO %d. DETTAGLI NEL LOG.' % rc)
    return rc


def select_operation(mode):
    while True:
        raw = prompt('C - COMPETIZIONI\nR - ROSE\nK - CLUB NUOVI\nS - STATISTICHE EA (SOLO DATI, CONVERSIONE SOSPESA)\nINVIO = C (COMPETIZIONI + ROSE VERIFICATE)\n0 - INDIETRO')
        if raw == '0':
            return None
        try:
            domains = choose_domains(raw)
            match, label = selection(mode)
        except ValueError as exc:
            ui('SCELTA NON VALIDA: ' + str(exc))
            continue
        return None if match is None else (domains, match, label)


def approved_catalogue_selection(mode, domains, label, load=evidence_publish.load_approval):
    """Only explicit country C/K selection, with a pre-existing catalogue-only approval."""
    if mode not in ('2', '3') or not domains or not set(domains) <= {'C', 'K'}:
        return None
    if not label.startswith('paese '):
        return None
    country = label[len('paese '):]
    if not re.fullmatch(r'[A-Z]{3}', country):
        return None
    approval = load(country, ROOT)
    return country if approval and approval.get('catalogueOnly') is True else None


def catalogue_selection_selftest():
    load = lambda country, root: {'catalogueOnly': country == 'ARG'}
    assert approved_catalogue_selection('2', ('C',), 'paese ARG', load) == 'ARG'
    assert approved_catalogue_selection('2', ('K',), 'paese ARG', load) == 'ARG'
    assert approved_catalogue_selection('3', ('C', 'K'), 'paese ARG', load) == 'ARG'
    assert approved_catalogue_selection('1', ('C',), 'paese ARG', load) is None
    assert approved_catalogue_selection('2', ('C',), 'paese ITA', load) is None
    assert approved_catalogue_selection('2', ('C', 'R'), 'paese ARG', load) is None
    assert approved_catalogue_selection('2', ('K',), 'confederazione CONMEBOL', load) is None
    assert approved_catalogue_selection('2', ('C',), 'paese GLOBAL_2627', load) is None


def execute_operation(mode, choice, a, audit=None):
    domains, match, label = choice
    exact = re.fullmatch(r'paese ([A-Z]{3})', label)
    country_scope = exact.group(1) if exact else None
    apply = mode in ('1', '2')
    approved = tuple(x for x in a.approve_partial.split(',') if x)
    out = ['INSERIMENTO domini=%s modo=%s selezione=%s scrittura=%s' % (''.join(domains), mode, label, 'SI' if apply else 'NO')]
    comp_rows = []
    heading('ELABORAZIONE - ' + label)
    converted = None
    frozen = {}
    row_overrides = {}
    # Exact-country previews and batches can use read-time projection without writing sources.
    if country_scope:
        import gap_exchange
        if 'C' in domains:
            converted, changed = gap_exchange.prepare(ROOT, country_scope, apply=apply, row_overrides=row_overrides, frozen_out=frozen)
            out.extend(gap_exchange.compiler_inputs(ROOT, converted))
            out.extend(gap_exchange.catalogue_report(ROOT,country_scope,converted,frozen.get('dossier')))
            out.append('CONVERSIONE DOSSIER/TXT: %d audit | %d file %s' %
                       (len(converted), changed, 'aggiornati' if apply else 'proposti'))
            if audit is None:
                out.append('LACUNE TXT: %d righe informative (nel file domande)' % len(gap_exchange.gap_log(ROOT, country_scope, converted)))
        if audit is None and ('K' in domains or 'R' in domains):
            out.append('LACUNE MASSIVE JSON: ' + str(gap_exchange.bulk(ROOT, country_scope)))
    catalogue = approved_catalogue_selection(mode, domains, label)
    if catalogue:
        # The existing approval authorizes identities only, not sporting definitions.
        # Keep the existing publisher and its gate; no cup questions or second K batch.
        import source_coverage
        out.extend(source_coverage.report(ROOT,match,'C',country_scope)[0])
        outcome = {}
        out.extend(evidence_publish.run(catalogue, apply=apply, years=max(2, min(a.years, 70)), outcome=outcome))
        if audit is not None and not outcome.get('ok'):
            audit.append('catalogue gate failed: ' + catalogue)
    elif 'C' in domains:
        comp_rows = run_competitions(mode, match, apply, approved, max(1, min(a.years, 70)), out, audit=audit,
                                     country_scope=country_scope, row_overrides=row_overrides, frozen=frozen or None)
        if comp_rows and not country_scope:
            intl_gaps = write_international_gaps(comp_rows)
            if intl_gaps:
                out.append('LACUNE INTERNAZIONALI: ' + ', '.join(intl_gaps))
    if 'K' in domains and 'C' not in domains and not catalogue:
        run_new_clubs(mode, match, apply, out, audit=audit, country_scope=country_scope, years=max(2,min(a.years,70)))
    if 'R' in domains and 'C' not in domains:
        run_rosters(mode, match, apply, out, audit=audit, country_scope=country_scope, years=max(2,min(a.years,70)))
    elif 'R' in domains:
        import source_coverage
        out.extend(source_coverage.report(ROOT,match,'R',country_scope)[0])
        out.append('ROSE: con C sono pianificate per i partecipanti esatti, non pubblicate separatamente')
    if 'S' in domains:
        run_stats(mode, match, apply, out)
    if 'K' in domains and 'C' in domains and not catalogue:
        # New K packets do not yet bind a planned native UUID to a verified CE participant.
        # With C never publish an independent club batch after a failed competition gate.
        run_new_clubs(mode, match, False, out, audit=audit, country_scope=country_scope)
        if 'C' in domains:
            ui('CLUB NUOVI: SOLO VERIFICA IN C+K; SERVE IDENTITA CE ESATTA PRIMA DELLA PUBBLICAZIONE.')
    if country_scope and ('K' in domains or 'C' in domains):
        import asset_bindings
        asset_lines=asset_bindings.run(ROOT,country_scope,apply,domains)
        out.extend(asset_lines)
        if audit is not None:
            audit.extend(line for line in asset_lines if line.startswith('CREST BLOCKED'))
    if converted is not None and (apply or audit is None):
        out.append('LACUNE TXT (dopo verifica): %d righe informative' % len(gap_exchange.gap_log(ROOT, country_scope, converted, comp_rows, classify_result=classify)))
    for line in out:
        print(line)
    heading('RIEPILOGO FINALE')
    if comp_rows:
        from collections import Counter
        modern = [(p, r, act, post) for p, r, act, post in comp_rows if p['world'] == '2627']
        ready = [(p, r) for p, r, act, post in modern if r['status'] == 'READY' and
                 (post or act in ('ADDED', 'UPDATED', 'ADOPTED', 'ALREADY_CURRENT'))]
        ui('PACCHETTI CE 2627: %d  |  COMPILABILI: %d  |  BLOCCATI: %d' %
           (len(modern), len(ready), len(modern)-len(ready)))
        ui('9697 FUORI PRIORITA: %d (DATI CONSERVATI)' % (len(comp_rows)-len(modern)))
        classes = Counter(classify(p, r) if r['status'] != 'READY' else 'CONFLITTO / MENU'
                          for p, r, act, post in modern if not (r['status'] == 'READY' and
                          (post or act in ('ADDED', 'UPDATED', 'ADOPTED', 'ALREADY_CURRENT'))))
        for name, count in classes.most_common():
            ui('  %-32s %5d' % (name, count))
        if ready:
            heading('COMPILABILI - PRIMA DEL GATE')
            for p, r in ready[:15]:
                ui('  ' + str(r['definition'].get('name') or p.get('_name') or r['key'])[:90])
            if len(ready) > 15:
                ui('  ... ALTRI %d NEL LOG' % (len(ready)-15))
        blocked = Counter(p['identity'].get('country') or 'INTERNAZIONALI'
                          for p, r, act, post in modern if not (r['status'] == 'READY' and
                          (post or act in ('ADDED', 'UPDATED', 'ADOPTED', 'ALREADY_CURRENT'))))
        if blocked:
            heading('PAESI CON PIU BLOCCHI')
            for country, count in blocked.most_common(10):
                ui('  %-22s %5d' % (country, count))
            if len(blocked) > 10:
                ui('  ... ALTRI PAESI NEL LOG')
    for line in out:
        result_line(line)
        if line.startswith(('NON PUBBLICATO:', 'POOL NON PUBBLICATI:', 'PUBBLICATO ', 'ADOZIONE:', 'CATALOGO COMPLETO', 'CATALOGO C ', 'CATALOGO POOL ', 'CATALOGO REGISTRO ')):
            ui(line[:160])
    ui()
    ui('DETTAGLIO COMPLETO: diagnostica/LOG/INSERIMENTO_COMPETIZIONI.log')
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (ValueError, KeyError, TypeError, OSError, EOFError) as exc:
        print('ERROR INSERIMENTO:', exc)
        raise SystemExit(2)
