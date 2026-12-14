/* OBS-Talk build configuration for SpeexDSP (floating point, KISS FFT, static). */
#ifndef OBSTALK_SPEEXDSP_CONFIG_H
#define OBSTALK_SPEEXDSP_CONFIG_H

#define inline __inline

#if _M_IX86_FP >= 1 || defined(_M_X64)
#define USE_SSE
#endif
#if _M_IX86_FP >= 2 || defined(_M_X64)
#define USE_SSE2
#endif

#define FLOATING_POINT
#define USE_KISS_FFT
#define EXPORT

#endif
