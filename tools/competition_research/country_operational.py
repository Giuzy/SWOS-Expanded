"""One operational country/world input; old approvals are immutable migration evidence.
The V2 matrix and roster Store remain the upstream research writers. Technical
approvals are generated from explicit decisions, never inferred from candidates.
"""
from contextlib import contextmanager
from contextvars import ContextVar
from copy import deepcopy
import json
import os
import tempfile
from pathlib import Path
import country_data

SCHEMA = 'SWOS_COUNTRY_OPERATIONAL_1'
APPROVAL = 'SWOS_USER_APPROVALS_1'
DIRECTORY = 'docs/competition_research/closure/countries'
HEADER = frozenset(('schema', 'country', 'world'))
ACTIVE = ContextVar('swos_country_input', default=None)
UNSET = object()


def relative(country, world):
    country_data.scope(country, world)
    return f'{DIRECTORY}/{world}/{country}.json'


def path(root, country, world):
    return country_data.safe_path(root, relative(country, world))


def decision_body(approval, country, world):
    if approval is None:
        return None
    if (not isinstance(approval, dict) or
            (approval.get('schema'), approval.get('country'), approval.get('world')) !=
            (APPROVAL, country, world) or
            not isinstance(approval.get('approvedBy'), str) or not approval['approvedBy'].strip() or
            not isinstance(approval.get('competitions'), dict)):
        raise ValueError('Invalid explicit approval: ' + country)
    return deepcopy({k: v for k, v in approval.items() if k not in HEADER})


def generate_approval(document):
    body = document['decisions']
    if body is None:
        return None
    if not isinstance(body, dict) or HEADER.intersection(body):
        raise ValueError('Invalid canonical decisions')
    value = dict(body, schema=APPROVAL, country=document['country'], world=document['world'])
    decision_body(value, document['country'], document['world'])
    return deepcopy(value)


def stored(root, country, world, legacy):
    p = path(root, country, world)
    if not p.is_file():
        return None
    doc = json.loads(p.read_text(encoding='utf-8-sig'))
    if (not isinstance(doc, dict) or
            (doc.get('schema'), doc.get('country'), doc.get('world')) != (SCHEMA, country, world) or
            'decisions' not in doc or 'legacyApprovalSha256' not in doc):
        raise ValueError('Invalid canonical country: ' + str(p))
    allowed = {legacy.get('sha256')}
    if legacy['state'] == 'PRESENT':
        allowed.update((legacy['lfSha256'], legacy['crlfSha256']))
    if doc['legacyApprovalSha256'] not in allowed:
        raise ValueError('Legacy approval changed after migration; reconcile explicit decisions: ' + country)
    generate_approval(doc)
    return doc


def capture(root, country, world='2627', *, include_bookmark=True):
    """Refresh source data, without promoting any field or rewriting evidence."""
    doc = country_data.read_country_data(root, country, world, include_bookmark=include_bookmark)
    legacy = doc['sections'].pop('approval')
    old = stored(root, country, world, legacy)
    body = old['decisions'] if old is not None else decision_body(legacy['data'], country, world)
    doc.update(schema=SCHEMA, decisions=deepcopy(body),
               legacyApprovalSha256=legacy.get('lfSha256', legacy.get('sha256')),
               status='OPERATIONAL_INPUT_NOT_SPORT_CERTIFICATION')
    generate_approval(doc)
    return doc


def section(root, country, world, name):
    root = Path(root).resolve()
    active = ACTIVE.get()
    if active is not None and active[:3] == (root, country, world):
        doc = active[3]
        if name != 'approval':
            return deepcopy(doc['sections'][name])
    elif name != 'approval':
        return country_data.read_section(root, country, world, name)
    else:
        legacy = country_data.read_section(root, country, world, 'approval')
        doc = stored(root, country, world, legacy)
        if doc is None:
            return legacy
    value = generate_approval(doc)
    return {'state': 'PRESENT' if value is not None else 'MISSING_FILE',
            'path': relative(country, world), 'data': value}


def approval(root, country, world='2627'):
    return section(root, country, world, 'approval')['data']


def approved_countries(root, world='2627'):
    country_data.scope('ITA', world)
    root = Path(root)
    import re
    directories = (root / 'docs/competition_research/approvals' / world, root / DIRECTORY / world)
    return sorted({p.stem for folder in directories if folder.is_dir()
                   for p in folder.glob('*.json') if re.fullmatch(r'[A-Z]{3}', p.stem)})


@contextmanager
def _lock(p):
    p.parent.mkdir(parents=True, exist_ok=True)
    lock = p.with_suffix('.lock')
    try:
        fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
    except FileExistsError as exc:
        raise ValueError('Canonical country already being updated: ' + str(lock)) from exc
    os.close(fd)
    try:
        yield
    finally:
        lock.unlink(missing_ok=True)


