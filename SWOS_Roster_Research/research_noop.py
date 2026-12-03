"""Research-only semantic no-op helpers; never delete existing evidence."""
import json

FM_SCOPE = "FM_MOD_LEAD_NOT_REAL_EDITION_OR_RULE"
OFFICIAL_SCOPE = "OFFICIAL_DOMAIN_CANDIDATE_NOT_FIELD_EVIDENCE"

def canonical(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"))

def lead_key(lead):
    # Raw page churn is not a new extracted fact. Preserve old provenance.
    value = dict(lead)
    if value.get("scope") == FM_SCOPE:
        value.pop("pageSha256", None)
    if value.get("scope") == OFFICIAL_SCOPE:
        value.pop("sha256", None)
    return canonical(value)

def known_lead(old, lead):
    key = lead_key(lead)
    return any(lead_key(x) == key for x in old)

def merge_leads(old, incoming, archive_url_only=False):
    merged = list(old)
    keys = {lead_key(x) for x in old}
    urls = {x.get("url") for x in old}
    for lead in incoming:
        key = lead_key(lead)
        if key in keys:
            continue
        if archive_url_only and lead.get("scope") not in (FM_SCOPE, OFFICIAL_SCOPE) and lead.get("url") in urls:
            continue
        merged.append(lead)
        keys.add(key)
        urls.add(lead.get("url"))
    return merged, len(merged) - len(old)

def roster_facts(packet):
    # Root execution history remains durable in SQLite, not discarded.
    return {k: v for k, v in packet.items() if k not in ("errors", "wikidataQueryStatus", "fmQueryStatus", "efemQueryStatus")}

def candidate_facts(packet):
    return {k: v for k, v in packet.items() if k != "lastSearch" and not (
        k in ("externalSportsSourceLeads", "archiveSourceLeads") and not v)}

def wiki_same(old, new):
    # Same scope, identity and facts, not merely the same display name.
    def base(row):
        return {k: v for k, v in row.items() if k not in (
            "source", "sourceRevision", "revisionTime", "positionObservations", "profileObservations")}
    def facts(row, field):
        return {canonical({k: v for k, v in item.items() if k != "evidence" or item.get("source") != "Wikipedia"})
                for item in row.get(field, [])}
    if not old.get("sourceRevision") or not new.get("sourceRevision"):
        return False
    if old.get("scope") != "CURRENT_SQUAD_NOT_JULY1_OR_EDITION" or old.get("scope") != new.get("scope"):
        return False
    if not all(str(row.get("source", "")).startswith("https://en.wikipedia.org/w/index.php?oldid=") for row in (old, new)):
        return False
    return base(old) == base(new) and all(facts(new, f) <= facts(old, f) for f in (
        "positionObservations", "profileObservations"))

def selftest():
    a = {"scope": FM_SCOPE, "url": "fm", "pageSha256": "old", "competitions": [{"name": "A"}]}
    b = dict(a, pageSha256="new")
    c = dict(b, competitions=[{"name": "B"}])
    assert merge_leads([a], [b, c, c]) == ([a, c], 1)
    assert a["pageSha256"] == "old"
    o = {"scope": OFFICIAL_SCOPE, "url": "official", "sha256": "1", "reviewTopics": ["format"]}
    assert known_lead([o], dict(o, sha256="2"))
    assert not known_lead([o], dict(o, reviewTopics=["movement"]))
    assert roster_facts({"targets": [1], "errors": [2]}) == roster_facts({"targets": [1], "wikidataQueryStatus": {"x": 1}})
    assert roster_facts({"targets": [1]}) != roster_facts({"targets": [2]})
    assert candidate_facts({"observations": [], "lastSearch": 1}) == candidate_facts({"observations": [], "externalSportsSourceLeads": []})
    p = {"wikiPlayerPage": "A", "clubQid": "Q1", "sourceRevision": 1,
         "source": "https://en.wikipedia.org/w/index.php?oldid=1",
         "scope": "CURRENT_SQUAD_NOT_JULY1_OR_EDITION",
         "positionObservations": [{"source": "Wikipedia", "raw": "GK", "evidence": "1"}]}
    q = dict(p, sourceRevision=2, source="https://en.wikipedia.org/w/index.php?oldid=2",
             positionObservations=[{"source": "Wikipedia", "raw": "GK", "evidence": "2"}])
    assert wiki_same(p, q) and not wiki_same(p, dict(q, clubQid="Q2"))
    assert not wiki_same(p, dict(q, positionObservations=[{"source": "Wikipedia", "raw": "DF", "evidence": "2"}]))
    assert not wiki_same(p, dict(q, scope="OTHER"))
