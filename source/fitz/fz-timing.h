/* Millisecond clock used by the FZ_JPX_TIMING instrumentation.
 *
 * WinCE's clock() measures CPU time and has a coarse granularity, which made
 * the measured values ~10x larger than the wall clock (GetTickCount).  Every
 * timing site must use FZ_NOW_MS() so the numbers can be compared with the
 * log timestamps. */
#ifndef FZ_TIMING_H
#define FZ_TIMING_H

#ifdef _WIN32
#include <windows.h>
#define FZ_NOW_MS() ((double)GetTickCount())
#else
#include <time.h>
#define FZ_NOW_MS() ((double)clock() * 1000.0 / CLOCKS_PER_SEC)
#endif

#endif
