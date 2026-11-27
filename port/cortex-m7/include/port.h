/*
 * port.h — interfejs warstwy rdzenia (Cortex-M7) dla jądra.
 *
 * Jądro woła wyłącznie te funkcje i nie dotyka rejestrów bezpośrednio.
 * Przy przejściu na inny rdzeń (np. Cortex-M33) piszemy nowy katalog port/.
 */
#ifndef PORT_H
#define PORT_H

#include <stdbool.h>
#include <stdint.h>

#include "cmsis_device.h"
#include "port_config.h"

/* PORT_MAX_SYSCALL_BASEPRI jako numer dla NVIC_SetPriority(): przerwanie, które
 * woła API RTOS-a, musi mieć priorytet liczbowo >= PORT_MAX_SYSCALL_PRIO. */
#define PORT_MAX_SYSCALL_PRIO  (PORT_MAX_SYSCALL_BASEPRI >> (8u - __NVIC_PRIO_BITS))

/* Uruchamia SysTick z częstotliwością tick_hz i ustawia priorytety
 * wyjątków systemowych (PendSV i SysTick najniższe). */
void port_init(uint32_t core_clock_hz, uint32_t tick_hz);

/*
 * Sekcja krytyczna przez BASEPRI (docs/05, rozdz. 2).
 *
 * Maskuje tylko przerwania, które mogą wołać API RTOS-a (priorytet >= granicy),
 * oraz SysTick i PendSV. Pilniejsze przerwania (np. szybki sterownik silnika)
 * działają dalej — byle nie dotykały struktur jądra.
 *
 *   uint32_t s = port_enter_critical();
 *   ... kilka instrukcji ...
 *   port_exit_critical(s);      // przywraca poprzednią wartość → sekcje mogą się zagnieżdżać
 *
 * Wolno wołać z zadania i z przerwania (o priorytecie >= granicy).
 */
static inline uint32_t port_enter_critical(void)
{
    uint32_t old = __get_BASEPRI();
    /* cpsid/cpsie wokół zapisu BASEPRI: errata 837070 rdzenia Cortex-M7 r0p1
     * (nasz F746) — podniesienie BASEPRI mogłoby zadziałać o instrukcję za późno. */
    __asm volatile(
        "cpsid i            \n"
        "msr   basepri, %0  \n"
        "dsb                \n"
        "isb                \n"
        "cpsie i            \n"
        :
        : "r"(PORT_MAX_SYSCALL_BASEPRI)
        : "memory"
    );
    return old;
}

static inline void port_exit_critical(uint32_t old)
{
    __set_BASEPRI(old);
}

/* true = kod wykonuje się w przerwaniu (IPSR = numer wyjątku), false = w zadaniu. */
static inline bool port_in_isr(void)
{
    return __get_IPSR() != 0u;
}

/* Numer najstarszego ustawionego bitu (x != 0). Cortex-M3 i nowsze mają
 * instrukcję CLZ (count leading zeros): jedna instrukcja zamiast pętli po
 * 32 bitach — tak scheduler znajduje najwyższy gotowy priorytet (docs/04). */
static inline uint32_t port_highest_bit(uint32_t x)
{
    return 31u - __CLZ(x);
}

/* Licznik cykli rdzenia DWT->CYCCNT (216 MHz na F746 → przekręca się co ~20 s).
 * Włącza go port_init(). QEMU go nie emuluje — tam zwraca 0. */
static inline uint32_t port_cycles(void)
{
    return DWT->CYCCNT;
}

/* Czekaj na przerwanie (zadanie idle). */
static inline void port_wait_for_interrupt(void)
{
    __DSB();
    __WFI();
}

/* Zgłoś potrzebę przełączenia kontekstu — PendSV wykona się, gdy skończą się
 * wszystkie inne przerwania. */
static inline void port_request_context_switch(void)
{
    SCB->ICSR = SCB_ICSR_PENDSVSET_Msk;
    __DSB();
    __ISB();
}

/*
 * Układa na nowym stosie ramkę wyglądającą tak, jakby zadanie zostało kiedyś
 * przerwane tuż przed pierwszą instrukcją fn (docs/03, rozdz. 3). Zwraca
 * wskaźnik stosu do zapisania w tcb->sp.
 *   stack_top — adres TUŻ ZA końcem tablicy stosu (stos rośnie w dół)
 *   exit_fn   — trafia do LR: tu skoczy fn, gdyby kiedyś wróciła
 */
uint32_t *port_stack_init(uint32_t *stack_top, void (*fn)(void *), void *arg,
                          void (*exit_fn)(void));

/* Uruchamia zadanie os_current_tcb przez instrukcję svc. Wołać przy wyłączonych
 * przerwaniach (PRIMASK = 1). Nie wraca. */
void port_start_first_task(void) __attribute__((noreturn));

#endif /* PORT_H */
