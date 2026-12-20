/* Linux only: keep OHRP runnable on glibc 2.34 and newer (Ubuntu 22.04,
   Debian 12, Fedora 35, RHEL 9, Mint 21 ...).
   - glibc 2.38 headers redirect strtol, sscanf ... to __isoc23_* versions
     that older glibc does not have; these wrappers provide them locally.
   - fmod, fmodf, hypot and hypotf got new symbol versions in glibc 2.35 /
     2.38; the .symver lines bind the old ones. */
#if defined(__linux__)
#undef _GNU_SOURCE
#undef _ISOC2X_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

long __isoc23_strtol(const char* s, char** e, int b) { return strtol(s, e, b); }
long long __isoc23_strtoll(const char* s, char** e, int b) { return strtoll(s, e, b); }
unsigned long __isoc23_strtoul(const char* s, char** e, int b) { return strtoul(s, e, b); }
unsigned long long __isoc23_strtoull(const char* s, char** e, int b) { return strtoull(s, e, b); }
int __isoc23_sscanf(const char* s, const char* f, ...) {
    va_list a; va_start(a, f); int r = vsscanf(s, f, a); va_end(a); return r;
}
int __isoc23_vsscanf(const char* s, const char* f, va_list a) { return vsscanf(s, f, a); }
#endif

#if defined(__linux__)
/* libstdc++'s std::random_device calls arc4random (glibc 2.36+). */
#include <stdint.h>
#include <sys/random.h>
uint32_t arc4random(void) {
    uint32_t v = 0;
    while (getrandom(&v, sizeof v, 0) != (ssize_t)sizeof v) {}
    return v;
}
#endif
