#!/usr/bin/env python3
"""Bind verified real lower-division reserve pools to existing CE exchanges.

User decision 08/12/2026: only real clubs, TEST players only. This planner
must never invent club names, reserve identities or administrative results.
Named, approved real identities are registered through evidence_publish;
this planner can attach already registered real clubs with reviewed movement
evidence. Missing eligible identities => BLOCKED, no partial write.
Preserve existing capacity, explicit row and play-out validations; never
change pool_id, raw keys or national affiliation.
"""
import copy
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASE = ROOT / 'data_json/worlds/2627/competitions'
TEAMS = ROOT / 'data_json/worlds/2627/teams'
POOL_CAPACITY_IDS = 2560 - 2313 - 128   # SAVED_CAPACITY - native end - margin; native end 2313 is the TESTS' value:
# the game's real value is not in any log yet (see docs/DATA_COMPILER.md), so this is an assumption, reported as such
POLICY = 'USER_APPROVED_GAME_POLICY 08/12/2026: real reserve club identities only, TEST players permitted, normal OG results'


def engine_limit(name):
    """Use the engine's declared capacity, not a second importer-only limit."""
    source=(ROOT/'sorgenti/include/expanded_ce_engine.h').read_text(encoding='utf-8')
    match=re.search(r'^#define '+re.escape(name)+r' ([0-9]+)u\b',source,re.M)
    if not match:
        raise ValueError('Missing CE capacity '+name)
    return int(match.group(1))


MAX_POOL_CLUBS = engine_limit('EXP_CE_MAX_POOL')
MAX_POOL_EXCHANGES = engine_limit('EXP_CE_MAX_POOL_EXCHANGES')


def levels(divisions):
    """Group division indices into pyramid levels from the native movement counts:
    a level is closed when the promotions of the following divisions add up to
    the relegations of the level above. Returns a list of index lists, or None
    if the counts do not reconcile (then nothing is planned for the family)."""
    out = [[0]] if divisions else []
    need = divisions[0]['relegated'] if divisions else 0
    cur, got = [], 0
    for i in range(1, len(divisions)):
        cur.append(i)
        got += divisions[i]['promoted'] + divisions[i].get('promoted_po', 0)
        if got == need:
            out.append(cur)
            need = sum(divisions[j]['relegated'] for j in cur)
            cur, got = [], 0
        elif got > need:
            return None
    if cur:
        return None
    return out


def team_files(country):
    """[(file number, json name, teams)] that can host raw keys of the country's pool clubs:
    its own TEAM file, then its second file declared in world_data.c (kWorld2627Pools, e.g.
    Italy -> file 194 ITALY_POOL.json). A second file keeps free ordinals after its teams."""
    import re
    out = []
    for p in sorted(TEAMS.glob('*.json')):
        d = json.loads(p.read_text(encoding='utf-8'))
        if d.get('country') == country and d.get('type') == 'team' and not p.name.endswith('_POOL.json'):
            out.append((country, p.name, max((t['team']['team_ordinal'] for t in d['teams']), default=-1) + 1))
    src = (ROOT / 'sorgenti/src/world_data.c').read_text(encoding='utf-8', errors='replace')
    block = src[src.index('kWorld2627Pools[]'):]
    block = block[:block.index('};')]
    for c, f, name, n in re.findall(r'\{\s*(\d+),\s*(\d+),\s*"([A-Z_]+\.json)",\s*(\d+),', block):
        if int(c) == country:
            out.append((int(f), name, int(n)))
    return out


def playout_pairs(row):
    """Play-out pairs declared in the reviewed normalized input (0 when none)."""
    return (((row or {}).get('ceDefinitionCompilerInput') or {}).get('movement') or {}).get('playout', 0)


