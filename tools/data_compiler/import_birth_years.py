"""Import sourced birth years on exact club/player matches into a staged world."""
import argparse
from collections import defaultdict
from datetime import date
import json
from pathlib import Path
import unicodedata


def normal_name(value):
    ascii_value = unicodedata.normalize("NFKD", value).encode("ascii", "ignore").decode()
    return "".join(char for char in ascii_value.upper() if char.isalnum())


def evidence_values(field):
    values = field if isinstance(field, list) else [field]
    return {value for entry in values
            if isinstance(value := entry.get("value") if isinstance(entry, dict) else entry, str)}


def birth_evidence(record, years):
    if isinstance(record, list):
        for item in record:
            birth_evidence(item, years)
    elif isinstance(record, dict):
        names = evidence_values(record.get("name"))
        clubs = evidence_values(record.get("club"))
        if len(names) == len(clubs) == 1:
            key = normal_name(next(iter(clubs))), normal_name(next(iter(names)))
            for value in evidence_values(record.get("dateOfBirth")):
                try:
                    birthday = date.fromisoformat(value)
                except ValueError:
                    continue
                years[key].add(birthday)
        for item in record.values():
            if isinstance(item, (list, dict)):
                birth_evidence(item, years)


def import_years(world, research, countries):
    years = defaultdict(set)
    for code, _ in countries:
        birth_evidence(json.loads((research / f"{code}.json").read_bytes()), years)

    total = 0
    for _, file_name in countries:
        for folder, players in (("teams", "players"), ("squad_extras", "extra_players")):
            path = world / folder / f"{file_name}.json"
            if not path.is_file():
                continue
            document = json.loads(path.read_bytes())
            added = 0
            for team in document["teams"]:
                club = normal_name(team["team"]["team_name"])
                for player in team[players]:
                    if "birth_year" in player:
                        continue
                    matches = years.get((club, normal_name(player["player_name"])), ())
                    if len(matches) == 1:
                        player["birth_year"] = next(iter(matches)).year
                        added += 1
            if added:
                output = path.with_suffix(".birth-staging")
                output.write_text(json.dumps(document, ensure_ascii=False, separators=(",", ":")) + "\n",
                                  encoding="utf-8")
                output.replace(path)
            print(f"{folder}/{file_name}: {added}")
            total += added
    return total


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--world", type=Path, required=True)
    parser.add_argument("--research", type=Path, required=True)
    parser.add_argument("country", nargs="+", help="Pair CODE:NATIVE_FILE without extensions")
    args = parser.parse_args()
    pairs = [value.split(":", 1) for value in args.country]
    print(f"Imported birth years: {import_years(args.world, args.research, pairs)}")
