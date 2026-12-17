"""Locate browser exports inside the existing local repository, never outside it."""
import os
import gzip
import zlib
import json
from pathlib import Path

from efem_bookmark import catalogue_scope, club_header, country_matches, title, uid, norm
from bookmark_formats import SCHEMAS, STANDARD_SCHEMA, FM_SCHEMA, SORT_SCHEMA, SORT_STAFF_SCHEMA, fm_matches
from sortitoutsi_bookmark import matches as sort_matches, known_staff_clubs

# Preferred archive directory, relative to repository root (portable on Windows).
PREFERRED_ARCHIVES = Path('docs/swos rose')

# Browser-generated names (including Edge's numbered duplicate downloads).
PREFIXES = ('efem_', 'swos_lacune_', 'swos_gap_worklist_')
# Tracked importer reference, not a browser archive despite its prefix.
INTERNAL_REFERENCES = {'docs/competition_research/efem_club_route_leads.json'}
SKIP_DIRS = {'.git', '.venv', 'venv', 'node_modules', '__pycache__', '.cache',
             '.vs', '.idea', '.compiler_backups', 'build', 'bookmark_gaps'}


def archive_paths(root):
    root = Path(root).resolve()
    junction = getattr(os.path, 'isjunction', lambda path: False)
    found = []

    def inside(path):
        try:
            return not path.is_symlink() and not junction(path) and path.resolve(strict=True).is_relative_to(root)
        except (OSError, RuntimeError):
            return False

    def unreadable(error):
        print('BOOKMARK DISCOVERY SKIPPED DIRECTORY', str(error), flush=True)

    for folder, dirs, files in os.walk(root, followlinks=False, onerror=unreadable):
        folder = Path(folder)
        dirs[:] = sorted(d for d in dirs if d.casefold() not in SKIP_DIRS and inside(folder / d))
        for name in files:
            low = name.casefold()
            path = folder / name
            if path.relative_to(root).as_posix().casefold() in INTERNAL_REFERENCES:
                continue
            if not low.endswith(('.json','.json.gz')) and not (low.startswith(PREFIXES) and low.endswith('.gz')):
                continue
            if not inside(path) or not path.is_file():continue
            # Probe only the format header; the full reader checks schema and scope.
            # New exports put their schema in the header. Legacy named files remain
            # eligible even if malformed, so existing failure reporting is retained.
            kind=archive_hint(path)
            if kind is not None or low.startswith(PREFIXES):
                order=3 if kind=='SWOS_GAP_WORKLIST_V1' or low.startswith(('swos_lacune_','swos_gap_worklist_')) else 2 if kind==SORT_STAFF_SCHEMA else 1 if kind in (FM_SCHEMA,SORT_SCHEMA) else 0
                found.append((order,path))
    return [p for _,p in sorted(found,key=lambda r:(r[0], not r[1].relative_to(root).is_relative_to(PREFERRED_ARCHIVES),str(r[1].relative_to(root)).casefold(),str(r[1])))]


_HINTS = None


def _hint_cache_path():
    return Path(__file__).resolve().parents[1] / 'tools/data_compiler/.cache/archive_hints.json'


def archive_hint(path):
    """archive_header(path) remembered while the file (size, mtime) stays the same."""
    global _HINTS
    if _HINTS is None:
        try:
            _HINTS = json.loads(_hint_cache_path().read_text(encoding='utf-8'))
        except (OSError, ValueError):
            _HINTS = {}
    try:
        st = path.stat()
        key = '%s|%d|%d' % (path.resolve(), st.st_size, st.st_mtime_ns)
    except OSError:
        return archive_header(path)
    if key not in _HINTS:
        _HINTS[key] = archive_header(path)
        try:
            _hint_cache_path().parent.mkdir(parents=True, exist_ok=True)
            _hint_cache_path().write_text(json.dumps(_HINTS), encoding='utf-8')
        except OSError:
            pass
    return _HINTS[key]


def archive_header(path):
    try:
        with path.open('rb') as f:magic=f.read(2)
        with (gzip.open(path,'rb') if magic==b'\x1f\x8b' else path.open('rb')) as f:
            head=f.read(65536).decode('utf-8-sig',errors='replace')
    except (OSError,EOFError,zlib.error):return None
    # Only inspect top-level header members; a generated matrix may contain a
    # nested worklist and must never be discovered as a browser export.
    decoder=json.JSONDecoder();head=head.lstrip();pos=1;header={}
    if not head.startswith('{'):return None
    try:
        while pos<len(head):
            while head[pos].isspace():pos+=1
            key,pos=decoder.raw_decode(head,pos)
            if not isinstance(key,str):break
            while head[pos].isspace():pos+=1
            if head[pos]!=':':break
            pos+=1
            while head[pos].isspace():pos+=1
            value,pos=decoder.raw_decode(head,pos)
            if key=='schema':return value if value in SCHEMAS else None
            if key in ('source','edition'):header[key]=value
            if header.get('edition')=='27.0.0' and isinstance(header.get('source'),str) and uid(header['source'],'clubs'):
                return 'EFEM_CLUB_LEGACY'
            while head[pos].isspace():pos+=1
            if head[pos]!=',':break
            pos+=1
    except (ValueError,IndexError):pass
    return None