def reviewed_direct_pool(row):
    """Exact source input for an existing direct-exchange module.
    A named reserve list is membership evidence, not an instruction to
    discard a conditional movement rule.
    """
    if not row or row.get('conflicts') or row.get('familyCompilerInput'):
        return None
    from legacy_dossier import _refs
    audits=row.get('pilotResearchAudits') or row.get('pilotResearchAudit') or []
    if isinstance(audits,dict):audits=[audits]
    if not audits:return None
    tid=row.get('technicalIdentity') or {}
    values=[]
    for a in audits:
        if not isinstance(a,dict):return None
        m=a.get('movement')
        if (a.get('world')!='2627' or a.get('country')!=tid.get('country') or
            a.get('category')!='LEAGUE_DIVISION' or a.get('season') not in ('2026','2026/27') or
            not _refs(a,'movement') or not isinstance(m,dict) or
            set(m)!={'promoted','relegated','poolMembers'} or
            not all(type(m[k]) is int and m[k]>=0 for k in ('promoted','relegated'))):
            return None
        names=m['poolMembers']
        if (not isinstance(names,list) or not 1<=m['relegated']<=15 or
            not m['relegated']<=len(names)<=MAX_POOL_CLUBS or
            not all(isinstance(n,str) and n.strip() for n in names) or
            len({n.casefold().strip() for n in names})!=len(names)):
            raise ValueError('invalid reviewed reserve membership')
        values.append(m)
    if any(v!=values[0] for v in values):raise ValueError('conflicting reserve membership')
    return copy.deepcopy(values[0])


def bind_reviewed_pool(root,row):
    """Resolve names to already registered native identities, not new clubs."""
    move=reviewed_direct_pool(row)
    if move is None:return row
    from legacy_dossier import _members
    country,members=_members(root,row['technicalIdentity']['country'],
                             {'names':move['poolMembers'],'count':len(move['poolMembers'])})
    out=copy.deepcopy(row)
    out['nativePoolCompilerInput']={'country':country,'pool_keys':[e['club'] for e,_ in members],
                                   'direct':move['relegated']}
    return out


def relegations(row, docs_root):
    """(R, where) from a research row with movement V, or (None, reason)."""
    if not row:
        return None, 'no research row for the division'
    if row.get('familyCompilerInput'):
        return None,'movement: reviewed family graph owns exchange; no simple pool inference'
    direct=reviewed_direct_pool(row)
    if direct is not None:
        return direct['relegated'],'reviewed direct exchange and exact reserve membership'
    # Reuse the reviewed sport packet from the existing league compiler,
    # including read-time dossier/TXT projection. Counts are not proof of
    # a simple pool route if additional movement rules are present.
    sport = row.get('sportCompilerInput') or {}
    fields = sport.get('fields') or {}
    move = fields.get('movement')
    tid = row.get('technicalIdentity') or {}
    if (sport.get('schema') == 1 and sport.get('world') == row.get('world') == '2627'
            and sport.get('identity') == tid and
            sport.get('scope') == 'REVIEWED_CE_SPORT_FIELDS' and
            (sport.get('verification') or {}).get('movement') == 'V' and
            (sport.get('sources') or {}).get('movement') and
            isinstance(move, dict) and set(move) == {'promoted','relegated'} and
            all(type(v) is int and v >= 0 for v in move.values()) and
            not any(k in fields for k in ('parallelLevel','playout','finals'))):
        return move['relegated'], 'sportCompilerInput.movement'
    # A source audit can establish a simple direct bottom movement even
    # when unrelated calendar fields cannot yet be normalized. It must not
    # be reduced to a count if a conditional rule or special family exists.
    audits=row.get('pilotResearchAudits') or row.get('pilotResearchAudit') or []
    if isinstance(audits,dict):audits=[audits]
    if audits:
        from legacy_dossier import _refs
        moves=[]
        for a in audits:
            m=a.get('movement') if isinstance(a,dict) else None
            if (not isinstance(a,dict) or a.get('world')!='2627' or a.get('country')!=tid.get('country')
                    or a.get('category')!='LEAGUE_DIVISION' or a.get('season') not in ('2026','2026/27')
                    or not _refs(a,'movement') or not isinstance(m,dict)
                    or set(m)!={'promoted','relegated'} or
                    not all(type(v) is int and v>=0 for v in m.values())):
                return None,'movement: source clauses/identity not normalized as simple direct exchange'
            moves.append(m)
        if all(m==moves[0] for m in moves):
            return moves[0]['relegated'],'reviewed exact audit direct movement'
        return None,'conflicting reviewed movement audits'
    st = (row.get('operationalFields') or {}).get('movement') or (row.get('fields') or {}).get('movement')
    if st != 'V':
        return None, 'movement=%s (not V)' % st
    normalized = (row.get('ceDefinitionCompilerInput') or {}).get('movement') or {}
    rev = normalized.get('relegated') if isinstance(normalized,dict) else None
    if type(rev) is int:
        if set(normalized)<={'promoted','relegated','playout'}:
            return rev, 'ceDefinitionCompilerInput'
        return None,'movement: additional clauses must be compiled as a family'
    try:
        sheet = json.loads((docs_root / row['inventoryPath']).read_text(encoding='utf-8'))
    except (OSError, KeyError, ValueError):
        return None, 'evidence sheet unreadable'
    recs = [x for x in sheet if isinstance(x, dict) and x.get('row') == row.get('row')] if isinstance(sheet, list) else []
    found = set()
    for rec in recs:
        for k, v in rec.items():
            if k.startswith('block') and k.endswith('Research') and isinstance(v, dict):
                n = (v.get('rules') or {}).get('relegated')
                if type(n) is int:
                    found.add((n, k + '.rules.relegated'))
    if len({n for n, _ in found}) == 1:
        n, where = sorted(found)[0]
        return n, where
    return None, 'no single numeric relegation in the evidence' if not found else 'conflicting relegation values'


