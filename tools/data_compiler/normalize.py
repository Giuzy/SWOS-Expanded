#!/usr/bin/env python3
"""Universal normalization of research already collected (read only, nothing duplicated).

Research left competition data in several structures of the matrix row. This module
reads them where they are and presents them in the compiler's vocabulary, ONE generic
adapter per STRUCTURE (never per country or competition):

  ceDefinitionCompilerInput   already normalized: passed through
  cupResearchInput            single cup / tournament research card (phases, rules, calendar, entrants)
  calendarCompilerInput, sportCompilerInput, familyCompilerInput
                              league route: consumed by definition_preview/definition_publish
  pilotResearchAudit(s)      reviewed audit adapter: safe CE subset + explicit unmapped fields

Rules: nothing is invented; a value is only copied or computed by a fixed rule from
the structure (weekday of a verified date, month-day of a verified date). Whatever the
CE cannot execute exactly is listed in `unmapped` with the missing generic mechanism,
and the packet field is CAPPED at P (never published, never silently approximated).
States are those of the row (operationalFields / verification); a cap only lowers.
"""
import datetime
import json
import re
from pathlib import Path

LEAGUES = Path(__file__).resolve().parents[2] / 'data_json/worlds/2627/competitions/leagues.json'

LEAGUE_STRUCTURES = ('calendarCompilerInput', 'sportCompilerInput', 'familyCompilerInput',
                     'pilotResearchAudit', 'pilotResearchAudits')
DAYS = ('MON', 'TUE', 'WED', 'THU', 'FRI', 'SAT', 'SUN')


def md(date):
    return date[5:7] + '-' + date[8:10]


def weekdays(dates):
    return ','.join(sorted({DAYS[datetime.date.fromisoformat(d).weekday()] for d in dates}, key=DAYS.index))


ROOT = Path(__file__).resolve().parents[2]


def _native_keys(c, root=None):
    """Derive CE one-based slots from a unique UUID in a 2627 native file.

    Research stableClub labels can be zero-based; never reinterpret them as
    CE slots. Duplicate UUIDs/ordinals and foreign files are not bindings.
    """
    path = c.get('nativeDbPath')
    if not isinstance(path, str) or not path:
        return {}
    root = Path(root or ROOT).resolve()
    base = (root / 'data_json/worlds/2627/teams').resolve()
    try:
        target = (root / path).resolve()
        if not base.is_relative_to(root) or target.parent != base or target.suffix != '.json':
            return {}
        d = json.loads(target.read_text(encoding='utf-8-sig'))
        country = d['country']
        if type(country) is not int or not 0 <= country <= 255:
            return {}
        result, slots = {}, set()
        for row in d['teams']:
            uid, team = row['uuid'], row['team']
            ordinal = team['team_ordinal']
            if (not isinstance(uid, str) or not uid or uid in result or type(ordinal) is not int
                    or not 0 <= ordinal < 256 or ordinal in slots or team.get('country_number', country) != country):
                return {}
            slots.add(ordinal)
            result[uid] = '%d:%d' % (country, ordinal + 1)
        return result
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        return {}


def _clubs(struct, root=None):
    """CE key of every participant uuid named anywhere in the structure (uuid + stableClub pairs say WHICH clubs;
    the key itself comes from the native file)."""
    seen = set()

    def walk(o):
        if isinstance(o, dict):
            if o.get('uuid') and o.get('stableClub'):
                seen.add(o['uuid'])
            for v in o.values():
                walk(v)
        elif isinstance(o, list):
            for v in o:
                walk(v)
    walk(struct)
    nk = _native_keys(struct, root)
    return {u: nk[u] for u in seen if u in nk}


def _group_map(c):
    """uuid -> group number from the card's observed group template (the CE keeps a club's group for later
    editions); the clubs entering later are placed by the card's own per-group seed candidate."""
    ge = c.get('groupEvidence') or {}
    gm = {}
    for g in ge.get('groups') or []:
        for cl in g.get('clubs') or []:
            if cl.get('uuid'):
                gm[cl['uuid']] = g.get('group')
        sc = g.get('r2SeedCandidate')
        if isinstance(sc, dict) and sc.get('uuid'):
            gm[sc['uuid']] = g.get('group')
    return gm


def _phase_pairing(ph, groups_ok, late_ok):
    """(pairing, node extras, unmet). Each rule is mapped only when the card says it in the words of a
    CE mechanism: 'host drawn' / 'home leg order' -> higher_home 1; 'draw position lower hosts' ->
    host_rule SECOND_DRAWN_HOSTS; 'seeded club hosts' (clubs entering that phase) -> LATE_ENTRANT_HOSTS;
    a draw restricted to the card's fixed groups -> draw_within_groups."""
    text = (ph.get('draw') or '').lower()
    unmet, extra = [], {}
    if ph.get('groups') and ph.get('groupSize'):
        if groups_ok:
            extra['draw_within_groups'] = True
            extra['draw_groups'] = ph['groups']   # later editions: generated geographically from verified positions
        else:
            unmet.append('draw restricted to groups but the card does not place every club in a group')
    if 'host drawn' in text or 'home leg order' in text:
        extra['higher_home'] = 1
    elif 'lower hosts' in text and 'position' in text:
        extra['higher_home'] = 1
        extra['host_rule'] = {'type': 'SECOND_DRAWN_HOSTS'}
    elif 'seeded club hosts' in text and late_ok and ph.get('newEntrants'):
        extra['higher_home'] = 1
        extra['host_rule'] = {'type': 'LATE_ENTRANT_HOSTS'}
    elif 'host' in text:
        unmet.append('host rule not expressible by a CE mechanism: ' + text[:60])
    return ('BRACKET' if 'bracket' in text else 'DRAW'), extra, unmet


