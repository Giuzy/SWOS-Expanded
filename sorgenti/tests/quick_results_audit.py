"""Statistical audit of the QUICK CE 2627 results (22/12/2026).
Input: a game log written with SWOS_QUICK_NEW_LOG=1 (F12+7 five-year jump of an unemployed career).
Checks, on the matches whose two teams have a complete strength (att/def > 0):
  1X2 split, goals per match, BTTS, 0-0, matches with 9+ goals, share of wins of the stronger side (effective strength),
  effect of the season boost, and the bounds of morale / stamina / form from the [cond] lines.
Usage: python quick_results_audit.py SWOS.log      (exit code 1 when a band is violated; bands = approved calibration)"""
import re, sys, statistics as st
rx = re.compile(r'\[quick-new\] event=(\d+) .*? day=(-?\d+) hid=\d+ aid=\d+ .*? (\d+)-(\d+) .*?att=([\d.]+)/([\d.]+) '
                r'def=([\d.]+)/([\d.]+) lam=[\d.]+/[\d.]+ eff=([\d.]+)/([\d.]+) boost=(-?\d+)/(-?\d+)')
seen, rows, cond = set(), [], []
for line in open(sys.argv[1], encoding='utf-8', errors='replace'):
    if line.startswith('[cond]'):
        m = re.search(r'mor=([\d.]+) sta=([\d.]+) form=(-?[\d.]+)', line)
        if m:
            cond.append(tuple(float(x) for x in m.groups()))
    elif line.startswith('[quick-new]'):
        m = rx.match(line)
        if m and m.group(1) not in seen:
            seen.add(m.group(1))
            rows.append(m.groups())
valid = [r for r in rows if min(float(r[4]), float(r[5]), float(r[6]), float(r[7])) > 0]
n = len(valid)
if n < 5000:
    sys.exit('too few matches with a complete strength: %d' % n)
h = sum(int(r[2]) > int(r[3]) for r in valid) / n
d = sum(int(r[2]) == int(r[3]) for r in valid) / n
goals = sum(int(r[2]) + int(r[3]) for r in valid) / n
btts = sum(int(r[2]) > 0 and int(r[3]) > 0 for r in valid) / n
zero = sum(int(r[2]) + int(r[3]) == 0 for r in valid) / n
big = sum(int(r[2]) + int(r[3]) >= 9 for r in valid) / n
dec = [r for r in valid if abs(float(r[8]) - float(r[9])) / max(float(r[8]), float(r[9])) > 0.1]
strong = sum((int(r[2]) > int(r[3])) if float(r[8]) > float(r[9]) else (int(r[3]) > int(r[2])) for r in dec) / len(dec)
hi = [r for r in valid if int(r[10]) - int(r[11]) > 30]
lo = [r for r in valid if int(r[10]) - int(r[11]) < -30]
hw = sum(int(r[2]) > int(r[3]) for r in hi) / len(hi)
lw = sum(int(r[2]) > int(r[3]) for r in lo) / len(lo)
bands = [('home win', h, .47, .54), ('draw', d, .18, .25), ('goals/match', goals, 2.6, 3.1), ('BTTS', btts, .44, .50),
         ('0-0', zero, .04, .08), ('9+ goals', big, 0, .008), ('stronger side wins', strong, .55, .65),
         ('home win with boost > +30', hw, .50, .65), ('home win with boost < -30', lw, .25, .40)]
bad = 0
print('matches with complete strength: %d of %d' % (n, len(rows)))
for name, v, lo_, hi_ in bands:
    ok = lo_ <= v <= hi_
    bad += not ok
    print('%-28s %.3f  band %.3f..%.3f  %s' % (name, v, lo_, hi_, 'OK' if ok else 'OUT'))
if cond:
    mor, sta, frm = ([c[i] for c in cond] for i in range(3))
    ok = min(mor) >= 10 and max(mor) <= 100 and min(sta) >= 0 and max(sta) <= 100 and min(frm) >= -50 and max(frm) <= 50
    bad += not ok
    print('morale %.1f..%.1f stamina %.1f..%.1f form %.1f..%.1f  %s' % (min(mor), max(mor), min(sta), max(sta), min(frm), max(frm),
          'OK' if ok else 'OUT OF BOUNDS'))
    late = cond[len(cond) // 2:]
    print('INFO: second half of the run, mean morale %.1f stamina %.1f form %.1f (drift of the CPU squads)' %
          tuple(st.mean(c[i] for c in late) for i in range(3)))
sys.exit(1 if bad else 0)