def native_binding(pyramid, country, divisions, shared, native_index):
    """Validate an explicit existing native pool, never discover a new pool."""
    if native_index is None:
        raise ValueError('native TEAM witness unavailable')
    keys = pyramid.get('pool_keys')
    if not isinstance(keys, list) or not keys or len(keys)>MAX_POOL_CLUBS or len(set(keys)) != len(keys):
        raise ValueError('empty or duplicate pool binding')
    seen = set()
    for key in keys:
        if not isinstance(key, str) or not key.startswith(str(country)+':'):
            raise ValueError('foreign pool club '+str(key))
        if key in shared:
            continue
        logical = 'club:'+key
        raw = native_index.resolve(logical)
        rec = native_index.by_key.get(raw)
        if (rec is None or native_index.ce_key(raw) != logical or
                native_index.logical_country.get(rec['team']['country_number'],rec['team']['country_number']) != country or
                rec['team'].get('league',-1) < divisions or
                not rec['uuid'] or len(native_index.by_uuid[rec['uuid']]) != 1 or
                not str(rec['team'].get('team_name') or '').strip() or
                str(rec['team']['team_name']).upper().startswith(('TEST ', 'RESERVE '))):
            raise ValueError('unverified native pool club '+key)
        if rec['uuid'] in seen:
            raise ValueError('duplicate native pool UUID '+key)
        seen.add(rec['uuid'])
    return keys


