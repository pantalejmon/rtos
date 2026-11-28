/*
 * bsp.c — QEMU mps2-an500.
 *
 * Konsola: CMSDK UART0 → w QEMU uruchomionym z -nographic trafia na terminal.
 * Dioda:   płytka MPS2 nie ma diody, którą widać w QEMU, więc stan „LD1”
 *          trzymamy w zmiennej (podgląd w debuggerze) i wypisujemy zmiany.
 */
#include "bsp.h"
#include "cmsis_device.h"

uint32_t SystemCoreClock = 25000000u;   /* SYSCLK maszyn MPS2 w QEMU */

static volatile bool led_state;

void bsp_init(void)
{
    CMSDK_UART0->BAUDDIV = 16;              /* minimum dla CMSDK; QEMU i tak nie spowalnia */
    CMSDK_UART0->CTRL    = CMSDK_UART_CTRL_TXEN | CMSDK_UART_CTRL_RXEN;
}

const char *bsp_board_name(void) { return "QEMU mps2-an500 (Cortex-M7)"; }
uint32_t bsp_core_clock_hz(void) { return SystemCoreClock; }

void bsp_led_set(bool on)
{
    if (on == led_state)
        return;
    led_state = on;
    bsp_console_write(on ? "[LD1 *]\r\n" : "[LD1 .]\r\n", 9);
}

void bsp_led_toggle(void)
{
    bsp_led_set(!led_state);
}

void bsp_console_putc(char c)
{
    while (CMSDK_UART0->STATE & CMSDK_UART_STATE_TXFULL) { }
    CMSDK_UART0->DATA = (uint8_t)c;
}

void bsp_console_write(const char *buf, size_t len)
{
    for (size_t i = 0; i < len; i++)
        bsp_console_putc(buf[i]);
}

int bsp_console_getc(void)
{
    if (!(CMSDK_UART0->STATE & CMSDK_UART_STATE_RXFULL))
        return -1;
    return (int)(CMSDK_UART0->DATA & 0xFFu);
}

/* MPS2 w QEMU nie ma ekranu obsługiwanego przez ten projekt. */
bool bsp_display_init(bsp_display_t *disp)
{
    (void)disp;
    return false;
}

void bsp_display_backlight(bool on)
{
    (void)on;
}

void bsp_display_flush(const void *addr, size_t len)
{
    (void)addr;
    (void)len;
}

/* ---- Przerwania: odbiór UART (docs/05). Przycisku w QEMU nie ma. ---------- */

__attribute__((weak)) void bsp_console_rx_callback(uint8_t byte)
{
    (void)byte;
}

__attribute__((weak)) void bsp_button_callback(void)
{
}

void bsp_console_rx_irq_enable(uint32_t nvic_prio)
{
    NVIC_SetPriority(UARTRX0_IRQn, nvic_prio);
    CMSDK_UART0->CTRL |= CMSDK_UART_CTRL_RXINTEN;
    NVIC_EnableIRQ(UARTRX0_IRQn);
}

void UARTRX0_IRQHandler(void)
{
    CMSDK_UART0->INTSTATUS = CMSDK_UART_INT_RX;
    while (CMSDK_UART0->STATE & CMSDK_UART_STATE_RXFULL)
        bsp_console_rx_callback((uint8_t)(CMSDK_UART0->DATA & 0xFFu));
}

uint32_t bsp_console_rx_overruns(void)
{
    return 0;
}

bool bsp_button_irq_enable(uint32_t nvic_prio)
{
    (void)nvic_prio;
    return false;
}

bool bsp_button_pressed(void)
{
    return false;
}

/* ---- „DMA” (docs/06): QEMU MPS2 nie ma DMA dla UART — wysyłamy od razu
 * i od razu zgłaszamy koniec. Sterownik konsoli działa bez zmian. ----------- */

__attribute__((weak)) void bsp_console_tx_done_callback(void)
{
}

void bsp_console_tx_dma_init(uint32_t nvic_prio)
{
    (void)nvic_prio;
}

void bsp_console_tx_dma_start(const void *buf, size_t len)
{
    bsp_console_write(buf, len);
    bsp_console_tx_done_callback();
}

/* ---- Pamięć zewnętrzna i DMA2D: w QEMU brak ------------------------------ */

void *bsp_ext_ram(size_t *size)
{
    *size = 0;
    return NULL;
}

__attribute__((weak)) void bsp_gfx_done_callback(void)
{
}

bool bsp_gfx_available(void)
{
    return false;
}

void bsp_gfx_init(uint32_t nvic_prio)
{
    (void)nvic_prio;
}

void bsp_gfx_fill_start(uint16_t *dst, uint16_t w, uint16_t h, uint16_t stride, uint16_t color)
{
    (void)dst; (void)w; (void)h; (void)stride; (void)color;
}

void bsp_gfx_copy_start(uint16_t *dst, uint16_t dst_stride, const uint16_t *src, uint16_t src_stride,
                        uint16_t w, uint16_t h)
{
    (void)dst; (void)dst_stride; (void)src; (void)src_stride; (void)w; (void)h;
}

bool bsp_gfx_busy(void)
{
    return false;
}

/* ---- I2C i dotyk: w QEMU brak --------------------------------------------- */

__attribute__((weak)) void bsp_i2c_done_callback(bool ok)
{
    (void)ok;
}

__attribute__((weak)) void bsp_touch_int_callback(void)
{
}

bool bsp_i2c_available(void)
{
    return false;
}

void bsp_i2c_init(uint32_t nvic_prio)
{
    (void)nvic_prio;
}

void bsp_i2c_start(uint8_t addr, const uint8_t *w, uint32_t wlen, uint8_t *r, uint32_t rlen)
{
    (void)addr; (void)w; (void)wlen; (void)r; (void)rlen;
}

bool bsp_i2c_busy(void)
{
    return false;
}

bool bsp_touch_int_active(void)
{
    return false;
}

/* ---- Ethernet: w tej konfiguracji QEMU go nie obsługujemy (docs/07) ------ */

__attribute__((weak)) void bsp_eth_rx_callback(void)
{
}

__attribute__((weak)) void bsp_eth_tx_callback(void)
{
}

bool bsp_eth_init(const uint8_t mac[6], uint32_t nvic_prio)
{
    (void)mac;
    (void)nvic_prio;
    return false;
}

void bsp_eth_default_mac(uint8_t mac[6])
{
    static const uint8_t m[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 };
    for (int i = 0; i < 6; i++)
        mac[i] = m[i];
}

void bsp_eth_link_poll(bsp_eth_link_t *link)
{
    link->up = false;
    link->full_duplex = false;
    link->mbps = 0;
}

uint8_t *bsp_eth_tx_buffer(void)
{
    return NULL;
}

void bsp_eth_tx_send(uint32_t len)
{
    (void)len;
}

uint32_t bsp_eth_rx_frame(const uint8_t **data)
{
    *data = NULL;
    return 0;
}

void bsp_eth_rx_release(void)
{
}

void bsp_eth_stats(bsp_eth_stats_t *st)
{
    st->rx_frames = st->rx_errors = st->rx_missed = st->tx_frames = 0;
}

/* Brak sprzętowego RNG: prosty generator xorshift (wystarczy do testów). */
uint32_t bsp_random(void)
{
    static uint32_t x = 2463534242u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}
