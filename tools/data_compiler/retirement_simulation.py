"""Stress-test retirement and independent academy intake without a transfer market."""

import random
from collections import Counter

# Jones et al., Appendix A1, outfield retention at ages 16 through 43.
OUTFIELD_RETENTION = (
    100, 99.9, 99.1, 97.6, 95.7, 93.7, 91.4, 89.8, 88.5, 85.7,
    83.6, 80.2, 76.2, 71.6, 66.7, 62.0, 55.4, 48.2, 38.2, 28.6,
    19.9, 12.8, 7.6, 5.0, 3.1, 1.5, 0.7, 0.2,
)


# Jones et al., Figure 2b, panel All. Approximate percentages inferred
# from the blue share of each stacked bar; ages 17 through 43.
# Flatten small reversals caused by reading the plot.
KEEPER_RETENTION = (
    100, 97, 97, 97, 93, 93, 93, 90, 89, 85, 83, 79, 79, 79,
    76, 73, 71, 64, 62, 53, 39, 30, 22, 15, 8, 6, 0,
)


def retirement_probability(age: int, goalkeeper: bool) -> float:
    retention = KEEPER_RETENTION if goalkeeper else OUTFIELD_RETENTION
    first_age = 17 if goalkeeper else 16
    index = age - first_age
    if index <= 0:
        return 0
    if index >= len(retention):
        return 1
    previous = retention[index - 1]
    if previous == 0:
        return 1
    return 1 - retention[index] / previous

# Synthetic assumption for the stress test, not the configured game intake.
ACADEMY_CANDIDATES = 3
ROSTER_LIMIT = 30


def main() -> None:
    rng = random.Random(2627)
    # Stress case for databases with no dates of birth: everyone starts at 25.
    squads = [[(slot < 3, 25) for slot in range(25)] for _ in range(1000)]
    ages = {False: Counter(), True: Counter()}
    print("season,retired_outfield,retired_goalkeepers,promoted,min_roster,clubs_below_16,clubs_without_keeper")
    for season in range(1, 21):
        retired = Counter()
        promoted = 0
        for squad in squads:
            # Independent intake, even if nobody is about to retire.
            candidates = [(rng.random() < 0.12, rng.randint(16, 19))
                          for _ in range(ACADEMY_CANDIDATES)]
            active = []
            for goalkeeper, age in squad:
                age += 1
                if rng.random() < retirement_probability(age, goalkeeper):
                    retired[goalkeeper] += 1
                    ages[goalkeeper][age] += 1
                else:
                    active.append((goalkeeper, age))
            candidates.sort(key=lambda player: player[0],
                            reverse=not any(goalkeeper for goalkeeper, _ in active))
            accepted = candidates[:ROSTER_LIMIT - len(active)]
            promoted += len(accepted)
            squad[:] = active + accepted
            assert len(squad) <= ROSTER_LIMIT
        sizes = [len(squad) for squad in squads]
        without_keeper = sum(not any(goalkeeper for goalkeeper, _ in squad) for squad in squads)
        print(season, retired[False], retired[True], promoted, min(sizes),
              sum(size < 16 for size in sizes), without_keeper, sep=",")
    for goalkeeper, counts in ages.items():
        median = next(age for age in sorted(counts)
                      if sum(n for a, n in counts.items() if a <= age) * 2 >= counts.total())
        print(f"{'goalkeepers' if goalkeeper else 'outfield'} median retirement age: {median}")


if __name__ == "__main__":
    main()
