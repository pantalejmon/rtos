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

/* Pamięć dla buforów DMA i innych układów (LTDC, DMA2D): poza DTCM, wyrównana
 * do linii cache (32 B). Sekcja .sram w linker scripcie płytki.
 *   static uint8_t buf[256] BSP_DMA_MEM; */
#define BSP_DMA_MEM __attribute__((section(".sram"), aligned(32)))

/* Wysyłanie przez DMA (docs/06): bsp_console_tx_dma_start() zleca transfer
 * i od razu wraca; koniec zgłasza bsp_console_tx_done_callback() w przerwaniu.
 * Bufor musi być w BSP_DMA_MEM i nie wolno go zmieniać do końca transferu.
 * Płytki bez DMA (QEMU) wysyłają od razu i wołają callback przed powrotem. */
void bsp_console_tx_dma_init(uint32_t nvic_prio);
void bsp_console_tx_dma_start(const void *buf, size_t len);
void bsp_console_tx_done_callback(void);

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

/* Dokąd _write() (printf) wysyła tekst. Słaba wersja w syscalls.c pisze na
 * UART znak po znaku (odpytywanie); sterownik konsoli z DMA ją zastępuje
 * (drivers/console.c, docs/06). */
void console_output_write(const char *buf, int len);

/* ---- I2C (magistrala dotyku) i linia przerwania dotyku (docs/06) ---------
 * bsp_i2c_start: transakcja „zapisz w[], potem odczytaj r[]” w przerwaniach;
 * koniec → bsp_i2c_done_callback(ok) w przerwaniu. addr: 7-bitowy.
 * Bufory muszą istnieć do końca transakcji. Wołać przez drivers/i2c.c. */
bool bsp_i2c_available(void);
void bsp_i2c_init(uint32_t nvic_prio);
void bsp_i2c_start(uint8_t addr, const uint8_t *w, uint32_t wlen, uint8_t *r, uint32_t rlen);
bool bsp_i2c_busy(void);
void bsp_i2c_done_callback(bool ok);
void bsp_touch_int_callback(void);      /* zbocze na linii INT kontrolera dotyku */
bool bsp_touch_int_active(void);

/* Kopia wszystkiego, co printf wysyła na konsolę. Słaba funkcja w syscalls.c
 * nic nie robi; aplikacja może ją nadpisać (app/lcd_console.c → ekran). */
void console_mirror_write(const char *buf, int len);

/* ---- Wyświetlacz (opcjonalny) ------------------------------------------- */

/* Kolor RGB565: 5 bitów czerwieni, 6 zieleni, 5 niebieskiego (docs/06, rozdz. 3). */
#define BSP_RGB(r, g, b) \
    ((uint16_t)((((r) & 0xF8u) << 8) | (((g) & 0xFCu) << 3) | ((b) >> 3)))

typedef struct {
    uint16_t *fb;               /* bufor ramki RGB565: width × height pikseli, wiersz po wierszu */
    uint16_t  width;
    uint16_t  height;
} bsp_display_t;

/* Włącza SDRAM i wyświetlacz, wypełnia *disp. false = brak ekranu (QEMU) albo
 * SDRAM nie przeszła testu. */
bool bsp_display_init(bsp_display_t *disp);

/* Po zapisie procesora do bufora, który przeczyta DMA2D albo LTDC: upewnij się,
 * że dane są w pamięci. Bufor ramki w SDRAM jest bez cache (wystarczy bariera),
 * ale np. bufory rysowania LVGL w SRAM1 są za D-cache (clean, docs/08). */
void bsp_display_flush(const void *addr, size_t len);

/* Podświetlenie ekranu (wygaszanie po bezczynności, docs/08). */
void bsp_display_backlight(bool on);

/* Wolna pamięć zewnętrzna (SDRAM za buforem ramki, z cache). NULL = brak. */
void *bsp_ext_ram(size_t *size);

