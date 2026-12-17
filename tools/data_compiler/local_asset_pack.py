"""Offline FM graphics pack index: archive/folder facts, never native identity.

Read an extracted directory or ZIP. RAR is deliberately extracted locally by
WinRAR first; no archive tool or proprietary data is bundled with SWOS.
"""
import hashlib
import json
import re
import sys
import zipfile
from collections import Counter
from pathlib import Path, PurePosixPath
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[2]
SCHEMA = 'SWOS_LOCAL_GRAPHICS_INDEX_1'
MAX_CONFIG = 32 * 1024 * 1024
MAX_IMAGE = 4 * 1024 * 1024
ROUTE = re.compile(r'graphics/pictures/(club|comp)/([0-9]+)/(logo|icon|trophy)')
GENERIC_TROPHY = re.compile(r'graphics/pictures/comp/trophy/([0-9]+)')


def member(value):
    if not isinstance(value, str) or not value or '\\' in value or ':' in value:
        raise ValueError('invalid pack member')
    p = PurePosixPath(value)
    if p.is_absolute() or '..' in p.parts or p.as_posix() != value:
        raise ValueError('invalid pack member: ' + value)
    return value


class Pack:
    def __init__(self, path):
        self.path = Path(path).resolve()
        self.zip = None
        self.files = {}
        if self.path.is_dir():
            for p in self.path.rglob('*'):
                if p.is_file() and not p.is_symlink() and p.resolve().is_relative_to(self.path):
                    self.add(p.relative_to(self.path).as_posix(), p.stat().st_size)
        elif self.path.suffix.lower() == '.zip':
            self.zip = zipfile.ZipFile(self.path)
            for info in self.zip.infolist():
                if not info.is_dir():
                    self.add(info.filename, info.file_size)
        else:
            raise ValueError('Select an extracted directory or ZIP; extract RAR locally with WinRAR')

    def add(self, name, size):
        member(name)
        key = name.casefold()
        if key in self.files:
            raise ValueError('ambiguous member (including Windows case): ' + name)
        self.files[key] = (name, size)

    def read(self, name, limit):
        name = member(name)
        actual, size = self.files[name.casefold()]
        if actual != name or not 0 < size <= limit:
            raise ValueError('invalid member size or spelling: ' + name)
        if self.zip:
            with self.zip.open(name) as f:
                data = f.read(limit + 1)
        else:
            p = self.path / name
            if p.resolve() != p or not p.is_file():
                raise ValueError('redirected or missing member: ' + name)
            with p.open('rb') as f:
                data = f.read(limit + 1)
        if len(data) != size:
            raise ValueError('member changed while reading: ' + name)
        return data

    def close(self):
        if self.zip:
            self.zip.close()


def index(pack):
    assets = []
    counts = Counter()
    for name, _ in sorted(pack.files.values()):
        if PurePosixPath(name).name.casefold() != 'config.xml':
            continue
        raw = pack.read(name, MAX_CONFIG)
        if b'<!DOCTYPE' in raw.replace(b'\x00', b'').upper() or b'<!ENTITY' in raw.replace(b'\x00', b'').upper():
            raise ValueError('DTD/entity declarations not accepted: ' + name)
        digest = hashlib.sha256(raw).hexdigest()
        for rec in ElementTree.fromstring(raw).iter('record'):
            if 'from' not in rec.attrib or 'to' not in rec.attrib:
                continue
            route = ROUTE.fullmatch(rec.get('to', ''))
            generic = GENERIC_TROPHY.fullmatch(rec.get('to', ''))
            if generic:
                kind, uid, variant = 'genericTrophy', generic.group(1), 'trophy'
            elif route and not (route.group(1) == 'club' and route.group(3) == 'trophy'):
                domain, uid, variant = route.groups()
                kind = 'trophy' if variant == 'trophy' else ('clubCrest' if domain == 'club' else 'competitionCrest')
            else:
                counts['otherMappings'] += 1
                continue
            counts[kind+'Mappings'] += 1
            original = rec.get('from', '')
            # Exact relative mapping. Extensionless FM config paths name PNGs.
            member(original)
            if not PurePosixPath(original).suffix:
                original += '.png'
            if PurePosixPath(original).suffix.lower() != '.png':
                counts['otherFormats'] += 1
                continue
            image = (PurePosixPath(name).parent / original).as_posix()
            candidate = pack.files.get(image.casefold())
            if not candidate:
                counts['missingImages'] += 1
                continue
            assets.append({'kind':kind, 'source':'FM_GRAPHICS', 'sourceId':uid, 'variant':variant,
                           'member':candidate[0], 'bytes':candidate[1], 'config':name,
                           'configSha256':digest, 'route':rec.get('to')})
    # Keep every distinct mapping; never choose a normal/small or competing pack image.
    unique = {json.dumps(a, sort_keys=True):a for a in assets}
    assets = sorted(unique.values(), key=lambda a:(a['kind'], a['sourceId'], a['variant'], a['member'], a['config']))
    counts.update(a['kind'] for a in assets)
    mapped = {a['member'] for a in assets}
    counts['unmappedPng'] = sum(n.lower().endswith('.png') and n not in mapped for n,_ in pack.files.values())
    return {'schema':SCHEMA,'scope':'PACK_MAPPING_NOT_NATIVE_BINDING','pack':pack.path.name,
            'counts':dict(counts),'assets':assets}