def _save(p, doc, expected):
    data = (json.dumps(doc, ensure_ascii=False, separators=(',', ':')) + '\n').encode('utf-8')
    if p.is_file() and p.read_bytes() == data:
        return False
    tmp = None
    try:
        with tempfile.NamedTemporaryFile(dir=p.parent, prefix=p.name + '.', suffix='.tmp', delete=False) as f:
            tmp = Path(f.name)
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        if (p.read_bytes() if p.is_file() else None) != expected:
            raise ValueError('Canonical country changed during update: ' + str(p))
        os.replace(tmp, p)
        return True
    finally:
        if tmp is not None:
            tmp.unlink(missing_ok=True)


def refresh(root, country, world='2627', *, new_approval=UNSET, expected_approval=UNSET, require_catalogue=False):
    """Only an explicit operator answer can replace the decisions. No-op is byte-identical."""
    if ACTIVE.get() is not None:
        raise ValueError('Cannot update decisions during an active import')
    p = path(root, country, world)
    with _lock(p):
        previous = p.read_bytes() if p.is_file() else None
        doc = capture(root, country, world)
        if require_catalogue:
            require_catalogue_entry(doc)
        if new_approval is not UNSET:
            if expected_approval is UNSET or generate_approval(doc) != expected_approval:
                raise ValueError('Approval changed since operator review: ' + country)
            doc['decisions'] = decision_body(new_approval, country, world)
        changed = _save(p, doc, previous)
    return doc, changed


def require_catalogue_entry(doc):
    if not (doc['matrix']['rows'] or doc['matrix']['ceOnlyEntries']):
        raise ValueError('No catalogue entries in selected country/world')


def sync_countries(root, countries, world='2627', *, apply=False):
    """Diagnostic migration only: no sporting publication or new decisions.

    Validate all requested scopes before writing. Each country is independent;
    preview never writes. Reuse the canonical lock/CAS writer on apply.
    """
    codes = list(dict.fromkeys(countries))
    if not codes:
        country_data.scope('ITA', world)
    for code in codes:
        country_data.scope(code, world)
    result = []
    for code in codes:
        try:
            if apply:
                doc, changed = refresh(root, code, world, require_catalogue=True)
                status = 'UPDATED' if changed else 'UNCHANGED'
            else:
                doc = capture(root, code, world)
                require_catalogue_entry(doc)
                status = 'PREVIEW'
            result.append({'country': code, 'world': world, 'status': status,
                           'matrixRows': len(doc['matrix']['rows']),
                           'ceOnlyEntries': len(doc['matrix']['ceOnlyEntries']),
                           'explicitDecisions': doc['decisions'] is not None,
                           'unavailableSections': {k: v['state'] for k, v in doc['sections'].items()
                                                   if v['state'] != 'PRESENT'}})
        except (ValueError, KeyError, TypeError, OSError, AttributeError) as exc:
            result.append({'country': code, 'world': world, 'status': 'BLOCKED', 'reason': str(exc)})
    return result


@contextmanager
def operation(root, country, world='2627', *, persist=False):
    """One frozen input for the existing publisher; verification never writes."""
    root = Path(root).resolve()
    if ACTIVE.get() is not None:
        raise ValueError('Nested country import')
    doc = refresh(root, country, world)[0] if persist else capture(root, country, world)
    token = ACTIVE.set((root, country, world, doc))
    try:
        yield deepcopy(doc)
    finally:
        ACTIVE.reset(token)


def assert_current(root, country, world='2627'):
    active = ACTIVE.get()
    if active is not None and (active[:3] != (Path(root).resolve(), country, world) or
                               capture(root, country, world) != active[3]):
        raise ValueError('Country input changed since preview/gate: ' + country)


