#!/usr/bin/env python3
"""Read-only derivation of WORLD catalogue denominators. No sporting import.
Run after catalogue changes; compare arrays with expanded_world_map_totals.h.
An unrecognised global catalogue row needs explicit family/scope review.
"""
import json
import re
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
def read(p):
    return (ROOT / p).read_text(encoding="utf-8")
def load(p):
    return json.loads(read(p))
def totals():
    regions = ("EUROPE","AFRICA","SOUTH_AMERICA","NORTH_AMERICA","ASIA","OCEANIA")
    nat = read("sorgenti/include/expanded_national_2627.h")
    rows = re.findall(r'\{\{(\d+),(\d+),(\d+),(\d+),(\d+)\},(\d+),"([A-Z]{3})","[^"]*","[^"]*",(\d+)\}', nat)
    assert len(rows) == 211 and len({x[6] for x in rows}) == 211
    modern = {x[6]:int(x[7])-80 for x in rows}
    homes = {x[6]:int(x[3]) for x in rows}
    q = load("data_json/competitions/qualifying.json")["groups"]
    tables = ("_europeTable","_africaTable","_southAmericaTable","_northAmericaTable","_asiaTable","_oceaniaTable")
    old = {h:i for i,name in enumerate(tables) for g in q if g["id"]==name for h in g["countries"] if h!=255}
    idx = load("docs/competition_research/INDEX.json")["rowPath"]
    matrix = load("docs/competition_research/closure/AUTOMATIC_INSERTION.json")
    c97, c26 = [0]*6,[0]*6
    domestic = {"LEAGUE_DIVISION.json","NATIONAL_CUP.json","LEAGUE_CUP.json"}
    global_club = {89:(0,),90:(0,),165:(0,),178:(2,),423:(2,),424:(2,),425:(2,),426:(3,),427:(4,),428:(4,),429:(4,),430:(1,),431:(1,),432:(1,),433:(5,),434:tuple(range(6)),525:(0,),526:(0,),527:(0,)}
    global_club.update({n:(2,) for n in range(435,448)})
    global_national = set(range(91,100))|set(range(103,112))|set(range(166,178))|set(range(528,537))
    global_skip = {100,101,102,321}|set(range(179,186))|set(range(483,521))
    for rid,p in idx.items():
        n=int(rid); area,c,w,k=p.split("/")
        if c=="INTERNATIONAL":
            if n in global_club:
                for i in global_club[n]: (c97 if w=="9697" else c26)[i]+=1
            elif n not in global_national and n not in global_skip:
                raise ValueError("unreviewed international family "+rid+" "+p)
            continue
        if k not in domestic: continue # derived playoff/split/group specs
        if w=="9697":
            c97[old.get(homes.get(c,255),regions.index(area))]+=1
        elif w=="2627":
            if n!=320: c26[modern[c]]+=1 # possible Copa Bolivia alias, no duplicate
        else: raise ValueError(w)
    extra=matrix["ceOnlyEntries"]
    keys=set()
    for e in extra:
        assert e["world"]=="2627" and e["researchKey"] not in keys
        keys.add(e["researchKey"])
        # Existing CE-only entries are domestic club competitions. Future
        # international/national additions require a reviewed scope.
        assert e["country"] in modern and e["inventoryPath"].split("/")[1]==e["country"]
        c26[modern[e["country"]]]+=1
    files=[ROOT/"sorgenti/include/expanded_nominal_world_2627.h"]+sorted((ROOT/"sorgenti/include").glob("expanded_nominal_world_group*_2627.h"))
    nominal=[]
    for p in files:
        nominal+=re.findall(r'\{0x[0-9a-fA-F]+u,"[^"]+","[^"]+",expNominal_([A-Z]{3}),',p.read_text(encoding="utf-8"))
    assert len(nominal)==len(set(nominal))
    for c in nominal:
        if f"2627:{c}:DIV1" not in keys: c26[modern[c]]+=1
    f97=[load(f"data_json/teams/{r}.json")["count"] for r in regions]
    f26=[sum(x==i for x in modern.values()) for i in range(6)]
    # Each region: own continental championship, WC qualifying family,
    # global FIFA WC. EURO qualifying rounds belong to EURO. Plus modern
    # UEFA NL and the 10 explicitly approved national competitions in
    # GAME_DESIGN (28/11/2026); Arab Cup and Finalissima span two regions.
    n97=[3]*6
    n26=[5,6,4,4,9,3]
    return f97,f26,c97,c26,n97,n26
if __name__=="__main__":
    a=totals()
    for i,name in enumerate(("Federation","Club","National")):
        print("kExpWorld"+name+"Total[2][6] = "+str(a[i*2:i*2+2]))
