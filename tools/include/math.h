/* The C library as translated games use it (tools/engine.py), written for dolnative: a player's PC has no Windows SDK.
   The functions themselves are the engine's. */
#pragma once
double fma(double, double, double); double nearbyint(double); double sqrt(double); double floor(double); double ceil(double);
double fabs(double); double sin(double); double cos(double); double tan(double); double atan2(double, double);
double pow(double, double); double fmod(double, double); double ldexp(double, int);
#define INFINITY __builtin_inff()
#define NAN __builtin_nanf("")
#define signbit(x) __builtin_signbit(x)
#define isinf(x) __builtin_isinf(x)
#define isnan(x) __builtin_isnan(x)
