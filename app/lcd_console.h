/*
 * lcd_console.h — najprostsza konsola tekstowa na ekranie (docs/03a).
 *
 * Po lcd_console_init() wszystko, co idzie przez printf, pojawia się też na
 * ekranie: 80 kolumn × 24 wiersze fontem 6×12 (11 px na wiersz), przewijanie w górę.
 * Na płytce bez ekranu (QEMU) init zwraca false, a reszta nic nie robi.
 */
#ifndef LCD_CONSOLE_H
#define LCD_CONSOLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bsp.h"

bool lcd_console_init(void);

/* Bufor ramki uruchomiony przez lcd_console_init() — np. dla LVGL (docs/08).
 * NULL = brak ekranu. */
const bsp_display_t *lcd_console_display(void);
void lcd_console_write(const char *buf, size_t len);

/* Odświeżanie w miejscu zamiast przewijania (podgląd zadań, docs/04):
 *   lcd_console_home();  printf(...tabela...);  lcd_console_clear_below();
 * Każde '\n' czyści resztę wiersza, więc krótsza linia nie zostawia śmieci. */
void lcd_console_home(void);
void lcd_console_clear_below(void);

/* true (domyślnie): printf pisze też na ekran. false: ekran tylko przez
 * lcd_console_write() — np. gdy ekran to pulpit, a UART to konsola (docs/05). */
void lcd_console_mirror(bool on);

/* Kwadracik 9×9 pikseli w kolorze RGB565 (np. ślad palca na ekranie dotykowym). */
void lcd_console_dot(uint16_t x, uint16_t y, uint16_t color);

#endif /* LCD_CONSOLE_H */
