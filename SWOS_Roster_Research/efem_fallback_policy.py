"""Research-only EFEM historical fallback eligibility shared by collector and delta.
Never creates membership or relabels old observations as current.
"""
import re
import unicodedata
from datetime import date

CURRENT_VERSION = "27.0.0"
HISTORICAL_SCOPE = "HISTORICAL_FALLBACK_NOT_CURRENT_MEMBERSHIP_OR_NATIVE_BINDING"
USABLE_SCOPE = "HISTORICAL_ESTIMATE_SAME_CURRENT_CLUB"
# Age, contract, wage and membership are time-dependent facts, not estimates
# of present ability. Keep the original archive values but never select them.
PLAYER_ESTIMATES = frozenset({"nationality", "position", "ca", "pa", "maxPotential",
    "predictedPotential", "efemScore", "positionProficiency", "value",
    "estimatedBuyPrice", "recommendedBuyPrice"})
UNKNOWN = {"", "unknown", "n/a", "na", "-", "–", "—", "?", "not available",
    "unavailable", "not listed", "loading", "data could not be loaded",
    "not disclosed", "unavailable efem"}

def present(value):
    return isinstance(value, str) and value.strip().casefold() not in UNKNOWN

def name_key(value):
    if not present(value):return ""
    return "".join(c for c in unicodedata.normalize("NFKD",value).casefold() if c.isalnum())

def same_uid_person_name(a,b,birth_a,birth_b):
    """Call only within an independently matched numeric source UID.
    Permit word-order variants with identical valid DOB, never fuzzy matching."""
    if not name_key(a) or not name_key(b):return False
    if name_key(a)==name_key(b):return True
    if not valid_birth(birth_a) or birth_a!=birth_b:return False
    def tokens(value):
        return sorted(name_key(w) for w in re.findall(r"\w+",value,flags=re.UNICODE) if name_key(w))
    left,right=tokens(a),tokens(b)
    return len(left)>=2 and left==right

def edition_key(version):
    if not isinstance(version,str) or not re.fullmatch(r"\d+\.\d+\.\d+",version):return ()
    return tuple(map(int,version.split(".")))

def valid_birth(value):
    if not isinstance(value,str) or not re.fullmatch(r"\d{4}-\d{2}-\d{2}",value):return False
    try:return date.fromisoformat(value).year>=1900
    except ValueError:return False

def current_observation(row,field):
    # Match the existing current reader's source priority, excluding UNKNOWN.
    for source in ("EFEM","FM"):
        for o in reversed(row.get("fields",{}).get(field,[])):
            if o.get("source")==source and present(o.get("value")):return o
    return {}

def current_identity_value(row,field):
    o=current_observation(row,field)
    if (o.get("source"),o.get("version")) not in (("EFEM",CURRENT_VERSION),("FM","FM27")):
        return None
    return o["value"] if present(o.get("url")) else None

def matching_current_identity(row,packet):
    if row.get("kind")!="players" or row.get("version")!=CURRENT_VERSION:return False
    if not isinstance(row.get("id"),str) or not row["id"].isdigit():return False
    name=current_identity_value(row,"name")
    club_id=current_identity_value(row,"clubSourceId")
    club=current_identity_value(row,"club")
    birth=current_identity_value(row,"dateOfBirth")
    return bool(same_uid_person_name(name,packet.get("name"),birth,packet.get("dateOfBirth"))
                and isinstance(club_id,str) and club_id.isdigit() and club_id==packet.get("clubSourceId")
                and present(club) and valid_birth(birth) and birth==packet.get("dateOfBirth"))

def usable_historical(row,field):
    if field not in PLAYER_ESTIMATES or current_observation(row,field):return {}
    packets=row.get("historical",{})
    for edition in sorted(packets,key=edition_key,reverse=True):
        version=edition_key(edition)
        packet=packets[edition]
        if not version or version>=edition_key(CURRENT_VERSION):continue
        if packet.get("source")!="EFEM_HISTORICAL" or packet.get("scope")!=HISTORICAL_SCOPE:continue
        if not matching_current_identity(row,packet):continue
        o=packet.get("fields",{}).get(field,{})
        if present(o.get("value")) and present(o.get("url")):
            return dict(o,source="EFEM_HISTORICAL",version=edition,scope=USABLE_SCOPE,
                        clubSourceId=packet["clubSourceId"],identityUrl=packet.get("identityUrl"),
                        context=dict(packet.get("context",{})))
    return {}

