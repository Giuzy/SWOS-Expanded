#!/usr/bin/env python3
"""Bounded research matrix queries; country-sync writes only with explicit --apply."""
import argparse,json,sys
from collections import Counter
from pathlib import Path
from matrix_storage import raw,read_index,read_row,read_matrix,selftest,key
import country_data
import country_operational
MATRIX=Path(__file__).resolve().parents[2]/"docs/competition_research/closure/AUTOMATIC_INSERTION.json"
LEGACY=("name","identity","participants","format","calendar","regulation","movement","qualification","july1","evolution")
READY_ORDER=("identity","participants","format","regulation","roundDates","competitionDays","qualification","movement","july1","seasonChange","evolution","name","calendar")
OPERATIONAL=("name","identity","participants","format","regulation","movement","qualification","july1","roundDates","competitionDays","evolution","seasonChange")
ROSTER=Path(__file__).resolve().parents[2]/"SWOS_Roster_Research/results_2627/countries"
_roster_cache={}
def roster_state(code):
    """2627 roster readiness of a country from its existing shard (read-only):
    [clubs with roster gaps, missing roster slots, NO DATA clubs, new target clubs];
    None when the country has no shard. Country level only: club->competition
    membership is not in the shard."""
    if code in _roster_cache:return _roster_cache[code]
    f=ROSTER/f"{code}.json";v=None
    if code and f.is_file():
        d=json.loads(f.read_text(encoding="utf-8"));g=d.get("existing_club_gaps",{}) or {}
        v=[len(g),sum(int(x.get("capacity_gap",0) or 0) for x in g.values()),
           sum(x.get("status")=="NO DATA" for x in g.values()),len(d.get("targets",[]) or [])]
    _roster_cache[code]=v;return v
def emit(x):print(json.dumps(x,ensure_ascii=False,separators=(",",":")))
def states(r,mode):return r.get("operationalFields" if mode=="operational" else "fields",{})
def label(r,mode):
    status=r.get("operationalStatus" if mode=="operational" else "status","UNREVIEWED")
    # Research-only candidate IDs use a stable prefix; derive their field status
    # instead of trusting the old hardcoded INCOMPLETA value in existing shards.
    technical_id=str(r.get("technicalIdentity",{}).get("id",""))
    research_only=technical_id.startswith("reviewed:")
    if mode=="operational" and research_only:
        from candidate_registration import summarize_fields
        status=summarize_fields(states(r,mode))["operationalStatus"]
    result={"id":r.get("row",r.get("researchKey")),"world":r["world"],"name":r.get("name"),
            "status":status,"fields":states(r,mode),"path":r.get("path",r.get("inventoryPath"))}
    if research_only:
        result["ceStatus"]="NON REGISTRATA"
    return result


