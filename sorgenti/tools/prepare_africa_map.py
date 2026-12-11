#!/usr/bin/env python3
"""Prepare CAF UI assets from the exact user-approved PNG (Pillow, offline)."""
import argparse
import heapq
import io
import re
from array import array
from itertools import combinations
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter
from prepare_oceania_map import digest, png_bytes, make_flags

BASE_SHA = 'c34c1299b1f9a6150317e7ddb3869b8a5f5a3e125d0835ebf0502248996528f2'
SIZE = (1670, 942)
BASE_BYTES = 1888912
# Extra seeds cover the visible islands of one federation, not new IDs.
EXTRA = {'COM':[(1195,555),(1189,565)], 'CPV':[(482,290),(475,301),(459,305),(468,286)],
         'SEY':[(1319,492),(1330,501)], 'STP':[(708,449)]}
# Close open art boundaries in the mask only. The Sudan/South Sudan seam
# is an approximate graphic partition, not a certified political boundary.
SEAMS = [
    [(834,97),(834,80)], [(750,120),(750,91)], [(1002,147),(992,126)],
    [(538,242),(525,242)], [(623,392),(618,415)], [(681,385),(681,399)],
    [(696,370),(696,397)], [(703,385),(703,399)], [(1000,750),(998,759)],
    [(999,749),(1020,749)], [(795,768),(789,781)], [(743,439),(731,438)],
    [(744,450),(731,450)], [(1202,451),(1202,465)],
    [(988,299),(1000,309),(1021,306),(1040,315),(1060,311),(1078,327),(1109,320)],
]
LIMITS = {
    'TUN':[(834,80),(850,80),(877,100),(864,111),(859,122),(850,132),(843,140),(832,150),(831,136),(824,128),(824,117),(833,110)],
    'SWZ':[(985,738),(992,742),(1000,749),(998,758),(980,757),(973,751),(974,744)],
    'EQG':[(731,439),(745,436),(750,444),(746,450),(731,450)],
}


def read_rows(root):
    src = (root/'sorgenti/src/expanded_world_map.c').read_text(encoding='utf-8')
    part = src.split('static const ExpRegionMapEntry rm_africa[]={',1)[1].split('};',1)[0]
    rows = [(c,int(fx),int(fy),int(x),int(y)) for c,fx,fy,x,y in re.findall(
        r'\{"[^"]+","([A-Z]{3})",(?:NULL|"[^"]*"),(\d+),(\d+),(\d+),(\d+),0,',part)]
    if len(rows)!=54 or len({r[0] for r in rows})!=54:
        raise ValueError('CAF art table must match all 54 catalogue rows')
    for c,fx,fy,x,y in rows:
        if not (400<=fx<=1664-26 and 60<=fy<=865 and 0<=x<SIZE[0] and 0<=y<SIZE[1]):
            raise ValueError(f'Bad CAF anchor: {c}')
    for a,b in combinations(rows,2):
        if abs(a[1]-b[1])<52 and abs(a[2]-b[2])<38:
            raise ValueError(f'Overlapping outlined CAF flags: {a[0]} {b[0]}')
    return rows


def neighbors(p,w,h):
    y,x=divmod(p,w)
    if x: yield p-1
    if x<w-1: yield p+1
    if y: yield p-w
    if y<h-1: yield p+w


