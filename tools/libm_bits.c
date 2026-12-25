/* libm_bits: the libm functions the engine and the importers call, over
 * the same inputs on every platform, for comparing one libm's bits
 * against another's (tools/winbits.py).
 *
 *   libm_bits [OUT]   prints a hash per function; with OUT, writes the low
 *                     16 bits of every result there
 *
 * The inputs are built from a fixed xorshift's bits (no libm in making
 * them), uniform or log-uniform over the ranges the code uses. A result's
 * low 16 bits are enough: two results within 32767 ulps of each other
 * differ there by exactly their distance in ulps (taken mod 2^16).
 *
 * Built with -fno-builtin so the compiler folds or inlines none of the
 * calls: the platform's libm answers each one. With LIBM_BITS_REF (a
 * header of a reference platform's hashes, made by winbits.py) it also
 * says per function whether this libm gives the reference's bits. */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

#define N (1u << 18)

static uint64_t rng = 0x9e3779b97f4a7c15u;

static uint64_t next(void) {
  rng ^= rng >> 12;
  rng ^= rng << 25;
  rng ^= rng >> 27;

  return rng * 0x2545f4914f6cdd1du;
}

/* Uniform in [lo, hi): a 53-bit fraction, exact arithmetic but the last
 * rounding, the same on every IEEE platform. */
static double uni(double lo, double hi) {
  double u = (double)(next() >> 11) * 0x1p-53;
  return lo + u * (hi - lo);
}

/* Log-uniform over [2^e0, 2^e1): a random exponent and mantissa put
 * together as bits. */
static double logu(int e0, int e1) {
  uint64_t random_bits = next();
  int64_t exponent = e0 + (int64_t)(random_bits % (uint64_t)(e1 - e0));
  uint64_t bits = ((uint64_t)(exponent + 1023) << 52) | (next() >> 12);
  double x;
  memcpy(&x, &bits, sizeof x);

  return x;
}

enum { D1, D2, F1, F2 };

typedef struct {
  const char *name;
  int kind;
  double (*d1)(double);
  double (*d2)(double, double);
  float (*f1)(float);
  float (*f2)(float, float);
  void (*gen)(double *a, double *b);
} Fn;

static void g_trig(double *a, double *band) {
  (void)band;
  *a = uni(-7.0, 7.0); /* phases, 2 pi f / fs, one turn either way */
}
static void g_tan(double *a, double *band) {
  (void)band;
  *a = uni(0.0, 1.5707); /* the bilinear prewarp: tan(pi f / fs) */
}
static void g_atan(double *a, double *band) {
  (void)band;
  *a = uni(-20.0, 20.0);
}
static void g_tanh(double *a, double *band) {
  (void)band;
  *a = uni(-20.0, 20.0);
}
static void g_exp(double *a, double *band) {
  (void)band;
  *a = uni(-60.0, 12.0); /* decays, dB to gain */
}
static void g_exp2(double *a, double *band) {
  (void)band;
  *a = uni(-40.0, 16.0); /* semitones / 12, octaves */
}
static void g_expm1(double *a, double *band) {
  (void)band;
  *a = uni(-12.0, 12.0);
}
static void g_log(double *a, double *band) {
  (void)band;
  *a = logu(-40, 20); /* gains to dB, frequencies, times */
}
static void g_log1p(double *a, double *band) {
  (void)band;
  *a = uni(-0.999, 100.0);
}
static void g_pow(double *a, double *band) {
  *a = logu(-20, 16);
  *band = uni(-4.0, 4.0);
}
static void g_pow10(double *a, double *band) {
  *a = 10.0; /* dB to gain: pow(10, dB / 20) */
  *band = uni(-8.0, 3.0);
}
static void g_hypot(double *a, double *band) {
  *a = uni(-10.0, 10.0);
  *band = uni(-10.0, 10.0);
}
static void g_fmod(double *a, double *band) {
  *a = uni(-1e4, 1e4);
  *band = uni(0.5, 100.0);
}

static const Fn fns[] = {
    {"sin", D1, sin, 0, 0, 0, g_trig},
    {"cos", D1, cos, 0, 0, 0, g_trig},
    {"tan", D1, tan, 0, 0, 0, g_tan},
    {"atan", D1, atan, 0, 0, 0, g_atan},
    {"tanh", D1, tanh, 0, 0, 0, g_tanh},
    {"exp", D1, exp, 0, 0, 0, g_exp},
    {"exp2", D1, exp2, 0, 0, 0, g_exp2},
    {"expm1", D1, expm1, 0, 0, 0, g_expm1},
    {"log", D1, log, 0, 0, 0, g_log},
    {"log2", D1, log2, 0, 0, 0, g_log},
    {"log10", D1, log10, 0, 0, 0, g_log},
    {"log1p", D1, log1p, 0, 0, 0, g_log1p},
    {"pow", D2, 0, pow, 0, 0, g_pow},
    {"pow10", D2, 0, pow, 0, 0, g_pow10},
    {"hypot", D2, 0, hypot, 0, 0, g_hypot},
    {"fmod", D2, 0, fmod, 0, 0, g_fmod},
    {"sinf", F1, 0, 0, sinf, 0, g_trig},
    {"cosf", F1, 0, 0, cosf, 0, g_trig},
    {"expf", F1, 0, 0, expf, 0, g_exp},
    {"exp2f", F1, 0, 0, exp2f, 0, g_exp2},
    {"logf", F1, 0, 0, logf, 0, g_log},
    {"log2f", F1, 0, 0, log2f, 0, g_log},
    {"log10f", F1, 0, 0, log10f, 0, g_log},
    {"powf", F2, 0, 0, 0, powf, g_pow},
    {"powf10", F2, 0, 0, 0, powf, g_pow10},
};
#define NFN (sizeof fns / sizeof fns[0])

