#!/usr/bin/env python3
"""Offline asset verification, not SDL/gameplay. Requires Pillow."""
import argparse
import hashlib
import io
import subprocess
import re
from pathlib import Path
from PIL import Image

BASE_SHA = 'ac6fc1a2282b0627faa25fa43b99186e8004ffafbc417f571c7ab2401de6f9de'
MASK_SHA = 'c47f613aa853e1ae1ccde80076d2eca680e4158ee637862c766163184ec3424d'
SOURCE_SHA = 'b10b7c0b6b036dfc4a7c5b6bfa8853836087b2d19b7e0edeef11bbe1ce538cb6'
CODES = 'ALB ARM AUT AZE BLR BEL BUL CRO CYP CZE DEN ENG EST FRO FIN FRA GEO GER GRE NED HUN ISL ISR ITA LVA LIE LTU LUX MKD MLT MDA NIR NOR POL POR IRL ROU RUS SMR SCO SVK SVN ESP SWE SUI TUR UKR WAL SRB AND BIH GIB KAZ KOS MNE'.split()

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def verify(base, mask, header, source):
    assert sha(base) == BASE_SHA and sha(mask) == MASK_SHA
    # The editable docs PNG is now an unfinished replacement, not v425 art.
    source_data = source.read_bytes() if source is not None else subprocess.check_output(
        ['git', '-C', str(Path(__file__).resolve().parents[2]), 'cat-file', 'blob',
         '4018fe9b7be03e800f31668b3947ea8460e6a607'])
    assert hashlib.sha256(source_data).hexdigest() == SOURCE_SHA
    a, m = [Image.open(p).convert('RGBA') for p in (base, mask)]
    s = Image.open(io.BytesIO(source_data)).convert('RGBA')
    assert a.size == m.size == s.size == (1671, 941)
    rows = re.findall(r'\{"([^"]+)","([A-Z]{3})",(?:NULL|"[^"]*"),(\d+),(\d+),(\d+),(\d+),0,\{\{0,0\}\}\}', header.read_text(encoding='utf-8'))
    assert [r[1] for r in rows] == CODES
    count = [0]*56
    changed = 0
    for idx, (p, q, original) in enumerate(zip(a.getdata(), m.getdata(), s.getdata())):
        rid = q[0]
        assert rid <= 55 and q == (rid, rid, rid, 255)
        if rid:
            y, x = divmod(idx, 1671)
            assert x >= 360 and 28 <= y < 941-28  # lossless display translation
            assert p[1] > p[0] and p[1] > p[2]
            assert original[1] > original[0]+25 and original[1] > original[2]+40
        count[rid] += 1
        if p != original:
            changed += 1
            assert not rid and original[1] > original[0]+25 and original[1] > original[2]+40
    assert sum(count[1:]) == 386418 and all(count[1:])
    positions = []
    for i, row in enumerate(rows, 1):
        _, _, fx, fy, x, y = row
        fx, fy, x, y = map(int, (fx, fy, x, y))
        assert m.getpixel((x,y))[0] == i
        assert 20 <= fx <= 1644 and 15 <= fy-28 <= 921
        assert not (fx < 384 and 345 < fy-28 < 579)
        assert not (fx > 1456 and 740 < fy-28 < 866)
        assert all(abs(fx-u)>=40 or abs(fy-v)>=30 for u,v in positions)
        positions.append((fx,fy))
    assert count[49]+count[54]+count[55] == 3456
    print(f'PASS: 55 masks / 49 historic identities, {sum(count[1:])} green pixels, {changed} local border pixels, 55 anchors, 1485 flag pairs, historical union 3456 pixels')

if __name__ == '__main__':
    root = Path(__file__).resolve().parents[2]
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--base', type=Path, default=root/'assets/ui/world/europe.png')
    p.add_argument('--mask', type=Path, default=root/'assets/ui/world/europe_mask.png')
    p.add_argument('--header', type=Path, default=root/'sorgenti/include/expanded_world_map_europe.h')
    p.add_argument('--source', type=Path, default=None, help='Override pinned original source with a local PNG')
    a = p.parse_args()
    verify(a.base, a.mask, a.header, a.source)