REVIEW_SCHEMA = 'SWOS_LOCAL_GRAPHICS_REVIEW_1'
ASSET_SCHEMA = 'SWOS_LOCAL_GRAPHICS_ASSETS_1'
FOLDERS = {'clubCrest':'crests', 'competitionCrest':'competition_crests', 'trophy':'trophies', 'genericTrophy':'generic_trophies'}


def stage(root, pack, request, *, apply=False):
    """Explicit source selection only; a later crest review binds native IDs."""
    for folder in ('SWOS_Roster_Research', 'tools/competition_research'):
        path = str(ROOT/folder)
        if path not in sys.path:sys.path.insert(0,path)
    import country_data
    from efem_assets import image_format
    import publish_files
    root=Path(root).resolve()
    if (not isinstance(request,dict) or request.get('schema')!=REVIEW_SCHEMA or request.get('world')!='2627'
            or request.get('pack')!=pack.path.name or not isinstance(request.get('reviewedBy'),str)
            or not request['reviewedBy'].strip() or not isinstance(request.get('selections'),list)
            or not request['selections']):
        raise ValueError('explicit scoped asset selection required')
    cc=request.get('country');country_data.scope(cc,'2627')
    rel=country_data.section_path(cc,'2627','localAssets')
    before=country_data.read_section(root,cc,'2627','localAssets')
    manifest=before['data'] or {'schema':ASSET_SCHEMA,'country':cc,'world':'2627','assets':{}}
    rows=dict(manifest['assets']);docs={};selected=[];seen=set();sources=[]
    mapping=index(pack)['assets']
    fields=('kind','sourceId','variant','member','config','configSha256')
    for choice in request['selections']:
        if not isinstance(choice,dict):raise ValueError('invalid asset selection')
        matches=[a for a in mapping if all(a[k]==choice.get(k) for k in fields)]
        if len(matches)!=1:raise ValueError('selected pack mapping missing or ambiguous')
        asset=matches[0];key=asset['kind']+':'+asset['sourceId']
        if key in seen:raise ValueError('duplicate asset namespace: '+key)
        seen.add(key)
        raw=pack.read(asset['member'],MAX_IMAGE);digest=hashlib.sha256(raw).hexdigest()
        if image_format(raw,'image/png')!='png':raise ValueError('invalid PNG: '+asset['member'])
        if (apply or choice.get('sha256') is not None) and choice.get('sha256')!=digest:
            raise ValueError('asset bytes differ from explicit review')
        image=f"{FOLDERS[asset['kind']]}/{cc}/{asset['sourceId']}/{digest}.png"
        record=dict(asset,pack=pack.path.name,crestFile=image,crestSha256=digest,reviewedBy=request['reviewedBy'])
        if key in rows and rows[key]!=record:raise ValueError('existing asset selection differs: '+key)
        target=country_data.ROSTER+'/'+image
        if (root/target).exists() and (root/target).read_bytes()!=raw:
            raise ValueError('existing asset bytes differ: '+key)
        rows[key]=record;docs[target]=raw;sources.append((asset,raw));selected.append(dict(choice,sha256=digest))
    docs[rel]=dict(manifest,assets=rows)
    result={'schema':REVIEW_SCHEMA,'country':cc,'world':'2627','pack':pack.path.name,
            'reviewedBy':request['reviewedBy'],'selections':selected,'status':'PREVIEW','written':0}
    if not apply:return result
    guard=publish_files.snapshot_guard(root,tuple(docs))
    def check():
        guard()
        if country_data.read_section(root,cc,'2627','localAssets')!=before:
            raise ValueError('asset evidence changed since planning')
        for asset,raw in sources:
            if (pack.read(asset['member'],MAX_IMAGE)!=raw or hashlib.sha256(pack.read(asset['config'],MAX_CONFIG)).hexdigest()!=asset['configSha256']):
                raise ValueError('pack source changed since selection')
    written=publish_files.publish(docs,root,guard=check)
    return dict(result,status='STAGED_SOURCE_ASSETS' if written else 'ALREADY_CURRENT',written=written)


