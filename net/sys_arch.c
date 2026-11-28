/*
 * sys_arch.c — lwIP na naszym jądrze (docs/07, rozdz. 4).
 *
 * To cały „port” lwIP na RTOS: kilkanaście krótkich funkcji, które tłumaczą
 * wywołania lwIP na nasze os_sem_*, os_mutex_*, os_queue_*, os_task_create.
 * Jądro nie musiało się zmienić ani o linijkę — wystarczyło to, co zbudowaliśmy
 * w etapach 3 i 4 (czekanie z limitem czasu, kolejki, mutexy).
 *
 * Dwie różnice konwencji, o które łatwo się potknąć:
 *   - lwIP liczy czas w milisekundach, jądro w tickach (ms_to_ticks),
 *   - u lwIP timeout = 0 znaczy „czekaj w nieskończoność”, u nas „nie czekaj”.
 */
#include <string.h>

#include "lwip/mem.h"
#include "lwip/opt.h"
#include "lwip/sys.h"

#include "os.h"
#include "port.h"

_Static_assert(1000u % OS_TICK_HZ == 0u, "sys_now() zakłada, że tick to całkowita liczba ms");

#define MS_PER_TICK  (1000u / OS_TICK_HZ)

/* Timeout lwIP (ms, 0 = bez limitu) → timeout jądra (ticki, OS_WAIT_FOREVER = bez limitu). */
static uint32_t lwip_timeout(u32_t ms)
{
    if (ms == 0u)
        return OS_WAIT_FOREVER;
    return (ms + MS_PER_TICK - 1u) / MS_PER_TICK;   /* w górę: nie krócej, niż prosił */
}

/* Ile ms minęło od `start` (lwIP chce to wiedzieć po każdym czekaniu). */
static u32_t elapsed_ms(uint32_t start)
{
    return (os_ticks() - start) * MS_PER_TICK;
}

void sys_init(void)
{
    /* Nic: jądro działa, zanim lwIP wystartuje. */
}

u32_t sys_now(void)
{
    return os_ticks() * MS_PER_TICK;    /* zegar lwIP (timery TCP, DHCP, ARP) */
}

/* ---- Sekcja krytyczna ------------------------------------------------------ */

/* Bardzo krótkie fragmenty lwIP (np. zdejmowanie elementu z puli pamięci).
 * BASEPRI jak w jądrze: przerwania ważniejsze niż granica dalej działają. */
sys_prot_t sys_arch_protect(void)
{
    return port_enter_critical();
}

void sys_arch_unprotect(sys_prot_t pval)
{
    port_exit_critical(pval);
}

/* ---- Semafory ---------------------------------------------------------------- */

err_t sys_sem_new(sys_sem_t *sem, u8_t count)
{
    os_sem_init(&sem->sem, count);
    sem->valid = true;
    return ERR_OK;
}

void sys_sem_free(sys_sem_t *sem)
{
    sem->valid = false;                 /* statyczny obiekt — nie ma czego zwalniać */
}

void sys_sem_signal(sys_sem_t *sem)
{
    os_sem_give(&sem->sem);
}

u32_t sys_arch_sem_wait(sys_sem_t *sem, u32_t timeout)
{
    uint32_t start = os_ticks();
    if (os_sem_take(&sem->sem, lwip_timeout(timeout)) != OS_OK)
        return SYS_ARCH_TIMEOUT;
    return elapsed_ms(start);
}

/* ---- Mutexy -------------------------------------------------------------------- */

/* lwIP używa ich m.in. jako „core lock” (LOCK_TCPIP_CORE). Nasze mutexy
 * dziedziczą priorytet, więc zadanie o niskim priorytecie, które trzyma
 * blokadę lwIP, nie zablokuje na długo wątku tcpip. */
err_t sys_mutex_new(sys_mutex_t *mutex)
{
    os_mutex_init(&mutex->mutex);
    mutex->valid = true;
    return ERR_OK;
}

void sys_mutex_free(sys_mutex_t *mutex)
{
    mutex->valid = false;
}

void sys_mutex_lock(sys_mutex_t *mutex)
{
    os_mutex_lock(&mutex->mutex, OS_WAIT_FOREVER);
}

void sys_mutex_unlock(sys_mutex_t *mutex)
{
    os_mutex_unlock(&mutex->mutex);
}

/* ---- Skrzynki (mbox) --------------------------------------------------------------- */

/* Skrzynka = kolejka wskaźników. Przez nią wątek tcpip dostaje odebrane ramki
 * i prośby od zadań, a netconn — odebrane dane. Skrzynki powstają i znikają
 * razem z połączeniami, więc ich bufor bierzemy ze sterty lwIP. */
