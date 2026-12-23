// The math functions whose results aren't pinned down by any standard, for the whole game to use in place of the system's: the simulation, Lua and the libraries alike.
// Each system's math library rounds these a little differently, which is enough for two machines that play each other in lockstep to drift apart. So these are built from one and the same source everywhere, the routines that SDL comes with.
// They take the place of the system's simply by having the same names, and being part of the executable.
// shortcut: asinh, cbrt, expm1 and the like are still the system's, as neither the game nor Lua has a use for them. Add them here if that changes.
// shortcut: a call with constant arguments can still be worked out by the compiler, in its own way. None are known to matter.
#include "math_libm.h"

#if defined(_MSC_VER)
// Every function below, by how many numbers it takes.
#define FOR_EACH_MATH_FUNCTION(ONE, TWO) \
	ONE(sin) ONE(cos) ONE(tan) ONE(asin) ONE(acos) ONE(atan) ONE(exp) ONE(log) ONE(log2) ONE(log10) ONE(sinh) ONE(cosh) ONE(tanh) TWO(atan2) TWO(pow)

// The compiler only lets the functions it knows itself be defined once it's told not to use its own.
#define DECLARE_ONE(name) double name(double); float name##f(float);
#define DECLARE_TWO(name) double name(double, double); float name##f(float, float);
FOR_EACH_MATH_FUNCTION(DECLARE_ONE, DECLARE_TWO)
#pragma function(sin, cos, tan, asin, acos, atan, exp, log, log2, log10, sinh, cosh, tanh, atan2, pow)
#pragma function(sinf, cosf, tanf, asinf, acosf, atanf, expf, logf, log2f, log10f, sinhf, coshf, tanhf, atan2f, powf)

// The runtime's headers have some of these called through pointers into its DLL. Having the pointers here too keeps the linker from ever turning to the runtime for them.
#define IMPORT_ONE(name) double (*__imp_##name)(double) = name; float (*__imp_##name##f)(float) = name##f;
#define IMPORT_TWO(name) double (*__imp_##name)(double, double) = name; float (*__imp_##name##f)(float, float) = name##f;
FOR_EACH_MATH_FUNCTION(IMPORT_ONE, IMPORT_TWO)

#define __builtin_sqrt SDL_uclibc_sqrt
#endif

static const double c_InverseLn2 = 1.44269504088896338700e+00;

double sin(double x) { return SDL_uclibc_sin(x); }
double cos(double x) { return SDL_uclibc_cos(x); }
double tan(double x) { return SDL_uclibc_tan(x); }
double atan(double x) { return SDL_uclibc_atan(x); }
double atan2(double y, double x) { return SDL_uclibc_atan2(y, x); }
double exp(double x) { return SDL_uclibc_exp(x); }
double log(double x) { return SDL_uclibc_log(x); }
double log10(double x) { return SDL_uclibc_log10(x); }
double pow(double x, double y) { return SDL_uclibc_pow(x, y); }

// These two come out as not-a-number for anything outside of -1 to 1, as they should, since the square root does.
double asin(double x) { return SDL_uclibc_atan2(x, __builtin_sqrt((1.0 - x) * (1.0 + x))); }
double acos(double x) { return SDL_uclibc_atan2(__builtin_sqrt((1.0 - x) * (1.0 + x)), x); }

double log2(double x) {
	double result = SDL_uclibc_log(x) * c_InverseLn2;
	// Powers of two have to come out exact, which the multiplication doesn't see to.
	double rounded = SDL_uclibc_floor(result + 0.5);
	return (rounded > -1000.0 && rounded < 1000.0 && SDL_uclibc_scalbn(1.0, (int)rounded) == x) ? rounded : result;
}

// The AI's aiming goes by tanh.
double sinh(double x) {
	double size = SDL_uclibc_fabs(x);
	if (size < 0.5) {
		// The two exponentials below would cancel out most of the digits here, so this adds up the series instead.
		double square = x * x;
		return x * (1.0 + square / 6.0 * (1.0 + square / 20.0 * (1.0 + square / 42.0 * (1.0 + square / 72.0 * (1.0 + square / 110.0 * (1.0 + square / 156.0))))));
	}
	// In halves, since the whole exponential overflows a little before the result does.
	double half = SDL_uclibc_exp(size * 0.5);
	double result = size < 700.0 ? 0.5 * (half * half - 1.0 / (half * half)) : 0.5 * half * half;
	return x < 0.0 ? -result : result;
}
double cosh(double x) {
	double size = SDL_uclibc_fabs(x);
	double half = SDL_uclibc_exp(size * 0.5);
	return size < 700.0 ? 0.5 * (half * half + 1.0 / (half * half)) : 0.5 * half * half;
}
double tanh(double x) {
	double size = SDL_uclibc_fabs(x);
	if (size < 0.5) {
		return sinh(x) / cosh(x);
	}
	double result = size > 22.0 ? 1.0 : 1.0 - 2.0 / (SDL_uclibc_exp(2.0 * size) + 1.0);
	// The first is for not-a-number.
	return x != x ? x : x < 0.0 ? -result : result;
}

// The ones for floats work the number out as a double and round that, which gives the same float everywhere just the same.
float sinf(float x) { return (float)SDL_uclibc_sin(x); }
float cosf(float x) { return (float)SDL_uclibc_cos(x); }
float tanf(float x) { return (float)SDL_uclibc_tan(x); }
float atanf(float x) { return (float)SDL_uclibc_atan(x); }
float atan2f(float y, float x) { return (float)SDL_uclibc_atan2(y, x); }
float expf(float x) { return (float)SDL_uclibc_exp(x); }
float logf(float x) { return (float)SDL_uclibc_log(x); }
float log10f(float x) { return (float)SDL_uclibc_log10(x); }
float log2f(float x) { return (float)log2(x); }
float powf(float x, float y) { return (float)SDL_uclibc_pow(x, y); }
float sinhf(float x) { return (float)sinh(x); }
float coshf(float x) { return (float)cosh(x); }
float tanhf(float x) { return (float)tanh(x); }
float asinf(float x) { return (float)asin(x); }
float acosf(float x) { return (float)acos(x); }

// GCC and Clang turn a sine and a cosine of the same angle into one call to these, which would otherwise get past the ones above.
#if defined(_MSC_VER)
#elif defined(__APPLE__) && defined(__aarch64__)
struct SinCos {
	double Sin;
	double Cos;
};
struct SinCosF {
	float Sin;
	float Cos;
};
struct SinCos __sincos_stret(double x) { return (struct SinCos){SDL_uclibc_sin(x), SDL_uclibc_cos(x)}; }
struct SinCosF __sincosf_stret(float x) { return (struct SinCosF){(float)SDL_uclibc_sin(x), (float)SDL_uclibc_cos(x)}; }
// GCC on macOS makes them the exponential of an imaginary number instead.
double _Complex cexp(double _Complex x) {
	double size = SDL_uclibc_exp(__real__ x);
	return __builtin_complex(size * SDL_uclibc_cos(__imag__ x), size * SDL_uclibc_sin(__imag__ x));
}
float _Complex cexpf(float _Complex x) { return (float _Complex)cexp(x); }
#else
void sincos(double x, double* sine, double* cosine) {
	*sine = SDL_uclibc_sin(x);
	*cosine = SDL_uclibc_cos(x);
}
void sincosf(float x, float* sine, float* cosine) {
	*sine = (float)SDL_uclibc_sin(x);
	*cosine = (float)SDL_uclibc_cos(x);
}
#endif