def read_review(path):
    import gzip
    path=Path(path)
    if path.suffix.lower()=='.gz':
        with gzip.open(path,'rt',encoding='utf-8-sig') as source:
            return json.load(source)
    return json.loads(path.read_text(encoding='utf-8-sig'))


def interactive():
    """Local operator only: no web, no large archive copy, no game publication."""
    import gzip
    import datetime
    mode=input('1 = index pack; 2 = preview selected images; 3 = stage explicitly reviewed images: ').strip()
    if mode not in ('1','2','3'):raise ValueError('unknown action')
    pack=Pack(input('Extracted folder or ZIP path: ').strip().strip('"'))
    try:
        if mode=='1':result=index(pack)
        else:
            req=Path(input('Review JSON or JSON.GZ path: ').strip().strip('"'))
            result=stage(ROOT,pack,read_review(req),apply=mode=='3')
    finally:pack.close()
    dest=ROOT/'docs/swos rose/scambio'          # user 17/12/2026: files of the importer stay in the repository
    dest.mkdir(parents=True,exist_ok=True)
    stamp=datetime.datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    name=dest/f'SWOS_graphics_{stamp}.json.gz'
    with name.open('xb') as file:
        with gzip.GzipFile(fileobj=file,mode='wb') as out:
            out.write(json.dumps(result,ensure_ascii=False,separators=(',',':')).encode('utf-8'))
    print('Saved:',name)

