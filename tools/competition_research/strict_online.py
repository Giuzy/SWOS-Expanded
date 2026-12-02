#!/usr/bin/env python3
"""Acquire exact men's competition sources into the canonical research matrix, not runtime."""
import argparse, collections, datetime as dt, hashlib, json, os, re, tempfile, time, urllib.request, sys
from pathlib import Path
from matrix_storage import read_matrix, plan_matrix
from research_checkpoint import publish as publish_checkpoint, recover as recover_checkpoint, writer_lock, selftest as checkpoint_selftest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/"SWOS_Roster_Research"))
from http_retry import fetch as request_bytes
from research_status import report, outcome, progress, show_progress, WorkTotal
from research_noop import merge_leads, selftest as noop_selftest
from competition_sources import Cached, Discovery, fd_route, fd_packet, rsssf_route, rsssf_packet, RSSSF, wanted as gap_fields, selftest as sources_selftest
from research import COUNTRIES
from evidence_delta import delta as evidence_delta, selftest as delta_selftest
from betexplorer_source import route as bet_route, packet as bet_packet
FIELDS=("name","identity","participants","format","regulation","movement","qualification","july1","roundDates","competitionDays","evolution","seasonChange")
ROUTES=[
 (186,"ITA","div1","2026-27/it.1.json","Italian Serie A 2026/27",20),
 (217,"BRA","div1","2026/br.1.json","Brasileiro Série A 2026",20),
 (231,"ENG","div1","2026-27/en.1.json","English Premier League 2026/27",20),
 (232,"ENG","div2","2026-27/en.2.json","English Championship 2026/27",24),
 (235,"ESP","div1","2026-27/es.1.json","Spain Primera División 2026/27",20),
 (239,"FRA","div1","2026-27/fr.1.json","French Ligue 1 2026/27",18),
 (243,"GER","div1","2026-27/de.1.json","Deutsche Bundesliga 2026/27",18),
 (275,"NED","div1","2026-27/nl.1.json","Netherlands Eredivisie 2026/27",18),
 (286,"POR","div1","2026-27/pt.1.json","Portuguese Primeira Liga 2026/27",18)]
BASE="https://raw.githubusercontent.com/openfootball/football.json/master/"
BAD=re.compile(r"\b(women|woman|female|ladies|feminine|femenin[oa]|femminile|frauen|damen|feminin|u[- ]?(?:17|18|19|20|21|23)|youth|reserve[s]?)\b",re.I)
def read(p):return json.loads(p.read_text(encoding="utf-8-sig"))
def encode(x):return (json.dumps(x,ensure_ascii=False,indent=2)+"\n").encode()
def matrix_digest(obj):return hashlib.sha256(json.dumps(obj,ensure_ascii=False,sort_keys=True,separators=(",",":")).encode()).hexdigest()
def merge_source_leads(old, leads):
    return merge_leads(old, leads, archive_url_only=True)
def states(row):
    s=dict(row.get("fields",{}));s.update(row.get("operationalFields",{}));return s
def missing(row,k):return states(row).get(k,"I")=="I"
def fetch(path):
    req=urllib.request.Request(BASE+path,headers={"User-Agent":"SWOS-Expanded/1.0"})
    return request_bytes(req,timeout=45,limit=4194304)