def plan(leagues, calendar, pools, code_of, research_rows=None, docs_root=None, select=None, native_index=None):
    cal, bp = copy.deepcopy(calendar), copy.deepcopy(pools)
    report = []
    for lg in leagues['leagues']:
        comp = lg['comp']
        if comp.get('type') != 0:
            continue
        country, cid, divs = comp['team_number'], comp['comp_id'], lg['divisions']
        name = lg['id']
        for d, dv in enumerate(divs):
            if dv['relegated'] or dv.get('relegated_po', 0):
                continue          # something below it in the game: not a bottom division
            tag = '%s div%d' % (name, d + 1)
            if select is not None and not select(country, tag):
                continue
            research = (research_rows or {}).get((name, d))
            try:
                r, why = relegations(research, docs_root)
            except ValueError as exc:
                report.append((tag,'?','BLOCKED',str(exc)))
                continue
            rows = [x for x in cal['leagues'] if x.get('team_number') == country and x.get('comp_id') == cid
                    and x.get('division') == d]
            ce = [c for c in bp['countries'] if c.get('country') == country]
            pyr = [p for c in ce for p in c['pyramids']
                   if p.get('comp_id') == cid and p.get('division') == d]
            # An activated native CE qualification pool is NOT a simple
            # direct bottom-pool exchange. Its own definition/gate owns it.
            if len(rows) == 1 and rows[0].get('native_ce_definition',{}).get('pool_draw'):
                if rows[0].get('pool') or pyr:
                    report.append((tag, r, 'CONFLICT', 'pool_draw and simple pool overlap'))
                else:
                    report.append((tag, r, 'NOT_APPLICABLE', 'native CE pool_draw: existing qualification route, own gate'))
                continue
            if len(ce) > 1 or len(pyr) > 1:
                report.append((tag, r, 'BLOCKED', 'ambiguous country or pyramid registration'))
                continue
            if (research or {}).get('nativePoolCompilerBlocker'):
                report.append((tag,r,'BLOCKED',research['nativePoolCompilerBlocker']))
                continue
            derived=(research or {}).get('nativePoolCompilerInput')
            proposed=None
            if derived is not None:
                # The verified source list must not silently replace an existing
                # pyramid or attach to a different division/country.
                try:
                    move=reviewed_direct_pool(research)
                    if move is None or derived.get('country')!=country or derived.get('direct')!=r or r!=move['relegated']:
                        raise ValueError('source pool selector or movement differs')
                    proposed={'comp_id':cid,'division':d,'pool_keys':copy.deepcopy(derived['pool_keys']),
                              'native_pool':True}
                    if len(proposed['pool_keys'])!=len(move['poolMembers']):
                        raise ValueError('source pool count differs')
                    if pyr and (not pyr[0].get('native_pool') or pyr[0].get('pool_keys')!=proposed['pool_keys']):
                        raise ValueError('existing pool differs from reviewed source; not replaced')
                except (ValueError,TypeError,KeyError) as exc:
                    report.append((tag,r,'CONFLICT',str(exc)))
                    continue
            fresh=not pyr and proposed is not None
            if fresh:
                pyr=[proposed]
            if pyr and pyr[0].get('native_pool'):
                # Preserve the selected list, including its first-season order.
                # A native pool has no obligation to duplicate clubs in bp.clubs.
                try:
                    if len(rows) != 1:
                        raise ValueError('no explicit calendar division')
                    row = rows[0]
                    selected=pyr[0].get('pool_keys',[])
                    if not isinstance(selected,list) or not all(isinstance(k,str) for k in selected) or len(set(selected))!=len(selected):
                        raise ValueError('invalid explicit native pool list')
                    existing = [c for c in bp['clubs'] if c['country']==country and c['home_pyramid_division']==d and c['key'] in selected]
                    shared = {c['key'] for c in existing if
                              c.get('identity_status') in ('REAL_NAME_REAL_PLAYERS','REAL_NAME_TEST_PLAYERS') and
                              c.get('name') and c.get('native_name') and c.get('administrative_test') is False}
                    if len(shared) != len(existing):
                        raise ValueError('unverified shared pool identity')
                    keys = native_binding(pyr[0], country, len(divs), shared, native_index)
                    other = {key for c in bp['countries'] for x in c['pyramids'] if x is not pyr[0]
                             for key in x.get('pool_keys',[])}
                    if set(keys)&other:
                        raise ValueError('pool clubs shared by another pyramid')
                    current = row.get('pool')
                    pairs = playout_pairs(research)
                    if current:
                        if fresh:raise ValueError('existing pool rule without its recorded membership')
                        direct, po = current.get('direct'), current.get('playoff',0)
                        if (type(direct) is not int or type(po) is not int or not 1<=direct<=15 or
                                not 0<=po<=8 or direct+po>len(keys) or direct+po>MAX_POOL_EXCHANGES or
                                (r is not None and (r!=direct or pairs!=po))):
                            raise ValueError('existing pool movement differs or invalid')
                        report.append((tag,direct,'ALREADY_CURRENT',
                                       '%d explicit real pool clubs in native/shared storage; no new sporting certification' % len(keys)))
                        continue
                    if type(r) is not int or not 1<=r<=15 or type(pairs) is not int or not 0<=pairs<=8 or r+pairs>min(MAX_POOL_EXCHANGES,len(keys)) or r+pairs>=dv['teams']:
                        raise ValueError('verified direct/play-out movement or eligible capacity missing')
                    if pairs and (not row.get('playout') or 1+len(row['playout'].get('additional_pairs') or [])!=pairs):
                        raise ValueError('explicit play-out config missing')
                    if fresh:
                        if not ce:
                            bp['countries'].append({'country':country,'code':code_of.get(country,str(country)),'pyramids':[]})
                            ce=bp['countries'][-1:]
                        ce[0]['pyramids'].append(proposed)
                    row['pool']={'direct':r,'playoff':pairs,'provenance':POLICY}
                    report.append((tag,r,'PLANNED','%d explicitly bound native/shared pool clubs' % len(keys)))
                except (ValueError, KeyError, TypeError, AttributeError) as exc:
                    report.append((tag,r,'CONFLICT',str(exc)))
                continue
            if r is None:
                report.append((tag, '?', 'NO DATA', why))
                continue
            if type(r) is not int or r < 0:
                report.append((tag, r, 'BLOCKED', 'invalid reviewed relegation count'))
                continue
            if r == 0:
                report.append((tag, 0, 'NOT_APPLICABLE', 'no relegation (%s)' % why))
                continue
            pairs = playout_pairs((research_rows or {}).get((name, d)))
            if type(pairs) is not int or pairs < 0:
                report.append((tag, r, 'BLOCKED', 'invalid reviewed play-out count'))
                continue
            if pairs > 8:
                report.append((tag, r, 'NOT_CONNECTED', 'CE supports up to 8 play-out pairs per division (%d declared)' % pairs))
                continue
            if r + pairs >= dv['teams']:
                report.append((tag,r,'BLOCKED','movement exhausts the division'))
                continue
            if r + pairs > MAX_POOL_EXCHANGES or r > 15:
                report.append((tag, r, 'NOT_CONNECTED', 'CE supports up to %d exchanges (direct 1..15 + play-out pairs)' % MAX_POOL_EXCHANGES))
                continue
            need_clubs = r + pairs
            rows = [x for x in cal['leagues'] if x.get('team_number') == country and x.get('comp_id') == cid
                    and x.get('division') == d]
            if len(rows) != 1:
                report.append((tag, r, 'BLOCKED', 'no explicit calendar row for the division'))
                continue
            row = rows[0]
            existing = [c for c in bp['clubs'] if c['country'] == country and c['home_pyramid_division'] == d]
            # An explicit existing pyramid list defines its own universe.
            # Unrelated reserved records in the same country/division must not
            # be swept into it or block it merely because another list is incomplete.
            if pyr:
                selected=pyr[0].get('pool_keys',[])
                if not isinstance(selected,list) or not all(isinstance(k,str) for k in selected) or len(set(selected))!=len(selected):
                    report.append((tag,r,'CONFLICT','invalid explicit pool list'))
                    continue
                existing=[c for c in existing if c['key'] in selected]
            elif sum(1 for other_lg in leagues['leagues'] if other_lg['comp'].get('type')==0
                     and other_lg['comp']['team_number']==country and d<len(other_lg['divisions']))>1:
                report.append((tag,r,'CONFLICT','shared division index: explicit pyramid pool list required'))
                continue
            if pairs and 'playout' not in row:
                report.append((tag, r, 'NOT_CONNECTED', 'play-out declared but the division has no `playout` config'))
                continue
            if pairs and 1 + len(row['playout'].get('additional_pairs') or []) != pairs:
                report.append((tag, r, 'NOT_CONNECTED', 'the `playout` config declares %d pair(s), the movement %d'
                               % (1 + len(row['playout'].get('additional_pairs') or []), pairs)))
                continue
            # Do not generate TEST club identities to fill a deficit. Only the
            # named, reviewed registration path can add real clubs to the pool.
            eligible = [c for c in existing
                        if c.get('identity_status') in ('REAL_NAME_REAL_PLAYERS', 'REAL_NAME_TEST_PLAYERS')
                        and c.get('name') and c.get('native_name')
                        and c.get('administrative_test') is False]
            if len(eligible) != len(existing) or len({c['key'] for c in eligible}) != len(eligible):
                report.append((tag, r, 'BLOCKED', 'pool contains unverified or non-eligible identities'))
                continue
            if len(eligible) < need_clubs:
                report.append((tag, r, 'BLOCKED', 'real eligible pool identities %d/%d; register named real clubs first' % (len(eligible), need_clubs)))
                continue
            keys = [c['key'] for c in eligible]
            ce = [c for c in bp['countries'] if c.get('country') == country]
            pyr = [p for c in ce for p in c['pyramids']
                   if p.get('comp_id') == cid and p.get('division') == d]
            if len(ce) > 1 or len(pyr) > 1:
                report.append((tag, r, 'BLOCKED', 'ambiguous country or pyramid registration'))
                continue
            # Explicit existing lists are decisions, not a cache of all club rows.
            selected = pyr[0].get('pool_keys', []) if pyr else keys
            other = {key for c in bp['countries'] for p in c['pyramids']
                     if not pyr or p is not pyr[0] for key in p.get('pool_keys', [])}
            if (not isinstance(selected, list) or not all(isinstance(k, str) for k in selected)
                    or len(set(selected)) != len(selected)
                    or not need_clubs <= len(selected) <= MAX_POOL_CLUBS or not set(selected) <= set(keys)
                    or set(selected) & other):
                report.append((tag, r, 'CONFLICT', 'explicit pool binding missing, ineligible or shared with another pyramid'))
                continue
            if row.get('pool'):
                if (pyr and row['pool'].get('direct') == r
                        and row['pool'].get('playoff', 0) == pairs):
                    report.append((tag, r, 'ALREADY_CURRENT', '%d pool clubs' % len(selected)))
                else:
                    report.append((tag, r, 'CONFLICT', 'existing pool config differs or lacks binding, not replaced'))
                continue
            code = code_of.get(country, str(country))
            row['pool'] = {'direct': r, 'playoff': pairs, 'provenance': POLICY}
            if not ce:
                bp['countries'].append({'country': country, 'code': code, 'pyramids': []})
                ce = bp['countries'][-1:]
            if not pyr:
                ce[0]['pyramids'].append({'comp_id': cid, 'division': d, 'pool_keys': selected})
            keys = selected
            report.append((tag, r, 'PLANNED', '%d registered real pool clubs (%s)%s' % (len(keys), ', '.join(keys),
                                                                     ', play-out pair' if pairs else '')))
    return cal, bp, report


