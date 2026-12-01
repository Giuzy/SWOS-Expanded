#!/usr/bin/env python3
"""Roster packets from the player research, and their verified publication.

Input (read only): SWOS_Roster_Research/results_2627/import_candidates/extras/*.json
(name groups per club, produced by AVVIA_RICERCA_GIOCATORI.bat).

Each name group becomes a 'player' packet. The research statuses are NOT
verification: NOMINAL_CANDIDATE / CURRENT_SQUAD_REVIEW / IDENTITY_REVIEW map
to '?' (identity) and the position candidate to 'P' (ROLE_CANDIDATE) or '?'.
Only a player packet whose identity, club, name, position and shirt are all V
(a reviewed join written by the research/verification step under
docs/competition_research/packets/2627/players/) is turned into a proof for
SWOS_Roster_Research/verified_extra_batch.plan, the existing reviewed EXTRA
planner (person, club, season and senior registration checks, duplicate and
homonym guards, packed-pool name guard). Nothing else is ever imported.
No skill is written or invented: EXTRA skills stay those of the planner (0).
"""
import json
import sys
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
CANDIDATES = ROOT / 'SWOS_Roster_Research/results_2627/import_candidates/extras'
VERIFIED = ROOT / 'docs/competition_research/packets/2627/players'
sys.path.insert(0, str(HERE))
import packets  # noqa: E402

STATE_IDENTITY = {'NOMINAL_CANDIDATE': '?', 'CURRENT_SQUAD_REVIEW': '?', 'IDENTITY_REVIEW': '?'}
STATE_POSITION = {'ROLE_CANDIDATE': 'P', 'GROUP_ONLY': '?', 'IDENTITY_REVIEW': '?'}


def candidate_packets(country=None):
    """Research name groups -> player packets (never V)."""
    out = []
    for path in sorted(CANDIDATES.glob('*.json')) if CANDIDATES.is_dir() else []:
        doc = json.loads(path.read_text(encoding='utf-8'))
        if country and doc.get('country') != country:
            continue
        for club in doc.get('clubs', []):
            for g in club.get('groups') or []:
                srcs = [{'url': o.get('evidence'), 'ref': '%s:%s' % (o.get('source'), o.get('sourceId'))}
                        for o in g.get('observations', []) if o.get('evidence')]
                pos = g.get('positionCandidate') or {}
                out.append({'schema': packets.SCHEMA, 'domain': 'player', 'world': '2627', 'season': '2026-27',
                            'identity': {'key': 'cand:%s:%s' % (club.get('clubKey'), g.get('normalizedName')),
                                         'name': g.get('name'), 'birthDate': '?', 'nationality': '?'},
                            'fields': {'name': {'state': 'P', 'value': g.get('name'), 'sources': srcs},
                                       'identity': {'state': STATE_IDENTITY.get(g.get('status'), '?')},
                                       'club': {'state': '?', 'value': club.get('clubKey'), 'sources': srcs},
                                       'position': {'state': STATE_POSITION.get(pos.get('status'), '?'),
                                                    'value': pos.get('swosCode'), 'sources': srcs}},
                            'provenance': {'producer': 'import_candidates/' + path.name},
                            '_country': doc.get('country'), '_status': g.get('status')})
    return out


PROOF_FIELDS = ('clubKey', 'clubId', 'source', 'sourceId', 'candidateName', 'fullName', 'gameName', 'fifa',
                'position', 'shirt', 'cutoff', 'identityEvidence', 'membershipEvidence', 'sources')


def verified_proofs(match):
    """Reviewed player packets (all required fields V) -> planner proofs."""
    proofs, rejected = [], []
    ok, bad = packets.load_dir(VERIFIED) if VERIFIED.is_dir() else ([], [])
    rejected += ['%s: %s' % (p.name, e) for p, e in bad]
    for path, p in ok:
        st = packets.field_status(p)
        if p['domain'] != 'player' or p['world'] != '2627':
            continue
        if not match(world='2627', country=p['identity'].get('nationality'), confederation=None,
                     key=p['identity']['key'], name=p['identity']['name']):
            continue
        need = ('identity', 'club', 'name', 'position', 'shirt')
        if any(st.get(k) != 'PUBLISHABLE' for k in need):
            rejected.append('%s: %s' % (path.name, ', '.join('%s=%s' % (k, st.get(k)) for k in need)))
            continue
        proof = {}
        for k in need:
            v = p['fields'][k]['value']
            if isinstance(v, dict):
                proof.update(v)
        proof['sources'] = sorted({s.get('url') for k in need for s in p['fields'][k]['sources'] if s.get('url')})
        miss = [k for k in PROOF_FIELDS if k not in proof]
        if miss:
            rejected.append('%s: proof incomplete (%s)' % (path.name, ', '.join(miss)))
            continue
        proofs.append(proof)
    return proofs, rejected


def report(match, apply):
    lines = []
    cands = [p for p in candidate_packets() if match(world='2627', country=p['_country'], confederation=None,
                                                      key=p['identity']['key'], name=p['identity']['name'])]
    st = Counter(p['_status'] for p in cands)
    lines.append('ROSE candidati dalla ricerca=%d (%s); nessuno è V: restano candidati, non importati'
                 % (len(cands), ', '.join('%s=%d' % kv for kv in sorted(st.items()))))
    proofs, rejected = verified_proofs(match)
    for r in rejected[:30]:
        lines.append('ROSE non pubblicabile ' + r)
    if not proofs:
        lines.append('RESULT ROSE | giocatori verificati=0 | pubblicati=0 | motivo: nessun pacchetto giocatore con identità, club, nome, ruolo e numero tutti V')
        return lines
    sys.path.insert(0, str(ROOT / 'SWOS_Roster_Research'))
    import verified_extra_batch as veb
    docs, outcomes = veb.prepare(ROOT, proofs)
    lines.append('ROSE piano EXTRA: file=%d esiti=%s' % (len(docs), json.dumps(outcomes, ensure_ascii=False)[:800]))
    written = 0
    if apply:
        import publish_files
        written = publish_files.publish(docs)
    lines.append('RESULT ROSE | giocatori verificati=%d | file EXTRA scritti=%d' % (len(proofs), written))
    return lines


def selftest():
    ps = candidate_packets()
    for p in ps[:50]:
        q = {k: v for k, v in p.items() if not k.startswith('_')}
        packets.validate(q)
        assert all(f['state'] != 'V' for f in q['fields'].values()), 'research candidate promoted to V'
    print('PASS rosters candidates=%d none promoted to V' % len(ps))


if __name__ == '__main__':
    selftest()