def _next_entrants(c, n_participants, late_phase):
    """Later editions of a cup open to the clubs of native league divisions ("All admitted ... clubs"):
    the clubs that are MEMBERS of those divisions in the same season (promotion/relegation already
    applied by the CE). Seeds entering a later round, when the card names them as the cup winner plus
    one runner-up per division, come first (join_phase), only if still members, never twice.
    Only when the divisions' sizes sum to the verified participant count. Returns (list, unmapped)."""
    sel = c.get('nativeLeagueSelector') or {}
    if not (str(c.get('entryRule', '')).lower().startswith('all admitted') and sel.get('divisions') and n_participants):
        return None, []
    try:
        lg = [x for x in json.loads(LEAGUES.read_text(encoding='utf-8'))['leagues']
              if x['comp']['team_number'] == sel['country'] and x['comp']['comp_id'] == sel['compId']][0]
        sizes = [lg['divisions'][d]['teams'] for d in sel['divisions']]
    except (OSError, ValueError, KeyError, IndexError):
        return None, []
    if sum(sizes) != n_participants:
        return None, []
    leagues = [{'country': sel['country'], 'comp_id': sel['compId'], 'division': d} for d in sel['divisions']]
    out, unmapped = [], []
    ny = (c.get('qualification') or {}).get('nextYear') or {}
    if late_phase is not None and c.get('lateEntrantsFrom'):
        link = c['lateEntrantsFrom']
        count = link.get('expectedCount')
        if (type(count) is int and 0 < count <= n_participants and
                isinstance(link.get('competitionRef'), str) and
                c['phases'][late_phase].get('newEntrants') == count):
            out.append({'source': 'LEAGUE_MEMBERS', 'competition_ref': link['competitionRef'],
                        'expected_count': count, 'join_phase': late_phase,
                        'only_members_of': leagues, 'skip_qualified': True})
        else:
            unmapped.append('exact late entrant source identity or count pending in the research')
    elif late_phase is not None:
        slots = ny.get('otherSerieCSlots') or []
        if (str(ny.get('default', '')).lower().startswith('cup winner') and len(slots) == len(leagues) and
                'runners-up' in str(ny.get('otherEntry', '')).lower()):
            out.append({'source': 'CUP_WINNER', 'competition': 'SELF', 'join_phase': late_phase,
                        'only_members_of': leagues, 'skip_qualified': True})
            for lgx in leagues:
                out.append({'source': 'LEAGUE_RANK', 'league': lgx, 'from': 2, 'to': 2, 'join_phase': late_phase,
                            'only_members_of': leagues, 'skip_qualified': True})
            if ny.get('runnerUpReplacement') or ny.get('replacement'):
                unmapped.append('replacement of an ineligible seed (best eligible club of the national playoff '
                                'second round) needs the league playoff graph: not expressible yet')
        else:
            unmapped.append('late entrants of later editions are not described as cup winner + one runner-up per division')
    for lgx in leagues:
        out.append({'source': 'LEAGUE_MEMBERS', 'league': lgx, 'skip_qualified': True})
    return out, unmapped


def cup_phase_match(legs, rule):
    """Normalize only explicitly documented KO deciders; no implicit shootout."""
    m, gaps = {'legs': legs}, []
    if not isinstance(rule, dict):
        return m, ['invalid phase match rules']
    # With exactly two ordinary legs, one win each or two draws is the only
    # points tie; aggregate goal difference then decides identically to CE.
    derived = {}
    if 'tieBreak' in rule:
        if legs == 2 and rule['tieBreak'] == ['MATCH_POINTS', 'AGGREGATE_GOAL_DIFF', 'EXTRA_TIME', 'PENALTIES']:
            derived = {'extraTime': True, 'penalties': True}
        else:
            gaps.append('unmapped phase tie-break sequence')
    for key, dst in (('extraTime', 'extra_time'), ('penalties', 'penalties'), ('awayGoals', 'away_goals')):
        if key == 'awayGoals' and legs == 1:
            if key in rule and rule[key] is not False:
                gaps.append('away goals in single-leg phase')
            continue
        value = rule.get(key, derived.get(key))
        if type(value) is not bool or (key in derived and derived[key] != value):
            gaps.append('missing, invalid or conflicting phase rule: ' + key)
        else:
            m[dst] = int(value)
    if 'extraTimeMinutes' in rule and (rule['extraTimeMinutes'] != [15, 15] or m.get('extra_time') != 1):
        gaps.append('extra-time duration not equivalent to OG 15+15')
    if m.get('penalties') == 0:
        gaps.append('knockout without terminal penalties needs explicit supported decider')
    for key in sorted(set(rule) - {'extraTime', 'penalties', 'awayGoals', 'tieBreak', 'extraTimeMinutes'} - MATCH_LIMIT_METADATA):
        gaps.append('unmapped phase rule: ' + key)
    return m, gaps


