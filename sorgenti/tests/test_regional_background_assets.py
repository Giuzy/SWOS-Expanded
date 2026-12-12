#!/usr/bin/env python3
"""Offline v429 regional asset/anchor regression. Requires Pillow; not SDL."""
import hashlib
import re
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT / 'assets/ui/world'
SRC = (ROOT / 'sorgenti/src/expanded_world_map.c').read_text(encoding='utf-8')
ROW = re.compile(r'\{"[^"]+","([A-Z]{3})",(?:NULL|"[^"]*"),(-?\d+),(-?\d+),(-?\d+),(-?\d+),\d+,\{\{')
REGIONS = [
    ('africa', 'africa', 'Retro CAF Africa Map Screen.png', (1670, 942), 0xb1854edf, 0x85499c2e,
     [18286,11073,682,7608,1685,201,4929,2879,8279,7080,1846,1616,1734,2998,5185,322,833,1543,10082,5016,10033,11022,7481,1483,1017,16624,9727,387,12694,581,1339,1621,10271,4441,12825,26142,350,580,6372,120,266,783,190,374,17203,8653,9794,10946,274,327,6031,6857,351,243]),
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
    if name == 'africa':
        # The approved original PNG retains the yellow inline; only verified
        # unselectable bright-interior seam pixels are drawn at load time.
        patch = re.search(r'rm_caf_border_pixels\[\]=\{([\s\S]*?)\n\};', SRC)[1]
        pixels = [int(x) for x in re.findall(r'(\d+)u', patch)]
        assert len(pixels) == 578 and pixels == sorted(set(pixels))
        ids = mask.getchannel('R').tobytes()
        w, h = dims
        for i, rid in enumerate(ids):
            if rid:
                if i % w + 1 < w:
                    assert ids[i+1] in (0, rid), ('CAF horizontal seam', i)
                if i + w < len(ids):
                    assert ids[i+w] in (0, rid), ('CAF vertical seam', i)
        def eligible(p):
            r, g, b, _ = p
            return (g > 145 and g > r+25 and g > b+40 and
                    not (r >= 100 and g >= 140 and b < 110 and r*5 >= g*3 and r <= g+35))
        stroke = set()
        for i in pixels:
            assert 0 <= i < w*h and ids[i] == 0
            x, y = i % w, i // w
            assert eligible(base.getpixel((x, y)))
            for dy in range(-2, 3):
                for dx in range(-2, 3):
                    if dx*dx+dy*dy <= 5 and 0 <= x+dx < w and 0 <= y+dy < h:
                        if eligible(base.getpixel((x+dx, y+dy))):
                            stroke.add((x+dx, y+dy))
        assert len(stroke) == 3402
        display_mask = mask.copy()
        for xy in stroke:
            base.putpixel(xy, (1,114,1,255))
            display_mask.putpixel(xy, (0,0,0,255))
        assert fnv(base.tobytes()) == 0x0633e90a
        assert fnv(display_mask.tobytes()) == 0xf565f605
        display_ids = display_mask.getchannel('R').tobytes()
        assert all(display_ids.count(i) > 0 for i in range(1,55))
        for i, row in enumerate(ROW.findall(re.search(r'static const ExpRegionMapEntry rm_africa\[\]=\{([\s\S]*?)\n\};', SRC)[1]), 1):
            assert display_mask.getpixel((int(row[3]), int(row[4])))[0] == i
        assert all(display_mask.getpixel(xy)[0] == 0 for xy in stroke)
        assert 'if(region!=80u)return 1;' in SRC
        assert 'rm_caf_complete_borders(rm_rgba,rm_mask)' in SRC
        print('PASS CAF: 54 separated masks, 3402 thickened border pixels; inline and all anchors preserved')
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
