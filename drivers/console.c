/*
 * console.c — sterownik konsoli UART pod RTOS-em (docs/06, rozdz. 2).
 *
 * Typowy kształt sterownika w RTOS-ie:
 *
 *   zadanie                         sprzęt                    przerwanie
 *   ───────                         ──────                    ──────────
 *   mutex_lock      (jeden użytkownik sprzętu naraz)
 *   przygotuj bufor
 *   start transferu ───────────────► DMA wysyła sam ──┐
 *   sem_take  … śpi, CPU wolny …                      │
 *                                                     └─────► DMA: koniec
 *        ◄───────────────────────────────────────────────── sem_give
 *   mutex_unlock
 *
 * Zadanie wygląda, jakby wysyłało synchronicznie, ale w czasie transferu
 * procesor dostają inne zadania albo idle.
 */
#include "console.h"

#include "bsp.h"
#include "os.h"
#include "port.h"

#define TX_CHUNK  256u                   /* bajtów na jeden transfer DMA */

static os_mutex_t tx_mutex;
static os_sem_t   tx_done;
static uint8_t    tx_buf[TX_CHUNK] BSP_DMA_MEM;   /* DMA nie widzi DTCM i omija cache */

static os_queue_t rx_queue;
static uint8_t    rx_buf[128];
static volatile uint32_t rx_dropped;

void console_init(uint32_t irq_prio)
{
    os_mutex_init(&tx_mutex);
    os_sem_init(&tx_done, 0);
    os_queue_init(&rx_queue, rx_buf, 1, sizeof rx_buf);

    bsp_console_tx_dma_init(irq_prio);
    bsp_console_rx_irq_enable(irq_prio);
}

/* ---- Nadawanie --------------------------------------------------------- */

/* Przed os_start() i w przerwaniu: po staremu, znak po znaku. */
static void write_polled(const char *buf, size_t len)
{
    for (size_t i = 0; i < len; i++)
    {
        if (buf[i] == '\n')
            bsp_console_putc('\r');
        bsp_console_putc(buf[i]);
    }
}

void console_write(const char *buf, size_t len)
{
    if (!os_is_running() || port_in_isr())
    {
        write_polled(buf, len);
        return;
    }

    os_mutex_lock(&tx_mutex, OS_WAIT_FOREVER);
    while (len > 0u)
    {
        /* Kopia do bufora DMA z zamianą '\n' na "\r\n". -1: miejsce na parę CR LF. */
        size_t n = 0;
        while (len > 0u && n < TX_CHUNK - 1u)
        {
            char c = *buf++;
            len--;
            if (c == '\n')
                tx_buf[n++] = '\r';
            tx_buf[n++] = (uint8_t)c;
        }
        bsp_console_tx_dma_start(tx_buf, n);
        os_sem_take(&tx_done, OS_WAIT_FOREVER);   /* ← śpimy, DMA wysyła */
    }
    os_mutex_unlock(&tx_mutex);
}

/* W przerwaniu DMA: transfer skończony. */
void bsp_console_tx_done_callback(void)
{
    os_sem_give(&tx_done);
}

/* printf → _write → tutaj (zastępuje słabą wersję z syscalls.c). */
void console_output_write(const char *buf, int len)
{
    console_write(buf, (size_t)len);
}

/* ---- Odbiór ------------------------------------------------------------ */

/* W przerwaniu UART: bajt do kolejki, bez czekania. */
void bsp_console_rx_callback(uint8_t byte)
{
    if (os_queue_send_isr(&rx_queue, &byte) != OS_OK)
        rx_dropped++;                    /* kolejka pełna — odbiorca nie nadąża */
}

int console_getc(uint32_t timeout)
{
    uint8_t b;
    int r = os_queue_receive(&rx_queue, &b, timeout);
    return r == OS_OK ? (int)b : r;
}

uint32_t console_rx_dropped(void)
{
    return rx_dropped;
}
