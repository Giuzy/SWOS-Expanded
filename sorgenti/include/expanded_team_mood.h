#ifndef EXPANDED_TEAM_MOOD_H
#define EXPANDED_TEAM_MOOD_H
/* Shared team-wide form/morale. Original SWOS PlayerFile stats are untouched. */
static inline unsigned Expanded_FaceTier(unsigned value) {
    if (value > 100u) value=100u;
    return value >= 80u ? 4u : value >= 60u ? 3u :
           value >= 40u ? 2u : value >= 20u ? 1u : 0u;
}
/* 02/12/2026 user decision: team form and morale are temporarily frozen.
 * The former +/-20% formula is suspended until training/morale are designed.
 * Defensive neutral result even if a stale caller supplies non-neutral inputs. */
#define EXPANDED_TEAM_MOOD_NEUTRAL 65u
static inline unsigned Expanded_TeamPerformancePct(unsigned form,unsigned morale) {
    (void)form;
    (void)morale;
    return 100u;
}
#endif