def _cup(c, root=None):
    out, unmapped, sources = {}, {}, []
    for k, v in (c.get('sources') or {}).items():
        if isinstance(v, str) and v.startswith('http'):
            sources.append({'url': v, 'ref': k})
    mr = c.get('matchRules') or {}
    phases, cal_phases, un = [], {}, []
    gmap = _group_map(c)
    uu0 = c.get('participantUuids') or []
    groups_ok = bool(uu0) and all(u in gmap for u in uu0)
    late = [(i, ph.get('newEntrants')) for i, ph in enumerate(c.get('phases') or []) if ph.get('newEntrants')]
    seeds0 = [x.get('uuid') for x in c.get('initialSeeds') or []]
    late_ok = (len(late) == 1 and len(seeds0) == late[0][1] and set(seeds0) <= set(uu0) and
               (c.get('phases') or [{}])[0].get('entrants') == len(uu0) - late[0][1])
    for i, ph in enumerate(c.get('phases') or []):
        legs = ph.get('legs')
        if legs not in (1, 2):
            un.append('phase %s: legs %r' % (ph.get('phase'), legs))
            continue
        rule = mr.get('singleLeg' if legs == 1 else 'twoLeg', {})
        m, issues = cup_phase_match(legs, rule)
        if issues:
            unmapped.setdefault('regulation', []).extend('phase %s: %s' % (ph.get('phase'), issue) for issue in issues)
        pairing, extra, unmet = _phase_pairing(ph, groups_ok, late_ok)
        un += ['phase %s: %s' % (ph.get('phase'), u) for u in unmet]
        phases.append(dict({'kind': 'KNOCKOUT', 'pairing': pairing, 'match': m}, **extra))
        dates = ph.get('dates') or []
        win = ph.get('publishedWindow')
        if dates:
            # Later editions are planned inside a window and a short window with one weekday misses that
            # weekday in some years. GAME_TEMPLATE window = reference days +-3 (united with the published window),
            # same weekdays; the first edition keeps its exact days (first_edition_days).
            lo = datetime.date.fromisoformat(min(dates)) - datetime.timedelta(days=3)
            hi = datetime.date.fromisoformat(max(dates)) + datetime.timedelta(days=3)
            if win:
                lo = min(lo, datetime.date.fromisoformat(win[0]))
                hi = max(hi, datetime.date.fromisoformat(win[1]))
            win = [lo.isoformat(), hi.isoformat()]
        if dates and win:
            cal_phases[str(len(phases) - 1)] = {
                'window': {'first': md(win[0]), 'last': md(win[1]), 'weekdays': weekdays(dates)},
                'first_edition_days': list(dates)}
        else:
            un.append('phase %s: no verified date' % ph.get('phase'))
    if phases:
        out['format'] = {'phases': phases}
    total = sum((p.get('ties') or 0) * (p.get('legs') or 0) for p in c.get('phases') or [])
    if c.get('totalMatches') is not None and total != c.get('totalMatches'):
        un.append('totalMatches %s differs from ties x legs of the phases (%d)' % (c.get('totalMatches'), total))
    if un:
        unmapped['format'] = un
    if cal_phases and len(cal_phases) == len(phases):
        cal = {'phases': cal_phases}
        tmpl = (c.get('calendar') or {}).get('seasonChangeTemplate')
        if tmpl and re.fullmatch(r'\d\d-\d\d', tmpl):
            cal['expiry'] = {'date': tmpl, 'year_offset': 1}
        out['calendar'] = cal
    clubs = _clubs(c, root)
    uu = c.get('participantUuids') or []
    seeds = seeds0
    join = {}
    if late:
        # clubs entering after the first phase: only mapped when the card names exactly that many
        # seeds for the single later entry phase (CE: first_edition.entrants[].join_phase, 0-based)
        if late_ok:
            join = {u: late[0][0] for u in seeds}
        else:
            unmapped['participants'] = ['entrants joining later phases %s cannot be tied to named clubs' % late]
    if uu and len(set(uu)) == len(uu) and all(u in clubs for u in uu) and len(uu) == c.get('participants') and 'participants' not in unmapped:
        out['participants'] = {'first_edition': {
            'year': int(str(c.get('edition', '2026'))[:4]),
            'entrants': [dict({'club': clubs[u], 'source': 'VERIFIED'},
                              **({'join_phase': join[u]} if u in join else {}),
                              **({'group': gmap[u]} if groups_ok and isinstance(gmap.get(u), int) and 1 <= gmap[u] <= 16 else {}))
                         for u in uu]}}
    elif uu and 'participants' not in unmapped:
        unmapped['participants'] = ['duplicate participant UUIDs or wrong count' if len(set(uu)) != len(uu) or len(uu) != c.get('participants') else
                                    '%d of %d participant uuids lack a native club key' % (sum(1 for u in uu if u not in clubs), len(uu))]
    nxt, nxt_un = _next_entrants(c, len(uu), late[0][0] if late_ok else None)
    if nxt and 'participants' in out:
        out['participants']['next_entrants'] = nxt
    if nxt_un:
        unmapped.setdefault('participants', []).extend(nxt_un)
    match, gaps = match_limit_values({k: v for k, v in mr.items() if k not in ('singleLeg', 'twoLeg', 'unusedSubsCarryIntoET')},
                                    required=('bench', 'subs', 'windows'))
    if 'unusedSubsCarryIntoET' in mr and (mr['unusedSubsCarryIntoET'] is not True or not match.get('windows')):
        gaps.append('unused substitutions carry rule not equivalent to OG cumulative ET allowance')
    if gaps:
        unmapped.setdefault('regulation', []).extend(gaps)
    if match:
        match['discipline'] = 1
        match['provenance'] = 'VERIFIED'   # CE vocabulary VERIFIED|GAME_TEMPLATE|OG_NATIVE; the packet state still gates publication
        out['regulation'] = {'match': match}
    q = c.get('qualification') or {}
    if q:
        unmapped['qualification'] = ['routes %s -> %s: CE route not implemented (%s)' % (
            (q.get('sameYear') or {}).get('destination'), (q.get('nextYear') or {}).get('destination'),
            (q.get('status') or '')[:60])]
    sel = c.get('nativeLeagueSelector') or {}
    if c.get('displayName') and sel.get('country') is not None and phases:
        kinds = {p['kind'] for p in phases}
        out['identity'] = {'name': c['displayName'].upper(), 'country': sel['country'],
                           'type': 1 if kinds == {'KNOCKOUT'} else 2}
    return out, unmapped, sources


