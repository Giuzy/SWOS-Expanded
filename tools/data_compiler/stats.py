#!/usr/bin/env python3
"""EA FC26/FC27 statistics -> standard 'stats' packets (NO skill conversion).

Input (read only): SWOS_Roster_Research/ea_local/stats.sqlite3 (AVVIA_RICERCA_GENERALE.bat, choice 4),
whose snapshots are verified by hash/row count/digest (completed_snapshots).

Per EA record: identity (playerKey ea:<edition>:<id>, source EA, edition),
normalized attributes (integers), overall, position, and the snapshot digest
as provenance. Then a CONSERVATIVE identity link to SWOS 2627 players:
same normalized full name AND same normalized club name AND a unique
candidate on both sides -> LINK_CANDIDATE (state P: needs review, never
applied). Men's senior football only (EA gender field).

The EA -> SWOS conversion algorithm is SUSPENDED by user decision (01/12/2026):
only the universal-scale principle is approved. This module writes nothing
into teams/EXTRA and never touches SWOS skills.
"""
import json
import re
import sqlite3
import sys
import unicodedata
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DB = ROOT / 'SWOS_Roster_Research/ea_local/stats.sqlite3'
TEAMS = ROOT / 'data_json/worlds/2627/teams'
OUT = ROOT / 'SWOS_Roster_Research/ea_local/packets'
ATTRS = ('attacking_crossing', 'attacking_finishing', 'attacking_heading_accuracy', 'attacking_short_passing',
         'attacking_volleys', 'defending_awareness', 'defending_sliding_tackle', 'defending_standing_tackle',
         'goalkeeping_diving', 'goalkeeping_handling', 'goalkeeping_kicking', 'goalkeeping_positioning',
         'goalkeeping_reflexes', 'mentality_aggression', 'mentality_composure', 'mentality_interceptions',
         'mentality_penalties', 'mentality_positioning', 'mentality_vision', 'movement_acceleration',
         'movement_agility', 'movement_balance', 'movement_reactions', 'movement_sprint_speed', 'power_jumping',
         'power_long_shots', 'power_shot_power', 'power_stamina', 'power_strength', 'skill_ball_control',
         'skill_curve', 'skill_dribbling', 'skill_fk_accuracy', 'skill_long_passing', 'pace', 'shooting',
         'passing', 'dribbling', 'defending', 'physicality')


def norm(s):
    s = unicodedata.normalize('NFKD', str(s or '')).casefold()
    return ''.join(c for c in s if c.isalnum())


def to_int(v):
    try:
        n = int(str(v).strip())
    except ValueError:
        return None
    return n if 0 <= n <= 99 else None


def read_snapshots(con, sources, snapshot_digest):
    """Reuse the collector's exact count/digest witness in a read transaction."""
    marks = {e: {'sourceHash':h,'rows':n,'digest':d}
             for e,h,n,d in con.execute('select edition,source_hash,row_count,digest from completed_snapshots')}
    editions={e for e, in con.execute('select distinct edition from players')}
    rows=[];snaps={};issues=[]
    for e in sorted(editions | marks.keys()):
        mark=marks.get(e)
        if mark is None:
            issues.append(e+': snapshot non completato')
            continue
        if e not in sources or mark['sourceHash']!=sources[e][1]:
            issues.append(e+': hash fonte non riconosciuto')
            continue
        if (mark['rows'],mark['digest'])!=snapshot_digest(con,e):
            issues.append(e+': conteggio/digest snapshot non coerenti')
            continue
        snaps[e]=mark
        rows.extend((e,i,json.loads(p)) for i,p in con.execute(
            'select id,payload from players where edition=? order by id',(e,)))
    return rows,snaps,issues


def ea_records():
    if not DB.is_file():
        return [], {}
    sys.path.insert(0,str(ROOT/'SWOS_Roster_Research'))
    from collect_ea import SOURCES, snapshot_digest
    con=sqlite3.connect(DB.resolve().as_uri()+'?mode=ro',uri=True)
    try:
        con.execute('PRAGMA query_only=ON')
        con.execute('BEGIN')
        rows,snaps,issues=read_snapshots(con,SOURCES,snapshot_digest)
        for issue in issues:
            print('STATS SNAPSHOT ESCLUSO: '+issue,flush=True)
        return rows,snaps
    finally:
        con.close()


def packet(edition, pid, rec, snap):
    attrs = {k: to_int(rec.get(k)) for k in ATTRS}
    bad = [k for k, v in attrs.items() if v is None]
    src = [{'ref': 'EA %s snapshot digest %s' % (edition, snap['digest'][:16])}]
    return {'schema': 'swos-packet-1', 'domain': 'stats', 'world': '2627', 'season': '2026-27',
            'identity': {'playerKey': 'ea:%s:%s' % (edition, pid), 'source': 'EA', 'edition': edition,
                         'name': rec.get('name'), 'club': rec.get('club'), 'nationality': rec.get('nationality'),
                         'birthDate': rec.get('birthdate')},
            'fields': {'edition': {'state': 'V', 'value': edition, 'sources': src},
                       'attributes': {'state': 'V' if not bad else 'P', 'value': attrs, 'sources': src},
                       'overall': {'state': 'V' if to_int(rec.get('overall_rating')) is not None else '?',
                                   'value': to_int(rec.get('overall_rating')), 'sources': src},
                       'position': {'state': 'V' if rec.get('position') else '?', 'value': rec.get('position'),
                                    'sources': src}},
            'provenance': {'producer': 'tools/data_compiler/stats.py', 'snapshot': snap}}


