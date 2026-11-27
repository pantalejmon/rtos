/*
 * i2c.h — magistrala I2C pod RTOS-em (docs/06, rozdz. 6).
 */
#ifndef I2C_H
#define I2C_H

#include <stdbool.h>
#include <stdint.h>

/* irq_prio >= PORT_MAX_SYSCALL_PRIO. false = płytka nie ma I2C (QEMU). */
bool i2c_init(uint32_t irq_prio);

/* Zapisz w[0..wlen), potem odczytaj r[0..rlen) z urządzenia o adresie 7-bitowym
 * addr. Z zadania: śpi do końca transakcji (najwyżej timeout ticków).
 * Zwraca OS_OK, OS_TIMEOUT albo OS_ERROR (brak odpowiedzi, błąd magistrali). */
int i2c_transfer(uint8_t addr, const uint8_t *w, uint32_t wlen, uint8_t *r, uint32_t rlen,
                 uint32_t timeout);

#endif /* I2C_H */
