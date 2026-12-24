"""Publish the approved Copa AUF preliminary field and its successor quota."""

import argparse
import json
from pathlib import Path
from tempfile import NamedTemporaryFile

ROOT = Path(__file__).resolve().parents[2]
PATH = ROOT / "data_json/worlds/2627/competitions/ce_competitions.json"


def apply(path=PATH, *, check=False):
    path = Path(path)
    raw = path.read_bytes()
    text = raw.decode("utf-8")
    newline = "\r\n" if "\r\n" in text else "\n"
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
    if phase_one == replacement_rows:
        return False
    rows[index:stop] = replacement_rows
    if not check:
        start = text.index("[", text.index('"next_entrants"', text.index('"id": 1212272130,')))
        stop = json.JSONDecoder().raw_decode(text, start)[1]
        replacement = json.dumps(rows, indent=1).replace("\n", newline + "   ")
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
    return True


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    changed = apply(check=args.check)
    status = ("pending" if args.check else "updated") if changed else "up to date"
    print("Copa AUF preliminary:", status)
