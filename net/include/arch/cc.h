/*
 * arch/cc.h — kompilator i platforma dla lwIP (docs/07).
 *
 * lwIP dołącza ten plik wszędzie. Typy całkowite, kolejność bajtów (little
 * endian) i wyrównanie struktur lwIP ustala sam na podstawie <stdint.h>
 * i GCC — tu zostaje to, czego zgadnąć nie może.
 */
#ifndef ARCH_CC_H
#define ARCH_CC_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* Kody błędów (ENOMEM, ECONNRESET…) z biblioteki C, a nie własne kopie lwIP. */
#define LWIP_ERRNO_STDINCLUDE   1

/* Komunikaty diagnostyczne (LWIP_DEBUGF) — przy włączonym LWIP_DEBUG. */
#define LWIP_PLATFORM_DIAG(x)   do { printf x; } while (0)

/* Złamane założenie wewnątrz lwIP: wypisz i zatrzymaj się (net/sys_arch.c). */
void sys_arch_assert(const char *msg, const char *file, int line);
#define LWIP_PLATFORM_ASSERT(x) sys_arch_assert((x), __FILE__, __LINE__)

/* Liczby losowe: numery portów, identyfikatory DHCP, numery sekwencji TCP. */
uint32_t bsp_random(void);
#define LWIP_RAND()             bsp_random()

#endif /* ARCH_CC_H */
