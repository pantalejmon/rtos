/*
 * arch/sys_arch.h — typy „systemu operacyjnego” dla lwIP (docs/07, rozdz. 4).
 *
 * lwIP nie wie nic o naszym jądrze. Potrzebuje czterech rzeczy:
 *
 *   sys_sem_t    semafor     → os_sem_t
 *   sys_mutex_t  mutex       → os_mutex_t
 *   sys_mbox_t   skrzynka    → os_queue_t z elementami typu void* (wskaźnik na wiadomość)
 *   sys_thread_t wątek       → tcb_t*
 *
 * Do każdego obiektu dokładamy flagę `valid`, bo lwIP pyta „czy ten obiekt
 * w ogóle został utworzony?” (sys_*_valid) — nasze jądro tego nie śledzi.
 */
#ifndef ARCH_SYS_ARCH_H
#define ARCH_SYS_ARCH_H

#include <stdbool.h>

#include "os.h"

typedef struct {
    os_sem_t sem;
    bool     valid;
} sys_sem_t;

typedef struct {
    os_mutex_t mutex;
    bool       valid;
} sys_mutex_t;

typedef struct {
    os_queue_t queue;
    void     **buf;                 /* miejsce na wskaźniki — ze sterty lwIP (mem_malloc) */
    bool       valid;
} sys_mbox_t;

typedef tcb_t *sys_thread_t;

/* Wartość zwracana przez SYS_ARCH_PROTECT: poprzedni BASEPRI (sekcje się zagnieżdżają). */
typedef uint32_t sys_prot_t;

#define sys_sem_valid(s)            ((s)->valid)
#define sys_sem_set_invalid(s)      ((s)->valid = false)
#define sys_mutex_valid(m)          ((m)->valid)
#define sys_mutex_set_invalid(m)    ((m)->valid = false)
#define sys_mbox_valid(mb)          ((mb)->valid)
#define sys_mbox_set_invalid(mb)    ((mb)->valid = false)

/* i-ty wątek utworzony przez sys_thread_new (0 = tcpip_thread); NULL = nie ma.
 * Dla pulpitu z listą zadań. */
const tcb_t *sys_arch_thread(unsigned i);

#endif /* ARCH_SYS_ARCH_H */