def swos_index():
    """Active TEAM/EXTRA slots; association, never nationality of the player."""
    sys.path.insert(0,str(ROOT/'SWOS_Roster_Research'))
    from collect_names import existing_index
    from collect_ea import native_slots
    from native_roster_scope import national_scope
    records=json.loads((ROOT/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json').read_text(encoding='utf-8-sig'))['records']
    manifest=json.loads((ROOT/'data_json/worlds/2627/competitions/team_files.json').read_text(encoding='utf-8-sig'))
    _,assoc=national_scope(records,manifest)
    active={}
    club_names=defaultdict(set)
    for group in existing_index(ROOT).values():
        for row in group.values():
            uid=row.get('uuid')
            if not uid:continue
            countries=assoc.get(row['country'],set())
            country=next(iter(countries)) if len(countries)==1 else None
            if uid in active:raise ValueError('Duplicate active EA club identity '+uid)
            active[uid]=country
            club_names[norm(row['name'])].add(uid)
    idx=defaultdict(list)
    for (clubkey,slot),names in native_slots(ROOT).items():
        if clubkey in active:
            idx[names].append((active[clubkey],clubkey,slot))
    return idx,{name:active[next(iter(keys))] for name,keys in club_names.items() if len(keys)==1}


def select_records(men,idx,club_countries,match):
    """Scope only uniquely identified club labels or unique nominal player links.
    Unbound observations remain in the global view, not in an invented country.
    """
    ea_keys=Counter((e,norm(r.get('name')),norm(r.get('club'))) for e,i,r in men)
    for e,i,r in men:
        k=(norm(r.get('name')),norm(r.get('club')))
        hits=idx.get(k,[])
        link=len(hits)==1 and ea_keys[(e,*k)]==1
        country=hits[0][0] if link else club_countries.get(k[1])
        if match(world='2627',country=country,confederation=None,key='ea:%s:%s'%(e,i),name=r.get('name')):
            yield e,i,r,link,country


def report(match):
    rows, snaps = ea_records()
    if not rows:
        return ['RESULT STATS | nessuno snapshot EA locale verificato; controllare eventuali esclusioni nel log']
    men = [(e, i, r) for e, i, r in rows if 'women' not in str(r.get('gender', '')).casefold()]
    idx,club_countries = swos_index()
    links,states=Counter(),Counter()
    unscoped=0
    selected=list(select_records(men,idx,club_countries,match))
    for e,i,r,link,country in selected:
        p=packet(e,i,r,snaps[e])
        states[p['fields']['attributes']['state']]+=1
        if link:links[e]+=1
        if country is None:unscoped+=1
    lines = ['STATS snapshot EA verificati (globali): ' + ', '.join('%s=%d righe (digest %s)' % (e,s['rows'],s['digest'][:12]) for e,s in sorted(snaps.items())),
             'STATS osservazioni maschili selezionate=%d attributi V fonte=%d P=%d senza associazione certa=%d' %
             (len(selected),states['V'],states['P'],unscoped),
             'STATS collegamenti candidati a giocatori TEAM/EXTRA (nome+club identici, unici): ' +
             ', '.join('%s=%d'%kv for kv in sorted(links.items()))+' -> stato P, da rivedere',
             'RESULT STATS | conversione EA->SWOS SOSPESA (decisione utente): nessuna abilità scritta']
    return lines


def selftest():
    rec = {'name': 'A B', 'club': 'C', 'gender': "Men's Football", 'overall_rating': '80', 'position': 'ST',
           **{k: '50' for k in ATTRS}}
    p = packet('fc27', 1, rec, {'digest': '0' * 64})
    assert p['fields']['attributes']['state'] == 'V' and p['fields']['attributes']['value']['pace'] == 50
    rec['pace'] = 'x'
    assert packet('fc27', 1, rec, {'digest': '0' * 64})['fields']['attributes']['state'] == 'P'
    # Country filters use active club association, not player nationality.
    sample=[('fc27','1',{'name':'A','club':'C','nationality':'Other'}),
            ('fc27','2',{'name':'B','club':'D'}),('fc27','3',{'name':'X','club':'Unknown'})]
    chosen=list(select_records(sample,{('a','c'):[('PAR','u','p')]},{'c':'PAR','d':'URU'},
                                lambda **kw:kw['country']=='PAR'))
    assert len(chosen)==1 and chosen[0][1]=='1' and chosen[0][3]
    assert len(list(select_records(sample,{}, {},lambda **kw:True)))==3
    con=sqlite3.connect(':memory:')
    try:
        con.executescript('CREATE TABLE players(edition TEXT,id TEXT,payload TEXT); CREATE TABLE completed_snapshots(edition TEXT,source_hash TEXT,row_count INTEGER,digest TEXT);')
        con.executemany('INSERT INTO players VALUES(?,?,?)',[('fc27','1','{}'),('fc26','2','{}'),('bad','3','{}')])
        con.executemany('INSERT INTO completed_snapshots VALUES(?,?,?,?)',[('fc27','h',1,'digest'),('bad','h',2,'bad')])
        rs,marks,issues=read_snapshots(con,{'fc27':('', 'h'),'bad':('', 'h')},lambda db,e:(1,'digest'))
        assert len(rs)==1 and set(marks)=={'fc27'} and len(issues)==2
    finally:con.close()
    print('PASS stats packets, snapshot guard and association scope (no conversion)')


if __name__ == '__main__':
    selftest()