#ifdef LIBM_BITS_REF
#include LIBM_BITS_REF /* static const uint64_t ref_hash[NFN]; ref_name */
#endif

static void cpu_name(char *out, size_t len) {
  snprintf(out, len, "unknown");
#if defined(__x86_64__) || defined(__i386__)
  unsigned r[12];

  for (unsigned i = 0; i < 3; i++) {
    __asm__("cpuid"
            : "=a"(r[i * 4]), "=b"(r[i * 4 + 1]), "=c"(r[i * 4 + 2]),
              "=d"(r[i * 4 + 3])
            : "a"(0x80000002u + i), "c"(0));
  }

  char text[49];
  memcpy(text, r, 48);
  text[48] = 0;
  const char *cur = text;

  while (*cur == ' ') {
    cur++;
  }

  snprintf(out, len, "%s", cur);
#endif
}

static int has_fma(void) {
#if defined(__x86_64__) || defined(__i386__)
  unsigned a;
  unsigned b;
  unsigned c;
  unsigned d;

  __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
  return (c >> 12) & 1;
#else
  return -1;
#endif
}

static void os_name(char *out, size_t len) {
#ifdef _WIN32
  /* RtlGetVersion: GetVersionEx lies to unmanifested programs. */
  typedef LONG(WINAPI * Fv)(OSVERSIONINFOW *);
  OSVERSIONINFOW v = {.dwOSVersionInfoSize = sizeof v};
  HMODULE nt = GetModuleHandleA("ntdll.dll");
  const char *wine = GetProcAddress(nt, "wine_get_version") ? " (wine)" : "";
  Fv f = (Fv)(void *)GetProcAddress(nt, "RtlGetVersion");

  if (f && f(&v) == 0) {
    snprintf(out, len, "Windows %lu.%lu.%lu%s", v.dwMajorVersion,
             v.dwMinorVersion, v.dwBuildNumber, wine);
  }

  else {
    snprintf(out, len, "Windows%s", wine);
  }
#else
  snprintf(out, len, "posix");
#endif
}

static uint16_t lo16(const Fn *fn, double r) {
  if (fn->kind == F1 || fn->kind == F2) {
    float x = (float)r;
    uint32_t bits;
    memcpy(&bits, &x, sizeof bits);

    return (uint16_t)bits;
  }

  uint64_t u;
  memcpy(&u, &r, sizeof u);
  return (uint16_t)u;
}

int main(int argc, char **argv) {
  FILE *out = NULL;
  if (argc > 1 && !(out = fopen(argv[1], "wb"))) {
    perror(argv[1]);
    return 1;
  }

  char cpu[64];
  char os[64];

  cpu_name(cpu, sizeof cpu);
  os_name(os, sizeof os);
  printf("libm_bits: %u inputs per function\n", N);
  printf("os:  %s\ncpu: %s (fma %d)\n\n", os, cpu, has_fma());

  if (out) {
    fprintf(out, "libm_bits 1 %u %u\nos %s\ncpu %s (fma %d)\n", N,
            (unsigned)NFN, os, cpu, has_fma());
  }

  static uint16_t low[N];
  int differ = 0;

  for (size_t i = 0; i < NFN; i++) {
    const Fn *fn = &fns[i];
    uint64_t hash = 0xcbf29ce484222325u;

    rng = 0x9e3779b97f4a7c15u + i; /* each function its own inputs */
    for (unsigned k = 0; k < N; k++) {
      double a = 0;
      double b = 0;
      double r = 0;

      fn->gen(&a, &b);
      switch (fn->kind) {
      case D1:
        r = fn->d1(a);
        break;
      case D2:
        r = fn->d2(a, b);
        break;
      case F1:
        r = fn->f1((float)a);
        break;
      case F2:
        r = fn->f2((float)a, (float)b);
        break;
      }

      uint64_t bits;
      if (fn->kind == F1 || fn->kind == F2) {
        float x = (float)r;
        uint32_t u;
        memcpy(&u, &x, sizeof u);
        bits = u;
      }

      else {
        memcpy(&bits, &r, sizeof bits);
      }

      for (int j = 0; j < 8; j++) {
        hash ^= (bits >> (j * 8)) & 0xff;
        hash *= 0x100000001b3u;
      }

      low[k] = lo16(fn, r);
    }

    printf("%-7s %016llx", fn->name, (unsigned long long)hash);
#ifdef LIBM_BITS_REF
    int same = hash == ref_hash[i];

    differ += !same;
    printf("  %s", same ? "same as " REF_NAME : "DIFFERS from " REF_NAME);
#endif
    printf("\n");

    if (out) {
      fprintf(out, "fn %s %016llx\n", fn->name, (unsigned long long)hash);
      for (unsigned k = 0; k < N; k++) {
        unsigned char le[2] = {(unsigned char)low[k],
                               (unsigned char)(low[k] >> 8)};
        fwrite(le, 1, 2, out);
      }
    }
  }
#ifdef LIBM_BITS_REF
  printf("\n%d of %u functions differ from %s.\n", differ, (unsigned)NFN,
         REF_NAME);
#endif
  if (out && fclose(out) != 0) {
    perror(argv[1]);
    return 1;
  }

  (void)differ;
  return 0;
}