def current_or_fallback(row,field):
    return current_observation(row,field) or usable_historical(row,field)

def selftest():
    from copy import deepcopy
    def obs(value,source="EFEM",version=CURRENT_VERSION):
        return [{"source":source,"version":version,"url":"https://efem.club/players/7-Test","value":value}]
    def old(version,ca,cid="42",birth="2000-01-01",name="Test Player"):
        url="https://efem.club/players/"+version+"/7-Test"
        return {"source":"EFEM_HISTORICAL","scope":HISTORICAL_SCOPE,"name":name,
                "clubSourceId":cid,"dateOfBirth":birth,"identityUrl":url,
                "fields":{k:{"value":v,"url":url} for k,v in
                    {"ca":ca,"pa":"0","age":"24","wage":"500","contract":"2026-06-30","clubSourceId":cid}.items()}}
    row={"kind":"players","id":"7","version":CURRENT_VERSION,
         "fields":{"name":obs("Test Player"),"club":obs("Test"),"clubSourceId":obs("42"),
                   "dateOfBirth":obs("2000-01-01")},
         "historical":{"24.3.0":old("24.3.0","20"),"26.0.0":old("26.0.0","30"),
                       "26.2.0":old("26.2.0","40")}}
    original=deepcopy(row)
    assert current_or_fallback(row,"ca")["value"]=="40"
    assert current_or_fallback(row,"ca")["version"]=="26.2.0"
    assert usable_historical(row,"pa")["value"]=="0"
    for field in ("age","wage","contract","clubSourceId","name"):assert not usable_historical(row,field)
    assert row==original
    reversed_name=deepcopy(original)
    reversed_name["historical"]["26.2.0"]["name"]="Player Test"
    assert usable_historical(reversed_name,"ca")["version"]=="26.2.0"
    assert same_uid_person_name("Sri Piseth","Piseth Sri","2000-01-01","2000-01-01")
    assert not same_uid_person_name("Sri Piseth","Piseth Sri",None,None)
    assert not same_uid_person_name("Sri Piseth","Piseth Sri","2000-01-01","2001-01-01")
    assert not same_uid_person_name("Barbosa","Mateus Barbosa","2000-01-01","2000-01-01")
    assert not same_uid_person_name("Anderson Zogbé","Vireak Zogbe","2000-01-01","2000-01-01")
    row["fields"]["ca"]=obs("50")
    assert current_or_fallback(row,"ca")["value"]=="50" and not usable_historical(row,"ca")
    row["fields"]["ca"]=obs("55","FM","FM27")
    assert current_or_fallback(row,"ca")["value"]=="55"
    row=deepcopy(original)
    row["historical"]["26.2.0"]["clubSourceId"]="99"
    assert usable_historical(row,"ca")["version"]=="26.0.0"
    for key,value in (("clubSourceId","99"),("dateOfBirth","2001-01-01"),("name","Other Player")):
        changed=deepcopy(original);changed["fields"][key]=obs(value)
        assert not usable_historical(changed,"ca")
    for field in ("clubSourceId","dateOfBirth","club","name"):
        changed=deepcopy(original);del changed["fields"][field]
        assert not usable_historical(changed,"ca")
    changed=deepcopy(original);changed["fields"]["clubSourceId"]=obs("42","EFEM","26.2.0")
    assert not usable_historical(changed,"ca")
    changed=deepcopy(original);changed["fields"]={}
    assert not usable_historical(changed,"ca")
    assert not usable_historical(dict(original,kind="clubs"),"ca")
    print("PASS EFEM historical estimates: same current club, identity, priority, zero, no membership promotion")

if __name__=="__main__":selftest()
