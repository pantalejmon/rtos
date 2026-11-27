/*
 * console.h — sterownik konsoli UART pod RTOS-em (docs/06, rozdz. 2).
 *
 * Nadawanie: DMA. Zadanie zleca transfer i śpi na semaforze, aż przerwanie
 * DMA zgłosi koniec — procesor nie czeka na każdy znak.
 * Odbiór: przerwanie wkłada bajty do kolejki (jak w etapie 4).
 *
 * Po console_init() printf też idzie przez DMA (zastępuje console_output_write
 * z syscalls.c). Przed os_start() i w przerwaniach sterownik pisze po staremu,
 * znak po znaku — tam nie ma czego uśpić.
 */
#ifndef CONSOLE_H
#define CONSOLE_H

#include <stddef.h>
#include <stdint.h>

/* Po bsp_init(), przed os_start(). irq_prio: priorytet przerwań UART i DMA,
 * >= PORT_MAX_SYSCALL_PRIO (wołają API RTOS-a). */
void console_init(uint32_t irq_prio);

/* Wyślij len bajtów ('\n' → "\r\n"). Z zadania: przez DMA, zadanie śpi do końca
 * transferu. Wolno wołać z wielu zadań — kolejne wywołania czekają na mutex. */
void console_write(const char *buf, size_t len);

/* Następny odebrany bajt (0–255) albo OS_TIMEOUT. Tylko z zadania. */
int console_getc(uint32_t timeout);

/* Ile odebranych bajtów przepadło, bo kolejka była pełna. */
uint32_t console_rx_dropped(void);

#endif /* CONSOLE_H */
