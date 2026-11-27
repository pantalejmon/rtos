/*
 * bsp.h — interfejs warstwy płytki.
 *
 * Ten sam nagłówek dla każdej płytki; implementacja w bsp/<płytka>/bsp.c.
 * Jądro (kernel/) NIE korzysta z tego pliku — używa go tylko aplikacja
 * i ewentualnie sterowniki. Dzięki temu zmiana płytki = nowy katalog w bsp/.
 */
#ifndef BSP_H
#define BSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Zegary, cache, piny, LED, UART konsoli. Wołać jako pierwsze w main(). */
void bsp_init(void);

/* Nazwa płytki do wypisania w bannerze. */
const char *bsp_board_name(void);

/* Częstotliwość rdzenia po bsp_init() (np. 216 MHz na F746). */
uint32_t bsp_core_clock_hz(void);

/* Dioda użytkownika (LD1 na F746G-DISCO). */
void bsp_led_set(bool on);
void bsp_led_toggle(void);

/* Konsola UART (115200 8N1). Na F746G-DISCO to wirtualny port COM ST-Linka
 * (/dev/ttyACM0), w QEMU — standardowe wyjście terminala. */
void bsp_console_putc(char c);
void bsp_console_write(const char *buf, size_t len);
int  bsp_console_getc(void);   /* zwraca bajt albo -1, gdy nic nie przyszło; nie blokuje */

/* ---- Przerwania płytki → aplikacja (docs/05) ---------------------------
 * Callbacki są słabe (puste) w bsp.c; aplikacja definiuje własne. Wykonują się
 * W PRZERWANIU: z API RTOS-a wolno w nich tylko os_sem_give / os_queue_send_isr,
 * a priorytet przerwania (nvic_prio) musi być >= PORT_MAX_SYSCALL_PRIO (port.h). */

/* Każdy odebrany bajt konsoli trafia do bsp_console_rx_callback(). Od tej chwili
 * nie używaj bsp_console_getc() — bajty zabiera przerwanie. */
void bsp_console_rx_irq_enable(uint32_t nvic_prio);
void bsp_console_rx_callback(uint8_t byte);
uint32_t bsp_console_rx_overruns(void);   /* ile bajtów zginęło w sprzęcie (overrun) */

/* Przycisk użytkownika (B1 na F746G-DISCO): callback przy naciśnięciu.
 * false = płytka nie ma przycisku (QEMU). */
bool bsp_button_irq_enable(uint32_t nvic_prio);
void bsp_button_callback(void);
bool bsp_button_pressed(void);

/* Kopia wszystkiego, co printf wysyła na konsolę. Słaba funkcja w syscalls.c
 * nic nie robi; aplikacja może ją nadpisać (app/lcd_console.c → ekran). */
void console_mirror_write(const char *buf, int len);

/* ---- Wyświetlacz (opcjonalny) ------------------------------------------- */

/* Paleta: piksel w buforze ramki to numer koloru (1 bajt), nie sam kolor. */
enum {
    BSP_COLOR_BLACK,
    BSP_COLOR_GRAY,
    BSP_COLOR_WHITE,
    BSP_COLOR_GREEN,
    BSP_COLOR_YELLOW,
    BSP_COLOR_RED,
    BSP_COLOR_CYAN,
    BSP_COLOR_BLUE,
};

typedef struct {
    uint8_t  *fb;               /* bufor ramki: width × height bajtów, wiersz po wierszu */
    uint16_t  width;
    uint16_t  height;
} bsp_display_t;

/* Włącza wyświetlacz i wypełnia *disp. false = płytka nie ma ekranu (QEMU). */
bool bsp_display_init(bsp_display_t *disp);

/* Po zapisie do bufora ramki: wypchnij zmienione bajty z D-cache do RAM-u,
 * żeby kontroler wyświetlacza je zobaczył (docs/03a, rozdz. 4). */
void bsp_display_flush(const void *addr, size_t len);

#endif /* BSP_H */
