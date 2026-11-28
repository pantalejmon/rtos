/*
 * lwipopts.h — konfiguracja lwIP dla naszego RTOS-a (docs/07).
 *
 * lwIP ma kilkaset opcji z wartościami domyślnymi w lwip/opt.h. Tu zmieniamy
 * tylko te, które mają znaczenie dla nas — każda z komentarzem „dlaczego”.
 */
#ifndef LWIPOPTS_H
#define LWIPOPTS_H

/* ---- Tryb pracy: z systemem operacyjnym --------------------------------- */

/* NO_SYS = 1 to lwIP „bez systemu”: jedna pętla w main() woła lwIP co chwilę.
 * My mamy RTOS, więc NO_SYS = 0: lwIP dostaje własny wątek (tcpip_thread)
 * i używa naszych semaforów, mutexów i kolejek przez net/sys_arch.c. */
#define NO_SYS                      0

/* Krótkie sekcje krytyczne lwIP (SYS_ARCH_PROTECT) → nasze BASEPRI z port.h. */
#define SYS_LIGHTWEIGHT_PROT        1

/* Zadania aplikacji wołają lwIP pod jednym mutexem („core lock”) zamiast
 * wysyłać każdą prośbę do tcpip_thread kolejką i czekać na odpowiedź.
 * Szybciej, a mutex z dziedziczeniem priorytetu mamy z etapu 4. */
#define LWIP_TCPIP_CORE_LOCKING     1

/* Wątek tcpip: obsługuje wszystkie odebrane pakiety i liczniki czasu lwIP.
 * Priorytet wyżej niż zadania aplikacji (najwyższe ma 6), żeby długie
 * obliczenia (zadanie `sredni`: 200 ms) nie opóźniały odpowiedzi na ping. */
#define TCPIP_THREAD_NAME           "tcpip"
#define TCPIP_THREAD_STACKSIZE      2048        /* bajty */
#define TCPIP_THREAD_PRIO           8
#define TCPIP_MBOX_SIZE             16          /* kolejka próśb do wątku tcpip */

/* Rozmiary skrzynek (kolejek) połączeń netconn. */
#define DEFAULT_TCP_RECVMBOX_SIZE   8
#define DEFAULT_UDP_RECVMBOX_SIZE   4
#define DEFAULT_RAW_RECVMBOX_SIZE   4
#define DEFAULT_ACCEPTMBOX_SIZE     8           /* połączenia czekające na netconn_accept; pełna
                                                 * skrzynka = nowe połączenie odrzucone (RST) */

/* ---- Pamięć ---------------------------------------------------------------- */

/* Cortex-M7 czyta słowa niewyrównane, ale wskaźniki i liczniki w lwIP lubią 4 B. */
#define MEM_ALIGNMENT               4

/* Cała pamięć lwIP (sterta i pule) do SRAM1 (sekcja .sram), żeby nie zajmować
 * szybkiego DTCM, w którym są stosy. Pamięć ta nie jest zerowana przy starcie
 * — lwIP sam ją układa w mem_init()/memp_init(). */
#define LWIP_DECLARE_MEMORY_ALIGNED(variable_name, size) \
    u8_t variable_name[LWIP_MEM_ALIGN_BUFFER(size)] __attribute__((section(".sram"), aligned(4)))

/* Sterta lwIP: pakiety wysyłane (nagłówki, dane TCP) i skrzynki netconn. */
#define MEM_SIZE                    (16 * 1024)

/* Pula buforów na odebrane ramki: każdy po ~1,5 KB (cała ramka Ethernet). */
#define PBUF_POOL_SIZE              12

#define MEMP_NUM_PBUF               16
#define MEMP_NUM_UDP_PCB            4
#define MEMP_NUM_TCP_PCB            10          /* jednocześnie otwarte połączenia TCP (także
                                                 * zamknięte, czekające w stanie TIME_WAIT) */
#define MEMP_NUM_TCP_PCB_LISTEN     2           /* gniazda nasłuchujące (serwer www) */
#define MEMP_NUM_TCP_SEG            16
#define MEMP_NUM_NETBUF             4
#define MEMP_NUM_NETCONN            6
#define MEMP_NUM_TCPIP_MSG_INPKT    16          /* ramki czekające w kolejce do tcpip_thread */

/* ---- Protokoły --------------------------------------------------------------- */

#define LWIP_IPV4                   1
#define LWIP_IPV6                   0
#define LWIP_ARP                    1           /* IP → MAC w sieci lokalnej */
#define LWIP_ETHERNET               1
#define LWIP_ICMP                   1           /* ping */
#define LWIP_RAW                    0
#define LWIP_UDP                    1           /* potrzebne m.in. DHCP */
#define LWIP_TCP                    1
#define LWIP_IGMP                   0
#define LWIP_DNS                    0

/* DHCP: adres, maska i brama od routera. Sprawdzanie konfliktu adresów (ACD)
 * wyłączone — opóźniałoby otrzymanie adresu o kilka sekund. */
#define LWIP_DHCP                   1
#define LWIP_DHCP_DOES_ACD_CHECK    0

/* Backlog: najwyżej tyle połączeń może czekać na netconn_accept. Kolejne
 * zgłoszenie (SYN) lwIP po prostu ignoruje, a klient sam ponawia je po ~1 s.
 * Bez limitu lwIP przyjąłby połączenie, a potem — gdy zabraknie skrzynki
 * albo pamięci na połączenie — zerwał je (RST) już po wysłaniu zapytania. */
#define TCP_LISTEN_BACKLOG          1
#define TCP_DEFAULT_LISTEN_BACKLOG  4

/* Rozmiary TCP: segment = cała ramka, okno = 4 segmenty. */
#define TCP_MSS                     1460
#define TCP_WND                     (4 * TCP_MSS)
#define TCP_SND_BUF                 (4 * TCP_MSS)

/* ---- Interfejs sieciowy ------------------------------------------------------ */

#define LWIP_SINGLE_NETIF           1           /* mamy jedno gniazdo RJ45 */
#define LWIP_NETIF_STATUS_CALLBACK  1           /* powiadomienie „mamy adres IP” */
#define LWIP_NETIF_HOSTNAME         1           /* nazwa w DHCP → widać ją na liście w routerze */

/* ---- API dla aplikacji ------------------------------------------------------ */

#define LWIP_NETCONN                1           /* netconn: proste API dla zadań (docs/07) */
#define LWIP_SOCKET                 0           /* gniazda BSD — większe, na razie niepotrzebne */
#define LWIP_SO_RCVTIMEO            1           /* netconn_set_recvtimeout: serwer nie zawiśnie na kliencie */

/* ---- Diagnostyka ------------------------------------------------------------ */

#define LWIP_STATS                  1           /* liczniki pakietów (komenda `net`) */
#define LWIP_STATS_DISPLAY          0

#endif /* LWIPOPTS_H */
