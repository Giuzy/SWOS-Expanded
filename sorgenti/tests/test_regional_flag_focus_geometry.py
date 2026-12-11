#!/usr/bin/env python3
"""Static reference-canvas audit; not SDL, screenshot or gameplay."""
import re
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
src = (ROOT / 'src/expanded_world_map.c').read_text(encoding='utf-8')
eu = (ROOT / 'include/expanded_world_map_europe.h').read_text(encoding='utf-8')
row = re.compile(r'\{"[^"]+","([A-Z]{3})",(?:NULL|"[^"]*"),(-?\d+),(-?\d+),(-?\d+),(-?\d+),\d+,\{\{')
groups = [('europe', eu)] + re.findall(r'static const ExpRegionMapEntry (rm_\w+)\[\]=\{([\s\S]*?)\n\};', src)
dims = re.search(r'RM_MAP_FW=(\d+), RM_MAP_FH=(\d+)', src)
w,h = map(int,dims.groups())
k = float(re.search(r'#define RM_MAP_FOCUS_SCALE ([\d.]+)f', src)[1])
assert (w,h,k) == (40,30,1.25)
total = pairs = 0
errors = []
for name, body in groups:
    pts = [(code,int(x),int(y)-(28 if name=='europe' else 0)) for code,x,y,lx,ly in row.findall(body)]
    total += len(pts)
    bad = []
    for i,(code,x,y) in enumerate(pts):
        assert w*k/2 <= x <= 1664-w*k/2 and h*k/2 <= y <= 936-h*k/2
        for other,u,v in pts[:i]:
            pairs += 1
            assert abs(x-u)>=w or abs(y-v)>=h, (name,code,other,'inactive')
            if abs(x-u)<w*(1+k)/2 and abs(y-v)<h*(1+k)/2:
                bad.append((code,other,abs(x-u),abs(y-v)))
    print(name,len(pts),'potential selected overlaps',len(bad),bad)
    errors.extend((name,*p) for p in bad)
assert total==217 and pairs==4783
assert not errors, ('selected overlap: publication blocked',errors)
print(f'PASS: {total} flag centres, {pairs} pairs, selected/inactive bounds and spacing')