def selftest():
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        def put(rel, obj):
            p = root / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(json.dumps(obj), encoding='utf-8')
            return p
        row = {'row': 1, 'world': '2627', 'technicalIdentity': {'country': 'ECU'}, 'fields': {'name': 'P'}}
        oldrow = dict(row, row=2, world='9697')
        put(country_data.MATRIX, {'rows': [row, oldrow], 'ceOnlyEntries': []})
        app = {'schema': APPROVAL, 'country': 'ECU', 'world': '2627',
               'approvedBy': 'explicit test decision', 'competitions': {}, 'newDivisions': [{'test': 1}]}
        legacy = put(country_data.section_path('ECU', '2627', 'approval'), app)
        original = legacy.read_bytes()
        dossier = country_data.section_path('ECU', '2627', 'dossier')
        put(dossier, {'country': 'ECU', 'world': '2627', 'evidence': [1]})
        with operation(root, 'ECU') as doc:
            assert generate_approval(doc) == app and approval(root, 'ECU') == app
            assert doc['matrix']['rows'] == [row]
            assert_current(root, 'ECU')
        assert not path(root, 'ECU', '2627').exists()
        doc, changed = refresh(root, 'ECU')
        assert changed and generate_approval(doc) == app and legacy.read_bytes() == original
        assert 'approval' not in doc['sections'] and not refresh(root, 'ECU')[1]
        legacy.write_bytes((json.dumps(app, indent=2) + '\n').encode())
        # Whitespace edits other than LF/CRLF still require reconciliation.
        try:
            capture(root, 'ECU')
        except ValueError:
            pass
        else:
            raise AssertionError('Changed approval bytes accepted')
        legacy.write_bytes(original)
        # Simulate a previous Windows snapshot with its raw CRLF digest.
        other = put(country_data.section_path('CHI', '2627', 'approval'), dict(app, country='CHI'))
        raw = other.read_bytes() + b'\n'
        other.write_bytes(raw.replace(b'\n', b'\r\n'))
        previous, _ = refresh(root, 'CHI')
        previous['legacyApprovalSha256'] = country_data.read_section(root, 'CHI', '2627', 'approval')['sha256']
        path(root, 'CHI', '2627').write_text(json.dumps(previous), encoding='utf-8')
        other.write_bytes(raw)
        assert refresh(root, 'CHI')[1]
        assert approval(root, 'CHI') == dict(app, country='CHI') and not refresh(root, 'CHI')[1]
        other.write_bytes(raw.replace(b'\n', b'\r\n'))
        assert not refresh(root, 'CHI')[1]
        # Return the test fixture to the original country inventory.
        other.unlink(); path(root, 'CHI', '2627').unlink()
        assert approved_countries(root) == ['ECU']
        assert capture(root, 'ECU', '9697')['matrix']['rows'] == [oldrow]
        with operation(root, 'ECU'):
            put(dossier, {'country': 'ECU', 'world': '2627', 'evidence': [1, 2]})
            assert section(root, 'ECU', '2627', 'dossier')['data']['evidence'] == [1]
            try:
                assert_current(root, 'ECU')
            except ValueError:
                pass
            else:
                raise AssertionError('Changed evidence accepted after gate')
        assert refresh(root, 'ECU')[1]
        edited = dict(app, approvedBy='next explicit answer')
        refresh(root, 'ECU', new_approval=edited, expected_approval=app)
        assert approval(root, 'ECU') == edited and legacy.read_bytes() == original
        try:
            refresh(root, 'ECU', new_approval=app, expected_approval=app)
        except ValueError:
            pass
        else:
            raise AssertionError('Stale answer overwrote newer decision')
        legacy.write_text(json.dumps(dict(app, approvedBy='external edit')), encoding='utf-8')
        try:
            capture(root, 'ECU')
        except ValueError:
            pass
        else:
            raise AssertionError('Conflicting legacy edit silently accepted')
        assert approval(root, 'CHI') is None
        assert not path(root, 'CHI', '2627').exists()
    print('PASS canonical country: migration, decisions, no-op, preview, scope, stale input and conflicts')
    sync_selftest()


def sync_selftest():
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        def put(rel, obj):
            p = root / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(json.dumps(obj), encoding='utf-8')
            return p
        rows = [{'row': i, 'world': w, 'technicalIdentity': {'country': cc}}
                for i, w, cc in ((1,'2627','ECU'),(2,'2627','CHI'),(3,'9697','ECU'))]
        put(country_data.MATRIX, {'rows': rows, 'ceOnlyEntries': []})
        app = {'schema': APPROVAL, 'country': 'ECU', 'world': '2627',
               'approvedBy': 'explicit test decision', 'competitions': {}}
        legacy = put(country_data.section_path('ECU','2627','approval'), app)
        put(country_data.section_path('CHI','2627','approval'), dict(app,country='CHI'))
        before = {p: p.read_bytes() for p in root.rglob('*.json')}
        codes = approved_countries(root)
        assert codes == ['CHI','ECU']
        preview = sync_countries(root, codes)
        assert all(r['status']=='PREVIEW' and r['matrixRows']==1 and r['explicitDecisions'] for r in preview)
        assert {p: p.read_bytes() for p in root.rglob('*.json')} == before
        try:
            sync_countries(root, ['ECU','../'], apply=True)
        except ValueError:
            pass
        else:
            raise AssertionError('Invalid scope accepted')
        assert not path(root,'ECU','2627').exists()
        first = sync_countries(root, ['ECU','XXX','CHI','ECU'], apply=True)
        assert [r['status'] for r in first]==['UPDATED','BLOCKED','UPDATED']
        assert not path(root,'XXX','2627').exists()
        assert approval(root,'ECU')==app
        assert legacy.read_bytes()==before[legacy]
        snapshots = {p: p.read_bytes() for p in root.rglob('*.json')}
        assert all(r['status']=='UNCHANGED' for r in sync_countries(root,codes,apply=True))
        assert {p: p.read_bytes() for p in root.rglob('*.json')}==snapshots
        legacy.write_text(json.dumps(dict(app,approvedBy='external edit')),encoding='utf-8')
        assert [r['status'] for r in sync_countries(root,['ECU','CHI'],apply=True)]==['BLOCKED','UNCHANGED']
        assert path(root,'ECU','2627').read_bytes()==snapshots[path(root,'ECU','2627')]
        old = sync_countries(root,['ECU','CHI'],'9697',apply=True)
        assert [r['status'] for r in old]==['UPDATED','BLOCKED']
        assert not old[0]['explicitDecisions'] and approval(root,'ECU','9697') is None
        assert not path(root,'CHI','9697').exists()
    print('PASS canonical country sync: preview, explicit scope, no-op, blocked independence, legacy and world isolation')


if __name__ == '__main__':
    selftest()