def load(countries=None, row_overrides=None):
    """leagues, calendar, pools, {team_number: FIFA code}, {(league id, division): matrix row}."""
    import sys
    sys.path.insert(0, str(ROOT / 'tools/competition_research'))
    from matrix_storage import raw, read_country
    rd = lambda n: json.loads((BASE / n).read_text(encoding='utf-8'))
    matrix = ROOT / 'docs/competition_research/closure/AUTOMATIC_INSERTION.json'
    rows, code_of = {}, {}
    leagues = rd('leagues.json')
    by_id = {l['id']: l['comp']['team_number'] for l in leagues['leagues']}
    for c in raw(matrix)['rowShards']:
        if countries is not None and c not in countries:
            continue
        for r in read_country(matrix, c):
            r=(row_overrides or {}).get(r['row'],r)
            if r.get('pilotResearchAudit') or r.get('pilotResearchAudits'):
                import legacy_dossier
                r=legacy_dossier.operational_row(ROOT,r)
                try:r=bind_reviewed_pool(ROOT,r)
                except (ValueError,KeyError,TypeError,OSError) as exc:
                    r=dict(r,nativePoolCompilerBlocker=str(exc))
            t = r.get('technicalIdentity', {})
            if r['world'] == '2627' and t.get('category') == 'LEAGUE_DIVISION' and str(t.get('detail', '')).startswith('div'):
                rows[(t.get('id'), int(t['detail'][3:]) - 1)] = r
                if t.get('id') in by_id:
                    code_of[by_id[t['id']]] = t.get('country') or c
    return leagues, rd('league_calendar.json'), rd('bottom_pools.json'), code_of, rows


