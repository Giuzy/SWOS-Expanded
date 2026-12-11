#!/usr/bin/env python3
"""Prepare the approved Oceania map assets offline; Pillow is already used by the font tools."""
import argparse
import hashlib
import io
import json
from collections import deque
from pathlib import Path
from PIL import Image

BASE_SHA = 'a0250a4d549cfd71ed1b26f8f834aeff01d493b58e6b4f44a1d40559a7c2ae78'
SIZE = (1671, 941)
CODES = ('ASA','AUS','COK','FIJ','NCL','NZL','PNG','SAM','SOL','TAH','TGA','VAN')
SEEDS = {
    'ASA': [(1388,393)],
    'AUS': [(784,566),(822,785),(710,691),(833,772),(767,769),(802,815),(734,384),(625,401),(762,458),(450,538)],
    'COK': [(1450,433),(1421,457),(1471,456),(1452,458),(1454,486)],
    'FIJ': [(1218,456),(1204,482),(1246,482),(1219,484),(1261,482),(1226,505),(1196,510)],
    'NCL': [(1026,530),(1070,545)],
    'NZL': [(1133,672),(1047,764),(1103,722),(1136,768),(997,826)],
    'PNG': [(891,239),(941,239),(951,287),(831,294)],
    'SAM': [(1299,356),(1328,363)],
    'SOL': [(1016,304),(1088,329),(1023,335),(1073,357),(1134,362)],
    'TAH': [(1541,479),(1572,484),(1577,516)],
    'TGA': [(1292,519),(1312,517),(1302,543),(1290,569)],
    'VAN': [(1067,394),(1053,424),(1064,420),(1062,440),(1062,461),(1067,490),(1080,511)],
}
ANCHORS = [(1401,390),(790,578),(1422,457),(1185,483),(1006,523),(1033,780),
           (826,297),(1299,354),(1127,362),(1545,484),(1290,568),(1040,423)]
NEIGHBORS = ((0,-1),(-1,0),(1,0),(0,1),(-1,-1),(1,-1),(-1,1),(1,1))


def digest(data):
    return hashlib.sha256(data).hexdigest()


def png_bytes(image):
    buf = io.BytesIO()
    image.save(buf, format='PNG', optimize=True)
    return buf.getvalue()


def make_mask(base):
    w,h = base.size
    rgb = base.tobytes()
    green = bytearray(w*h)
    strong = bytearray(w*h)
    for i in range(w*h):
        r,g,b = rgb[3*i:3*i+3]
        if g>r and g>b and not (i//w<310 and i%w<350):
            green[i] = 1
            strong[i] = g>70 and b<120
    visited = bytearray(w*h)
    mask = bytearray(w*h)
    for k,code in enumerate(CODES,1):
        for sx,sy in SEEDS[code]:
            seed = sy*w+sx
            if not green[seed]:
                raise ValueError(f'Invalid approved-art seed: {code} {(sx,sy)}')
            if visited[seed]:
                if mask[seed] not in (0,k):
                    raise ValueError('Overlapping territory seed')
                continue
            q = deque([seed]); visited[seed] = 1
            while q:
                i = q.popleft(); y,x = divmod(i,w)
                # Preserve the drawn stepped New Guinea border: no Indonesian land.
                east = code!='PNG' or (sx,sy)!=(831,294) or x >= (797 if 284<=y<=315 else 792)
                if strong[i] and east:
                    if mask[i] not in (0,k):
                        raise ValueError('Overlapping mask')
                    mask[i] = k
                for dx,dy in NEIGHBORS:
                    nx,ny = x+dx,y+dy
                    if 0<=nx<w and 0<=ny<h:
                        j = ny*w+nx
                        if green[j] and not visited[j]:
                            visited[j] = 1; q.append(j)
    # One-pixel connected green edge only; never expand onto sea or black coast.
    raw = bytes(mask)
    for i,k in enumerate(raw):
        if not k: continue
        y,x = divmod(i,w)
        for dx,dy in NEIGHBORS:
            nx,ny = x+dx,y+dy
            if 0<=nx<w and 0<=ny<h:
                j = ny*w+nx
                if green[j] and not raw[j] and rgb[3*j+1]>35 and not mask[j]:
                    mask[j] = k
    for k,(x,y) in enumerate(ANCHORS,1):
        if mask[y*w+x]!=k:
            raise ValueError(f'Territory anchor mismatch: {CODES[k-1]}')
    if set(mask)!=set(range(13)) or any(k and not green[i] for i,k in enumerate(mask)):
        raise ValueError('Mask validation failed')
    print('Mask pixels:', {c:mask.count(k) for k,c in enumerate(CODES,1)})
    return Image.frombytes('L',(w,h),bytes(mask)).convert('RGB')


def make_flags(ranking, codes=CODES):
    data = json.loads(ranking.read_text(encoding='utf-8'))
    if data['flagSize'] not in ([12,8], {'width':12,'height':8}, {'w':12,'h':8}):
        raise ValueError('Unexpected flag geometry')
    rows = {r['code']:r for r in data['records']}
    palette = {c:tuple(bytes.fromhex(v))+(255,) for c,v in data['palette'].items()}
    atlas = Image.new('RGBA',(48*len(codes),34))
    px = atlas.load()
    wave = (1,0,0,1,1,2,2,1,1,0,0,1)
    for n,code in enumerate(codes):
        flag = rows[code]['flag']
        if len(flag)!=96 or any(c not in palette for c in flag):
            raise ValueError(f'Bad flag: {code}')
        for y in range(32):
            for x in range(48):
                px[n*48+x,y+wave[x//4]] = palette[flag[(y//4)*12+x//4]]
    return atlas


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image',type=Path,nargs='?',help='Approved PNG in docs (auto-detected by SHA if omitted)')
    parser.add_argument('--root',type=Path,default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    root = args.root.resolve()
    src = args.image
    if src is None:
        src = next((p for p in (root/'docs').rglob('*.png') if p.stat().st_size==1900105 and digest(p.read_bytes())==BASE_SHA),None)
        if src is None:
            raise SystemExit('Approved Oceania PNG not found. Pass its exact path.')
    original = src.read_bytes()
    if digest(original)!=BASE_SHA:
        raise SystemExit('Approved PNG SHA mismatch; nothing written.')
    base = Image.open(io.BytesIO(original)).convert('RGB')
    if base.size!=SIZE:
        raise SystemExit('Approved PNG geometry mismatch.')
    mask = png_bytes(make_mask(base))
    flags = png_bytes(make_flags(root/'data_json/worlds/2627/rankings/fifa_nations.json'))
    out = root/'assets/ui/world'
    outputs = {'oceania.png':original,'oceania_mask.png':mask,'oceania_flags.png':flags}
    for name,value in outputs.items():
        p = out/name
        if p.exists() and p.read_bytes()!=value:
            raise SystemExit(f'Existing asset differs: {p}; nothing overwritten.')
    out.mkdir(parents=True,exist_ok=True)
    for name,value in outputs.items():
        p = out/name
        if not p.exists(): p.write_bytes(value)
        print(name,len(value),digest(value))


if __name__=='__main__':
    main()
