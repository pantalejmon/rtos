/*
 * display.h — operacje na prostokątach bufora ramki przez akcelerator 2D
 * (DMA2D na F746), pod RTOS-em (docs/06, rozdz. 4).
 *
 * Z zadania: zleca operację i śpi na semaforze do przerwania „koniec”.
 * Przed os_start() i na płytkach bez akceleratora: robi to samo procesorem.
 */
#ifndef DISPLAY_H
#define DISPLAY_H

#include <stdint.h>

/* Po bsp_display_init(), przed pierwszym użyciem. irq_prio >= PORT_MAX_SYSCALL_PRIO. */
void display_init(uint32_t irq_prio);

/* Wypełnij prostokąt w × h kolorem RGB565. stride = szerokość całego bufora w pikselach. */
void display_fill(uint16_t *dst, uint16_t w, uint16_t h, uint16_t stride, uint16_t color);

/* Skopiuj prostokąt. Wolno nakładać, jeśli dst leży przed src (przewijanie w górę). */
void display_copy(uint16_t *dst, const uint16_t *src, uint16_t w, uint16_t h, uint16_t stride);

/* To samo, ale źródło ma inną szerokość wiersza niż cel — np. bufor, w którym
 * LVGL narysował fragment ekranu (src_stride = w), do bufora ramki (docs/08). */
void display_blit(uint16_t *dst, uint16_t dst_stride, const uint16_t *src, uint16_t src_stride,
                  uint16_t w, uint16_t h);

/* Jak display_blit, ale nie czeka: zleca kopiowanie i od razu wraca. Po końcu
 * woła done(arg) W PRZERWANIU (wolno tam tylko os_sem_give itp.). Bufor src
 * nie może się zmienić do tego czasu. Kolejne zlecenie czeka na poprzednie.
 * Tylko z zadania przy działającym schedulerze (inaczej działa synchronicznie). */
void display_blit_async(uint16_t *dst, uint16_t dst_stride, const uint16_t *src, uint16_t src_stride,
                        uint16_t w, uint16_t h, void (*done)(void *), void *arg);

/* Ile operacji wykonał akcelerator (do pulpitu). */
uint32_t display_hw_ops(void);

#endif /* DISPLAY_H */