def validate(raw,route):
    _,_,_,path,title,n=route
    if len(raw)>4194304:raise ValueError("Oversize")
    data=json.loads(raw)
    if data.get("name")!=title or BAD.search(title):raise ValueError("Wrong competition/edition/gender")
    games=data["matches"]
    if not isinstance(games,list) or len(games)!=n*(n-1):raise ValueError("Incomplete round-robin")
    pairs=set();clubs=set();days=set();rounds=collections.defaultdict(list);pre=[]
    cut=dt.date(2026,7,1)
    lo,hi=(dt.date(2026,1,1),dt.date(2027,1,1)) if path.startswith("2026/") else (cut,dt.date(2027,7,1))
    for g in games:
        a,b=g["team1"],g["team2"];day=dt.date.fromisoformat(g["date"])
        r=re.fullmatch(r"Matchday ([1-9][0-9]*)",g["round"])
        if not a or not b or a==b or BAD.search(a) or BAD.search(b) or not r or not lo<=day<hi or (a,b) in pairs or (day,a) in days or (day,b) in days:raise ValueError("Scope/date/pair collision")
        pairs.add((a,b));clubs.update((a,b));days.update(((day,a),(day,b)));rounds[int(r[1])].append((day,a,b))
        if day<cut:
            score=g.get("score")
            ft=score if isinstance(score,list) else score.get("ft") if isinstance(score,dict) else None
            if not isinstance(ft,list) or len(ft)!=2 or any(type(x)!=int or x<0 for x in ft):raise ValueError("Missing pre-cutoff score")
            pre.append([day.isoformat(),a,b,*ft])
    if len(clubs)!=n or pairs!={(a,b) for a in clubs for b in clubs if a!=b} or set(rounds)!=set(range(1,2*n-1)):raise ValueError("Incomplete participants/rounds")
    if any(len(g)!=n//2 or len({t for _,a,b in g for t in (a,b)})!=n for g in rounds.values()):raise ValueError("Incomplete round membership")
    return {"participants":sorted(clubs),"format":{"teams":n,"cycles":2,"rounds":len(rounds)},
       "roundDates":[{"round":r,"first":min(x[0] for x in g).isoformat(),"last":max(x[0] for x in g).isoformat()} for r,g in sorted(rounds.items())],"july1":sorted(pre)}
def apply(root,download=fetch,refresh=False,only_country=None,only_world=None,fm_sources=None,only_fields=None):
    cache=root/"tools/competition_research/cache/strict_online"
    journal=cache/"publication_pending.json"
    with writer_lock(cache/"publication.lock"):
        recovered=recover_checkpoint(root,journal)
        if recovered:report("Competition matrix","SAVED",f"recovered {recovered} files")
        return apply_locked(root,journal,download,refresh,only_country,only_world,fm_sources,only_fields)

def apply_locked(root,journal,download,refresh,only_country,only_world,fm_sources=None,only_fields=None):
    docs=root/"docs/competition_research";index=read(docs/"INDEX.json")
    mp=docs/index["canonicalFieldMatrix"];cp=docs/"COVERAGE.json";matrix=read_matrix(mp);coverage=read(cp)
    rows={r["row"]:r for r in matrix["rows"]}
    if len(rows)!=len(matrix["rows"]):raise ValueError("Duplicate row")
    changes={};errors=[];inserted=0
    baseline=matrix_digest(matrix);coverage_baseline=cp.read_bytes();written_count=0
    processed=set()
    cache=Cached(root/"tools/competition_research/cache/strict_online",refresh)
    discovery=Discovery(cache,COUNTRIES)
    allrows=matrix["rows"]+matrix.get("ceOnlyEntries",[])
    field_scope=set(only_fields) if only_fields is not None else set(FIELDS)|{"calendar"}
    if not field_scope or not field_scope <= set(FIELDS)|{"calendar"}:
        raise ValueError("Invalid research field scope")
    def row_gaps(row):
        fields=gap_fields(row,tuple(k for k in FIELDS if k in field_scope))
        if "calendar" in field_scope and states(row).get("calendar") in ("P","I") and not all(states(row).get(k)=="V" for k in ("roundDates","competitionDays")):
            fields=list(dict.fromkeys(fields+["calendar"]))
        return fields
    selected=[r for r in allrows if (not only_country or (r.get("technicalIdentity",{}).get("country") or r.get("country") or "GLOBAL_"+r["world"])==only_country) and (not only_world or r["world"]==only_world)]
    if only_fields is not None:
        selected=[r for r in selected if row_gaps(r)]
    selected_ids={r["row"] for r in selected if "row" in r}
    gaps={k:sum(k in row_gaps(r) for r in selected) for k in sorted(field_scope)}
    print("Matrix scan",len(selected),"competitions; gaps",gaps,flush=True)
    scanned=0;lead_count=0;fd_routes=0
    searched=collections.defaultdict(set)
    attempted=collections.defaultdict(set)
    no_source=0
    quarantine_path=docs/"closure/AUTOMATIC_SEMANTIC_AUDIT_179.json"
    quarantine=collections.defaultdict(set)
    if quarantine_path.exists():
        for entry in read(quarantine_path).get("rows",[]):
            for obs in entry.get("observations",[]):
                if any(obs.get(k) for k in ("rules","tables","events")):quarantine[entry["row"]].add(obs["key"])
    def scope(row):
        route=fd_route(row)
        exact=next((r for r in ROUTES if r[0]==row.get("row") and row["world"]=="2627"),None)
        return {"fd":route[1] if route else None,"openfootball":exact[4] if exact else None,"calendar_year":bool(exact and exact[3].startswith("2026/"))}
    def stage(p,obj):
        if p not in changes:changes[p]=[p.read_bytes(),obj]
        else:changes[p][1]=obj
    def row_id(row):return row.get("row",row.get("researchKey"))
    def group_key(row):return row.get("technicalIdentity",{}).get("country") or row.get("country") or "GLOBAL_"+row["world"]
    row_baseline={row_id(row):matrix_digest(row) for row in selected}
    def checkpoint(label,complete=False):
        nonlocal baseline,coverage_baseline,written_count
        # A scan, retry or cached duplicate alone must not rewrite the matrix.
        if not changes and matrix_digest(matrix)==baseline and not (complete and written_count):return
        for row in selected:
            rid=row_id(row)
            if matrix_digest(row)==row_baseline[rid]:continue
            st=states(row);partial=set(row.get("strictAcquisitionFields",[]))
            availability=dict(row.get("acquisitionAvailability",{})) if only_fields is not None else {}
            availability.update({k:("AVAILABLE" if st.get(k)=="V" else "NA" if st.get(k)=="NA" else "PARTIAL" if st.get(k)=="P" or k in partial else "UNKNOWN" if st.get(k,"?")=="?" else "NO DATA" if k in searched[rid] else "SOURCE_ERROR" if k in attempted[rid] else "NOT_SEARCHED") for k in FIELDS if k in field_scope})
            row["acquisitionAvailability"]=availability
        if matrix_digest(read_matrix(mp))!=baseline or cp.read_bytes()!=coverage_baseline:
            raise RuntimeError("Concurrent matrix change; preserve current files and restart")
        matrix["strictAcquisitionSummary"]={"routes":len(ROUTES),"footballDataRoutes":fd_routes,"rowsScanned":scanned,"inventorySelected":len(selected),"gapCounts":gaps,"newObservations":inserted,"newSourceLeads":lead_count,"rowsWithoutRouteOrLead":no_source,"july1ApplicabilityUnknown":sum(states(r).get("july1","?")=="?" for r in selected),"errors":errors,"archiveIndexErrors":discovery.errors,"runComplete":complete,"rowsProcessed":len(processed),"scope":"OpenFootball exact routes, Football-Data observed league CSV, RSSSF two scoped 2026 participant routes plus archive leads, BetExplorer inspected 2026 first-tier routes; NO DATA is not absence; UNKNOWN is unreviewed; SOURCE_ERROR and NOT_SEARCHED distinguish missing adapter from a successful search. RSSSF links are not field evidence. No automatic status promotion."}
        if fm_sources is not None:
            matrix["strictAcquisitionSummary"]["fmDocumentation"]={"globalReference":fm_sources.global_lead,"sourceErrors":fm_sources.errors,"coverage":fm_sources.coverage(),"scope":"PUBLIC_FM_DOCUMENTATION_ONLY_NOT_FIELD_EVIDENCE"}
            official=getattr(fm_sources,"official",None)
            if official is not None:matrix["strictAcquisitionSummary"]["officialDiscovery"]={"sourceErrors":official.errors,"scope":"FEDERATION_DOCUMENT_LEADS_ONLY_NOT_FIELD_EVIDENCE"}
        if only_fields is not None:matrix["strictAcquisitionSummary"]["targetedFields"]=sorted(field_scope)
        coverage["strictAcquisitionSummary"]=matrix["strictAcquisitionSummary"]
        stage(cp,coverage)
        pending={p:(old,encode(obj)) for p,(old,obj) in changes.items() if json.loads(old)!=obj}
        pending.update({p:(p.read_bytes(),data) for p,data in plan_matrix(mp,matrix).items()})
        n=publish_checkpoint(root,journal,pending)
        written_count+=n;changes.clear();baseline=matrix_digest(matrix);coverage_baseline=cp.read_bytes()
        row_baseline.update((row_id(row),matrix_digest(row)) for row in selected)
        if n:report(label,"SAVED",f"{n} files; {inserted} new evidence packets so far")
    for route in progress("OpenFootball catalogue routes",ROUTES,overall=True):
        if changes:checkpoint("OpenFootball")
        rid,country,tier,path,title,n=route
        row=rows.get(rid)
        if row is None or rid not in selected_ids:continue
        ident=row.get("technicalIdentity",{})
        if (row.get("world"),ident.get("country"),ident.get("detail"),ident.get("category"))!=("2627",country,tier,"LEAGUE_DIVISION"):
            errors.append([rid,"identity mismatch"]);continue
        wanted=gap_fields(row,tuple(k for k in ("participants","format","roundDates","july1") if k in field_scope))
        label=f"OpenFootball {country}/{rid} {title}"
        if not wanted:
            report(label,"SKIPPED","no applicable field gaps");continue
        attempted[rid].update(wanted)
        try:
            report(label,"SEARCHING",",".join(wanted));before=inserted
            raw=cache.get(BASE+path) if download is fetch else download(path);ev=validate(raw,route)
            searched[rid].update(wanted)
            rel=index["rowPath"][str(rid)];sheet=(docs/rel).resolve()
            if not sheet.is_relative_to(docs.resolve()) or sheet.suffix!=".json":raise ValueError("Bad path")
            records=changes[sheet][1] if sheet in changes else read(sheet)
            matches=[r for r in records if r.get("row")==rid]
            if len(matches)!=1:raise ValueError("Sheet row mismatch")
            rec=matches[0]
            if (rec.get("world"),rec.get("country"),rec.get("detail"),rec.get("id"))!=("2627",country,tier,ident.get("id")):raise ValueError("Sheet identity mismatch")
            packet={k:ev[k] for k in wanted if ev[k]}
            if not packet:
                report(label,"NO DATA","no applicable source fields");continue
            fresh=evidence_delta(rec,packet,scope(row),quarantine[rid])
            if fresh:
                key="delta:"+hashlib.sha256(encode(fresh)).hexdigest()
                target=rec.setdefault("automaticResearch",{}).setdefault("strictAcquisition",{})
                if key not in target:
                    target[key]={"document":title,"fields":fresh,"deltaOnly":True,"scope":"P delta only: not a complete roster or round list; native IDs, conflicts, dates and rules require review; no post-start scores"}
                    stage(sheet,records);inserted+=1
            if fresh:
                row["strictAcquisitionFields"]=sorted(set(row.get("strictAcquisitionFields",[]))|set(fresh))
                row.setdefault("evidenceRefs",{})["strictAcquisition"]=rel+"#row"+str(rid)
            report(label,"ACQUIRED" if inserted>before else "NO NEW DATA","staged; next checkpoint" if inserted>before else "no new evidence")
        except Exception as e:
            errors.append([rid,str(e)]);report(label,"ERROR",str(e))
    checkpoint("OpenFootball")
    last_country=None
    missing_rows={row_id(row) for row in selected if row_gaps(row)}
    overall=WorkTotal("Competition matrix rows",len(selected),"with applicable gaps",len(missing_rows))
    # 30/11 readiness order: countries whose closest row has the fewest open
    # fields first, and inside a country fewest gaps first. Order only: same
    # rows, same gates, per-country checkpoints unchanged.
    gap_n={row_id(row):len(row_gaps(row)) for row in selected}
    best={}
    for row in selected:
        if gap_n[row_id(row)]:best[group_key(row)]=min(best.get(group_key(row),99),gap_n[row_id(row)])
    ready_key=lambda row:(best.get(group_key(row),99),group_key(row),gap_n[row_id(row)] or 99)
    source_yield={}
    def timed(name,fn):
        t=time.monotonic();out=fn() or []
        y=source_yield.setdefault(name,[0,0,0.0]);y[0]+=1;y[1]+=len(out);y[2]+=time.monotonic()-t
        return out
    for row in overall.walk(sorted(selected,key=ready_key),lambda row:row_id(row) in missing_rows):
        country=group_key(row)
        if last_country is not None and country!=last_country:checkpoint(last_country)
        last_country=country
        processed.add(row_id(row))
        fields=row_gaps(row)
        label=f"{row.get('technicalIdentity',{}).get('country',row.get('country','WORLD'))}/{row['world']}/{row.get('row',row.get('researchKey'))} {row.get('name','')}"
        if not fields:
            report(label,"SKIPPED","no applicable gaps");continue
        scanned+=1
        ident=row.get("technicalIdentity",{})
        old_lead_count=lead_count
        # Store source leads only in the canonical row, never promote V/P/I.
        leads=list(timed("archive-discovery",lambda:discovery.leads(row)))
        if fm_sources is not None:
            leads+=timed("source-catalogue",lambda:fm_sources.row(row))
            official=getattr(fm_sources,"official",None)
            if official is not None:leads+=timed("official-federation",lambda:official.row(row,fields))
        if leads:
            old=row.get("strictSourceLeads",[])
            merged,added=merge_source_leads(old,leads)
            lead_count+=added
            row["strictSourceLeads"]=merged
        if lead_count>old_lead_count:report(label,"LEAD",f"+{lead_count-old_lead_count} source references; not field evidence")
        rr=rsssf_route(row)
        if rr and "participants" in fields:
            rid=row["row"];url=RSSSF+rr[0];source_label="RSSSF "+label
            attempted[rid].add("participants")
            report(source_label,"SEARCHING","participants")
            try:
                packet=rsssf_packet(cache.get(url),rr)
                rel=index["rowPath"][str(rid)];sheet=(docs/rel).resolve()
                if not sheet.is_relative_to(docs.resolve()) or sheet.suffix!=".json":raise ValueError("Bad path")
                records=changes[sheet][1] if sheet in changes else read(sheet)
                matches=[r for r in records if r.get("row")==rid]
                if len(matches)!=1:raise ValueError("Sheet row mismatch")
                rec=matches[0]
                if (rec.get("world"),rec.get("country"),rec.get("detail"),rec.get("id"))!=(row["world"],ident.get("country"),ident.get("detail"),ident.get("id")):raise ValueError("Sheet identity mismatch")
                searched[rid].add("participants")
                fresh=evidence_delta(rec,packet,scope(row),quarantine[rid])
                if fresh:
                    key="rsssf:delta:"+hashlib.sha256(encode(fresh)).hexdigest()
                    target=rec.setdefault("automaticResearch",{}).setdefault("strictAcquisition",{})
                    if key not in target:
                        target[key]={"document":url,"fields":fresh,"deltaOnly":True,"scope":"2026 participant labels from exact men's league section; not July scores or rules"}
                        stage(sheet,records);inserted+=1
                    row["strictAcquisitionFields"]=sorted(set(row.get("strictAcquisitionFields",[]))|set(fresh))
                    row.setdefault("evidenceRefs",{})["strictAcquisition"]=rel+"#row"+str(rid)
                report(source_label,"ACQUIRED" if fresh else "NO NEW DATA",f"{len(fresh.get('participants',[]))} new labels; {len(packet['participants'])} observed")
            except Exception as e:
                errors.append([rid,"RSSSF: "+str(e)]);report(source_label,"ERROR",str(e))
        # Wikipedia season pages (v387 research source): page found by exact season+name, country
        # checked through the page categories; one source with its revision id proposes a value,
        # never a state. Cached; at most 25 s per row.
        if row["world"]=="2627" and ident.get("category")=="LEAGUE_DIVISION" and "row" in row and            any(f in fields for f in ("participants","format","calendar","movement")):
            rid=row["row"];source_label="Wikipedia "+label
            try:
                import wikipedia_seasons as wps
                from http_retry import time_budget
                cname=wps.country_name(ident.get("country"))
                with time_budget(25):
                    wfields,wsources=wps.packet_for(row.get("name",""),2026,cname,cache) if cname and row.get("name") else (None,[])
                if only_fields is not None and wfields:
                    wfields={k:v for k,v in wfields.items() if k in fields}
                if not wfields:
                    report(source_label,"NO DATA","no verified season page or selected fields for this exact name and country")
                else:
                    rel=index["rowPath"][str(rid)];sheet=(docs/rel).resolve()
                    if not sheet.is_relative_to(docs.resolve()) or sheet.suffix!=".json":raise ValueError("Bad path")
                    records=changes[sheet][1] if sheet in changes else read(sheet)
                    matches=[r for r in records if r.get("row")==rid]
                    if len(matches)!=1:raise ValueError("Sheet row mismatch")
                    rec=matches[0]
                    if (rec.get("world"),rec.get("country"),rec.get("detail"),rec.get("id"))!=(row["world"],ident.get("country"),ident.get("detail"),ident.get("id")):raise ValueError("Sheet identity mismatch")
                    key="wikipedia:season:"+hashlib.sha256(encode(wfields)).hexdigest()
                    target=rec.setdefault("automaticResearch",{}).setdefault("strictAcquisition",{})
                    if key not in target:
                        target[key]={"document":wsources,"fields":wfields,"deltaOnly":True,"scope":"Wikipedia season page(s) of the game's first season and the previous one (revision ids in document); single source, not verified; relegation count is a rules proxy from the previous season"}
                        stage(sheet,records);inserted+=1
                    row["strictAcquisitionFields"]=sorted(set(row.get("strictAcquisitionFields",[]))|set(wfields))
                    row.setdefault("evidenceRefs",{})["strictAcquisition"]=rel+"#row"+str(rid)
                    report(source_label,"ACQUIRED",",".join(sorted(wfields)))
            except Exception as e:
                errors.append([row.get("row"),"Wikipedia: "+str(e)]);report(source_label,"ERROR",str(e))
        # Exact country and first-tier route; no loose name matching, no cup,
        # historical edition or noncatalogue insertion. Labels are partial.
        beurl=bet_route(country,2026) if row["world"]=="2627" and ident.get("category")=="LEAGUE_DIVISION" and ident.get("detail")=="div1" and "row" in row else None
        if beurl and "participants" in fields:
            rid=row["row"];attempted[rid].add("participants")
            try:
                report("BetExplorer "+label,"SEARCHING","participant labels")
                from http_retry import time_budget
                with time_budget(15):be=bet_packet(cache.get(beurl),country,2026)
                rel=index["rowPath"][str(rid)];sheet=(docs/rel).resolve()
                if not sheet.is_relative_to(docs.resolve()) or sheet.suffix!=".json":raise ValueError("Bad path")
                records=changes[sheet][1] if sheet in changes else read(sheet)
                matches=[r for r in records if r.get("row")==rid]
                if len(matches)!=1:raise ValueError("Sheet row mismatch")
                rec=matches[0]
                if (rec.get("world"),rec.get("country"),rec.get("detail"),rec.get("id"))!=(row["world"],ident.get("country"),ident.get("detail"),ident.get("id")):raise ValueError("Sheet identity mismatch")
                searched[rid].add("participants")
                fresh=evidence_delta(rec,{"participants":[v["name"] for v in be["participants"]]},scope(row),quarantine[rid])
                if fresh:
                    key="betexplorer:delta:"+hashlib.sha256(encode(fresh)).hexdigest()
                    rec.setdefault("automaticResearch",{}).setdefault("strictAcquisition",{})[key]={"document":beurl,"fields":fresh,"deltaOnly":True,"scope":"Observed current edition first-tier labels only; no July membership, results or rules"}
                    stage(sheet,records);inserted+=1
                    row["strictAcquisitionFields"]=sorted(set(row.get("strictAcquisitionFields",[]))|set(fresh))
                    row.setdefault("evidenceRefs",{})["strictAcquisition"]=rel+"#row"+str(rid)
                report("BetExplorer "+label,"ACQUIRED" if fresh else "NO NEW DATA",f"{len(be['participants'])} observed labels")
            except Exception as e:
                errors.append([rid,"BetExplorer: "+str(e)]);report("BetExplorer "+label,"ERROR",str(e))
        route=fd_route(row)
        if not route or "row" not in row:
            if not leads and row.get("row") not in attempted:no_source+=1
            report(label,"NO ADAPTER","archive lead only" if leads else "no supported route")
            continue
        target_fields=[k for k in fields if k in ("participants","format","calendar","competitionDays")]
        if not target_fields:
            report(label,"SKIPPED","no applicable Football-Data field gaps");continue
        attempted[row["row"]].update(target_fields)
        url,code=route;fd_routes+=1
        try:
            rid=row["row"];before=inserted
            report("Football-Data "+label,"SEARCHING",",".join(target_fields))
            raw=cache.get(url);packet=fd_packet(raw,row,code)
            searched[rid].update(target_fields)
            wanted={k:v for k,v in packet.items() if k in target_fields}
            if not wanted:
                report("Football-Data "+label,"NO DATA","no applicable source fields");continue
            rel=index["rowPath"][str(rid)];sheet=(docs/rel).resolve()
            if not sheet.is_relative_to(docs.resolve()) or sheet.suffix!=".json":raise ValueError("Bad path")
            records=changes[sheet][1] if sheet in changes else read(sheet)
            matches=[r for r in records if r.get("row")==rid]
            if len(matches)!=1:raise ValueError("Sheet row mismatch")
            rec=matches[0]
            if (rec.get("world"),rec.get("country"),rec.get("detail"),rec.get("id"))!=(row["world"],ident.get("country"),ident.get("detail"),ident.get("id")):raise ValueError("Sheet identity mismatch")
            fresh=evidence_delta(rec,wanted,scope(row),quarantine[rid])
            if fresh:
                key="football-data:delta:"+hashlib.sha256(encode(fresh)).hexdigest()
                target=rec.setdefault("automaticResearch",{}).setdefault("strictAcquisition",{})
                if key not in target:
                    target[key]={"document":url,"fields":fresh,"deltaOnly":True,"scope":"P delta only: not a complete roster; observed dates and clubs, no scores, no certified rules"}
                    stage(sheet,records);inserted+=1
            if fresh:
                row["strictAcquisitionFields"]=sorted(set(row.get("strictAcquisitionFields",[]))|set(fresh))
                row.setdefault("evidenceRefs",{})["strictAcquisition"]=rel+"#row"+str(rid)
            report("Football-Data "+label,"ACQUIRED" if inserted>before else "NO NEW DATA","staged; country checkpoint follows" if inserted>before else "no new evidence")
        except Exception as e:
            errors.append([row.get("row"),"Football-Data: "+str(e)]);report("Football-Data "+label,"ERROR",str(e))
    checkpoint(last_country or "Competition matrix",complete=True)
    print("Scanned",scanned,"/",len(selected),"rows; new source leads",lead_count,"rows without route/lead",no_source,flush=True)
    for name,(calls,n,secs) in sorted(source_yield.items()):
        print(f"SOURCE_YIELD source={name} calls={calls} leads={n} seconds={secs:.1f} leads_per_min={(n*60/secs) if secs>0 else 0:.1f}",flush=True)
    report("Competition matrix","SAVED" if written_count else "NO NEW DATA",f"{inserted} new evidence packets; {written_count} file writes")
    print("Observations",inserted,"errors",len(errors),"archive index errors",len(discovery.errors),"files",written_count,flush=True)
    print(f"RESULT competition matrix | new evidence packets={inserted} | new source leads={lead_count} | rows handled={len(processed)}/{len(selected)} | rows without route/lead={no_source} | errors={len(errors)} | archive errors={len(discovery.errors)} | file writes={written_count} | no automatic V/P promotion",flush=True)
def selftest():
    from matrix_storage import selftest as matrix_selftest
    matrix_selftest()
    checkpoint_selftest()
    assert matrix_digest({'a':1,'b':2})==matrix_digest({'b':2,'a':1})
    sources_selftest()
    delta_selftest()
    noop_selftest()
    prior={"url":"fm","scope":"FM_MOD_LEAD_NOT_REAL_EDITION_OR_RULE","pageSha256":"old"}
    archive={"url":"archive","scope":"archive"}
    new=dict(prior,pageSha256="new",competitions=[{"name":"League"}])
    old=[prior,archive]
    merged,added=merge_source_leads(old,[new,new,dict(archive,label="other")])
    assert added==1 and merged==old+[new]
    assert merge_source_leads(merged,[new,dict(new,pageSha256="cosmetic")])==(merged,0) and prior["pageSha256"]=="old"
    r=(1,"ENG","div1","2026-27/x.json","Men League 2026/27",2)
    a={"name":r[4],"matches":[{"round":"Matchday 1","date":"2026-08-01","team1":"A","team2":"B","score":{"ft":[9,0]}},{"round":"Matchday 2","date":"2026-08-08","team1":"B","team2":"A"}]}
    assert validate(encode(a),r)["july1"]==[]
    br=(1,"BRA","div1","2026/x.json","Men League 2026",2)
    b={"name":br[4],"matches":[dict(a["matches"][0],date="2026-03-01",score=[0,0]),dict(a["matches"][1],date="2026-08-08")]}
    assert validate(encode(b),br)["july1"]==[["2026-03-01","A","B",0,0]]
    for bad in (dict(a,name="Women League 2026/27"),dict(a,name="Men League 2025/26"),dict(a,matches=a["matches"][:1])):
        try:validate(encode(bad),r)
        except ValueError:pass
        else:raise AssertionError("Wrong scope accepted")
    assert not missing({"fields":{"format":"V"}},"format")
    assert not missing({"fields":{"july1":"?"}},"july1")
def main():
    a=argparse.ArgumentParser();a.add_argument("--self-test",action="store_true");a.add_argument("--repo-root",type=Path,default=ROOT);a.add_argument("--refresh",action="store_true");a.add_argument("--country");a.add_argument("--world",choices=("9697","2627"),default="2627")
    from season_config import year_value,output_dir,cutoff
    a.add_argument("--year",type=year_value,default=2026,help="Later years: isolated domestic identity/entrant survey; no old matrix writes")
    a.add_argument("--fields", help="Comma-separated matrix gap fields; exact targeted research, 2627/2026 only")
    x=a.parse_args();selftest()
    from research_status import selftest as progress_selftest
    progress_selftest()
    from domestic_discovery import selftest as domestic_selftest, run as domestic_run
    # Synthetic country runs must never look like live acquisitions.
    import contextlib,io
    with contextlib.redirect_stdout(io.StringIO()):
        domestic_selftest()
    if x.country:x.country=x.country.upper()
    from http_retry import selftest as http_selftest
    http_selftest()
    from domestic_catalog import selftest as catalogue_selftest
    catalogue_selftest()
    from fm_rule_sources import selftest as fm_selftest
    from official_rule_sources import selftest as official_selftest
    with contextlib.redirect_stdout(io.StringIO()):
        fm_selftest()
        official_selftest()
    print("Self-test PASS",flush=True)
    if x.self_test:return
    root=x.repo_root.resolve()
    if x.year!=2026 and x.world!="2627":a.error("--year cannot be combined with historical world")
    only_fields=tuple(dict.fromkeys(x.fields.split(","))) if x.fields else None
    if only_fields is not None and (x.year!=2026 or x.world!="2627" or not set(only_fields)<=set(FIELDS)|{"calendar"}):a.error("invalid targeted fields/world/year")
    fm_sources=None
    if x.world=="2627" and x.year==2026:
        from fm_rule_sources import Sources
        from domestic_catalog import ALIASES
        national=read(root/"docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json")["records"]
        fm_sources=Sources(Cached(root/"tools/competition_research/cache/fm_documentation",x.refresh),national,ALIASES)
        fm_sources.load()
        from official_rule_sources import Sources as OfficialSources, Cache as OfficialCache
        fm_sources.official=OfficialSources(OfficialCache(root/"tools/competition_research/cache/official_discovery",x.refresh),national,ALIASES)
    phase_total=2 if x.world=="2627" and only_fields is None else 1
    show_progress("Competition research phases",0,phase_total)
    if x.world=="2627" and only_fields is None:
        import collect_names as roster_wiki
        roster_wiki.YEAR=x.year;roster_wiki.CUTOFF=cutoff(x.year)
        roster_wiki.CACHE=output_dir(root,x.year)/"sources"/"competition_wiki"
        roster_wiki.CACHE.mkdir(parents=True,exist_ok=True)
        roster_wiki.REFRESH_WIKI=x.refresh
        domestic_run(root,x.country,wiki_query=roster_wiki.query,year=x.year,source_catalog=True,refresh=x.refresh,fm_sources=fm_sources)
        show_progress("Competition research phases",1,phase_total)
    if x.year!=2026:
        from annual_delta import write_delta
        write_delta(root,x.year,scope='competitions')
        show_progress("Competition research phases",phase_total,phase_total)
        return
    apply(root,refresh=x.refresh,only_country=x.country,only_world=x.world,fm_sources=fm_sources,only_fields=only_fields)
    if x.world=="2627" and only_fields is None:
        from import_candidates import prepare
        snapshot=root/"SWOS_Roster_Research/results_2627/candidates.json"
        if snapshot.exists():
            # Read-only derived preview; never insert non-catalogue leagues in matrix.
            prepare(snapshot,root/"tools/competition_research/output/competition_roster_import",x.country,include_extras=False)
    show_progress("Competition research phases",phase_total,phase_total)
if __name__=="__main__":main()
