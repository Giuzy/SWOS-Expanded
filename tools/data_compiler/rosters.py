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
from copy import deepcopy
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
CANDIDATES = ROOT / 'SWOS_Roster_Research/results_2627/import_candidates/extras'
VERIFIED = ROOT / 'docs/competition_research/packets/2627/players'
sys.path.insert(0, str(HERE))
import packets  # noqa: E402
import verified_inputs

STATE_IDENTITY = {'NOMINAL_CANDIDATE': '?', 'CURRENT_SQUAD_REVIEW': '?', 'IDENTITY_REVIEW': '?'}
STATE_POSITION = {'ROLE_CANDIDATE': 'P', 'GROUP_ONLY': '?', 'IDENTITY_REVIEW': '?'}


def candidate_profile_fields(group, srcs):
    """Retain exact source profile values independently of other missing fields."""
    p=group.get('profileCandidate') or {}
    fields={}
    if group.get('status')!='IDENTITY_REVIEW':
        if p.get('birthStatus')=='CANDIDATE' and isinstance(p.get('birthDate'),str):
            from datetime import date
            try:valid=date.fromisoformat(p['birthDate']).isoformat()==p['birthDate']
            except ValueError:valid=False
            if valid:fields['birthDate']={'state':'P','value':p['birthDate'],'sources':srcs}
        ns=p.get('nationalityCandidates') or []
        if isinstance(ns,list) and len(ns)==1 and isinstance(ns[0],str) and ns[0].strip():
            fields['nationality']={'state':'P','value':ns[0],'sources':srcs}
    return fields


def candidate_packets(country=None, associations=None):
    """Research name groups -> player packets (never V); optional global club-country audit."""
    out = []
    for path in sorted(CANDIDATES.glob('*.json')) if CANDIDATES.is_dir() else []:
        doc = json.loads(path.read_text(encoding='utf-8-sig'))
        # A renamed or future-world shard is not evidence for this edition.
        if (doc.get('schema')!='SWOS_NOMINAL_EXTRA_CANDIDATES_1' or
                doc.get('country')!=path.stem or doc.get('world','2627')!='2627' or
                type(doc.get('researchYear',2026)) is not int or doc.get('researchYear',2026)!=2026):
            raise ValueError('EXTRA candidate shard scope mismatch: '+str(path))
        if associations is not None:
            for club in doc.get('clubs', []):
                if club.get('groups'):
                    associations.setdefault(club.get('clubKey'), set()).add(doc.get('country'))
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
                                                    'value': pos.get('swosCode'), 'sources': srcs},
                                       **candidate_profile_fields(g,srcs)},
                            'researchEvidence': deepcopy(g),
                            'provenance': {'producer': 'import_candidates/' + path.name},
                            '_country': doc.get('country'), '_clubKey': club.get('clubKey'), '_status': g.get('status')})
    return out


PROOF_FIELDS = ('clubKey', 'source', 'sourceId', 'candidateName', 'fullName', 'gameName', 'fifa',
                'position', 'shirt', 'cutoff', 'identityEvidence', 'membershipEvidence', 'sources')


