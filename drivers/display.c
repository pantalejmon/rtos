/*
 * display.c — DMA2D pod RTOS-em (docs/06, rozdz. 4).
 *
 * Ten sam kształt co drivers/console.c:
 *   mutex (jeden użytkownik akceleratora) → start → sem_take (śpij) → przerwanie → sem_give
 *
 * Różnica: używamy go też przed os_start() (czyszczenie ekranu przy starcie).
 * Wtedy nie ma czego uśpić, więc czekamy, odpytując bit START. Flaga
 * `sem_mode` mówi przerwaniu, czy ktoś czeka na semaforze — inaczej semafor
 * zostałby „naładowany” na zapas i pierwsze prawdziwe czekanie skończyłoby się
 * za wcześnie.
 */
#include "display.h"

#include <stdbool.h>

#include "bsp.h"
#include "os.h"
#include "port.h"

static os_mutex_t gfx_mutex;
static os_sem_t   gfx_done;
static volatile bool sem_mode;
static bool       hw;
static volatile uint32_t hw_ops;

void display_init(uint32_t irq_prio)
{
    os_mutex_init(&gfx_mutex);
    os_sem_init(&gfx_done, 0);
    hw = bsp_gfx_available();
    if (hw)
        bsp_gfx_init(irq_prio);
}

/* Z zadania przy działającym schedulerze: mutex + semafor. Inaczej: odpytywanie. */
static void begin(void)
{
    if (os_is_running() && !port_in_isr())
    {
        os_mutex_lock(&gfx_mutex, OS_WAIT_FOREVER);
        sem_mode = true;
    }
    else
    {
        sem_mode = false;
    }
}

static void wait_and_end(void)
{
    if (sem_mode)
    {
        os_sem_take(&gfx_done, OS_WAIT_FOREVER);    /* ← śpimy, DMA2D pracuje */
        sem_mode = false;
        os_mutex_unlock(&gfx_mutex);
    }
    else
    {
        while (bsp_gfx_busy()) { }
    }
}

/* W przerwaniu DMA2D. */
void bsp_gfx_done_callback(void)
{
    hw_ops++;
    if (sem_mode)
        os_sem_give(&gfx_done);
}

void display_fill(uint16_t *dst, uint16_t w, uint16_t h, uint16_t stride, uint16_t color)
{
    if (w == 0u || h == 0u)
        return;
    if (!hw)
    {
        for (uint16_t y = 0; y < h; y++, dst += stride)
            for (uint16_t x = 0; x < w; x++)
                dst[x] = color;
        return;
    }
    begin();
    bsp_gfx_fill_start(dst, w, h, stride, color);
    wait_and_end();
}

void display_copy(uint16_t *dst, const uint16_t *src, uint16_t w, uint16_t h, uint16_t stride)
{
    if (w == 0u || h == 0u)
        return;
    if (!hw)
    {
        for (uint16_t y = 0; y < h; y++, dst += stride, src += stride)
            for (uint16_t x = 0; x < w; x++)
                dst[x] = src[x];
        return;
    }
    begin();
    bsp_display_flush(src, (size_t)h * stride * 2u);   /* to, co procesor narysował, musi być w pamięci */
    bsp_gfx_copy_start(dst, src, w, h, stride);
    wait_and_end();
}

uint32_t display_hw_ops(void)
{
    return hw_ops;
}
