/*
 * os_config.h — parametry jądra ustawiane w czasie kompilacji.
 */
#ifndef OS_CONFIG_H
#define OS_CONFIG_H

#define OS_NAME               "JJ OS" /* nazwa systemu: baner, pulpit, strona www */

#define OS_TICK_HZ            1000u   /* tick co 1 ms */

/* Etap 2 */
#define OS_TIME_SLICE_TICKS   10u     /* kwant round-robin między zadaniami o RÓWNYM priorytecie */
#define OS_MIN_STACK_WORDS    64u     /* najgorszy przypadek samej ramki: 8 (sprzęt) + 18 (FPU S0–S15, FPSCR, wyr.)
                                       * + 16 (S16–S31) + 9 (R4–R11, EXC_RETURN) = 51 słów, reszta na funkcję zadania */
#define OS_STACK_FILL         0xA5A5A5A5u   /* wzór, którym jądro wypełnia nowy stos (pomiar zużycia) */

/* Etap 3 */
#define OS_MAX_PRIORITIES     32u     /* bitmapa gotowych zadań mieści się w jednym słowie → CLZ */
#define OS_IDLE_STACK_WORDS   128u    /* 512 B: idle to tylko pętla z WFI + ramka przełączenia */

/* Etap 4 */
#define OS_MUTEX_PRIO_INHERITANCE  1   /* wartość na starcie; w biegu: os_mutex_set_inheritance() (docs/05, docs/08) */

#endif /* OS_CONFIG_H */