def verified_proofs(match, club_keys=None, candidates=None, only_player_key=None, country_scope=None, associations=None):
    """Reviewed player packets (all required fields V) -> planner proofs."""
    proofs, rejected = [], []
    if associations is None:
        associations = {}
        if candidates is None or country_scope is not None:
            candidate_packets(country_scope, associations)
        else:
            for c in candidates:
                associations.setdefault(c.get('_clubKey'), set()).add(c.get('_country'))
    ok, bad = verified_inputs.load(ROOT, 'player', countries={country_scope} if country_scope else None)
    rejected += ['%s: %s' % (p.name, e) for p, e in bad
                 if only_player_key is None or e.startswith(only_player_key+':')
                 or e.startswith('GLOBAL_REVIEW_INCOMPLETE:')]
    for path, p in ok:
        if p['domain'] != 'player' or p['world'] != '2627':
            continue
        if only_player_key is not None and p['identity']['key'] != only_player_key:
            continue
        need = ('identity', 'club', 'name', 'position', 'shirt')
        try:
            proof = verified_inputs.proof_values(p, need)
        except ValueError as exc:
            rejected.append('%s: %s' % (path.name, exc))
            continue
        if p['identity'].get('nationality') not in ('?', proof.get('fifa')):
            rejected.append('%s: nationality identity/proof conflict' % path.name)
            continue
        miss = [k for k in PROOF_FIELDS if k not in proof]
        if miss:
            rejected.append('%s: proof incomplete (%s)' % (path.name, ', '.join(miss)))
            continue
        if club_keys is not None and proof['clubKey'] not in club_keys:
            continue
        countries = associations.get(proof['clubKey'], set())
        declared = p['identity'].get('country')
        # Legacy unscoped packets for other states are not gaps of this state.
        if club_keys is None and country_scope and declared is None and country_scope not in countries:
            continue
        if not countries and declared:
            # Consumed candidates may disappear from a new worklist. The
            # planner independently checks the active native association
            # and only accepts a candidate-free already-present source.
            country = declared
        elif len(countries) == 1:
            country = next(iter(countries))
        else:
            rejected.append('%s: candidate club association missing or ambiguous' % path.name)
            continue
        if declared not in (None, country):
            rejected.append('%s: reviewed packet/candidate club country mismatch' % path.name)
            continue
        if club_keys is None and not match(world='2627', country=country, confederation=None,
                                          key=p['identity']['key'], name=p['identity']['name']):
            continue
        proofs.append(dict(proof, _reviewCountry=country))
    return proofs, rejected


def prepare_for_clubs(club_keys, out):
    """Plan verified roster deltas for exact participant club UUIDs; never writes."""
    if not club_keys:
        return {}
    proofs, rejected = verified_proofs(lambda **k: True, club_keys=club_keys)
    out.extend('ROSE CONTESTUALI non pubblicabile ' + r for r in rejected)
    if not proofs:
        out.append('RESULT ROSE CONTESTUALI | club=%d | giocatori V da aggiungere=0' % len(club_keys))
        return {}
    sys.path.insert(0, str(ROOT / 'SWOS_Roster_Research'))
    import verified_extra_batch as veb
    import publish_files
    docs, outcomes = veb.prepare(ROOT, proofs)
    out.extend('ROSE CONTESTUALI %s: %s' % (key, status) for key, status in outcomes)
    out.append('RESULT ROSE CONTESTUALI | club=%d | giocatori V=%d | aggiunte/sostituzioni pianificate=%d | file=%d' %
               (len(club_keys), len(proofs), sum(s in ('APPEND_PREPARED', 'BASE_TEST_REPLACED', 'EXTRA_TEST_REPLACED', 'EXISTING_IDENTITY_BOUND') for _, s in outcomes), len(docs)))
    return {str(k).replace('\\', '/'): publish_files.encode(v) for k, v in docs.items()}


