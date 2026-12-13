"""Read native roster scope from the existing 2627 registration and aliases.
Never allocate identities or rewrite alias copies. Raw club keys use ordinal+1.
"""


def raw_key(row):
    t = row['team']
    return '%d:%d' % (t['country_number'], t['team_ordinal'] + 1)


def active_rows(team_docs, extra_docs, manifest):
    """Return alias-source raw keys which are retained only as historical copies.
    Any unregistered duplicate, wrong UUID or cyclic alias is an error.
    """
    teams = {}
    for file, doc in team_docs.items():
        for row in doc['teams']:
            if 80 <= row['team']['country_number'] <= 85:
                continue
            k = raw_key(row)
            if k in teams:
                raise ValueError('duplicate raw club key: ' + k)
            teams[k] = (file, row['uuid'])
    aliases = {}
    for a in (manifest or {}).get('aliases', []):
        if a['from'] in aliases:
            raise ValueError('duplicate alias source: ' + a['from'])
        aliases[a['from']] = a['to']
    skipped = set()
    for src in aliases:
        dst, visited = src, set()
        while dst in aliases:
            if dst in visited:
                raise ValueError('native alias cycle: ' + dst)
            visited.add(dst)
            dst = aliases[dst]
        if src in teams:
            if dst not in teams or teams[src][1] != teams[dst][1]:
                raise ValueError('native alias identity mismatch: ' + src)
            skipped.add(src)
    owners = {}
    for key, (file, uid) in teams.items():
        if key in skipped:
            continue
        if uid in owners:
            raise ValueError('unregistered duplicate club UUID: ' + uid)
        owners[uid] = (file, key)
    for file, doc in extra_docs.items():
        for row in doc['teams']:
            key = raw_key(row)
            if key in skipped and teams.get(key) != (file, row['uuid']):
                raise ValueError('alias overlay identity mismatch: ' + key)
    return skipped


def national_scope(records, manifest):
    """211 FIFA nationalities occupy a sparse native 0..223 table, not 0..213."""
    national, associations, used = {}, {}, set()
    for r in records:
        fifa, code = r['fifa'], r['expanded']['nationality']
        if fifa in national or type(code) is not int or not 0 <= code < 224 or code in used:
            raise ValueError('invalid nationality mapping')
        national[fifa] = code
        used.add(code)
        raw_file = r.get('source', {}).get('team_file')
        if raw_file is not None and raw_file != 255:
            associations.setdefault(raw_file, set()).add(fifa)
    files = (manifest or {}).get('files', [])
    # Root associations first, segments second, independent of manifest order.
    for e in files:
        if e.get('fifa'):
            if e['fifa'] not in national:
                raise ValueError('unknown manifest FIFA association')
            previous = associations.setdefault(e['number'], {e['fifa']})
            if previous != {e['fifa']}:
                raise ValueError('conflicting association for native file')
    for e in files:
        n, country = e['number'], e.get('country', e['number'])
        if n == country or len(associations.get(country, set())) != 1:
            continue
        codes = associations[country]
        if associations.setdefault(n, set(codes)) != codes:
            raise ValueError('conflicting segment association')
    return national, associations


def selftest():
    def row(country, ordinal, uid):
        return {'uuid': uid, 'team': {'country_number': country, 'team_ordinal': ordinal}}
    old, new = row(187, 44, 'same'), row(99, 9, 'same')
    teams = {'GUESTS.json': {'teams': [old]}, 'CAM.json': {'teams': [new]}}
    extras = {'GUESTS.json': {'teams': [old]}, 'CAM.json': {'teams': [new]}}
    manifest = {'aliases': [{'from': '187:45', 'to': '99:10'}],
                'files': [{'number': 100, 'country': 99}, {'number': 99, 'fifa': 'CAM'}]}
    assert active_rows(teams, extras, manifest) == {'187:45'}
    records = [{'fifa': 'CAM', 'expanded': {'nationality': 201}, 'source': {'team_file': 255}},
               {'fifa': 'AIA', 'expanded': {'nationality': 223}, 'source': {'team_file': 255}}]
    nat, assoc = national_scope(records, manifest)
    assert nat == {'CAM': 201, 'AIA': 223} and assoc == {99: {'CAM'}, 100: {'CAM'}}
    def fails(fn, *args):
        try:
            fn(*args)
        except ValueError:
            return
        raise AssertionError('invalid binding accepted')
    fails(active_rows, teams, extras, {})
    fails(active_rows, teams, extras, {'aliases': [{'from': '187:45', 'to': '99:10'}, {'from': '99:10', 'to': '187:45'}]})
    fails(active_rows, teams, {'GUESTS.json': {'teams': [row(187, 44, 'other')]}}, manifest)
    fails(national_scope, records + [{'fifa': 'XXX', 'expanded': {'nationality': 224}}], {})
    print('PASS native alias scope, duplicate/cycle guard, sparse nationality and segment binding')


if __name__ == '__main__':
    selftest()