def archive_for_country(obj, code, country, cp=None):
    """Use validated payload country context, never a filename or folder as proof."""
    if obj.get('schema') == STANDARD_SCHEMA:
        return obj.get('country') == code
    if obj.get('schema') == SORT_STAFF_SCHEMA:
        return cp is not None and bool(known_staff_clubs(cp,code,country,obj))
    if obj.get('schema') == SORT_SCHEMA:
        return sort_matches(obj,code,country)
    if obj.get('schema') == FM_SCHEMA:
        return fm_matches(obj,code,country)
    if obj.get('schema') == 'SWOS_GAP_WORKLIST_V1':
        return bool(obj.get('observations')) and norm(obj.get('country')) in (norm(code), norm(country))
    # A consistently declared foreign national archive is not an error
    # of the selected country, even if its detailed scope is malformed.
    if obj.get('schema')=='EFEM_NATION_CLUBS_V1' and obj.get('catalogueSource'):
        declared=obj.get('catalogueCountry')
        rows=obj.get('targets')
        if (isinstance(declared,str) and declared.strip() and norm(declared)!=norm(country)
                and isinstance(rows,list) and rows and all(isinstance(r,dict) and
                    norm(r.get('country'))==norm(declared) for r in rows)):
            return False
    scope=catalogue_scope(obj)
    if scope is not None:
        return norm(scope[0]) == norm(country)
    nation = uid(obj.get('source', ''), 'nations')
    if 'clubs' in obj and nation:
        return norm(title(obj)) == norm(country)
    records = obj.get('clubs', []) if 'clubs' in obj else [obj]
    return any(isinstance(c, dict) and country_matches(club_header(c), country) for c in records)


def selftest():
    from tempfile import TemporaryDirectory
    from efem_bookmark import VERSION, read_archive
    import gzip
    import json

    nation = {'schema': 'EFEM_NATION_CLUBS_V1', 'edition': VERSION,
              'source': 'https://efem.club/nations/117-Jordan', 'title': 'Jordan - Football Manager 27', 'clubs': []}
    complement = {'schema': 'SWOS_GAP_WORKLIST_V1', 'edition': VERSION,
                  'country': 'JOR', 'observations': [{'key': 'club:42'}]}
    club = {'source': 'https://efem.club/clubs/2410-Fafe', 'edition': VERSION,
            'title': 'Fafe - Football Manager 27', 'sections': {},
            'clubHeader': {'html': '<a href="/nations/132-Portugal">Portugal</a>'}}
    foreign=dict(nation,catalogueSource='invalid',catalogueCountry='Uruguay',
                 targets=[{'country':'Uruguay'}])
    assert not archive_for_country(foreign,'PAR','Paraguay')
    try:archive_for_country(foreign,'URU','Uruguay')
    except ValueError:pass
    else:raise AssertionError('Malformed selected country accepted')
    assert archive_for_country(nation, 'JOR', 'Jordan')
    assert not archive_for_country(nation, 'POR', 'Portugal')
    assert archive_for_country(club, 'POR', 'Portugal')
    assert not archive_for_country(club, 'JOR', 'Jordan')
    assert archive_for_country(complement, 'JOR', 'Jordan')
    assert not archive_for_country(dict(complement, observations=[]), 'JOR', 'Jordan')
    with TemporaryDirectory() as td:
        root = Path(td)
        a = root / 'a' / 'SWOS_LACUNE_117_27.0.0.json.gz'
        b = root / PREFERRED_ARCHIVES / 'Jordan Clubs Efem.json.gz'
        c = root / 'EFEM_2410-Fafe_27.0.0.json'
        for p, obj in ((a, complement), (b, nation), (c, club)):
            p.parent.mkdir(parents=True, exist_ok=True)
            raw = json.dumps(obj).encode()
            p.write_bytes(gzip.compress(raw) if p.suffix == '.gz' else raw)
        for folder in ('.git', 'bookmark_gaps', 'build'):
            p = root / folder / b.name
            p.parent.mkdir()
            p.write_bytes(b.read_bytes())
        (root / 'unrelated.json').write_text('{}')
        (root / 'canonical.json').write_text(json.dumps({'schema':'SWOS_COUNTRY_OPERATIONAL_1','nested':complement}))
        (root / 'nested.json').write_text(json.dumps({'nested':nation}))
        reference = root / 'docs/competition_research/EFEM_CLUB_ROUTE_LEADS.json'
        reference.parent.mkdir(parents=True)
        reference.write_text('{}')
        try:
            (root / 'EFEM_link.json').symlink_to(c)
        except (OSError, NotImplementedError):
            pass
        paths = archive_paths(root)
        assert set(paths) == {a, b, c} and paths[0] == b and paths[-1] == a
        assert [p for p in paths if archive_for_country(read_archive(p)[0], 'JOR', 'Jordan')] == [b, a]
        assert [p for p in paths if archive_for_country(read_archive(p)[0], 'POR', 'Portugal')] == [c]
    print('PASS bookmark discovery: repository only, country, EFEM-first, excluded paths, no generated worklist')


if __name__=='__main__':
    import argparse
    from efem_bookmark import read_archive
    parser=argparse.ArgumentParser(description='Validate recognized favorite archive envelopes, offline; no publication')
    parser.add_argument('--validate',nargs='+',type=Path,required=True)
    args=parser.parse_args();failed=False
    for path in args.validate:
        try:
            obj,sha=read_archive(path)
            print(json.dumps({'file':str(path),'schema':obj.get('sourceSchema',obj.get('schema','EFEM_CLUB_LEGACY')),
                              'sourceVersion':obj.get('databaseVersion',obj.get('edition')),'sha256':sha,
                              'status':'RECOGNIZED_ENVELOPE_NOT_DATA_CERTIFICATION'},ensure_ascii=False))
        except (OSError,ValueError,TypeError,KeyError,AttributeError,EOFError,zlib.error) as exc:
            print(json.dumps({'file':str(path),'status':'BLOCKED','reason':str(exc)},ensure_ascii=False));failed=True
    if failed:raise SystemExit(2)