def report(match, apply, audit=None, country_scope=None, years=2):
    guard = None
    if apply:
        import publish_files
        guard = publish_files.snapshot_guard(ROOT, publish_files.CE_READ_SET if country_scope else publish_files.ROSTER_READ_SET)
    lines = []
    associations = {}
    candidates = candidate_packets(country_scope, associations)
    cands = [p for p in candidates if match(world='2627', country=p['_country'], confederation=None,
                                                      key=p['identity']['key'], name=p['identity']['name'])]
    st = Counter(p['_status'] for p in cands)
    known=Counter(name for p in cands for name,f in p['fields'].items() if f.get('value') is not None)
    lines.append('ROSE CAMPI RICONOSCIUTI (non V): '+json.dumps(dict(sorted(known.items())),ensure_ascii=False))
    lines.append('ROSE candidati dalla ricerca=%d (%s); nessuno è V: restano candidati, non importati'
                 % (len(cands), ', '.join('%s=%d' % kv for kv in sorted(st.items()))))
    proofs, rejected = verified_proofs(match, candidates=candidates, country_scope=country_scope, associations=associations)
    if audit is not None:
        audit.extend(rejected)
    for r in rejected[:30]:
        lines.append('ROSE non pubblicabile ' + r)
    if not proofs and audit is not None and cands:
        audit.append('rose: %d gruppi nominali, nessuna prova completa V' % len(cands))
    docs, outcomes = {}, []
    if proofs:
        sys.path.insert(0, str(ROOT / 'SWOS_Roster_Research'))
        import verified_extra_batch as veb
        docs, outcomes = veb.prepare(ROOT, proofs)
    blocked = ['%s: %s' % (key,status) for key,status in outcomes if status not in
               ('APPEND_PREPARED','BASE_TEST_REPLACED','EXTRA_TEST_REPLACED','EXISTING_IDENTITY_BOUND','SOURCE_ALREADY_PRESENT')]
    if audit is not None:
        audit.extend(blocked)
    # Explicit reviewed records take precedence; do not bypass their conflicts
    # via an older approved archive. Exact country selection is required.
    if country_scope and not rejected and not blocked:
        import evidence_publish
        docs, archive_notes = evidence_publish.plan_approved_rosters(ROOT,country_scope,docs)
        lines.extend(archive_notes)
        if audit is not None:
            audit.extend(note for note in archive_notes if note.startswith('BLOCCATA'))
    lines.append('ROSE piano TEAM/EXTRA: file=%d esiti=%s' % (len(docs), json.dumps(outcomes, ensure_ascii=False)[:800]))
    written = 0
    if apply:
        import publish_files
        pool = 'data_json/worlds/2627/competitions/bottom_pools.json'
        if pool in docs:
            import gate
            prefix = 'data_json/worlds/2627/'
            candidate = {k[len(prefix):]:v if isinstance(v,bytes) else publish_files.encode(v) for k,v in docs.items()}
            report = gate.run(candidate, years=years)
            baseline = gate.baseline(years)
            worse = gate.regressions(baseline,report,set(),years) if baseline.get('ok') and report.get('ok') else []
            if not report.get('ok') or not baseline.get('ok') or worse:
                why = str(report.get('error') or baseline.get('error') or worse)
                if audit is not None:
                    audit.append('pool roster gate failed: '+why)
                return lines + ['ROSE NON PUBBLICATE: cancello CE pool ('+why+')']
        written = publish_files.publish(docs, guard=guard)
    counts = Counter(status.split(':',1)[0] for _,status in outcomes)
    lines.append('ROSE ESITI COMPLETI | ' + json.dumps(dict(sorted(counts.items())), ensure_ascii=False))
    lines.append('RESULT ROSE | giocatori verificati=%d | file TEAM/EXTRA scritti=%d' % (len(proofs), written))
    return lines


def selftest():
    group={'status':'NOMINAL_CANDIDATE','profileCandidate':{'birthDate':'2004-07-02',
        'birthStatus':'CANDIDATE','nationalityCandidates':['Paraguay'],'citizenshipCandidates':['Italy']}}
    fields=candidate_profile_fields(group,[{'ref':'source'}])
    assert fields['birthDate']['value']=='2004-07-02' and fields['nationality']['value']=='Paraguay'
    group['status']='IDENTITY_REVIEW'
    assert not candidate_profile_fields(group,[])
    ps = candidate_packets()
    for p in ps[:50]:
        q = {k: v for k, v in p.items() if not k.startswith('_')}
        packets.validate(q)
        assert all(f['state'] != 'V' for f in q['fields'].values()), 'research candidate promoted to V'
    print('PASS rosters candidates=%d none promoted to V' % len(ps))


if __name__ == '__main__':
    selftest()
