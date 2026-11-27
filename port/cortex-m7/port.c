/*
 * port.c — SysTick, priorytety wyjątków systemowych, stos nowego zadania
 * i start pierwszego zadania.
 *
 * Samo przełączanie kontekstu (PendSV_Handler) i SVC_Handler są w
 * context_switch.S — tam potrzebna jest pełna kontrola nad rejestrami.
 */
#include "port.h"
#include "os.h"

/* Wartość BASEPRI maskująca najniższy priorytet (czyli SysTick i PendSV).
 * W rejestrze priorytet zajmuje górne bity bajtu, stąd przesunięcie. */
#define PORT_LOWEST_PRIO   ((1u << __NVIC_PRIO_BITS) - 1u)
#define PORT_BASEPRI_LOWEST (PORT_LOWEST_PRIO << (8u - __NVIC_PRIO_BITS))

void port_init(uint32_t core_clock_hz, uint32_t tick_hz)
{
    /* PendSV na najniższym priorytecie: przełączenie kontekstu nigdy
     * nie przerwie obsługi innego przerwania w połowie. */
    NVIC_SetPriority(PendSV_IRQn, PORT_LOWEST_PRIO);
    NVIC_SetPriority(SysTick_IRQn, PORT_LOWEST_PRIO);

    /* Licznik cykli DWT do pomiaru czasu zadań (port_cycles). TRCENA włącza
     * bloki śledzenia (DWT, ITM); na M7 DWT trzeba też odblokować kluczem w LAR. */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->LAR = 0xC5ACCE55u;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    /* SysTick_Config liczy od 0, stąd w środku jest (ticks - 1); zwraca 1 przy błędzie. */
    if (SysTick_Config(core_clock_hz / tick_hz) != 0u)
    {
        for (;;)
        {
        } /* za duży dzielnik — źle ustawiony zegar albo tick_hz */
    }
}

void SysTick_Handler(void)
{
    os_tick_isr();
}

/*
 * Ramka początkowa (adresy rosną w górę, sp wskazuje najniższe słowo):
 *
 *   sp ──► R4 … R11     8 słów   ┐ zdejmuje nasz kod (ldmia w SVC/PendSV)
 *          EXC_RETURN   1 słowo  ┘
 *          R0 = arg              ┐
 *          R1, R2, R3, R12       │ zdejmuje sprzęt przy powrocie z wyjątku
 *          LR = exit_fn          │ (ta sama kolejność, w jakiej je odkłada)
 *          PC = fn               │
 *          xPSR                  ┘
 *   stack_top (wyrównany do 8)
 *
 * Rejestry, których wartość nie ma znaczenia, dostają wzór 0xNNNNNNNN = numer
 * rejestru. Gdy w debuggerze zobaczysz w R7 wartość 0x07070707, wiesz, że
 * zadanie wystartowało z tej ramki i jeszcze nie nadpisało R7.
 */
uint32_t *port_stack_init(uint32_t *stack_top, void (*fn)(void *), void *arg,
                          void (*exit_fn)(void))
{
    /* AAPCS: na granicy wywołania funkcji SP musi być wyrównany do 8 bajtów. */
    uint32_t *sp = (uint32_t *)((uintptr_t)stack_top & ~(uintptr_t)7u);

    /* Część odkładana przez sprzęt (ramka podstawowa, bez FPU). */
    *--sp = 0x01000000u;                         /* xPSR: bit T (Thumb) = 1, inaczej INVSTATE */
    *--sp = (uint32_t)(uintptr_t)fn & ~1u;       /* PC: adres funkcji bez bitu Thumb */
    *--sp = (uint32_t)(uintptr_t)exit_fn;        /* LR: gdzie skoczy fn po return */
    *--sp = 0x12121212u;                         /* R12 */
    *--sp = 0x03030303u;                         /* R3 */
    *--sp = 0x02020202u;                         /* R2 */
    *--sp = 0x01010101u;                         /* R1 */
    *--sp = (uint32_t)(uintptr_t)arg;            /* R0: pierwszy argument fn */

    /* Część odkładana przez nasz PendSV (stmdb r0!, {r4-r11, lr}). */
    *--sp = 0xFFFFFFFDu;                         /* EXC_RETURN: tryb wątku, stos PSP, ramka bez FPU */
    *--sp = 0x11111111u;                         /* R11 */
    *--sp = 0x10101010u;                         /* R10 */
    *--sp = 0x09090909u;                         /* R9 */
    *--sp = 0x08080808u;                         /* R8 */
    *--sp = 0x07070707u;                         /* R7 */
    *--sp = 0x06060606u;                         /* R6 */
    *--sp = 0x05050505u;                         /* R5 */
    *--sp = 0x04040404u;                         /* R4 */

    return sp;
}

/*
 * Start pierwszego zadania (docs/03, rozdz. 4). Kolejno:
 *
 * 1. MSP wraca na szczyt stosu głównego (słowo 0 tablicy wektorów). Ramki
 *    main() i os_start() już się nie przydadzą, a przerwania dostaną cały stos.
 * 2. CONTROL = 0: tryb uprzywilejowany, SP = MSP, FPCA = 0 (żaden kontekst
 *    FPU nie jest aktywny, więc svc nie odłoży niepotrzebnie rejestrów FPU).
 * 3. BASEPRI maskuje najniższy priorytet. Dzięki temu po cpsie SysTick nie
 *    wejdzie przed svc i nie zgłosi PendSV, zanim PSP wskazuje na prawdziwe
 *    zadanie. SVC ma priorytet 0, więc BASEPRI go nie blokuje; odmaskuje
 *    wszystko z powrotem SVC_Handler.
 *    (Kolejność „cpsid i → zapis BASEPRI → cpsie i” omija też erratę 837070
 *    rdzenia Cortex-M7 r0p1, który jest w naszym STM32F746.)
 * 4. svc 0 → SVC_Handler w context_switch.S zdejmuje ramkę pierwszego zadania.
 */
void port_start_first_task(void)
{
    const uint32_t initial_msp = *(const uint32_t *)SCB->VTOR;

    __asm volatile(
        "msr   msp, %0          \n"
        "movs  r0, #0           \n"
        "msr   control, r0      \n"
        "isb                    \n"
        "msr   basepri, %1      \n"
        "cpsie i                \n"
        "cpsie f                \n"
        "dsb                    \n"
        "isb                    \n"
        "svc   #0               \n"
        :
        : "r"(initial_msp), "r"(PORT_BASEPRI_LOWEST)
        : "r0", "memory"
    );

    for (;;)
    {
    } /* nigdy tu nie wrócimy: SVC_Handler skacze prosto do zadania */
}