def status_selftest():
    from candidate_registration import FIELDS, summarize_fields
    complete={k:"V" for k in FIELDS};complete["july1"]="NA"
    row={"world":"2627","name":"Complete","technicalIdentity":{"id":"reviewed:abc"},
         "operationalFields":complete,"operationalStatus":"INCOMPLETA_RESEARCH_ADVANCED",
         "fields":{"name":"I"},"status":"I"}
    assert summarize_fields(complete)["operationalStatus"]=="COMPLETA_VERIFICATA"
    assert label(row,"operational")["status"]=="COMPLETA_VERIFICATA"
    assert label(row,"operational")["ceStatus"]=="NON REGISTRATA"
    assert label(row,"legacy")["status"]=="I" and label(row,"legacy")["ceStatus"]=="NON REGISTRATA"
    partial=dict(complete,format="P")
    assert label(dict(row,operationalFields=partial),"operational")["status"]=="PARZIALE_RESEARCH_ADVANCED"
    incomplete=dict(complete,regulation="I")
    assert label(dict(row,operationalFields=incomplete),"operational")["status"]=="INCOMPLETA_RESEARCH_ADVANCED"
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("command",choices=("summary","progress","country","missing","next","show","validate","self-test","evidence","readiness","country-data","country-sync","country-gaps","annual-review","annual-registration","country-review-refs","country-compact-refs","crest-review","annual-native","annual-pool-review","annual-release-review"))
    p.add_argument("target",nargs="?")
    p.add_argument("--matrix",type=Path,default=MATRIX)
    p.add_argument("--world",choices=("9697","2627"))
    p.add_argument("--country")
    p.add_argument("--year",type=int,help="research edition for annual-review/annual-registration, separate from game world")
    p.add_argument("--mode",choices=("legacy","operational"),default="operational")
    p.add_argument("--field")
    p.add_argument("--limit",type=int,default=20)
    p.add_argument("--offset",type=int,default=0)
    p.add_argument("--full",action="store_true")
    p.add_argument("--apply",action="store_true",help="persist country-sync, reviewed/compacted references or derived annual-registration; never publish game data")
    p.add_argument("--review-file",type=Path,help="explicit reference review/compaction JSON")
    a=p.parse_args()
    if a.apply and a.command not in ("country-sync","annual-registration","country-review-refs","country-compact-refs","crest-review","annual-native"):p.error("--apply requires country-sync, country-review-refs or annual-registration")
    if a.review_file and a.command not in ("country-review-refs","country-compact-refs","crest-review"):p.error("--review-file requires a reference command")
    if a.command=="country-review-refs" and a.review_file and not a.apply:p.error("country-review-refs --review-file requires --apply")
    if a.command=="crest-review":
        if not a.target or a.world!="2627" or a.country or a.year is not None:
            p.error("crest-review requires FIFA code and --world 2627")
        if a.apply and not a.review_file:p.error("--apply requires explicit crest review JSON")
        if a.matrix.resolve()!=MATRIX.resolve():p.error("crest-review requires repository sources")
        root=Path(__file__).resolve().parents[2]
        compiler=str(root/'tools/data_compiler')
        if compiler not in sys.path:sys.path.insert(0,compiler)
        import asset_bindings
        try:
            request=json.loads(a.review_file.read_text(encoding="utf-8-sig")) if a.review_file else None
            emit(asset_bindings.review(root,a.target.upper(),request=request,apply=a.apply))
        except (ValueError,KeyError,TypeError,OSError) as exc:
            emit({"status":"BLOCKED","reason":str(exc)});raise SystemExit(2)
        return
    if a.command=="country-compact-refs":
        if not a.target or not a.world or not a.review_file or a.country or a.year is not None:
            p.error("country-compact-refs requires FIFA code, --world and --review-file")
        if a.matrix.resolve()!=MATRIX.resolve():p.error("country-compact-refs requires repository matrix")
        try:
            request=json.loads(a.review_file.read_text(encoding="utf-8-sig"))
            emit(country_operational.reference_compaction(Path(__file__).resolve().parents[2],a.target.upper(),a.world,
                                                            request=request,apply=a.apply))
        except (ValueError,KeyError,TypeError,OSError) as exc:
            emit({"status":"BLOCKED","reason":str(exc)});raise SystemExit(2)
        return
    if a.command=="country-review-refs":
        if not a.target or not a.world or a.country:p.error("country-review-refs requires FIFA code and --world")
        if a.matrix.resolve()!=MATRIX.resolve():p.error("country-review-refs requires repository matrix")
        if a.apply and not a.review_file:p.error("--apply requires explicit --review-file")
        try:
            review=json.loads(a.review_file.read_text(encoding="utf-8-sig")) if a.apply else None
            if a.apply and not isinstance(review,dict):raise ValueError("review file must be a JSON object")
            emit(country_operational.reference_review(Path(__file__).resolve().parents[2],a.target.upper(),a.world,
                                                        review=review,apply=a.apply))
        except (ValueError,KeyError,TypeError,OSError) as exc:
            emit({"status":"BLOCKED","reason":str(exc)});raise SystemExit(2)
        return
    if a.command=="annual-pool-review":
        if a.country or a.year is not None or a.world!="2627":p.error("annual-pool-review requires --world 2627, optional FIFA code")
        if a.matrix.resolve()!=MATRIX.resolve():p.error("annual-pool-review requires repository sources")
        root=Path(__file__).resolve().parents[2]
        folder=str(root/'SWOS_Roster_Research')
        if folder not in sys.path:sys.path.insert(0,folder)
        from native_identity_review import native_inventory
        from annual_pool import review
        try:
            if a.target:country_data.scope(a.target.upper(),'2627')
            native=native_inventory(root)
            if native is None:raise ValueError('missing native baseline')
            emit(review(root,native,a.target.upper() if a.target else None))
        except (ValueError,TypeError,KeyError,OSError) as exc:
            emit({"status":"BLOCKED","reason":str(exc)});raise SystemExit(2)
        return
    if a.year is not None and a.command not in ("annual-review","annual-registration","annual-native","annual-release-review"):p.error("--year requires annual-review, annual-registration, annual-native or annual-release-review")
    if a.command=="annual-release-review":
        if a.target or a.country or a.year is None or a.world:p.error("annual-release-review requires --year without --world")
        if a.matrix.resolve()!=MATRIX.resolve():p.error("annual-release-review requires repository sources")
        root=Path(__file__).resolve().parents[2]
        folder=str(root/'SWOS_Roster_Research')
        if folder not in sys.path:sys.path.insert(0,folder)
        from annual_native import release_review
        try:
            result=release_review(root,a.year);emit(result)
            if result['status']=='BLOCKED':raise SystemExit(2)
        except (ValueError,KeyError,TypeError,OSError) as exc:
            emit({"status":"BLOCKED","reason":str(exc)});raise SystemExit(2)
        return
    if a.command=="annual-native":
        if a.target or a.country or a.year is None or a.world:p.error("annual-native requires --year without --world")
        if a.matrix.resolve()!=MATRIX.resolve():p.error("annual-native requires repository sources")
        root=Path(__file__).resolve().parents[2]
        folder=str(root/'SWOS_Roster_Research')
        if folder not in sys.path:sys.path.insert(0,folder)
        from annual_native import publish
        try:
            result=publish(root,a.year,apply=a.apply)
            emit(result)
            if result['status']=='BLOCKED':raise SystemExit(2)
        except (ValueError,KeyError,TypeError,OSError) as exc:
            emit({"status":"BLOCKED","reason":str(exc)});raise SystemExit(2)
        return
    if a.command=="annual-registration":
        if a.target or a.country or a.year is None or a.world:p.error("annual-registration requires --year and all countries, without --world")
        if a.matrix.resolve()!=MATRIX.resolve():p.error("annual-registration requires repository sources")
        root=Path(__file__).resolve().parents[2]
        folder=str(root/'SWOS_Roster_Research')
        if folder not in sys.path:sys.path.insert(0,folder)
        from annual_registration import publish_edition
        result=publish_edition(root,a.year,apply=a.apply)
        emit(result)
        if result['publication']=='NOT_PUBLISHED':raise SystemExit(2)
        return
    if a.command=="annual-review":
        if not a.target or a.year is None or a.world:p.error("annual-review requires FIFA code and --year, without --world")
        if a.matrix.resolve()!=MATRIX.resolve():p.error("annual-review requires repository sources")
        root=Path(__file__).resolve().parents[2]
        folder=str(root/'SWOS_Roster_Research')
        if folder not in sys.path:sys.path.insert(0,folder)
        from annual_delta import review_country
        emit(review_country(root,a.year,a.target.upper()));return
    if a.command=="country-gaps":
        if not a.target or not a.world:p.error("country-gaps needs FIFA code and --world")
        if a.matrix.resolve()!=MATRIX.resolve():p.error("country-gaps requires repository matrix")
        import country_gaps
        emit(country_gaps.build(Path(__file__).resolve().parents[2],a.target.upper(),a.world));return
    if a.command=="country-sync":
        if not a.target or not a.world:p.error("country-sync requires FIFA code, approved or all and --world")
        if a.matrix.resolve()!=MATRIX.resolve():p.error("country-sync requires repository matrix")
        root=Path(__file__).resolve().parents[2]
        codes=(country_operational.approved_countries(root,a.world) if a.target.lower()=="approved"
               else country_operational.catalogue_countries(root,a.world) if a.target.lower()=="all"
               else [a.target.upper()])
        result=country_operational.sync_countries(root,codes,a.world,apply=a.apply)
        emit({"mode":"APPLY" if a.apply else "PREVIEW","world":a.world,"countries":result,
              "status":"MATRIX_SYNC_NOT_SPORT_CERTIFICATION"})
        if any(r["status"]=="BLOCKED" for r in result):raise SystemExit(2)
        return
    if not 1<=a.limit<=100 or a.offset<0:p.error("limit 1..100; non-negative offset")
    if a.command=="self-test":
        import country_gaps
        selftest();status_selftest();country_data.selftest();country_operational.selftest();country_gaps.selftest();print("PASS");return
    if a.command=="country-data":
        if not a.target or not a.world:p.error("country-data needs FIFA code and --world")
        if a.matrix.resolve()!=MATRIX.resolve():p.error("country-data requires repository matrix")
        emit(country_operational.capture(Path(__file__).resolve().parents[2],a.target.upper(),a.world));return
    m=raw(a.matrix)
    if a.command=="validate":
        d=read_matrix(a.matrix);rows=d["rows"]
        if len({r["row"] for r in rows})!=len(rows):raise ValueError("Duplicate row")
        emit({"rows":len(rows),"ceOnly":len(d.get("ceOnlyEntries",[])),"status":"STRUCTURE_VALID_NOT_SPORT_CERTIFICATION"});return
    if a.command in ("show","evidence"):
        if not a.target:p.error("needs row ID or CE research key")
        if a.target.isdecimal():r=read_row(a.matrix,int(a.target))
        else:
            matches=[x for x in m.get("ceOnlyEntries",[]) if x.get("researchKey")==a.target]
            if len(matches)!=1:p.error("unknown competition")
            r=matches[0]
        if a.command=="show":
            if a.field:emit({"id":a.target,"field":a.field,"status":states(r,a.mode).get(a.field,"?"),"evidence":r.get("evidenceByField",{}).get(a.field),"inventoryPath":r.get("inventoryPath")})
            else:emit(r if a.full else label(r,a.mode))
            return
        if not a.field:p.error("evidence needs --field (dotted source path)")
        relative=r.get("inventoryPath")
        if not relative:p.error("no inventory path")
        docs=a.matrix.parent.parent.resolve();source=(docs/relative).resolve()
        if not source.is_relative_to(docs) or source.suffix!=".json":p.error("invalid source path")
        obj=raw(source)
        if isinstance(obj,list):
            matches=[x for x in obj if x.get("row")==r.get("row")]
            if len(matches)!=1:p.error("ambiguous source row")
            obj=matches[0]
        elif "row" in r and (not isinstance(obj,dict) or obj.get("row")!=r["row"]):p.error("source identity not established")
        for part in a.field.split("."):
            if not isinstance(obj,dict) or part not in obj:p.error("field not found")
            obj=obj[part]
        if isinstance(obj,list):emit({"total":len(obj),"offset":a.offset,"items":obj[a.offset:a.offset+a.limit]})
        elif isinstance(obj,dict):emit({"totalKeys":len(obj),"offset":a.offset,"keys":list(obj)[a.offset:a.offset+a.limit]})
        else:emit(obj)
        return
    if a.command=="country":
        if not a.target:p.error("country needs FIFA code")
        a.country=a.target.upper()
    rows=read_index(a.matrix,a.country)
    if a.mode=="operational":rows+=m.get("ceOnlyEntries",[])
    if a.world:rows=[r for r in rows if r["world"]==a.world]
    if a.country:rows=[r for r in rows if (r.get("country") or key(r))==a.country]
    names=OPERATIONAL if a.mode=="operational" else LEGACY
    if a.field and a.field not in names:p.error("unknown field")
    if a.command in ("summary","progress"):
        emit({"mode":a.mode,"count":len(rows),"catalogueRows":sum("row" in r for r in rows),"ceOnly":sum("row" not in r for r in rows),
              "fields":{k:dict(Counter(states(r,a.mode).get(k,"?") for r in rows)) for k in names},
              "statuses":dict(Counter(label(r,a.mode)["status"] for r in rows)),
              "note":"NA separate; ? includes unreviewed; not certification"});return
    if a.command=="readiness":
        # Compact, derived, read-only: rows with the fewest open fields (I/P/?)
        # first. V and NA count as closed; nothing is promoted or certified.
        out=[]
        for r in rows:
            st=states(r,a.mode)
            op=[k for k in names if st.get(k,"?") in ("I","P","?")]
            if not op:continue
            # nominal = no '?' left; verified = number of V; next = first open
            # field in integration order (who plays, how, when, then the rest)
            nxt=next((k for k in READY_ORDER if k in op),op[0])
            out.append((len(op),str(r.get("row",r.get("researchKey"))),r["world"],(r.get("name") or "")[:40],
                        "N" if all(st.get(k,"?")!="?" for k in names) else "-",
                        sum(st.get(k)=="V" for k in names),nxt,
                        ",".join(f"{k}:{st.get(k,'?')}" for k in op),r))
        out.sort(key=lambda x:(x[0],x[2],x[1]))
        page=[list(x) for x in out[a.offset:a.offset+a.limit]]
        for x in page:
            r0=x.pop()
            try:c=r0.get("country") or key(r0)
            except Exception:c=None
            rs=roster_state(c) if x[2]=="2627" else None
            # integration: K = rules closed but rosters still have gaps/targets
            x.insert(7,(c or "-")+(":"+"/".join(map(str,rs)) if rs else ":-"))
            x.insert(8,"CE" if x[0]==0 else ("RULES" if x[6] not in ("identity","participants","format","regulation") else "BASE"))
        emit({"open_rows":len(out),"closed_rows":len(rows)-len(out),"offset":a.offset,
              "cols":"open,id,world,name,nominal(N=no ?),verifiedV,nextResearch,country:gapClubs/missingSlots/noDataClubs/newTargets,stage(BASE=identity..regulation open;RULES=later fields open),openFields",
              "rows":page,
              "note":"derived only; V/NA closed, I/P/? open; roster figures are country level from SWOS_Roster_Research shards; not certification"});return
    if a.command in ("missing","next"):
        wanted=[a.field] if a.field else names
        rows=[r for r in rows if any(states(r,a.mode).get(k,"?") in ("I","P","?") for k in wanted)]
        if a.command=="next":a.limit=min(a.limit,5)
    emit({"total":len(rows),"offset":a.offset,"rows":[label(r,a.mode) for r in rows[a.offset:a.offset+a.limit]]})
if __name__=="__main__":main()
