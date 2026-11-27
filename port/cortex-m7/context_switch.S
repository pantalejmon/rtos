/*
 * context_switch.S — przełączanie kontekstu na Cortex-M7 (docs/03, rozdz. 5).
 *
 * Dwa handlery:
 *   SVC_Handler    — jednorazowo: uruchamia pierwsze zadanie (port_start_first_task)
 *   PendSV_Handler — za każdym razem: zapisuje bieżące zadanie, wczytuje następne
 *
 * Podział pracy przy wyjątku:
 *   sprzęt odkłada na PSP:   R0–R3, R12, LR, PC, xPSR  (+ S0–S15, FPSCR, gdy zadanie używało FPU)
 *   my odkładamy na PSP:     R4–R11, EXC_RETURN        (+ S16–S31, gdy zadanie używało FPU)
 *
 * EXC_RETURN (wartość LR przy wejściu do handlera) zapisujemy razem z resztą,
 * bo każde zadanie może mieć inny: bit 4 = 0 oznacza „ramka z FPU”. Dzięki temu
 * zadania, które nie liczą na float, nie płacą za zapis 34 rejestrów FPU.
 *
 * Obsługa FPU zakłada, że rdzeń ma FPU (F746: FPv5-SP, H7S78: FPv5-DP —
 * w obu przypadkach są rejestry S16–S31).
 */
#include "port_config.h"

    .syntax unified
    .thumb

    .extern os_current_tcb
    .extern os_pick_next

/* ------------------------------------------------------------------------ */
    .section .text.SVC_Handler, "ax", %progbits
    .global  SVC_Handler
    .type    SVC_Handler, %function
    .thumb_func
SVC_Handler:
    /* Jedyne svc w systemie to start pierwszego zadania. */
    ldr     r1, =os_current_tcb
    ldr     r1, [r1]                @ r1 = os_current_tcb
    ldr     r0, [r1]                @ r0 = os_current_tcb->sp (pierwsze pole TCB)

    ldmia   r0!, {r4-r11, lr}       @ R4–R11 z ramki, LR = EXC_RETURN (0xFFFFFFFD)
    msr     psp, r0                 @ PSP wskazuje na część sprzętową ramki
    isb

    movs    r0, #0
    msr     basepri, r0             @ odmaskuj przerwania (port_start_first_task je zamaskował)

    bx      lr                      @ EXC_RETURN: sprzęt zdejmuje R0–R3, R12, LR, PC, xPSR z PSP
                                    @ i procesor startuje w funkcji zadania
    .size   SVC_Handler, . - SVC_Handler

/* ------------------------------------------------------------------------ */
    .section .text.PendSV_Handler, "ax", %progbits
    .global  PendSV_Handler
    .type    PendSV_Handler, %function
    .thumb_func
PendSV_Handler:
    /* --- 1. Zapis bieżącego zadania na jego stos --- */
    mrs     r0, psp                 @ r0 = stos przerwanego zadania (sprzęt już odłożył 8 słów)
    isb

    tst     lr, #0x10               @ bit 4 EXC_RETURN == 0 → zadanie używało FPU
    it      eq
    vstmdbeq r0!, {s16-s31}         @ zapisz górne rejestry FPU (dolne odłożył sprzęt;
                                    @ przy leniwym odkładaniu ta instrukcja je dopiero wymusza)

    stmdb   r0!, {r4-r11, lr}       @ zapisz R4–R11 i EXC_RETURN

    ldr     r1, =os_current_tcb
    ldr     r1, [r1]
    str     r0, [r1]                @ os_current_tcb->sp = r0

    /* --- 2. Wybór następnego zadania (C, task.c) --- */
    mov     r0, #PORT_MAX_SYSCALL_BASEPRI
    cpsid   i                       @ sekcja krytyczna jak port_enter_critical():
    msr     basepri, r0             @ os_pick_next() zmienia struktury jądra, więc
    dsb                             @ przerwania wołające API RTOS-a muszą poczekać
    isb                             @ (cpsid/cpsie: errata 837070 Cortex-M7 r0p1)
    cpsie   i
    bl      os_pick_next            @ ustawia nowe os_current_tcb (niszczy r0–r3, r12, lr)
    mov     r0, #0
    msr     basepri, r0

    /* --- 3. Odtworzenie nowego zadania z jego stosu --- */
    ldr     r1, =os_current_tcb
    ldr     r1, [r1]
    ldr     r0, [r1]                @ r0 = os_current_tcb->sp

    ldmia   r0!, {r4-r11, lr}       @ R4–R11 i EXC_RETURN nowego zadania

    tst     lr, #0x10
    it      eq
    vldmiaeq r0!, {s16-s31}         @ to zadanie było przerwane z aktywnym FPU

    msr     psp, r0
    isb
    bx      lr                      @ sprzęt zdejmuje resztę ramki — już z nowego stosu
    .size   PendSV_Handler, . - PendSV_Handler
