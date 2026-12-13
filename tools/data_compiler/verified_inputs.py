"""Merge only explicitly reviewed native packet fields; never certify observations."""
from copy import deepcopy
from pathlib import Path

SEASON = '2026-27'


def combine(records):
    """Same stable key, scope and identity; conflicting V values block the whole key."""
    groups = {}
    for origin, packet in records:
        ident = packet['identity']
        key = (packet['world'], packet['season'], packet['domain'], ident['key'])
        groups.setdefault(key, []).append((origin, packet))
    ok, bad = [], []
    for key, items in groups.items():
        origin, first = items[0]
        merged = deepcopy(first)
        try:
            for _, packet in items:
                if packet['identity'] != first['identity']:
                    raise ValueError('conflicting identity')
                for flag in ('homonym', 'distinctName', 'declaredNative'):
                    if packet.get(flag) != first.get(flag):
                        raise ValueError('conflicting binding flag ' + flag)
                for name, field in packet['fields'].items():
                    if field['state'] == 'V':
                        if field.get('value') is None or field.get('unmapped') or not field.get('sources') or any(
                            not isinstance(s, dict) or not any(isinstance(s.get(k), str) and s[k].strip() for k in ('url', 'ref'))
                            for s in field['sources']):
                            raise ValueError('invalid V evidence ' + name)
                    old = merged['fields'].get(name)
                    if old is None or old['state'] != 'V' and field['state'] == 'V':
                        merged['fields'][name] = deepcopy(field)
                    elif old['state'] == field['state'] == 'V':
                        if old['value'] != field['value']:
                            raise ValueError('conflicting V values ' + name)
                        for source in field['sources']:
                            if source not in old['sources']:
                                old['sources'].append(deepcopy(source))
                    elif old['state'] != 'V' and old != field:
                        merged['fields'][name] = {'state': '?', 'unmapped': ['unresolved source disagreement']}
            ok.append((origin, merged))
        except ValueError as exc:
            bad.append((origin, '%s: %s' % (key[-1], exc)))
    return ok, bad


def load(root, domain, *, countries=None):
    """Existing packet directory plus explicit nativeImportPackets in the existing country dossier.

    This is an optional normalized input, not a second store or automatic V promotion.
    Missing dossier is normal. Legacy packets and original facts remain untouched.
    """
    import packets
    import country_data
    root = Path(root)
    if domain not in ('club', 'player'):
        raise ValueError('native packet domain required')
    directory = root / 'docs/competition_research/packets/2627' / (domain + 's')
    records, bad = packets.load_dir(directory) if directory.is_dir() else ([], [])
    records = [(p, d) for p, d in records if d['domain'] == domain and d['world'] == '2627' and d['season'] == SEASON
               and (countries is None or d['identity'].get('country') is None or d['identity']['country'] in countries)]
    dossiers = root / country_data.ROSTER / 'competition_candidates'
    for path in sorted(dossiers.glob('*.json')):
        cc = path.stem
        if countries is not None and cc not in countries:
            continue
        try:
            section = country_data.read_section(root, cc, '2627', 'dossier')['data'] or {}
            embedded = section.get('nativeImportPackets', [])
            if not isinstance(embedded, list):
                raise ValueError('nativeImportPackets must be a list')
            valid = []
            for p in embedded:
                if not isinstance(p, dict):
                    raise ValueError('invalid nativeImportPackets member')
                if p.get('domain') != domain:
                    continue
                packets.validate(p)
                if p['world'] != '2627' or p['season'] != SEASON or p['identity'].get('country') != cc:
                    raise ValueError('embedded packet scope mismatch')
                if p.get('declaredNative'):
                    raise ValueError('embedded packet cannot bypass native identity checks')
                valid.append((path, p))
            records.extend(valid)
        except (ValueError, KeyError, TypeError, OSError) as exc:
            bad.append((path, str(exc)))
    merged, conflicts = combine(records)
    return merged, bad + conflicts


def proof_values(packet, required):
    """No last-field-wins proof assembly. Return only non-conflicting verified values."""
    import packets
    status = packets.field_status(packet)
    if any(status.get(k) != 'PUBLISHABLE' for k in required):
        raise ValueError('required fields: ' + ', '.join('%s=%s' % (k, status.get(k)) for k in required))
    proof, urls = {}, set()
    for k in required:
        field = packet['fields'][k]
        value = field['value']
        if isinstance(value, dict):
            for name, v in value.items():
                if name in proof and proof[name] != v:
                    raise ValueError('conflicting proof field ' + name)
                proof[name] = deepcopy(v)
        urls.update(s['url'] for s in field['sources'] if isinstance(s.get('url'), str) and s['url'].startswith('https://'))
    if not urls:
        raise ValueError('missing HTTPS proof sources')
    proof['sources'] = sorted(urls)
    return proof


def selftest():
    def packet(fields):
        return {'world':'2627','season':SEASON,'domain':'player','identity':{'key':'P1'},'fields':fields}
    def v(value, ref='a'):
        return {'state':'V','value':value,'sources':[{'ref':ref}]}
    a = packet({'name':v('One'), 'club':{'state':'P','value':'X'}})
    b = packet({'club':v('X'), 'name':v('One','b')})
    got, bad = combine([('a',a),('b',b)])
    assert not bad and got[0][1]['fields']['club']['state']=='V'
    assert len(got[0][1]['fields']['name']['sources'])==2 and len(a['fields']['name']['sources'])==1
    assert combine([('a',a),('b',packet({'name':v('Other')}))])[1]
    assert combine([('a',packet({'name':{'state':'V','value':'One','sources':[{}]}}))])[1]
    assert combine([('a',packet({'name':dict(v('One'),unmapped=['missing'])}))])[1]
    assert combine([('a',a),('b',dict(b,identity={'key':'P1','other':'X'}))])[1]
    print('PASS verified input merge / source guard / conflict / no mutation')


if __name__ == '__main__':
    selftest()
