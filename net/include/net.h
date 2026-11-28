/*
 * net.h — sieć: Ethernet + lwIP na naszym jądrze (docs/07).
 *
 *   net_start()  →  zadanie `eth`: sprzęt (BSP), lwIP (wątek tcpip), DHCP,
 *                   potem w pętli: odebrane ramki → lwIP, co 500 ms stan kabla.
 *
 * Aplikacja korzysta dalej wprost z API netconn lwIP ("lwip/api.h").
 */
#ifndef NET_H
#define NET_H

#include <stdbool.h>
#include <stdint.h>

#include "os.h"

/* Nazwa płytki w sieci (DHCP: widać ją na liście urządzeń w routerze). */
#define NET_HOSTNAME  "jjos"     /* tylko litery, cyfry i '-' — bez spacji */

typedef enum {
    NET_EV_NO_HW,                   /* brak Ethernetu (QEMU) albo PHY nie odpowiada */
    NET_EV_LINK_UP,                 /* kabel podłączony, tryb wynegocjowany */
    NET_EV_LINK_DOWN,               /* kabel odłączony */
    NET_EV_GOT_IP,                  /* DHCP przydzielił adres */
} net_event_t;

/* Wołane z zadania `eth`, POZA blokadą lwIP — wolno tu czekać na mutex,
 * printf itd. Nie wolno długo: w tym czasie nie odbieramy ramek. */
typedef void (*net_event_fn)(net_event_t ev);

/* Tworzy zadanie `eth` (priorytet prio). irq_prio: przerwanie ETH, >= PORT_MAX_SYSCALL_PRIO.
 * Wołać przed os_start() albo z zadania. */
void net_start(uint8_t prio, uint32_t irq_prio, net_event_fn on_event);

typedef struct {
    bool     hw;                    /* sprzęt działa */
    bool     link;
    uint16_t mbps;
    bool     full_duplex;
    bool     dhcp_bound;            /* adres z DHCP */
    uint8_t  mac[6];
    uint8_t  ip[4], mask[4], gw[4]; /* kolejność jak w zapisie 10.0.0.1 */
    uint32_t rx_frames, rx_errors, rx_missed, tx_frames;   /* sprzęt (BSP) */
    uint32_t rx_no_pbuf;            /* ramka przyszła, ale lwIP nie miał bufora */
    uint32_t icmp_rx, icmp_tx;      /* ping (echo) i komunikaty o błędach (np. „port nieosiągalny”) */
    uint32_t tcp_rx, tcp_tx;        /* segmenty TCP */
} net_info_t;

/* Z zadania: czekaj, aż lwIP wystartuje (wtedy wolno wołać netconn_*).
 * false = sieci nie będzie (brak sprzętu). */
bool net_wait_ready(void);

/* Migawka stanu. Bierze blokadę lwIP — nie wołać z wnętrza callbacków lwIP. */
void net_info(net_info_t *ni);

/* Zadania warstwy sieci do pulpitu: 0 = eth, 1 = tcpip; NULL = nie ma (jeszcze). */
const tcb_t *net_task(unsigned i);

#endif /* NET_H */
