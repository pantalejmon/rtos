/*
 * touch.c — FT5336 (kontroler dotyku pojemnościowego na F746G-DISCO), docs/06 rozdz. 6.
 *
 * Układ pod adresem I2C 0x38 wystawia rejestry:
 *   0x02  TD_STATUS   liczba palców (bity 3:0)
 *   0x03  P1_XH       bity 3:0 = X[11:8]   (bity 7:6 = zdarzenie: dotknięcie/ruch/puszczenie)
 *   0x04  P1_XL       X[7:0]
 *   0x05  P1_YH       bity 3:0 = Y[11:8]
 *   0x06  P1_YL       Y[7:0]
 *   0xA8  ID          0x51 dla FT5336
 * Odczyt: zapisujemy numer pierwszego rejestru, potem czytamy kilka kolejnych.
 *
 * Osie: panel jest zamontowany „na boku” — „X” kontrolera biegnie wzdłuż
 * krótszego boku ekranu (0–271), a „Y” wzdłuż dłuższego (0–479). Dlatego
 * zamieniamy je miejscami (sterownik ST dla tej płytki robi to samo: TS_SWAP_XY).
 *
 * Linia INT: przerwanie daje semafor — zadanie śpi, dopóki ktoś nie dotknie.
 */
#include "touch.h"

#include "bsp.h"
#include "i2c.h"
#include "os.h"

#define FT5336_ADDR     0x38u
#define FT5336_REG_TD   0x02u
#define FT5336_REG_ID   0xA8u
#define FT5336_ID       0x51u
#define I2C_TIMEOUT     10u              /* ms; odczyt trwa < 1 ms */

static os_sem_t int_sem;
static volatile uint32_t irq_count;

/* W przerwaniu EXTI13. */
void bsp_touch_int_callback(void)
{
    irq_count++;
    os_sem_give(&int_sem);
}

int touch_init(uint8_t *id)
{
    os_sem_init(&int_sem, 0);
    uint8_t reg = FT5336_REG_ID;
    int r = OS_ERROR;

    /* Kontroler startuje razem z płytką i przez ~200 ms po resecie nie odpowiada
     * na I2C (NACK). Zamiast sztywnego opóźnienia — kilka prób co 50 ms. */
    for (int attempt = 0; attempt < 10; attempt++)
    {
        *id = 0;
        r = i2c_transfer(FT5336_ADDR, &reg, 1, id, 1, I2C_TIMEOUT);
        if (r == OS_OK)
            break;
        os_delay(50);
    }
    if (r != OS_OK)
        return r;
    return *id == FT5336_ID ? OS_OK : 1;
}

bool touch_read(touch_state_t *st)
{
    uint8_t reg = FT5336_REG_TD, d[5];
    if (i2c_transfer(FT5336_ADDR, &reg, 1, d, sizeof d, I2C_TIMEOUT) != OS_OK)
        return false;
    st->points = d[0] & 0x0Fu;
    if (st->points > 5u)
        st->points = 0;                 /* 0x0F i inne śmieci = brak dotyku */
    st->y = (uint16_t)(((d[1] & 0x0Fu) << 8) | d[2]);   /* rejestry P1_X → oś pionowa ekranu */
    st->x = (uint16_t)(((d[3] & 0x0Fu) << 8) | d[4]);   /* rejestry P1_Y → oś pozioma ekranu */
    return true;
}

bool touch_wait(uint32_t timeout)
{
    bool irq = os_sem_take(&int_sem, timeout) == OS_OK;
    while (os_sem_take(&int_sem, 0) == OS_OK) { }   /* seria zboczy = jedno zdarzenie */
    return irq;
}

uint32_t touch_irq_count(void)
{
    return irq_count;
}
