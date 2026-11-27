/*
 * port_config.h — ustawienia portu. Same #define, bez typów C: plik dołącza
 * też context_switch.S (asembler).
 */
#ifndef PORT_CONFIG_H
#define PORT_CONFIG_H

/*
 * Granica przerwań „wolno wołać API RTOS-a” (docs/05, rozdz. 2).
 *
 * Wartość wpisywana do BASEPRI w sekcji krytycznej jądra: maskuje wszystkie
 * przerwania o priorytecie liczbowo >= tej wartości (czyli MNIEJ pilne).
 * Priorytet zajmuje górne bity bajtu, więc 0x50 oznacza:
 *   STM32F746 (4 bity, 16 poziomów): priorytet 5 → poziomy 0–4 nigdy nie są maskowane,
 *                                    5–15 mogą wołać os_sem_give, os_queue_send_isr…
 *   QEMU mps2 (3 bity, 8 poziomów):  bit 4 jest ignorowany → priorytet 2.
 */
#define PORT_MAX_SYSCALL_BASEPRI  0x50

#endif /* PORT_CONFIG_H */
