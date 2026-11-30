/* v00.13.376 START phase timing (diagnostics only, RG-CE-FORWARD-PERF):
 * one log line per START phase with an absolute monotonic time in ms; the
 * deltas between consecutive lines give each phase's cost. Header-only, no
 * shared state and no linking dependency (callers live in several modules
 * compiled by different isolated tests). */
#ifndef EXPANDED_START_PERF_H
#define EXPANDED_START_PERF_H
#include <stdio.h>
#include <time.h>
/* process clock (on Windows: wall time since process start, 1 ms); no
 * <windows.h> (it collides with OG names in several translation units) */
static inline double ExpStartPerf_NowMs(void)
{
    return (double)clock()*1000.0/(double)CLOCKS_PER_SEC;
}
static inline void ExpStartPerf_Mark(const char *phase)
{
    fprintf(stderr,"[start-perf] phase=%s t_ms=%.1f\n",phase,ExpStartPerf_NowMs());
}
#endif