err_t sys_mbox_new(sys_mbox_t *mbox, int size)
{
    LWIP_ASSERT("sys_mbox_new: size > 0", size > 0);
    mbox->buf = mem_malloc((mem_size_t)(sizeof(void *) * (size_t)size));
    if (mbox->buf == NULL)
    {
        mbox->valid = false;
        return ERR_MEM;
    }
    os_queue_init(&mbox->queue, mbox->buf, sizeof(void *), (uint32_t)size);
    mbox->valid = true;
    return ERR_OK;
}

void sys_mbox_free(sys_mbox_t *mbox)
{
    LWIP_ASSERT("sys_mbox_free: skrzynka pusta", mbox->queue.count == 0u);
    mem_free(mbox->buf);
    mbox->buf = NULL;
    mbox->valid = false;
}

void sys_mbox_post(sys_mbox_t *mbox, void *msg)
{
    os_queue_send(&mbox->queue, &msg, OS_WAIT_FOREVER);
}

err_t sys_mbox_trypost(sys_mbox_t *mbox, void *msg)
{
    return os_queue_send(&mbox->queue, &msg, 0) == OS_OK ? ERR_OK : ERR_MEM;
}

err_t sys_mbox_trypost_fromisr(sys_mbox_t *mbox, void *msg)
{
    return os_queue_send_isr(&mbox->queue, &msg) == OS_OK ? ERR_OK : ERR_MEM;
}

u32_t sys_arch_mbox_fetch(sys_mbox_t *mbox, void **msg, u32_t timeout)
{
    void *m;
    uint32_t start = os_ticks();
    if (os_queue_receive(&mbox->queue, &m, lwip_timeout(timeout)) != OS_OK)
    {
        if (msg != NULL)
            *msg = NULL;
        return SYS_ARCH_TIMEOUT;
    }
    if (msg != NULL)
        *msg = m;
    return elapsed_ms(start);
}

u32_t sys_arch_mbox_tryfetch(sys_mbox_t *mbox, void **msg)
{
    void *m;
    if (os_queue_receive(&mbox->queue, &m, 0) != OS_OK)
        return SYS_MBOX_EMPTY;
    if (msg != NULL)
        *msg = m;
    return 0;
}

/* ---- Wątki ------------------------------------------------------------------------- */

/* lwIP sam tworzy tylko jeden wątek (tcpip_thread) i nigdy go nie kończy.
 * Wystarczy więc statyczna pula: TCB-y i jeden blok na stosy, z którego
 * odcinamy kolejne kawałki („przesuń wskaźnik”, bez zwalniania). Własne
 * zadania aplikacja tworzy zwykłym os_task_create — jak www w app/main.c. */
#define SYS_ARCH_MAX_THREADS    1u
#define SYS_ARCH_STACK_WORDS    (TCPIP_THREAD_STACKSIZE / 4u)

static tcb_t    thread_tcb[SYS_ARCH_MAX_THREADS];
static uint32_t thread_stacks[SYS_ARCH_STACK_WORDS] OS_STACK_ALIGN;
static unsigned threads;
static uint32_t stack_used;             /* słów zajętych w thread_stacks */

sys_thread_t sys_thread_new(const char *name, lwip_thread_fn thread, void *arg,
                            int stacksize, int prio)
{
    uint32_t words = ((uint32_t)stacksize + 7u) / 8u * 2u;   /* w górę do 8 B (wyrównanie stosu) */
    LWIP_ASSERT("sys_thread_new: za duzo watkow", threads < SYS_ARCH_MAX_THREADS);
    LWIP_ASSERT("sys_thread_new: brak miejsca na stos", stack_used + words <= SYS_ARCH_STACK_WORDS);

    tcb_t *tcb = &thread_tcb[threads];
    if (os_task_create(tcb, name, thread, arg, (uint8_t)prio,
                       &thread_stacks[stack_used], words) != 0)
    {
        LWIP_ASSERT("sys_thread_new: os_task_create", 0);
        return NULL;
    }
    threads++;
    stack_used += words;
    return tcb;
}

const tcb_t *sys_arch_thread(unsigned i)
{
    return i < threads ? &thread_tcb[i] : NULL;
}

/* ---- Błąd wewnątrz lwIP ---------------------------------------------------------- */

void sys_arch_assert(const char *msg, const char *file, int line)
{
    printf("\n*** lwIP assert: %s (%s:%d)\n", msg, file, line);
    for (;;)
    {
        os_delay(1000);                 /* to zadanie stoi, reszta systemu działa dalej */
    }
}