def make_mask(base,rows):
    w,h=base.size
    n=w*h
    rgb=base.tobytes()
    green=bytearray(n)
    strong=bytearray(n)
    for i in range(n):
        r,g,b=rgb[i*3:i*3+3]
        if 400<=i%w<=1370 and 75<=i//w<=870 and g>r and g>b and g>105:
            green[i]=1
            strong[i]=int(g>r+15 and g>b+40 and g>110)
    # Cost near the already-drawn borders penalizes leakage through antialias.
    a=Image.frombytes('L',(w,h),bytes(strong))
    near=a.filter(ImageFilter.MinFilter(3)).tobytes()
    core=a.filter(ImageFilter.MinFilter(7)).tobytes()
    seam=Image.new('L',(w,h)); d=ImageDraw.Draw(seam)
    for line in SEAMS: d.line(line,fill=1,width=5)
    seam=seam.tobytes()
    ids={row[0]:k for k,row in enumerate(rows,1)}
    limits=Image.new('L',(w,h)); ld=ImageDraw.Draw(limits)
    for code,poly in LIMITS.items(): ld.polygon(poly,fill=ids[code])
    limits=limits.tobytes()
    restricted={ids[c] for c in LIMITS}
    eligible=bytes(green)
    for i in range(n):
        if seam[i]: green[i]=0; strong[i]=0
    cost=bytearray(n)
    for i in range(n):
        if green[i]: cost[i]=240 if not strong[i] else 40 if not near[i] else 10 if not core[i] else 1
    mask=bytearray(n)
    dist=array('I',[0xffffffff])*n
    heap=[]
    seeds=[]
    for k,(code,fx,fy,x,y) in enumerate(rows,1):
        for x,y in [(x,y)]+EXTRA.get(code,[]):
            p=y*w+x
            if not green[p] or (mask[p] and mask[p]!=k):
                raise ValueError(f'Bad CAF territory seed: {code} {(x,y)}')
            if (limits[p] and limits[p]!=k) or (k in restricted and limits[p]!=k):
                raise ValueError(f'CAF seed outside drawn limits: {code}')
            seeds.append((p,k))
            mask[p]=k; dist[p]=0
            heapq.heappush(heap,(0,k,p))
    while heap:
        dd,k,p=heapq.heappop(heap)
        if dd!=dist[p] or mask[p]!=k: continue
        for q in neighbors(p,w,h):
            if not green[q] or (limits[q] and limits[q]!=k) or (k in restricted and limits[q]!=k): continue
            nd=dd+max(cost[p],cost[q])
            if nd<dist[q] or (nd==dist[q] and k<mask[q]):
                dist[q]=nd; mask[q]=k
                heapq.heappush(heap,(nd,k,q))
    # Restore eligible pixels of closed seams from adjacent same-art land.
    pending={i for i in range(n) if seam[i] and eligible[i] and not mask[i]}
    while pending:
        updates=[]
        for p in sorted(pending):
            ks=[mask[q] for q in neighbors(p,w,h) if mask[q] and
                (not limits[p] or limits[p]==mask[q]) and (mask[q] not in restricted or limits[p]==mask[q])]
            if ks: updates.append((p,min(set(ks),key=lambda k:(-ks.count(k),k))))
        if not updates: break
        for p,k in updates: mask[p]=k; pending.remove(p)
    if set(mask)!=set(range(55)) or any(mask[p]!=k for p,k in seeds):
        raise ValueError('CAF mask missing country or island seed')
    if any(k and not eligible[i] for i,k in enumerate(mask)):
        raise ValueError('CAF mask outside eligible green artwork')
    print('Mask pixels:',{row[0]:mask.count(k) for k,row in enumerate(rows,1)})
    return Image.frombytes('L',(w,h),bytes(mask)).convert('RGB')


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image',type=Path,nargs='?',help='Approved PNG in docs (auto-detected by SHA if omitted)')
    parser.add_argument('--root',type=Path,default=Path(__file__).resolve().parents[2])
    args=parser.parse_args()
    root=args.root.resolve()
    src=args.image
    if src is None:
        src=next((p for p in (root/'docs').rglob('*.png') if p.stat().st_size==BASE_BYTES and digest(p.read_bytes())==BASE_SHA),None)
        if src is None: raise SystemExit('Approved CAF PNG not found. Pass its exact path.')
    original=src.read_bytes()
    if digest(original)!=BASE_SHA: raise SystemExit('Approved CAF PNG SHA mismatch; nothing written.')
    base=Image.open(io.BytesIO(original)).convert('RGB')
    if base.size!=SIZE: raise SystemExit('Approved CAF PNG geometry mismatch.')
    rows=read_rows(root)
    mask=png_bytes(make_mask(base,rows))
    flags=png_bytes(make_flags(root/'data_json/worlds/2627/rankings/fifa_nations.json',tuple(r[0] for r in rows)))
    out=root/'assets/ui/world'
    outputs={'africa.png':original,'africa_mask.png':mask,'africa_flags.png':flags}
    for name,value in outputs.items():
        p=out/name
        if p.exists() and p.read_bytes()!=value: raise SystemExit(f'Existing asset differs: {p}; nothing overwritten.')
    out.mkdir(parents=True,exist_ok=True)
    for name,value in outputs.items():
        p=out/name
        if not p.exists(): p.write_bytes(value)
        print(name,len(value),digest(value))


if __name__=='__main__':
    main()
