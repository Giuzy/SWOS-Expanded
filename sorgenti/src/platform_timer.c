/*
 * platform_timer.c -- ask Windows for a 1 ms scheduler tick.
 *
 * Every sleep we make (the vsync-off frame limiter in Platform_Present, the
 * netplay waits, the self-tests' pacing) is SDL_Delay. On Windows a sleep is
 * rounded up to the scheduler tick, which is 15.6 ms unless a process asks for
 * less, so SDL_Delay(18) sleeps 31 ms and SDL_Delay(1) sleeps 15.6.
 *
 * SDL_HINT_TIMER_RESOLUTION used to do this for us, and on the Cygwin build it
 * no longer does. Cygwin now ships SDL2 as sdl2-compat on top of SDL3, SDL3
 * removed the hint, and SDL3 built for Cygwin sleeps through Cygwin's
 * nanosleep, not the high-resolution waitable timer its native Windows build
 * uses. Measured there, with the hint set and SDL initialised:
 *
 *     SDL_Delay(18): min 30.10  avg 31.21  max 32.95 ms   (default tick)
 *     SDL_Delay(18): min 17.99  avg 18.45  max 19.27 ms   (after timeBeginPeriod(1))
 *
 * So the call is made here, directly, at the top of main() -- before the
 * self-tests, which run before Platform_Init.
 *
 * Its own file because <windows.h> must not meet the game's headers.
 */
#include "platform_sdl.h"

#if defined(_WIN32) || defined(__CYGWIN__)

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>
/* Use the OS PSAPI import explicitly on Windows/Cygwin. No shipped DLL. */
#ifndef PSAPI_VERSION
#define PSAPI_VERSION 1
#endif
#include <psapi.h>

/* Diagnostic only; main-thread caller. A non-match frame is not proof of
 * an idle menu: leave the menu untouched for a controlled measurement. */
static uint64_t resource_filetime(FILETIME t)
{
    return ((uint64_t)t.dwHighDateTime<<32)|(uint64_t)t.dwLowDateTime;
}
void Platform_ResourceSample(unsigned mode)
{
    static int enabled=-1,have_cpu=0,have_sample=0;
    static unsigned previous=0u;
    static uint64_t previous_ms,previous_cpu;
    static const char *const names[]={
        "FRAME_NONMATCH","FRAME_MATCH","FORWARD_BEGIN","FORWARD_END"
    };
    FILETIME creation,exit_time,kernel,user;
    PROCESS_MEMORY_COUNTERS_EX mem;
    uint64_t now,cpu=0u,elapsed=0u;
    int cpu_ok,mem_ok,interval_ok=0,cores;
    double core_pct=-1.0,machine_pct=-1.0;
    if(enabled<0)enabled=getenv("SWOS_DIAGNOSTIC_SESSION")!=NULL;
    if(!enabled || mode>3u)return;
    now=SDL_GetTicks64();
    if(mode<2u && have_sample && now-previous_ms<5000u &&
       previous<2u && previous==mode)return;
    cpu_ok=GetProcessTimes(GetCurrentProcess(),&creation,&exit_time,&kernel,&user)!=0;
    if(cpu_ok)cpu=resource_filetime(kernel)+resource_filetime(user);
    memset(&mem,0,sizeof mem);
    mem.cb=(DWORD)sizeof mem;
    mem_ok=GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS *)&mem,
                               (DWORD)sizeof mem)!=0;
    cores=SDL_GetCPUCount();
    if(cpu_ok && have_cpu && now>previous_ms && cpu>=previous_cpu) {
        elapsed=now-previous_ms;
        core_pct=(double)(cpu-previous_cpu)/((double)elapsed*100.0);
        if(cores>0)machine_pct=core_pct/(double)cores;
        interval_ok=1;
    }
    fprintf(stderr,"[resource-perf] sample=%s previous=%s elapsed_ms=%llu "
            "cpu_interval_valid=%d cpu_core_pct=%.3f cpu_machine_pct=%.3f "
            "logical_cpus=%d memory_valid=%d working_set_bytes=%llu "
            "peak_working_set_bytes=%llu private_commit_bytes=%llu\n",
            names[mode],have_cpu?names[previous]:"NONE",(unsigned long long)elapsed,
            interval_ok,core_pct,machine_pct,cores,mem_ok,
            (unsigned long long)(mem_ok?mem.WorkingSetSize:0u),
            (unsigned long long)(mem_ok?mem.PeakWorkingSetSize:0u),
            (unsigned long long)(mem_ok?mem.PrivateUsage:0u));
    previous=mode;previous_ms=now;previous_cpu=cpu;have_cpu=cpu_ok;have_sample=1;
}


static void restoreTimerResolution(void)
{
    timeEndPeriod(1);
}

int32_t Platform_RaiseTimerResolution(void)
{
    if (timeBeginPeriod(1) != TIMERR_NOERROR)
        return 0;
    /* Windows drops the request when the process exits anyway; this keeps the
     * begin/end pairing the API documents. */
    atexit(restoreTimerResolution);
    return 1;
}

#else

void Platform_ResourceSample(unsigned mode)
{
    (void)mode; /* Windows process counters not available here. */
}

int32_t Platform_RaiseTimerResolution(void)
{
    return 1;   /* nothing to raise: Linux, macOS and the rest sleep to ~1 ms already */
}

#endif
