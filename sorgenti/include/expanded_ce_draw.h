/* v00.13.357 generic constrained group draw (CE, pure C, no OG state).
 *
 * Items (teams or unresolved placeholders) are drawn pot by pot, in a CE
 * deterministic order, each into the FIRST group (lowest index allowed)
 * for which the whole remaining draw is still completable (look-ahead by
 * depth-first search), as in the UEFA "first feasible group" procedure.
 * Every constraint is data: separated sets, prohibited pairs, maximum
 * members of a set per group, maximum number of listed pairs per group,
 * maximum tagged items per group of a given size, allowed groups per pot
 * and per tag. A placeholder carries every identity it may become: a
 * constraint applies if it applies to ANY of them (propagation). */
#ifndef EXPANDED_CE_DRAW_H
#define EXPANDED_CE_DRAW_H
#include <stdint.h>

#define EXP_DRAW_MAX_ITEMS   64u
#define EXP_DRAW_MAX_GROUPS  16u
#define EXP_DRAW_MAX_IDS     2u
#define EXP_DRAW_MAX_SETS    8u
#define EXP_DRAW_MAX_SETSZ   16u
#define EXP_DRAW_MAX_PAIRS   32u
#define EXP_DRAW_MAX_POTS    12u
#define EXP_DRAW_MAX_TAGRULE 4u

typedef struct ExpDrawItem {
    uint32_t ids[EXP_DRAW_MAX_IDS];  /* identities this item may be (1 or 2) */
    uint8_t nids;
    uint8_t pot;                      /* 0-based */
    uint8_t tags;                     /* bit mask, see tag rules */
    uint32_t allowed;                 /* v00.13.357 allowed groups (0 = all) */
} ExpDrawItem;

typedef struct ExpDrawTagRule {       /* items with (tags & tag): */
    uint8_t tag;
    uint8_t size;                     /* in groups of this size (0 = any) */
    uint8_t max;                      /* at most max per group */
    uint32_t allowed_groups;          /* if non-zero: only these groups */
} ExpDrawTagRule;

typedef struct ExpDrawSpec {
    uint8_t ngroups;
    uint8_t group_size[EXP_DRAW_MAX_GROUPS];
    uint8_t npots;
    uint32_t pot_groups[EXP_DRAW_MAX_POTS];   /* allowed groups per pot (0 = all) */
    uint8_t one_per_pot;              /* a group never holds two items of one pot */
    uint8_t pot_max;                  /* v00.13.360 >0: at most pot_max items of one pot per group */
    uint8_t nsep;                     /* each set: at most ONE member per group */
    uint8_t sep_n[EXP_DRAW_MAX_SETS];
    uint32_t sep[EXP_DRAW_MAX_SETS][EXP_DRAW_MAX_SETSZ];
    uint8_t nmax;                     /* each set: at most max_v members per group */
    uint8_t max_n[EXP_DRAW_MAX_SETS], max_v[EXP_DRAW_MAX_SETS];
    uint32_t maxset[EXP_DRAW_MAX_SETS][EXP_DRAW_MAX_SETSZ];
    uint8_t nproh;                    /* never in the same group */
    uint32_t proh[EXP_DRAW_MAX_PAIRS][2];
    uint8_t npairmax, pairmax_v;      /* at most pairmax_v of these pairs per group */
    uint32_t pairs[EXP_DRAW_MAX_PAIRS][2];
    uint8_t ntag;
    ExpDrawTagRule tag[EXP_DRAW_MAX_TAGRULE];
} ExpDrawSpec;

/* Draw `n` items (order[] = drawing order, already pot by pot). Fills
 * group_of[item]. Returns 1 ok, 0 impossible (why), -1 search limit. */
int ExpDraw_Run(const ExpDrawSpec *s,const ExpDrawItem *items,uint32_t n,
                const uint32_t *order,uint8_t *group_of,
                char *why,unsigned whylen);
/* 1 if `group_of` (complete) satisfies every constraint (independent check) */
int ExpDraw_Validate(const ExpDrawSpec *s,const ExpDrawItem *items,uint32_t n,
                     const uint8_t *group_of,char *why,unsigned whylen);
#endif
