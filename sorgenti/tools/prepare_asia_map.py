#!/usr/bin/env python3
"""Install the exact approved Asian artwork and losslessly recover its tested mask."""
import argparse
import io
import lzma
import re
from itertools import combinations
from pathlib import Path
from PIL import Image
from prepare_oceania_map import digest, png_bytes, make_flags

BASE_SHA = 'cab515979996941a6eeccb972ebac0c48b10a4026c5146e91922acc1f1e8eed3'
BASE_BYTES = 899169
SIZE = (1664, 936)
MASK_XZ_SHA = '49a5538ca659ba18d2918b7d630391b8740fd753082f1fc4f3f4ac9e03471cc2'
MASK_RAW_SHA = 'a4ea5592b58d2eb592413f1ff0805d153bc0f05af19a2a6cd275bb79aeedbeea'
MASK_PNG_SHA = 'bf57a16232ac9f879ba4493225f0e8b0a4ccd7f450aaee0caf3179688ae70d50'
CROP = (484,333,1429,849)
CODES = tuple('BHR BAN BRU CHN HKG IND IDN IRN IRQ JPN JOR KUW LAO MAS MYA PRK OMA PAK PHI QAT KSA SGP KOR SRI SYR TPE UAE VIE YEM AFG BHU CAM GUM KGZ LBN MAC MDV MNG NEP PLE THA TJK TKM TLS UZB AUS MRI PNG'.split())


def read_rows(root):
    src = (root/'sorgenti/src/expanded_world_map.c').read_text(encoding='utf-8')
    part = src.split('static const ExpRegionMapEntry rm_asia[]={',1)[1].split('};',1)[0]
    rows = [(c,int(fx),int(fy),int(x),int(y)) for c,fx,fy,x,y in re.findall(
        r'\{"[^"]+","([A-Z]{3})",(?:NULL|"[^"]*"),(-?\d+),(-?\d+),(-?\d+),(-?\d+),0,',part)]
    if tuple(r[0] for r in rows)!=CODES:
        raise ValueError('Asia art IDs/order mismatch')
    for i,(code,fx,fy,x,y) in enumerate(rows,1):
        if not (26<=fx<=1638 and 19<=fy<=865):
            raise ValueError(f'Bad flag anchor: {code}')
        if i<=45 and not (400<=x<SIZE[0] and 0<=y<SIZE[1]):
            raise ValueError(f'Bad land anchor: {code}')
        if i>45 and (x,y)!=(-1,-1):
            raise ValueError(f'External federation has invented land: {code}')
    for a,b in combinations(rows,2):
        if abs(a[1]-b[1])<52 and abs(a[2]-b[2])<38:
            raise ValueError(f'Overlapping outlined flags: {a[0]} {b[0]}')
    return rows


def recover_mask(root,base,rows):
    # This is the lossless byte crop of the approved offline mask, not
    # flood-fill, polygon fitting or a newly generated territorial partition.
    data = (root/'sorgenti/tools/asia_mask_45.xz').read_bytes()
    if digest(data)!=MASK_XZ_SHA:
        raise ValueError('Exact compressed Asian mask mismatch')
    x,y,x2,y2 = CROP
    crop = lzma.decompress(data)
    if len(crop)!=(x2-x)*(y2-y):
        raise ValueError('Mask crop geometry mismatch')
    mask = Image.new('L',SIZE)
    mask.paste(Image.frombytes('L',(x2-x,y2-y),crop),(x,y))
    raw = mask.tobytes()
    if digest(raw)!=MASK_RAW_SHA or set(raw)!=set(range(46)):
        raise ValueError('Exact mask data/ID mismatch')
    if sum(bool(k) for k in raw)!=187065:
        raise ValueError('Mask coverage mismatch')
    rgb = base.convert('RGB').tobytes()
    for p,k in enumerate(raw):
        if k:
            r,g,b = rgb[p*3:p*3+3]
            if not (g>r and g>b):
                raise ValueError('Mask outside green artwork')
    for i,(code,fx,fy,lx,ly) in enumerate(rows[:45],1):
        if mask.getpixel((lx,ly))!=i:
            raise ValueError(f'Mask anchor mismatch: {code}')
    print('Mask pixels:',{c:raw.count(i) for i,c in enumerate(CODES,1)})
    # Match the original RGB PNG encoder; if a platform has another Pillow
    # encoder, the decoded mask is still exactly the approved bytes above.
    out = io.BytesIO()
    mask.convert('RGB').save(out,format='PNG')
    if digest(out.getvalue())!=MASK_PNG_SHA:
        print('Mask PNG encoder differs; decoded mask verified byte for byte.')
    return out.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image',type=Path,nargs='?',help='Exact approved PNG in docs (auto-detected by SHA if omitted)')
    parser.add_argument('--root',type=Path,default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root = args.root.resolve()
    src = args.image
    if src is None:
        src = next((p for p in (root/'docs').rglob('*.png') if p.stat().st_size==BASE_BYTES and digest(p.read_bytes())==BASE_SHA),None)
        if src is None:
            raise SystemExit('Approved ASIA PNG not found. Pass its exact path.')
    original = src.read_bytes()
    if digest(original)!=BASE_SHA:
        raise SystemExit('Approved ASIA PNG SHA mismatch; nothing written.')
    base = Image.open(io.BytesIO(original)).convert('RGBA')
    if base.size!=SIZE:
        raise SystemExit('Approved ASIA PNG geometry mismatch.')
    rows = read_rows(root)
    mask = recover_mask(root,base,rows)
    flags = png_bytes(make_flags(root/'data_json/worlds/2627/rankings/fifa_nations.json',CODES))
    out = root/'assets/ui/world'
    outputs = {'asia.png':original,'asia_mask.png':mask,'asia_flags.png':flags}
    for name,value in outputs.items():
        p = out/name
        if p.exists() and p.read_bytes()!=value:
            # Permit different PNG compression only when decoded mask is identical.
            if name=='asia_mask.png' and Image.open(p).convert('RGBA').tobytes()==Image.open(io.BytesIO(value)).convert('RGBA').tobytes():
                continue
            raise SystemExit(f'Existing asset differs: {p}; nothing overwritten.')
    out.mkdir(parents=True,exist_ok=True)
    for name,value in outputs.items():
        p = out/name
        if not p.exists(): p.write_bytes(value)
        print(name,p.stat().st_size,digest(p.read_bytes()))


if __name__=='__main__':
    main()
