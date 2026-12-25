"""Publish the approved Copa AUF preliminary field and its successor quota."""

import argparse
import json
from pathlib import Path
from tempfile import NamedTemporaryFile

ROOT = Path(__file__).resolve().parents[2]
PATH = ROOT / "data_json/worlds/2627/competitions/ce_competitions.json"
LEAGUE_PATH = PATH.with_name("league_calendar.json")


def write_array(path, text, anchor, key, rows, indent, prefix):
    start = text.index("[", text.index(f'"{key}"', text.index(anchor)))
    stop = json.JSONDecoder().raw_decode(text, start)[1]
    newline = "\r\n" if "\r\n" in text else "\n"
    replacement = json.dumps(rows, indent=indent).replace("\n", newline + prefix)
    updated = text[:start] + replacement + text[stop:]
    json.loads(updated)
    temporary = None
    try:
        with NamedTemporaryFile(dir=path.parent, delete=False) as out:
            temporary = Path(out.name)
            out.write(updated.encode("utf-8"))
        temporary.replace(path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def apply_divisional_d(path=LEAGUE_PATH, *, check=False):
    path = Path(path)
    text = path.read_bytes().decode("utf-8")
    league = next(r["native_ce_definition"] for r in json.loads(text)["leagues"]
                  if r.get("native_ce_definition", {}).get("id") == 1214776321)
    original = [{"table": [0, 1, 1]}, {"winner": [3, 1]}]
    updated = [{"winner": [4, 1]}, {"winner": [3, 1], "duplicate_regular_rank": 1}]
    if league["promote"] == updated:
        return False
    if league["promote"] != original:
        raise ValueError("unexpected Divisional D promotion rules")
    if not check:
        write_array(path, text, '"id": 1214776321,', "promote", updated, 2, "          ")
    return True


def apply_tercera(path=LEAGUE_PATH, *, check=False):
    path = Path(path)
    text = path.read_bytes().decode("utf-8")
    league = next(r["native_ce_definition"] for r in json.loads(text)["leagues"]
                  if r.get("native_ce_definition", {}).get("id") == 1214776065)
    original = [{"table": [3, 1, 1]}, {"winner": [4, 1]}]
    updated = [original[0], dict(original[1], duplicate_regular_rank=2)]
    if league["promote"] == updated:
        return False
    if league["promote"] != original:
        raise ValueError("unexpected Tercera promotion rules")
    if not check:
        write_array(path, text, '"id": 1214776065,', "promote", updated, 2, "          ")
    return True


def apply(path=PATH, *, check=False):
    path = Path(path)
    raw = path.read_bytes()
    text = raw.decode("utf-8")
    competition = next(c for c in json.loads(text)["competitions"] if c["id"] == 1212272130)
    if competition["first_edition"] != {"year": 2026, "from_sources": True}:
        raise ValueError("unexpected Copa AUF baseline")
    rows = competition["next_entrants"]
    phase_one = [r for r in rows if r.get("join_phase") == 1]
    if len(phase_one) == 4 and [r.get("successor") for r in phase_one] == [
        "INITIAL", "INITIAL", "AFTER_INITIAL", "AFTER_INITIAL",
    ]:
        historical, future = phase_one[:2], phase_one[2:]
    else:
        historical, future = [], phase_one
    if [(r.get("source"), r.get("competition")) for r in future] != [
        ("INTERIM_RANK", 1214776065), ("LEAGUE_RANK", 1214776065),
    ]:
        raise ValueError("unexpected Copa AUF preliminary sources")
    index = rows.index(phase_one[0])
    stop = index + len(phase_one)
    if rows[index:stop] != phase_one:
        raise ValueError("Copa AUF preliminary sources must be consecutive")
    historical = [
        {"source": "LISTED", "competition": 0, "count": 4, "join_phase": 1,
         "successor": "INITIAL", "clubs": clubs}
        for clubs in [
            ["71:268", "71:269", "71:305", "71:262"],  # 2025 Tercera
            ["71:314", "71:266", "71:261", "71:264"],  # 2026 Inicial
        ]
    ]
    interim, league = (dict(r, successor="AFTER_INITIAL") for r in future)
    # A club already qualified via Inicial does not consume a Tercera slot.
    league.pop("skip_qualified", None)
    league["reallocate"] = True
    replacement_rows = historical + [interim, league]
    divisional_d = [r for r in rows if r.get("competition") == 1214776321]
    if len(divisional_d) != 1 or divisional_d[0].get("source") != "LEAGUE_RANK":
        raise ValueError("unexpected Copa AUF Divisional D source")
    d_row = divisional_d[0]
    table = dict(d_row, **{"from": 1, "to": 2, "reallocate": True})
    table.pop("skip_qualified", None)
    if phase_one == replacement_rows and d_row == table:
        return False
    rows[rows.index(d_row)] = table
    rows[index:stop] = replacement_rows
    if not check:
        write_array(path, text, '"id": 1212272130,', "next_entrants", rows, 1, "   ")
    return True


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    changed = apply(check=args.check)
    changed_d = apply_divisional_d(check=args.check)
    if apply_tercera(check=args.check):
        print("TERCERA promotion fallback updated")
    status = ("pending" if args.check else "updated") if changed else "up to date"
    print("Copa AUF:", status)
    print("Divisional D:", ("pending" if args.check else "updated") if changed_d else "up to date")