/* ---- Akcelerator 2D (DMA2D na F746) — wołać przez drivers/display.c ------
 * *_start zleca operację i wraca od razu; koniec → bsp_gfx_done_callback()
 * w przerwaniu. Prostokąt: w × h pikseli, stride = szerokość całego bufora
 * w pikselach (przy kopiowaniu osobno dla celu i źródła). */
bool bsp_gfx_available(void);
void bsp_gfx_init(uint32_t nvic_prio);
void bsp_gfx_fill_start(uint16_t *dst, uint16_t w, uint16_t h, uint16_t stride, uint16_t color);
void bsp_gfx_copy_start(uint16_t *dst, uint16_t dst_stride, const uint16_t *src, uint16_t src_stride,
                        uint16_t w, uint16_t h);
bool bsp_gfx_busy(void);
void bsp_gfx_done_callback(void);

/* ---- Ethernet (opcjonalny) — wołać przez net/netif_eth.c, docs/07 ---------
 *
 * MAC + DMA mikrokontrolera i zewnętrzny układ PHY (na F746G-DISCO LAN8742A,
 * połączony przez RMII). Pierścienie deskryptorów i bufory ramek trzyma BSP
 * w pamięci bez cache; warstwa wyżej tylko kopiuje ramki do i z nich.
 *
 * Ramka = nagłówek Ethernet (adres docelowy, źródłowy, typ) + dane, bez CRC
 * (sumę kontrolną liczy i sprawdza sprzęt). Najwyżej BSP_ETH_FRAME_MAX bajtów. */
#define BSP_ETH_FRAME_MAX  1514u

typedef struct {
    bool     up;                /* kabel podłączony, autonegocjacja skończona */
    bool     full_duplex;
    uint16_t mbps;              /* 10 albo 100 */
} bsp_eth_link_t;

typedef struct {
    uint32_t rx_frames, rx_errors, rx_missed;   /* missed: DMA nie miało wolnego bufora */
    uint32_t tx_frames;
} bsp_eth_stats_t;

/* false = płytka nie ma Ethernetu albo PHY nie odpowiada na MDIO. */
bool bsp_eth_init(const uint8_t mac[6], uint32_t nvic_prio);

/* Adres MAC unikalny dla egzemplarza płytki (z numeru seryjnego układu). */
void bsp_eth_default_mac(uint8_t mac[6]);

/* Czyta stan łącza z PHY (przez MDIO, kilkadziesiąt µs). Gdy łącze właśnie
 * wstało, ustawia MAC na wynegocjowaną prędkość i tryb dupleksu. */
void bsp_eth_link_poll(bsp_eth_link_t *link);

/* Wysyłanie: weź wolny bufor, wpisz ramkę, zleć wysłanie. NULL = wszystkie
 * bufory jeszcze w DMA — poczekaj na bsp_eth_tx_callback(). */
uint8_t *bsp_eth_tx_buffer(void);
void     bsp_eth_tx_send(uint32_t len);

/* Odbiór: kolejna odebrana ramka (bez kopiowania — wskaźnik do bufora DMA).
 * Zwraca długość, 0 = nic nie przyszło. Po przepisaniu danych oddaj bufor
 * przez bsp_eth_rx_release(); do tego czasu następnej ramki nie ma. */
uint32_t bsp_eth_rx_frame(const uint8_t **data);
void     bsp_eth_rx_release(void);

/* W przerwaniu ETH: przyszła ramka / ramka wysłana (bufor wolny). */
void bsp_eth_rx_callback(void);
void bsp_eth_tx_callback(void);

void bsp_eth_stats(bsp_eth_stats_t *st);

/* ---- Liczby losowe ------------------------------------------------------- */

/* Sprzętowy generator (RNG na F746): numery portów, identyfikatory DHCP,
 * początkowe numery sekwencji TCP. Płytki bez RNG zwracają liczby pseudolosowe. */
uint32_t bsp_random(void);

#endif /* BSP_H */
