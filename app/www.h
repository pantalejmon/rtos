/*
 * www.h — najmniejszy serwer HTTP (docs/07, rozdz. 6).
 */
#ifndef WWW_H
#define WWW_H

#include <stddef.h>
#include <stdint.h>

/* Wypełnia buf tekstem strony (może zawierać kolory ANSI, jak w terminalu)
 * i zwraca jego długość. Woła ją zadanie www przy każdym zapytaniu. */
typedef size_t (*www_page_fn)(char *buf, size_t cap);

/* Funkcja zadania: os_task_create(..., www_task, (void *)page_fn, ...).
 * Czeka na lwIP, potem obsługuje port 80: jedno połączenie naraz. */
void www_task(void *arg);

/* Ile stron wysłano (do pulpitu). */
uint32_t www_requests(void);

#endif /* WWW_H */
