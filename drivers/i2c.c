/*
 * i2c.c — I2C pod RTOS-em (docs/06, rozdz. 6).
 *
 * Ten sam kształt co console.c i display.c: mutex → start w BSP → zadanie śpi
 * na semaforze → maszyna stanów w przerwaniu (bsp.c) kończy transakcję → sem_give.
 * Bajt przy 100 kHz trwa ~90 µs; odczyt 5 bajtów z dotyku to ~0,7 ms, przez
 * które procesor robi coś innego.
 */
#include "i2c.h"

#include "bsp.h"
#include "os.h"
#include "port.h"

static os_mutex_t bus_mutex;
static os_sem_t   done_sem;
static volatile bool last_ok;
static bool       present;

bool i2c_init(uint32_t irq_prio)
{
    os_mutex_init(&bus_mutex);
    os_sem_init(&done_sem, 0);
    present = bsp_i2c_available();
    if (present)
        bsp_i2c_init(irq_prio);
    return present;
}

/* W przerwaniu I2C: transakcja skończona (STOP). */
void bsp_i2c_done_callback(bool ok)
{
    last_ok = ok;
    os_sem_give(&done_sem);
}

int i2c_transfer(uint8_t addr, const uint8_t *w, uint32_t wlen, uint8_t *r, uint32_t rlen,
                 uint32_t timeout)
{
    if (!present || port_in_isr() || !os_is_running())
        return OS_ERROR;

    os_mutex_lock(&bus_mutex, OS_WAIT_FOREVER);
    bsp_i2c_start(addr, w, wlen, r, rlen);
    int res = os_sem_take(&done_sem, timeout);       /* ← śpimy, I2C pracuje w przerwaniach */
    if (res == OS_OK && !last_ok)
        res = OS_ERROR;
    os_mutex_unlock(&bus_mutex);
    return res;
}