def selftest():
    divs = [{'teams': 20, 'promoted': 0, 'relegated': 3}, {'teams': 20, 'promoted': 3, 'relegated': 2},
            {'teams': 18, 'promoted': 1, 'relegated': 0}, {'teams': 18, 'promoted': 1, 'relegated': 0}]
    leagues = {'leagues': [{'id': '_x', 'comp': {'type': 0, 'team_number': 99, 'comp_id': 7}, 'divisions': divs}]}
    cal = {'leagues': [{'id': '_x', 'team_number': 99, 'comp_id': 7, 'division': 2}]}
    bp = {'clubs': [], 'countries': [], 'storage': {'next_pool_id': 50}}
    def mv(n, po=0):
        return {'operationalFields': {'movement': 'V'}, 'ceDefinitionCompilerInput': {'movement': {'relegated': n, 'playout': po}}}
    rows = {('_x', 2): mv(3), ('_x', 3): mv(2)}
    c2, b2, rep = plan(leagues, cal, bp, {99: 'XXX'}, research_rows=rows)
    assert c2 == cal and b2 == bp and all(r[2] == 'BLOCKED' for r in rep)
    # Test-only fixtures represent pre-registered named real club records;
    # the planner itself must not create even one new record or slot.
    bp['clubs'] = [{'country': 99, 'home_pyramid_division': 2, 'key': '99:%d' % (k+11),
                   'name': 'Named club %d' % k, 'native_name': 'NAMED %d' % k,
                   'pool_id': k+40, 'identity_status': 'REAL_NAME_TEST_PLAYERS',
                   'administrative_test': False} for k in range(3)]
    before = copy.deepcopy(bp)
    c3, b3, rep3 = plan(leagues, cal, bp, {99: 'XXX'}, research_rows=rows)
    assert rep3[0][2] == 'PLANNED' and rep3[1][2] == 'BLOCKED'
    assert c3['leagues'][0]['pool']['direct'] == 3
    assert b3['clubs'] == before['clubs'] and b3['storage'] == before['storage'] and bp == before
    assert b3['countries'][0]['pyramids'][0]['pool_keys'] == ['99:11','99:12','99:13']
    cs, bs, rs = plan(leagues, cal, bp, {99:'XXX'}, research_rows=rows, select=lambda cc,tag: False)
    assert cs == cal and bs == bp and rs == []
    cs, bs, rs = plan(leagues, cal, bp, {99:'XXX'}, research_rows=rows, select=lambda cc,tag: tag.endswith('div3'))
    assert cs == c3 and bs == b3 and rs == rep3[:1]
    c4, b4, rep4 = plan(leagues, c3, b3, {99: 'XXX'}, research_rows=rows)
    assert c4 == c3 and b4 == b3 and rep4[0][2] == 'ALREADY_CURRENT'
    for field, value in (('administrative_test', True), ('identity_status', 'TEST_POOL_CLUB')):
        bad = copy.deepcopy(before)
        bad['clubs'][0][field] = value
        c, b, rep = plan(leagues, cal, bad, {99: 'XXX'}, research_rows=rows)
        assert c == cal and b == bad and rep[0][2] == 'BLOCKED'
        c, b, rep = plan(leagues, c3, bad, {99: 'XXX'}, research_rows=rows)
        assert c == c3 and b == bad and rep[0][2] == 'BLOCKED'
    c, b, rep = plan(leagues, cal, before, {99: 'XXX'}, research_rows={('_x',2):mv(16)})
    assert c == cal and b == before and rep[0][2] == 'NOT_CONNECTED'
    c, b, rep = plan(leagues, cal, before, {99: 'XXX'}, research_rows={('_x',2):mv(2,1)})
    assert c == cal and b == before and rep[0][2] == 'NOT_CONNECTED'
    explicit = copy.deepcopy(before)
    explicit['countries'] = [{'country':99,'pyramids':[{'comp_id':7,'division':2,'pool_keys':['99:12','99:13']}]}]
    c, b, rep = plan(leagues, cal, explicit, {99:'XXX'}, research_rows={('_x',2):mv(2)})
    assert rep[0][2]=='PLANNED' and b==explicit
    isolated=copy.deepcopy(explicit)
    isolated['clubs'][0]['administrative_test']=True
    c,b,rep=plan(leagues,cal,isolated,{99:'XXX'},research_rows={('_x',2):mv(2)})
    assert rep[0][2]=='PLANNED' and b==isolated
    isolated['clubs'][1]['administrative_test']=True
    c,b,rep=plan(leagues,cal,isolated,{99:'XXX'},research_rows={('_x',2):mv(2)})
    assert rep[0][2]=='BLOCKED' and c==cal
    audit={'country':'XXX','world':'2627','season':'2026/27','category':'LEAGUE_DIVISION',
           'fields':{'movement':'V'},'movement':{'promoted':1,'relegated':2},'sources':['https://example.org/rules']}
    source_row={'world':'2627','technicalIdentity':{'country':'XXX'},'pilotResearchAudit':audit}
    assert relegations(source_row,None)[0]==2
    audit['movement']['criterion']='average'
    assert relegations(source_row,None)[0] is None
    explicit['countries'][0]['pyramids'].append({'comp_id':8,'division':2,'pool_keys':['99:12']})
    c, b, rep = plan(leagues, cal, explicit, {99:'XXX'}, research_rows={('_x',2):mv(2)})
    assert c==cal and b==explicit and rep[0][2]=='CONFLICT'
    c,b,rep=plan(leagues,cal,before,{99:'XXX'},research_rows={('_x',2):mv(-1)})
    assert c==cal and b==before and rep[0][2]=='BLOCKED'
    # A segmented native pool must not be re-created in shared storage.
    from tempfile import TemporaryDirectory
    from roster_dependencies import NativeRosters
    with TemporaryDirectory() as td:
        w=Path(td)
        (w/'teams').mkdir()
        (w/'competitions').mkdir()
        (w/'competitions/team_files.json').write_text(json.dumps({'files':[{'number':107,'country':99}]}))
        (w/'teams/SECOND.json').write_text(json.dumps({'teams':[
            {'uuid':'real-'+str(i),'team':{'country_number':107,'team_ordinal':i,'league':4,'team_name':'REAL '+str(i)}}
            for i in range(3)]}))
        native=NativeRosters(w)
        assert native.resolve('club:99:257')=='club:107:1'
        assert native.ce_key('club:107:1')=='club:99:257'
        bp2={'clubs':[],'countries':[{'country':99,'pyramids':[{'comp_id':7,'division':2,
              'pool_keys':['99:257','99:258','99:259'],'native_pool':True}]}]}
        active=copy.deepcopy(cal)
        active['leagues'][0]['pool']={'direct':3,'playoff':0,'first_listed':True,'provenance':'approved'}
        a,b,rep=plan(leagues,active,bp2,{99:'XXX'},rows,native_index=native)
        assert a==active and b==bp2 and rep[0][2]=='ALREADY_CURRENT',rep
        a,b,rep=plan(leagues,cal,bp2,{99:'XXX'},rows,native_index=native)
        assert rep[0][2]=='PLANNED' and b==bp2 and a['leagues'][0]['pool']['direct']==3
        a,b,rep=plan(leagues,active,bp2,{99:'XXX'},{},native_index=native)
        assert a==active and b==bp2 and rep[0][2]=='ALREADY_CURRENT'
        # No pre-created pyramid/approval: an exact reviewed list produces
        # the same operational configuration through the existing planner.
        m={'country':'XXX','world':'2627','season':'2026/27','category':'LEAGUE_DIVISION',
           'fields':{'movement':'V'},'movement':{'promoted':1,'relegated':2,
            'poolMembers':['REAL 0','REAL 1','REAL 2']},'sources':['https://example.org/rules']}
        source={'world':'2627','technicalIdentity':{'country':'XXX'},'pilotResearchAudit':m,
                'nativePoolCompilerInput':{'country':99,'pool_keys':['99:257','99:258','99:259'],'direct':2}}
        empty={'countries':[],'clubs':[]}
        a,b,rep=plan(leagues,cal,empty,{99:'XXX'},{('_x',2):source},native_index=native)
        assert rep[0][2]=='PLANNED' and a['leagues'][0]['pool']['direct']==2
        assert b['countries'][0]['pyramids']==bp2['countries'][0]['pyramids'] and b['clubs']==[]
        a2,b2,rep2=plan(leagues,a,b,{99:'XXX'},{('_x',2):source},native_index=native)
        assert (a2,b2)==(a,b) and rep2[0][2]=='ALREADY_CURRENT'
        bad=copy.deepcopy(source);bad['pilotResearchAudit']['movement']['criterion']='average'
        a2,b2,rep2=plan(leagues,cal,empty,{99:'XXX'},{('_x',2):bad},native_index=native)
        assert (a2,b2)==(cal,empty) and rep2[0][2]!='PLANNED'
        native.by_key['club:107:1']['team']['league']=2
        a,b,rep=plan(leagues,active,bp2,{99:'XXX'},rows,native_index=native)
        assert a==active and b==bp2 and rep[0][2]=='CONFLICT'
        draw=copy.deepcopy(cal)
        draw['leagues'][0]['native_ce_definition']={'pool_draw':{'count':46}}
        a,b,rep=plan(leagues,draw,bp,{99:'XXX'},rows,native_index=native)
        assert a==draw and b==bp and rep[0][2]=='NOT_APPLICABLE'
    # Reserve population is independent of exchange quota, including 18/36/96.
    for size in (18,36,MAX_POOL_CLUBS,MAX_POOL_CLUBS+1):
        large=copy.deepcopy(before)
        large['clubs']=[dict(before['clubs'][0],key='99:%d'%(100+k),pool_id=100+k,
                             name='Named %d'%k,native_name='NAMED %d'%k) for k in range(size)]
        a,b,rep=plan(leagues,cal,large,{99:'XXX'},research_rows={('_x',2):mv(2)})
        if size<=MAX_POOL_CLUBS:
            assert rep[0][2]=='PLANNED' and len(b['countries'][0]['pyramids'][0]['pool_keys'])==size
        else:
            assert rep[0][2]=='CONFLICT' and a==cal and b==large
    print('PASS pools real identities only / native segmented pools / no invented clubs / no admin flags / idempotent binding / existing limits')


if __name__ == '__main__':
    selftest()
    lg, cal, bp, codes, rows = load()
    from roster_dependencies import NativeRosters
    _, _, rep = plan(lg, cal, bp, codes, rows, ROOT / 'docs/competition_research',
                     native_index=NativeRosters(BASE.parent))
    from collections import Counter
    print('POOLS', dict(Counter(r[2] for r in rep)))
    for r in rep[:60]:
        print('  %-40s R=%s %s %s' % r)