def embedded_definitions(row):
    """Complete CE definitions that a family structure carries as a component of the family (e.g. a
    national playoff of parallel divisions): any `familyCompilerInput.fields.<name>.definition` with an id
    and phases. One generic reader for every family field, never per competition."""
    fam = row.get('familyCompilerInput') or {}
    out = []
    for name, val in (fam.get('fields') or {}).items():
        d = val.get('definition') if isinstance(val, dict) else None
        if isinstance(d, dict) and isinstance(d.get('phases'), list) and type(d.get('id')) is int:
            out.append({'field': name, 'definition': d, 'extra': {k: v for k, v in val.items() if k != 'definition'},
                        'state': (fam.get('verification') or {}).get(name, '?'),
                        'sources': [{'url': u, 'ref': k} for k, u in (fam.get('sources') or {}).items()
                                    if isinstance(u, str) and u.startswith('http')]})
    return out


def embedded_fields(emb):
    """-> (fields {name: {state,value,sources,unmapped?}}) for a packet of the embedded definition.
    The phase `window` objects are split into the calendar field; windows with null values = no verified
    dates = calendar '?' (nothing invented). The state of every field is the family field's own."""
    d, st, src = emb['definition'], emb['state'], emb['sources']
    phases, cal, dated = [], {}, True
    for i, ph in enumerate(d['phases']):
        ph = dict(ph)
        entry = {}
        w = ph.pop('window', None)
        if isinstance(w, dict) and all(w.get(k) is not None for k in ('first', 'last', 'weekdays')):
            entry['window'] = w
        rel = ph.pop('after_phase_end', None)       # days after the real end of an earlier phase (CE: nrel)
        if isinstance(rel, dict) and type(rel.get('phase')) is int and 0 <= rel['phase'] < i and                 isinstance(rel.get('days'), list) and rel['days'] and all(type(x) is int for x in rel['days']):
            entry['after_phase_end'] = rel
        fe = ph.pop('first_edition_days', None)
        if fe and 'window' in entry:
            entry['first_edition_days'] = fe
        if entry.get('window') or entry.get('after_phase_end'):
            cal[str(i)] = entry
        else:
            dated = False
        phases.append(ph)
    fmt = {'phases': phases}
    if 'ranked_playoff' in d:
        fmt['ranked_playoff'] = d['ranked_playoff']
    f = {'identity': {'state': st, 'value': {k: d[k] for k in ('id', 'name', 'country', 'type') if k in d}, 'sources': src},
         'format': {'state': st, 'value': fmt, 'sources': src}}
    if 'first_edition' in d:
        f['participants'] = {'state': st, 'value': {'first_edition': d['first_edition']}, 'sources': src}
    if isinstance(d.get('match'), dict) and d['match'].get('provenance'):
        f['regulation'] = {'state': st, 'value': {'match': d['match']}, 'sources': src}
    else:   # the CE refuses a definition whose match rules have no provenance: it must come from research
        f['regulation'] = {'state': '?', 'unmapped': ['match rules (bench, subs, provenance) pending in the research']}
    if dated and cal:
        f['calendar'] = {'state': st, 'value': {'phases': cal}, 'sources': src}
    else:
        f['calendar'] = {'state': '?', 'unmapped': ['no verified window for %d of %d phases (dates pending in the research)' % (
            len(d['phases']) - len(cal), len(d['phases']))]}
    return f


