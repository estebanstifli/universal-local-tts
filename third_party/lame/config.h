/* Configuration of LAME 3.100's encoder library as Universal Local TTS builds it: plain C on
   every platform, no decoder, no assembly and no vector code. This file was written for this
   project; see UTTS-README.txt. */
#ifndef UTTS_LAME_CONFIG_H
#define UTTS_LAME_CONFIG_H

#define PACKAGE "lame"
#define VERSION "3.100"
#define LAME_LIBRARY_BUILD 1
#define PROTOTYPES 1

#define STDC_HEADERS 1
#define HAVE_ERRNO_H 1
#define HAVE_FCNTL_H 1
#define HAVE_LIMITS_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_STDINT_H 1
#define HAVE_STRCHR 1
#define HAVE_MEMCPY 1

typedef long double ieee854_float80_t;
typedef double ieee754_float64_t;
typedef float ieee754_float32_t;

#endif
