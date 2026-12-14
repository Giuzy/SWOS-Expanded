"""Project reviewed native league exchanges into the annual candidate only.

No new runtime membership writer, inferred promotions, or active-world changes.
Cross-family/pool moves, new identities, non-rename lifecycle changes and changed division
sizes require the existing K/C compiler and an explicit full cutoff review.
"""
from collections import Counter
from copy import deepcopy
import json
from pathlib import Path

from annual_clubs import project, replay
from annual_registration import read_decisions
from season_config import installed_year
from native_roster_scope import raw_key, active_rows


def stage(root, year, inventory, teams, extras, manifest, output, extra_output):
    base_year = installed_year(root)
    if year <= base_year:raise ValueError('annual membership must follow active cutoff')
    editions = {y: read_decisions(root, y) for y in range(2027, year + 1)}
    review = replay(year, editions.__getitem__)
    if review['state'] == 'BLOCKED':
        raise ValueError('annual club transition history blocked')
    history = [(y, item) for y, docs in editions.items() if y > base_year for item in project(y, docs)['ready']]
    if not history:
        return []
    lifecycle = [(y, item) for y, item in history if item['field'] == 'clubLifecycle']
    if any(item['decision']['kind'] != 'RENAME' for _, item in lifecycle):
        raise ValueError('club lifecycle requires reviewed native K/C publication')
    moves = [(y, item) for y, item in history if item['field'] == 'leagueTransitions']
    previous = {item['decision']['club']['clubKey'] for y, item in moves if y < year}
    current = {item['decision']['club']['clubKey'] for y, item in moves if y == year}
    if previous - current:
        raise ValueError('missing current reviewed movement for prior native membership change')
    # Existing CE IDs, never a provider/name-to-league guess.
    from squad_limit_profile import league_id
    from native_clubs import ascii_upper
    leagues = json.loads((Path(root)/'data_json/worlds/2627/competitions/leagues.json').read_text(encoding='utf-8-sig'))
    families, selectors = {}, {}
    for row in leagues['leagues']:
        c = row['comp']
        if c['type'] != 0:
            continue
        family = c['team_number'], c['comp_id']
        if family in families:
            raise ValueError('duplicate native league family')
        families[family] = row['divisions']
        for d in range(len(row['divisions'])):
            ident = str(league_id((*family, d)))
            if ident in selectors:
                raise ValueError('duplicate native competition identity')
            selectors[ident] = (*family, d)
    parents = {e['number']: e.get('country', e['number']) for e in manifest.get('files', [])}
    skipped = active_rows(teams, extras, manifest)
    owners = {r['uuid']: (f, r) for f, doc in teams.items() for r in doc['teams']
              if raw_key(r) not in skipped and r['uuid'] in inventory['clubs']}
    membership = {uid: row['team'].get('league') for uid, (_, row) in owners.items()}
    labels = {uid: row['team']['team_name'] for uid, (_, row) in owners.items()}
    renamed = set()
    # Use the existing native packed-name codec, not a second alias registry.
    for _, item in lifecycle:
        r = item['decision']; before, after = r['before'][0], r['after'][0]
        uid = before['clubKey']; c = inventory['clubs'].get(uid, {})
        old, new = ascii_upper(before['name'], 16), ascii_upper(after['name'], 16)
        if (uid not in owners or c.get('country') != item['country'] or
                c.get('bindingState') != 'ACTIVE_NATIVE' or
                c.get('stableClub') != raw_key(owners[uid][1]) or
                not old or not new or ascii_upper(labels[uid], 16) != old):
            raise ValueError('rename requires exact continuing native identity and prior name: '+uid)
        labels[uid] = new; renamed.add(uid)
    touched = set()
    def check_sizes():
        # Do not silently change division sizes or assume a missing exchange partner.
        for country, comp in touched:
            counts = Counter(membership[uid] for uid, (_, row) in owners.items()
                             if parents.get(row['team']['country_number'], row['team']['country_number']) == country)
            before = Counter(row['team'].get('league') for _, row in owners.values()
                             if parents.get(row['team']['country_number'], row['team']['country_number']) == country)
            for d, division in enumerate(families[(country, comp)]):
                if before[d] != division['teams'] or counts[d] != division['teams']:
                    raise ValueError('native division size mismatch; full reviewed K/C membership required')
    for y in range(base_year+1, year+1):
        for edition, item in moves:
            if edition != y:
                continue
            r = item['decision']; uid = r['club']['clubKey']
            a, b = selectors.get(r['from']['competitionId']), selectors.get(r['to']['competitionId'])
            c = inventory['clubs'].get(uid, {})
            if not a or not b or a[:2] != b[:2] or uid not in owners or c.get('country') != item['country'] or c.get('bindingState') != 'ACTIVE_NATIVE':
                raise ValueError('movement requires exact existing same-family native club and league IDs')
            _, row = owners[uid]; head = row['team']; f = head['country_number']
            if c['stableClub'] != raw_key(row) or parents.get(f, f) != a[0] or membership[uid] != a[2]:
                raise ValueError('native origin membership mismatch: '+uid)
            membership[uid] = b[2]; touched.add(a[:2])
        check_sizes()
    for uid in sorted(current | previous | renamed):
        file, old = owners[uid]
        if membership[uid] == old['team'].get('league') and labels[uid] == old['team']['team_name']:
            continue
        doc = output.setdefault(file, deepcopy(teams[file]))
        row = next(r for r in doc['teams'] if r['uuid'] == uid and raw_key(r) == raw_key(old))
        row['team']['league'] = membership[uid]
        if uid in renamed:
            row['team']['team_name'] = labels[uid]
            if file in extras or file in extra_output:
                xd = extra_output.get(file, extras.get(file))
                match = [r for r in xd['teams'] if r['uuid'] == uid and raw_key(r) == raw_key(old)]
                if len(match) > 1:
                    raise ValueError('duplicate EXTRA rename identity')
                if match:
                    xd = extra_output.setdefault(file, deepcopy(xd))
                    xr = next(r for r in xd['teams'] if r['uuid'] == uid and raw_key(r) == raw_key(old))
                    xr['team']['team_name'] = labels[uid]
    return [dict(researchYear=y, **item) for y, item in history]