def _seeded_cup(c):
    """Generic fixed access-list graph. Accept only the explicit researched
    seed order, links and dates; a candidate is never promoted by this adapter."""
    out, unmapped = {}, {}
    sources = c.get('sources') or []
    sources = [{'url': x['url'], 'ref': x.get('description', '')} for x in sources
               if isinstance(x, dict) and str(x.get('url', '')).startswith('http')]
    try:
        db = c['nativeDb']
        nk = _native_keys({'nativeDbPath': db['path']})
        entries = sorted(c['participants'], key=lambda x: x['seed'])
        n = len(entries)
        if not 2 <= n <= 128 or [x['seed'] for x in entries] != list(range(1, n + 1)):
            raise ValueError('non-contiguous entry seeds')
        if len({x['uuid'] for x in entries}) != n or any(nk.get(x['uuid']) != x['ceKey'] for x in entries):
            raise ValueError('native UUID/slot mismatch')
        country = int(c['country'])
        if any(not x['ceKey'].startswith(str(country) + ':') for x in entries):
            raise ValueError('foreign or mismatched native identity')
        out['identity'] = {'name': c['displayName'].upper(), 'country': country, 'type': 1}
        out['participants'] = {'first_edition': {'year': int(c['edition'][:4]),
            'entrants': [{'club': x['ceKey'], 'source': 'VERIFIED', 'join_phase': x['joinPhase']} for x in entries]}}
        if c.get('nextEntrants'):
            out['participants']['next_entrants'] = c['nextEntrants']
        else:
            unmapped['participants'] = ['verified successor access list and replacement rules pending in the research']
        graph = c.get('phaseGraph') or []
        research_phases = c.get('phases') or []
        if not graph or len(graph) != len(research_phases):
            raise ValueError('complete explicit phase graph pending in the research')
        used_seeds = {}
        phases, cal = [], {}
        total = 0
        for i, (g, ph) in enumerate(zip(graph, research_phases)):
            ties = g['ties']
            legs = ph['legs']
            if not 1 <= len(ties) <= 64 or len(ties) != ph['ties'] or legs not in (1, 2):
                raise ValueError('invalid phase cardinality')
            prev = len(graph[i-1]['ties']) if i else 0
            used_winners = set()
            for tie in ties:
                for side in ('home', 'away'):
                    v = tie[side]
                    if set(v) == {'entry_seed'}:
                        seed = v['entry_seed']
                        if type(seed) is not int or not 1 <= seed <= n or seed in used_seeds:
                            raise ValueError('invalid or repeated entry seed')
                        used_seeds[seed] = i
                    elif set(v) == {'winner'}:
                        pp, tt = v['winner']
                        if not i or pp != i-1 or type(tt) is not int or not 1 <= tt <= prev or tt in used_winners:
                            raise ValueError('invalid or repeated preceding-round winner')
                        used_winners.add(tt)
                    else:
                        raise ValueError('unknown graph selector')
            if used_winners != set(range(1, prev + 1)):
                raise ValueError('missing preceding-round winner')
            if ph.get('participants') != 2 * len(ties):
                raise ValueError('phase participant count mismatch')
            p = {'kind': 'KNOCKOUT', 'pairing': 'SOURCES', 'higher_home': g['higherHome'],
                 'ties': ties, 'match': g['match']}
            if g.get('hostRule'):
                p['host_rule'] = g['hostRule']
            if g.get('hostDraw'):
                p['host_draw'] = True
            if p['match'].get('legs') != legs:
                raise ValueError('match leg mismatch')
            phases.append(p)
            total += len(ties) * legs
            dates = ph.get('dates') or []
            if not dates:
                raise ValueError('phase dates pending in the research')
            lo = datetime.date.fromisoformat(min(dates)) - datetime.timedelta(days=3)
            hi = datetime.date.fromisoformat(max(dates)) + datetime.timedelta(days=3)
            cal[str(i)] = {'window': {'first': md(lo.isoformat()), 'last': md(hi.isoformat()), 'weekdays': weekdays(dates)}}
            td = g.get('firstEditionTieDays')
            if td:
                if len(td) != len(ties) * legs or any(x not in dates for x in td):
                    raise ValueError('tie date count or window mismatch')
                cal[str(i)]['first_edition_tie_days'] = td
        if (used_seeds != {x['seed']: x['joinPhase'] for x in entries} or
                len(graph[-1]['ties']) != 1 or total != c['totalMatches']):
            raise ValueError('entry phase, final or total match mismatch')
        out['format'] = {'seeded_bracket': True, 'phases': phases}
        out['calendar'] = {'phases': cal}
        if c.get('expiry'):
            out['calendar']['expiry'] = c['expiry']
        else:
            unmapped['calendar'] = ['edition renewal template pending in the research']
        if c.get('ceMatchRules'):
            out['regulation'] = {'match': c['ceMatchRules']}
        else:
            unmapped['regulation'] = ['complete CE match regulation pending in the research']
    except (ValueError, KeyError, TypeError, IndexError) as exc:
        unmapped.setdefault('format', []).append('seed graph: %s (pending in the research)' % exc)
    verification = c.get('verification') or {}
    for key in ('identity', 'participants', 'format', 'calendar', 'regulation'):
        if verification.get(key) != 'V':
            unmapped.setdefault(key, []).append('seeded cup card %s not V (pending in the research)' % key)
    if verification.get('qualification') not in ('V', 'NA'):
        unmapped.setdefault('qualification', []).append('outgoing qualification routes pending in the research')
    return out, unmapped, sources



def _audit_urls(obj, out=None):
    """Collect only literal source URLs from reviewed audit provenance."""
    out = out if out is not None else set()
    if isinstance(obj, dict):
        for value in obj.values():
            _audit_urls(value, out)
    elif isinstance(obj, list):
        for value in obj:
            _audit_urls(value, out)
    elif isinstance(obj, str) and obj.startswith(('https://', 'http://')) and not any(c.isspace() for c in obj):
        out.add(obj)
    return out


MATCH_LIMIT_ALIASES = {'bench': ('bench', 'benchMaximum'), 'subs': ('subs', 'ordinarySubs', 'substitutions'),
                       'windows': ('windows', 'ordinaryWindows'),
                       'et_extra_subs': ('et_extra_subs', 'extraTimeAdditionalSub', 'extraTimeAdditionalSubs'),
                       'et_extra_windows': ('et_extra_windows', 'extraTimeAdditionalWindow', 'extraTimeAdditionalWindows'),
                       'halftime_free': ('halftime_free', 'halfTimeFree', 'halftimeFree')}
MATCH_LIMIT_METADATA = {'articles', 'pdfPages', 'sources', 'ruleSource'}
REGULATION_METADATA = {'match', 'sources', 'ruleSource', 'status'}


def match_limit_values(match, *, required=(), combined=True):
    """One typed reader for audit and direct CE limit aliases; no defaults."""
    values, gaps = {}, []
    if not isinstance(match, dict):
        return values, ['invalid match-rule structure']
    recognized = {key for names in MATCH_LIMIT_ALIASES.values() for key in names}
    for key, names in MATCH_LIMIT_ALIASES.items():
        observed = []
        for name in names:
            if name not in match:
                continue
            v = match[name]
            if key == 'halftime_free':
                valid = type(v) is bool if name in ('halfTimeFree', 'halftimeFree') else type(v) is int and v in (0, 1)
            else:
                valid = type(v) is int and 0 <= v <= (15 if key == 'bench' else 255)
            observed.append(int(v) if valid else None)
        if not observed:
            if key in required:
                gaps.append('missing exact match limit: ' + key)
            continue
        if None in observed or len(set(observed)) != 1:
            gaps.append('invalid or conflicting match limit: ' + key)
            continue
        values[key] = observed[0]
    if 'matchSquadMaximum' in match:
        size = match['matchSquadMaximum']
        if type(size) is not int or 'bench' not in values or size != 11 + values['bench']:
            gaps.append('match squad maximum not equivalent to 11 plus bench')
    for key in sorted(set(match) - recognized - MATCH_LIMIT_METADATA - {'matchSquadMaximum'}):
        gaps.append('unmapped match rule: ' + key)
    if combined:
        gaps.extend(match_limit_invariants(values))
    return values, gaps


