"""Frozen CC0 Reep v0 identity/profile enrichment of existing research rows.
Not a squad/competition membership source; never writes game data.
"""
import csv
import hashlib
import re
import tempfile
import urllib.request
from collections import defaultdict
from pathlib import Path
from http_retry import fetch
from player_profiles import dob, evidence, merge_profiles
from player_roles import position_evidence, enrich
from role_backfill import owners_rows, qid, tm_id, needs
from alternative_sources import norm
from research_status import report

REVISION="0ec59faa5d81615b7a8200ae6121023a3bc14ce3"
VERSION="2026.25"
URL="https://raw.githubusercontent.com/withqwerty/reep/"+REVISION+"/data/people.csv"
BLOB="dc4441b1f94f05c36b807ed23f3a2b7dede5878d"
SIZE=65849459
FIELDS={"key_wikidata","type","name","full_name","date_of_birth","nationality","position","key_transfermarkt","key_sofifa"}

def pinned(data):
    return len(data)==SIZE and hashlib.sha1(("blob "+str(len(data))+"\0").encode()+data).hexdigest()==BLOB

def archive(cache):
    cache=Path(cache)
    path=cache/("reep-"+VERSION+"-people.csv")
    if path.exists():
        if not pinned(path.read_bytes()):
            raise ValueError("Reep cache hash mismatch; existing file preserved")
        return path
    data=fetch(urllib.request.Request(URL,headers={"User-Agent":"SWOS-Expanded-Research/1.2"}),timeout=120,limit=SIZE,total=240)
    if not pinned(data):
        raise ValueError("Reep source size/hash mismatch")
    cache.mkdir(parents=True,exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=cache,delete=False) as f:
        tmp=Path(f.name)
        f.write(data)
    try:tmp.replace(path)
    finally:tmp.unlink(missing_ok=True)
    return path

def targets(owners):
    out=defaultdict(list)
    for _,field,row in owners_rows(owners):
        key=("TM",tm_id(row.get("transfermarktPlayerId"))) if field=="transfermarkt_players" else ("WD",qid(row.get("player"))) if field in ("players","wikidata_undated_players") else None
        if key and key[1]:out[key].append(row)
    return out

def join(stream,wanted):
    reader=csv.DictReader(stream)
    if not FIELDS.issubset(reader.fieldnames or []):
        raise ValueError("Unexpected Reep CSV schema")
    matches=defaultdict(list)
    for row in reader:
        keys=[("WD",qid(row.get("key_wikidata"))),("TM",tm_id(row.get("key_transfermarkt")))]
        for key in keys:
            if key in wanted and row not in matches[key]:
                matches[key].append(row)
    return matches

def apply(cp,wanted,matches):
    changed=ambiguous=matched=0
    for key,rows in wanted.items():
        candidates=matches.get(key,[])
        if len(candidates)!=1 or candidates[0].get("type")!="player":
            ambiguous+=int(bool(candidates))
            continue
        p=candidates[0]
        names={norm(p.get(k) or "") for k in ("name","full_name")}-{""}
        for row in rows:
            if not names or norm(row.get("playerLabel") or "") not in names:
                ambiguous+=1
                continue
            matched+=1
            bio=[]
            birth=dob(p.get("date_of_birth"))
            if birth:bio+=evidence("birthDate",birth,"Reep",URL,sourceVersion=VERSION)
            if p.get("full_name"):bio+=evidence("fullName",p["full_name"],"Reep",URL,sourceVersion=VERSION)
            if p.get("nationality"):bio+=evidence("nationalityLead",p["nationality"],"Reep",URL,scope="REGISTER_NATIONALITY_NOT_SPORTING_VERIFIED",sourceVersion=VERSION)
            for column,provider,validator in (("key_wikidata","Wikidata",qid),("key_transfermarkt","Transfermarkt",tm_id),("key_sofifa","SoFIFA",tm_id)):
                value=validator(p.get(column))
                if value:bio+=evidence("providerId",value,"Reep",URL,provider=provider,sourceVersion=VERSION)
            update={"profileObservations":merge_profiles(bio)}
            if needs(row):update["positionObservations"]=position_evidence(p.get("position"),"Reep","REGISTER_CAREER_POSITION_NOT_EDITION",URL)
            changed+=int(enrich(cp,row,update))
    return matched,changed,ambiguous

def backfill(owners,cp,cache):
    wanted=targets(owners)
    if not wanted:return
    try:
        path=archive(cache)
        with path.open(encoding="utf-8-sig",newline="") as stream:
            matches=join(stream,wanted)
    except (OSError,ValueError,RuntimeError) as exc:
        report("Reep "+VERSION,"ERROR",str(exc))
        return
    matched,changed,ambiguous=apply(cp,wanted,matches)
    cp.save()
    report("Reep "+VERSION,"FOUND" if changed else "NO NEW DATA",f"{matched} matched observations; {changed} enriched; {ambiguous} ambiguous/name mismatch; no new membership")

def selftest():
    import io
    class CP:
        def update(self,old,**kw):old.update(kw)
    row={"playerLabel":"Example Person","transfermarktPlayerId":"123"}
    data="key_wikidata,type,name,full_name,date_of_birth,nationality,position,key_transfermarkt,key_sofifa\nQ42,player,Example Person,Example Person,2000-07-02,France,goalkeeper,123,999\n"
    wanted=targets([{"fifa":"FRA","transfermarkt_players":[row]}])
    matches=join(io.StringIO(data),wanted)
    assert apply(CP(),wanted,matches)==(1,1,0)
    assert apply(CP(),wanted,matches)==(1,0,0)
    assert row["positionObservations"][0]["swosCode"]==0
    assert {x["kind"] for x in row["profileObservations"]}=={"birthDate","fullName","nationalityLead","providerId"}
    assert apply(CP(),wanted,join(io.StringIO(data+data.split("\n")[1].replace("Q42","Q43")+"\n"),wanted))==(0,0,1)
    assert apply(CP(),wanted,join(io.StringIO(data.replace("Example Person","Different Person")),wanted))==(0,0,1)
    assert apply(CP(),wanted,join(io.StringIO(data.replace(",player,",",coach,")),wanted))==(0,0,1)
