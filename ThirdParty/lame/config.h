/* Hand-written for macOS (arm64 and x86_64), in place of LAME's configure script. Encoder only. */
#pragma once
#define STDC_HEADERS 1
#define HAVE_ERRNO_H 1
#define HAVE_FCNTL_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_STDINT_H 1
#define HAVE_LIMITS_H 1
#define HAVE_STRING_H 1
#define HAVE_STRCHR 1
#define HAVE_MEMCPY 1
#define PACKAGE "lame"
#define USE_FAST_LOG 1
#define ieee754_float32_t float
#if defined(__x86_64__)
 #define HAVE_XMMINTRIN_H 1
#endif
