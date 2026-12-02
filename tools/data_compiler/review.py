#!/usr/bin/env python3
"""'Rivedi bozze': the user looks at every P (partial/draft) field and, only by answering
yes, turns it into V. Nothing else changes a state. The confirmation is recorded in the
field (confirmedBy/confirmedAt) and the packet is rewritten atomically with a backup."""
import datetime
import json
import os
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import packets  # noqa: E402


def drafts(root):
    out = []
    ok, _ = packets.load_dir(root)
    for path, p in ok:
        for name, f in p['fields'].items():
            if f.get('state') == 'P' and f.get('sources') and 'value' in f:
                out.append((path, p, name, f))
    return out


def summary(v, n=600):
    t = json.dumps(v, ensure_ascii=False)
    return t if len(t) <= n else t[:n] + ' ... (%d caratteri)' % len(t)


def confirm(path, name, now=None):
    """Set one field to V, atomically, keeping a backup of the packet."""
    raw = json.loads(Path(path).read_text(encoding='utf-8'))
    f = raw['fields'][name]
    if f.get('state') != 'P':
        raise ValueError('only a P field can be confirmed')
    f['state'] = 'V'
    f['confirmedBy'] = 'user'
    f['confirmedAt'] = (now or datetime.datetime.now(datetime.timezone.utc)).strftime('%Y-%m-%dT%H:%M:%SZ')
    packets.validate(raw)
    path = Path(path)
    shutil.copy2(path, path.with_suffix('.json.bak'))
    tmp = path.with_suffix('.json.tmp')
    tmp.write_text(json.dumps(raw, ensure_ascii=False, indent=1), encoding='utf-8')
    os.replace(tmp, path)


def run(root, ask=input, say=print):
    items = drafts(root)
    say('Bozze (P) da rivedere: %d' % len(items))
    done = 0
    confirmed = set()
    for i, (path, p, name, f) in enumerate(items, 1):
        if (str(path), name) in confirmed:
            continue
        say('\n[%d/%d] %s | campo %s' % (i, len(items), p['identity']['key'], name))
        say('Valore: ' + summary(f['value']))
        for s in f['sources'][:3]:
            say('Fonte: ' + str(s.get('url') or s.get('ref')))
        a = ask('Confermare come verificato (V)?  s = si, a = si a TUTTI i campi P di questo pacchetto, invio = salta, q = esci').strip().lower()
        if a == 'q':
            break
        if a in ('s', 'a'):
            confirm(path, name)
            done += 1
            say('-> V')
            if a == 'a':
                for p2, _, n2, _ in items[i:]:
                    if p2 == path and n2 != name and Path(p2).exists():
                        try:
                            confirm(p2, n2)
                            confirmed.add((str(p2), n2))
                            done += 1
                            say('-> V (%s)' % n2)
                        except ValueError:
                            pass
    say('Confermati: %d' % done)
    return done


def selftest():
    import tempfile
    src = [{'url': 'https://example.org/x'}]
    p = {'schema': packets.SCHEMA, 'domain': 'competition', 'world': '2627', 'season': '2026-27',
         'identity': {'key': '2627:XXX:CUP', 'category': 'NATIONAL_CUP', 'confederation': 'NATIONAL'},
         'fields': {'identity': {'state': 'V', 'value': {}, 'sources': src},
                    'table': {'state': 'P', 'value': {'a': 1}, 'sources': src}},
         'provenance': {'producer': 'selftest'}}
    with tempfile.TemporaryDirectory() as d:
        f = Path(d) / 'x.json'
        f.write_text(json.dumps(p), encoding='utf-8')
        assert run(d, ask=lambda m: '', say=lambda *a: None) == 0
        assert json.loads(f.read_text())['fields']['table']['state'] == 'P'
        assert run(d, ask=lambda m: 's', say=lambda *a: None) == 1
        r = json.loads(f.read_text())['fields']['table']
        assert r['state'] == 'V' and r['confirmedBy'] == 'user' and Path(d, 'x.json.bak').exists()
        assert not drafts(d)
        p['fields']['name'] = {'state': 'P', 'value': 'X', 'sources': src}
        p['fields']['table'] = {'state': 'P', 'value': {'a': 1}, 'sources': src}
        f2 = Path(d) / 'y.json'
        f2.write_text(json.dumps(p), encoding='utf-8')
        assert run(d, ask=lambda m: 'a', say=lambda *x: None) == 2     # 'a': every P field of the packet at once
        assert not drafts(d)
    print('PASS review: P becomes V only on an explicit yes, atomic with backup')


if __name__ == '__main__':
    selftest()
