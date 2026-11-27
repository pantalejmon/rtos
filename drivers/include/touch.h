/*
 * touch.h — dotyk pojemnościowy FT5336 (F746G-DISCO) przez I2C (docs/06, rozdz. 6).
 */
#ifndef TOUCH_H
#define TOUCH_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t  points;            /* ile palców (0 = nikt nie dotyka); odczytujemy pierwszy */
    uint16_t x, y;              /* współrzędne pierwszego palca w pikselach */
} touch_state_t;

/* Po i2c_init(), z zadania. Czyta identyfikator układu do *id.
 * OS_OK = jest FT5336; OS_ERROR = nikt nie odpowiada na I2C; OS_TIMEOUT = brak
 * końca transakcji; 1 = odpowiada, ale inny identyfikator (patrz *id). */
int touch_init(uint8_t *id);

/* Odczyt stanu (z zadania). false = błąd I2C. */
bool touch_read(touch_state_t *st);

/* Czekaj na zmianę: zbocze na linii INT kontrolera albo upływ `timeout` ticków.
 * Zwraca true, jeśli obudziło przerwanie. */
bool touch_wait(uint32_t timeout);

/* Ile przerwań INT przyszło (do pulpitu). */
uint32_t touch_irq_count(void);

#endif /* TOUCH_H */