def match_limit_invariants(values):
    gaps = []
    bench, subs, windows = (values.get(k) for k in ('bench', 'subs', 'windows'))
    if bench is not None and subs is not None and subs + values.get('et_extra_subs', 0) > bench:
        gaps.append('substitutions including ET exceed bench')
    if windows is not None and subs is not None and windows > subs:
        gaps.append('ordinary windows exceed substitutions')
    if windows == 0 and (values.get('halftime_free') or values.get('et_extra_windows')):
        gaps.append('half-time or ET window rule requires ordinary window limit')
    if windows is None and (values.get('halftime_free') or values.get('et_extra_windows')):
        gaps.append('missing ordinary window limit for half-time or ET window rule')
    if (bench is None or subs is None) and values.get('et_extra_subs'):
        gaps.append('missing ordinary bench/substitution limit for ET substitutions')
    return gaps


def _reviewed_audits(audits, field_states=None):
    """Normalize safe, directly supported facts from reviewed competition audits.

    This is an evidence adapter, not a competition-definition publisher:
    no numeric CE identity, native participant keys, inferred phase graph,
    full calendar, movement route or qualification route is manufactured.
    """
    if isinstance(audits, dict):
        audits = [audits]
    if not isinstance(audits, list) or not audits or any(not isinstance(a, dict) for a in audits):
        raise ValueError('reviewed audit payload missing or invalid')
    identities = {(a.get('world'), a.get('country'), a.get('season'),
                   a.get('category'), a.get('name')) for a in audits}
    if len(identities) != 1 or None in next(iter(identities)):
        raise ValueError('reviewed audit identity mismatch')
    audit = audits[0]
    values, unmapped, research = {}, {}, {}
    sources = sorted(_audit_urls(audits))
    source_refs = [{'url': u, 'ref': 'pilotResearchAudit:' + str(audit.get('name') or '')}
                   for u in sources]
    states = field_states if field_states is not None else (audit.get('fields') or {})
    source_states = {k:audit.get('fields',{}).get(k,'?') for k in states}

    # Preserve the reviewed structures in a field-addressable research view.
    # These are not CE values where native IDs or exact executable rules are absent.
    for field in ('participants', 'format', 'regulation', 'movement', 'qualification',
                  'roundDates', 'competitionDays', 'july1', 'evolution', 'seasonChange'):
        value = audit.get(field)
        if isinstance(value, (dict, list, str, int, float, bool)):
            research[field] = json.loads(json.dumps(value, ensure_ascii=False))
        state = source_states.get(field, audit.get('fields',{}).get(field,'?'))
        if state not in ('V', 'NA'):
            unmapped.setdefault(field, []).append('evidenza revisionata ' + str(state) +
                                                  ': non certificabile come valore CE completo')
        elif states.get(field,'?') not in ('V','NA'):
            unmapped.setdefault(field, []).append('evidenza fonte '+state+'; contratto operativo non ancora verificato')

    # Exact existing CE match fields, not phase-dependent approximations.
    regulation = audit.get('regulation') or {}
    match = regulation.get('match', {}) if isinstance(regulation, dict) else {}
    normalized_match, gaps = match_limit_values(match, required=('bench', 'subs', 'windows'))
    if isinstance(regulation, dict):
        for key in sorted(set(regulation) - REGULATION_METADATA):
            gaps.append('unmapped regulation rule: ' + key)
    elif regulation:
        gaps.append('unmapped regulation structure')
    if normalized_match:
        values['regulation'] = {'match': normalized_match}
        if states.get('regulation') != 'V':
            gaps.append('match override normalized only partially; source state prevents automatic publication')
    if gaps:
        unmapped.setdefault('regulation', []).extend(gaps)

    if audit.get('country') and not isinstance(audit.get('ceCountry'), int):
        unmapped.setdefault('identity', []).append(
            'codice paese CE numerico e ID/slot nativo non derivabili dal codice ISO della ricerca')
    participants = audit.get('participants') or {}
    if isinstance(participants, list):                 # a plain list of names: evidence, not a verified registration
        participants = {}
        unmapped.setdefault('participants', []).append('elenco di nomi: non sono binding UUID/slot nativi CE')
    if participants and not participants.get('nativeRegistrationVerified', False):
        unmapped.setdefault('participants', []).append(
            'nomi e ID delle fonti non sono binding UUID/slot nativi CE')
    fmt = audit.get('format') or {}
    if fmt and not isinstance(fmt, dict):               # a text description: evidence, no stage structure
        unmapped.setdefault('format', []).append('formato scritto a testo: struttura di fase CE non dimostrata')
        fmt = {}
    if fmt:
        if fmt.get('stage2') or fmt.get('stages'):
            unmapped.setdefault('format', []).append(
                'fasi/split conservati come evidenza; grafo delle fasi, trasferimenti e passaggi non tutti normalizzati')
        else:
            unmapped.setdefault('format', []).append(
                'formato conservato come evidenza; struttura di fase CE non dimostrata')
    if audit.get('roundDates') or audit.get('competitionDays'):
        unmapped.setdefault('calendar', []).append(
            'date/campioni conservati; calendario completo di tutte le fasi e data di rinnovo non certificati')
    if audit.get('movement'):
        unmapped.setdefault('movement', []).append(
            'condizioni/licenze/playoff non convertiti in un grafo di movimento CE verificato')
    if audit.get('qualification'):
        unmapped.setdefault('qualification', []).append(
            'destinazioni e criteri di accesso non convertiti in collegamenti CE verificati')

    # Multiple audit records for one identity are never silently resolved by choosing one.
    if len(audits) > 1:
        for field in ('participants', 'format', 'regulation', 'movement', 'qualification',
                      'roundDates', 'competitionDays', 'july1', 'evolution', 'seasonChange'):
            vals = [a.get(field) for a in audits]
            if any(v != vals[0] for v in vals[1:]):
                values.pop(field, None)
                unmapped.setdefault(field, []).append(
                    'audit multipli con contenuti discordanti: riconciliazione esplicita necessaria')
        regs = [a.get('regulation') for a in audits]
        if any(x != regs[0] for x in regs[1:]):
            values.pop('regulation', None)
            unmapped.setdefault('regulation', []).append(
                'regole di gara discordanti fra audit: nessuna scelta automatica')

    return {'values': values, 'sources': source_refs, 'unmapped': unmapped,
            'research': research, 'structures': ['pilotResearchAudits'],
            'league': all(a.get('category') == 'LEAGUE_DIVISION' for a in audits)}