def selftest():
    from tempfile import TemporaryDirectory
    with TemporaryDirectory() as td:
        p = Path(td)
        config = b'<record><list><record from="TCM2_12015290" to="graphics/pictures/comp/12015290/logo"/><record from="same" to="graphics/pictures/club/12015290/logo"/><record from="cup" to="graphics/pictures/comp/12015290/trophy"/><record from="absent" to="graphics/pictures/comp/99/icon"/><record from="default" to="graphics/pictures/comp/trophy/0"/></list></record>'
        items = {'normal/config.xml':config, 'normal/TCM2_12015290.png':b'a', 'normal/same.png':b'b',
                 'normal/cup.png':b'c', 'normal/unmapped.png':b'd', 'normal/default.png':b'e'}
        folder = p/'pack'; folder.mkdir()
        with zipfile.ZipFile(p/'pack.zip','w') as z:
            for name,data in items.items():
                z.writestr(name,data)
                f=folder/name; f.parent.mkdir(exist_ok=True); f.write_bytes(data)
        results=[]
        for source in (folder,p/'pack.zip'):
            pack=Pack(source)
            try:
                got=index(pack);results.append(got['assets'])
                assert got['counts']=={'missingImages':1,'clubCrest':1,'competitionCrest':1,'trophy':1,'genericTrophy':1,'unmappedPng':1,
                    'clubCrestMappings':1,'competitionCrestMappings':2,'trophyMappings':1,'genericTrophyMappings':1}
                assert pack.read('normal/TCM2_12015290.png', MAX_IMAGE)==b'a'
                for name in ('../outside','normal/../same.png','/absolute'):
                    try:pack.read(name, MAX_IMAGE)
                    except ValueError:pass
                    else:raise AssertionError('unsafe member accepted')
            finally:pack.close()
        assert results[0]==results[1]
        with zipfile.ZipFile(p/'bad.zip','w') as z:
            z.writestr('a.png',b'a');z.writestr('A.png',b'b')
        try:Pack(p/'bad.zip')
        except ValueError:pass
        else:raise AssertionError('ambiguous members accepted')
    print('PASS local graphics pack: exact XML route, folder/ZIP parity, missing, unmapped, collision')
    import struct,zlib
    def chunk(tag,raw):
        return struct.pack('>I',len(raw))+tag+raw+struct.pack('>I',zlib.crc32(tag+raw)&0xffffffff)
    png=b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',1,1,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(b'\0\0\0\0'))+chunk(b'IEND',b'')
    with TemporaryDirectory() as td:
        root=Path(td)/'repo';root.mkdir();folder=Path(td)/'pack';folder.mkdir()
        (folder/'config.xml').write_text('<record><record from="42" to="graphics/pictures/club/42/logo"/>'
            '<record from="42" to="graphics/pictures/comp/42/logo"/><record from="cup" to="graphics/pictures/comp/42/trophy"/>'
            '<record from="default" to="graphics/pictures/comp/trophy/0"/></record>')
        for name in ('42.png','cup.png','default.png'):(folder/name).write_bytes(png)
        pack=Pack(folder)
        try:
            a=index(pack)['assets']
            req={'schema':REVIEW_SCHEMA,'country':'ECU','world':'2627','pack':'pack','reviewedBy':'synthetic review','selections':a}
            preview=stage(root,pack,req);assert not list(root.rglob('*'))
            import gzip
            gz=Path(td)/'review.json.gz'
            with gzip.open(gz,'wt',encoding='utf-8') as stream:json.dump(preview,stream)
            assert read_review(gz)==preview
            preview=read_review(gz)
            assert stage(root,pack,preview,apply=True)['written']==5
            assert stage(root,pack,preview,apply=True)['written']==0
            import country_data,country_gaps,asset_bindings
            doc={'world':'2627','country':'ECU','sections':{'rosterGaps':{'data':None},'localAssets':country_data.read_section(root,'ECU','2627','localAssets')}}
            assets=country_gaps.crest_inventory(root,doc)
            assert len(assets)==4 and all(a['state']=='LOCAL_VALID' for a in assets)
            targets={'club:a':{'stableClub':'50:1','uuid':'a'}, 'ce:7':{'ceId':7,'packetKey':'fixture'},
                     'trophy:ce:7':{'ceId':7,'packetKey':'fixture'}};app={'competitions':{},'approvedBy':'synthetic'}
            from verified_inputs import value_digest
            request={'schema':asset_bindings.REVIEW_SCHEMA,'country':'ECU','world':'2627','reviewedBy':'synthetic binding','expectedApprovalSha256':value_digest(app),
                     'selections':[{'key':k,'identity':targets[k],'source':'FM_GRAPHICS','sourceId':'42','sha256':preview['selections'][0]['sha256']} for k in targets]}
            _,selected=asset_bindings.reviewed_selections(doc,app,targets,assets,request)
            planned,lines=asset_bindings.plan(root,'ECU',selected,targets,{'schema':asset_bindings.SCHEMA,'world':'2627','bindings':{}},lambda name:doc['sections'][name]['data'])
            assert lines==['READY club:a','READY ce:7','READY trophy:ce:7'] and len(planned)==2
            assert set(planned[asset_bindings.DEST+'/manifest.json']['bindings'])==set(targets)
            generic=dict(request,selections=[dict(request['selections'][-1],assetKind='genericTrophy',sourceId='0')])
            _,selected=asset_bindings.reviewed_selections(doc,app,targets,assets,generic)
            planned,lines=asset_bindings.plan(root,'ECU',selected,targets,{'schema':asset_bindings.SCHEMA,'world':'2627','bindings':{}},lambda name:doc['sections'][name]['data'])
            assert lines==['READY trophy:ce:7'] and planned[asset_bindings.DEST+'/manifest.json']['bindings']['trophy:ce:7']['assetKind']=='genericTrophy'
            # Generic model slot 0 may never match a specific competition automatically.
            try:asset_bindings.reviewed_selections(doc,app,targets,assets,dict(generic,selections=[dict(generic['selections'][0],assetKind='trophy')]))
            except ValueError:pass
            else:raise AssertionError('generic trophy used as a specific trophy')
            bad=dict(preview,selections=[dict(preview['selections'][0],sha256='bad')])
            try:stage(root,pack,bad,apply=True)
            except ValueError:pass
            else:raise AssertionError('changed image review accepted')
        finally:pack.close()
    print('PASS local graphics source stage: preview, explicit digest, no-op, canonical refs and native plan')


if __name__ == '__main__':
    if sys.argv[1:] == ['--self-test']:
        selftest()
    elif sys.argv[1:] == ['--interactive']:
        interactive()
    else:
        pack = Pack(sys.argv[1])
        try:print(json.dumps(index(pack), ensure_ascii=False, separators=(',',':')))
        finally:pack.close()
