#!/usr/bin/env python3
"""Offline v427 regional asset/anchor regression. Requires Pillow; not SDL."""
import hashlib
import re
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT / 'assets/ui/world'
SRC = (ROOT / 'sorgenti/src/expanded_world_map.c').read_text(encoding='utf-8')
ROW = re.compile(r'\{"[^"]+","([A-Z]{3})",(?:NULL|"[^"]*"),(-?\d+),(-?\d+),(-?\d+),(-?\d+),\d+,\{\{')
REGIONS = [
    ('africa', 'africa', 'Retro CAF Africa Map Screen.png', (1670, 942), 0xb1854edf, 0x1280c83b,
     [18101,11252,768,7962,1828,285,4991,3049,8097,7413,1891,1931,2067,3101,5497,332,978,1629,10127,4682,10791,11091,7728,1415,858,17068,10336,339,13190,603,1287,1926,10647,4903,13163,26605,144,275,6768,27,147,789,142,329,16794,8695,10020,10971,312,172,6120,6645,180,189]),
    ('south_america', 'south', 'SouthAmerica.png', (1670, 942), 0xd80d1d54, 0xfeb03197,
     [19366,14224,2436,1225,1132,3189,14523,94188,13037,5553,8806,29755,2242]),
    ('north_america', 'north', 'america2.png', (1648, 928), 0xdfed475d, 0x65608a3d,
     [12,157303,433,170,972,0,1062,280,22700,847,604,32,0,126918,16,20,40,838,133,20,40,4546,32,40,1428,32,1062,28,12,402,24,72,160,36,40]),
    ('oceania', 'oceania', 'Retro Pixel-Art Oceania Map.png', (1448, 1086), 0x8c490e9f, 0xdf231558,
     [644,99238,1146,1633,1257,7928,7767,797,2266,1499,599,1333]),
    ('asia', 'asia', 'asia_world_corrected.png', (1664, 936), 0xe98cd19f, 0xb2f7deb6,
     [36,633,144,62376,25,17592,8258,8287,8271,3907,480,298,1031,1781,2953,566,8054,4744,2354,106,20908,25,531,496,1763,597,994,1661,2412,2463,316,1511,50,1094,333,25,66,9753,405,94,3552,1285,1816,52,2967,0,0,0]),
]

def fnv(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xffffffff
    return h

def git_blob(path):
    data = path.read_bytes()
    return hashlib.sha1(f'blob {len(data)}\0'.encode() + data).hexdigest()

for name, group, doc, dims, base_hash, mask_hash, expected in REGIONS:
    path = ART / (name + '.png')
    assert path.read_bytes() == (ROOT / 'docs' / doc).read_bytes(), name
    base = Image.open(path).convert('RGBA')
    mask = Image.open(ART / (name + '_mask.png')).convert('RGBA')
    assert base.size == mask.size == dims
    assert fnv(base.tobytes()) == base_hash and fnv(mask.tobytes()) == mask_hash
    body = re.search(r'static const ExpRegionMapEntry rm_' + group + r'\[\]=\{([\s\S]*?)\n\};', SRC)[1]
    rows = ROW.findall(body)
    assert len(rows) == len(expected)
    count = [0] * (len(rows) + 1)
    for idx, (p, q) in enumerate(zip(base.getdata(), mask.getdata())):
        rid = q[0]
        assert rid < len(count) and q == (rid, rid, rid, 255)
        if rid:
            assert p[1] > p[0] and p[1] > p[2]
            if name == 'oceania':
                assert 24 <= idx // dims[0] < 839
        count[rid] += 1
    assert count[1:] == expected, (name, count[1:])
    for rid, (code, fx, fy, x, y) in enumerate(rows, 1):
        x, y = int(x), int(y)
        if expected[rid-1]:
            assert 0 <= x < dims[0] and 0 <= y < dims[1]
            assert mask.getpixel((x,y))[0] == rid, (name, code, x, y)
        else:
            assert (x,y) == (-1,-1)
    print(f'PASS {name}: {sum(v>0 for v in expected)} masks, {sum(expected)} pixels, exact approved base')

for name, expected in [('europe_land_texture.png', 0x2bcc89b3),
                       ('africa_land_texture.png', 0xb2c4bfd5)]:
    sample = Image.open(ART / name).convert('RGBA')
    assert sample.size == (64,64) and fnv(sample.tobytes()) == expected

for name, expected in [
    ('europe.png','0b41537167311c198608b873eb814bb7268768f6'),
    ('europe_mask.png','45afbb8eadcb90b7624cc7e6e5cdfbce48a2ce89')]:
    assert git_blob(ART / name) == expected
assert 'rm_north_reframe(' not in SRC
assert 'rm_base,map_source,&full' in SRC and 'rm_highlight,map_source,&full' in SRC
print('PASS: unchanged Europe assets, pinned samples, shared OFC crop, no double NA inset')