def derive(row):
    """-> values/sources/unmapped/research/structures/league; values only where safely mappable."""
    if row.get('ceDefinitionCompilerInput'):
        r = row['ceDefinitionCompilerInput']
        return {'values': {k: v for k, v in r.items() if k != 'sources'}, 'sources': r.get('sources') or [],
                'unmapped': {}, 'research': {}, 'structures': ['ceDefinitionCompilerInput'], 'league': False}
    st = [k for k in LEAGUE_STRUCTURES if k in row]
    if row.get('seededCupResearchInput'):
        vals, un, src = _seeded_cup(row['seededCupResearchInput'])
        return {'values': vals, 'sources': src, 'unmapped': un, 'research': {}, 'structures': ['seededCupResearchInput'], 'league': False}
    if row.get('cupResearchInput'):
        vals, un, src = _cup(row['cupResearchInput'])
        return {'values': vals, 'sources': src, 'unmapped': un, 'research': {}, 'structures': ['cupResearchInput'] + st,
                'league': False}
    if row.get('pilotResearchAudits') or row.get('pilotResearchAudit'):
        return _reviewed_audits(row.get('pilotResearchAudits') or row.get('pilotResearchAudit'),
                                row.get('operationalFields', row.get('fields')))
    return {'values': {}, 'sources': [], 'unmapped': {}, 'research': {}, 'structures': st, 'league': bool(st)}


def selftest():
    import tempfile
    temp = tempfile.TemporaryDirectory()
    root = Path(temp.name)
    tf = root / 'data_json/worlds/2627/teams/native.json'
    tf.parent.mkdir(parents=True)
    tf.write_text(json.dumps({'country': 20, 'teams': [{'uuid': 'a', 'team': {'team_ordinal': 0}}, {'uuid': 'b', 'team': {'team_ordinal': 1}}]}), encoding='utf-8')
    NATIVE_FIXTURE = tf.relative_to(root).as_posix()
    c = {'phases': [{'phase': 'R1', 'legs': 1, 'ties': 1, 'dates': ['2026-08-16'],
                     'publishedWindow': ['2026-08-14', '2026-08-16'], 'draw': 'open draw'},
                    {'phase': 'F', 'legs': 2, 'ties': 1, 'dates': ['2027-03-17', '2027-03-31']}],
         'totalMatches': 3, 'matchRules': {'singleLeg': {'extraTime': False, 'penalties': True},
                                           'twoLeg': {'awayGoals': False, 'extraTime': True, 'penalties': True}, 'bench': 7, 'substitutions': 5,
                                           'windows': 3, 'halfTimeFree': True},
         'participantUuids': ['a', 'b'], 'participants': 2, 'edition': '2026/27', 'displayName': 'Test Cup',
         'nativeLeagueSelector': {'country': 20}, 'calendar': {'seasonChangeTemplate': '08-13'},
         'nativeDbPath': NATIVE_FIXTURE,
         'initialSeeds': [{'uuid': 'a', 'stableClub': '20:1'}, {'uuid': 'b', 'stableClub': '20:2'}],
         'sources': {'x': 'https://example.org'}}
    v, un, src = _cup(c, root)
    assert v['format']['phases'][0] == {'kind': 'KNOCKOUT', 'pairing': 'DRAW',
                                        'match': {'legs': 1, 'extra_time': 0, 'penalties': 1}}
    c['phases'][0]['draw'] = 'open draw and host drawn'
    assert _cup(c, root)[0]['format']['phases'][0]['higher_home'] == 1
    assert v['calendar']['phases']['1']['window'] == {'first': '03-14', 'last': '04-03', 'weekdays': 'WED'}
    assert v['participants']['first_edition']['entrants'][0]['club'] == '20:1' and 'format' not in un
    assert v['identity']['type'] == 1 and src[0]['ref'] == 'x'
    assert v['regulation']['match']['halftime_free'] == 1 and 'regulation' not in un
    rule = {'tieBreak': ['MATCH_POINTS', 'AGGREGATE_GOAL_DIFF', 'EXTRA_TIME', 'PENALTIES'],
            'awayGoals': False, 'extraTimeMinutes': [15, 15]}
    assert cup_phase_match(2, rule) == ({'legs':2, 'extra_time':1, 'penalties':1, 'away_goals':0}, [])
    for broken_rule in (dict(rule, penalties=False), dict(rule, extraTimeMinutes=[10,10]),
                        dict(rule, replay=True), {'awayGoals':False}, dict(rule, tieBreak=['DRAW'])):
        assert cup_phase_match(2, broken_rule)[1]
    assert cup_phase_match(1, {'extraTime':False,'penalties':False})[1]
    from copy import deepcopy
    carried = deepcopy(c)
    carried['matchRules']['unusedSubsCarryIntoET'] = True
    assert 'regulation' not in _cup(carried, root)[1]
    carried['matchRules']['unusedSubsCarryIntoET'] = False
    assert 'regulation' in _cup(carried, root)[1]

    from copy import deepcopy
    card = deepcopy(c)
    card['matchRules'].update(halftimeFree=True, matchSquadMaximum=18, extraTimeAdditionalSub=1,
                             extraTimeAdditionalWindows=1, articles='18', pdfPages=[4])
    got, gaps, _ = _cup(card, root)
    assert 'regulation' not in gaps and got['regulation']['match']['et_extra_subs'] == 1
    card['matchRules'].update(halftimeFree=False, matchSquadMaximum=19, foreignFieldMax=5)
    _, gaps, _ = _cup(card, root)
    assert {'invalid or conflicting match limit: halftime_free', 'match squad maximum not equivalent to 11 plus bench',
            'unmapped match rule: foreignFieldMax'} <= set(gaps['regulation'])
    c['phases'][0].update(groups=4, groupSize=14, draw='geographic groups; draw position lower hosts')
    v, un, _ = _cup(c, root)
    assert len(un['format']) == 1 and 'groups' in un['format'][0], un   # no group template on the card
    c['groupEvidence'] = {'groups': [{'group': 1, 'clubs': [{'uuid': 'a'}, {'uuid': 'b'}]}]}
    v, un, _ = _cup(c, root)
    ph0 = v['format']['phases'][0]
    assert 'format' not in un and ph0['draw_within_groups'] and ph0['host_rule'] == {'type': 'SECOND_DRAWN_HOSTS'}
    from copy import deepcopy
    broken = deepcopy(c)
    broken['participantUuids'] = ['a', 'a']
    assert 'participants' in _cup(broken, root)[1] and 'participants' not in _cup(broken, root)[0]
    native = json.loads(tf.read_text())
    for key, value in (('uuid', 'a'), ('team_ordinal', 0), ('country_number', 21)):
        wrong = deepcopy(native)
        if key == 'uuid':wrong['teams'][1][key] = value
        else:wrong['teams'][1]['team'][key] = value
        tf.write_text(json.dumps(wrong))
        assert _native_keys(c, root) == {}
    tf.write_text(json.dumps(native))
    outside = root / 'native.json'; outside.write_text(json.dumps(native))
    assert _native_keys({'nativeDbPath':str(outside)}, root) == {}
    assert _native_keys(c, root) == {'a':'20:1','b':'20:2'}
    temp.cleanup()
    audit = {'world':'2627','country':'AAA','season':'2026/27','category':'LEAGUE_DIVISION','name':'Test League',
             'fields':{'identity':'V','participants':'P','format':'P','regulation':'P','roundDates':'P','competitionDays':'P'},
             'participants':{'officialClubCount':4,'sourceIds':['a','b','c','d'],'nativeRegistrationVerified':False},
             'format':{'stage1':{'teams':4,'meetings':2},'stage2':{'teams':2}},
             'regulation':{'match':{'benchMaximum':10,'ordinarySubs':5,'ordinaryWindows':3}},
             'roundDates':{'firstMatch':'2026-08-01'},'sources':{'rules':'https://example.org/rules'}}
    adapted = _reviewed_audits([audit])
    assert adapted['values']['regulation'] == {'match':{'bench':10,'subs':5,'windows':3}}
    assert adapted['unmapped']['participants'] and adapted['unmapped']['format'] and adapted['unmapped']['calendar']
    assert adapted['unmapped']['regulation'] and adapted['sources'][0]['url']=='https://example.org/rules'
    assert not any(k in adapted['values'] for k in ('identity','participants','format','calendar','movement','qualification'))
    # Existing CE numeric fields are safe to normalize, but unrepresented
    # source rules must still cap V. Conditional benches/subs are not aliases.
    audit['fields']['regulation'] = 'V'
    audit['regulation']['match'].update(extraTimeAdditionalSub=1, extraTimeAdditionalWindow=1, halfTimeFree=False)
    got = _reviewed_audits([audit])
    assert got['values']['regulation']['match'] == {'bench':10,'subs':5,'windows':3,'et_extra_subs':1,'et_extra_windows':1,'halftime_free':0}
    assert 'regulation' not in got['unmapped']
    audit['regulation']['match'].update(topFourExtraSub=1, extraTimeBench=12, extraTimeAdditionalSubs=2)
    audit['regulation']['foreignOnPitch'] = 5
    got = _reviewed_audits([audit])
    assert 'et_extra_subs' not in got['values']['regulation']['match']
    assert {'unmapped match rule: topFourExtraSub','unmapped match rule: extraTimeBench',
            'unmapped regulation rule: foreignOnPitch','invalid or conflicting match limit: et_extra_subs'} <= set(got['unmapped']['regulation'])
    audit['regulation'] = {'match':{'benchMaximum':5,'ordinarySubs':5,'ordinaryWindows':6,'extraTimeAdditionalSub':1}}
    got = _reviewed_audits([audit], {})
    assert {'substitutions including ET exceed bench','ordinary windows exceed substitutions'} <= set(got['unmapped']['regulation'])
    assert any('source state' in x for x in got['unmapped']['regulation'])
    print('PASS normalize: one generic adapter per structure, reviewed audit mapped conservatively, unmet mechanisms listed')


if __name__ == '__main__':
    selftest()
