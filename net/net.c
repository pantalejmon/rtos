/*
 * net.c — sterownik interfejsu sieciowego dla lwIP i zadanie `eth` (docs/07, rozdz. 5).
 *
 * Droga ramki od kabla do aplikacji:
 *
 *   kabel → PHY → MAC → DMA → bufor w SRAM2 → przerwanie ETH ─┐
 *                                                             │ os_sem_give(rx_sem)
 *   zadanie eth:  budzi się, kopiuje ramkę do pbuf (lwIP) ◄───┘
 *                 → tcpip_input(): ramka do skrzynki wątku tcpip
 *   wątek tcpip:  Ethernet → ARP / IP → ICMP (ping) / UDP (DHCP) / TCP
 *                 → dane do skrzynki połączenia netconn
 *   zadanie www:  netconn_recv() budzi się z danymi
 *
 * I z powrotem: netconn_write → TCP → IP → etharp_output (dopisuje MAC odbiorcy)
 * → eth_output() tutaj → kopia do bufora DMA → bsp_eth_tx_send.
 *
 * Kopiujemy ramki (bufor DMA ↔ pbuf) zamiast podawać lwIP-owi bufory DMA
 * wprost („zero-copy”). Prościej, a memcpy 1,5 KB to ~2 µs przy 216 MHz.
 */
#include <string.h>

#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/stats.h"
#include "lwip/tcpip.h"
#include "netif/ethernet.h"

#include "bsp.h"
#include "net.h"
#include "os.h"

#define LINK_POLL_MS    500u            /* co ile sprawdzać kabel (PHY przez MDIO) */
#define ETH_STACK_WORDS 512u            /* 2 KB */

static tcb_t    eth_tcb;
static uint32_t eth_stack[ETH_STACK_WORDS] OS_STACK_ALIGN;

static struct netif netif;
static uint8_t      mac[6];
static uint32_t     irq_prio;
static net_event_fn on_event;
static bool         hw_ok, link_up;
static bsp_eth_link_t phy_link;

static os_sem_t rx_sem;                 /* przerwanie: przyszła ramka (albo coś do zrobienia) */
static os_sem_t tx_sem;                 /* przerwanie: ramka wysłana, bufor DMA wolny */
static volatile bool ip_changed;        /* ustawia wątek tcpip, obsługuje zadanie eth */
static volatile uint32_t rx_no_pbuf;
static os_sem_t ready_sem;              /* „bramka”: otwarta, gdy lwIP działa albo wiadomo, że nie będzie */

/* ---- Przerwanie ETH (callbacki z BSP) ------------------------------------- */

void bsp_eth_rx_callback(void)
{
    os_sem_give(&rx_sem);
}

void bsp_eth_tx_callback(void)
{
    os_sem_give(&tx_sem);
}

/* ---- Wysyłanie: lwIP → sprzęt -------------------------------------------- */

/*
 * linkoutput: lwIP woła to z gotową ramką (nagłówek Ethernet już jest).
 * Wywołujący trzyma blokadę lwIP, więc nadaje zawsze tylko jedno zadanie
 * naraz — osobny mutex nie jest potrzebny.
 *
 * Ramka w pbuf może być „łańcuchem” kilku kawałków (np. nagłówki w jednym
 * buforze, dane TCP w drugim); pbuf_copy_partial skleja je w buforze DMA.
 */
static err_t eth_output(struct netif *nif, struct pbuf *p)
{
    (void)nif;
    if (p->tot_len > BSP_ETH_FRAME_MAX)
        return ERR_BUF;

    uint8_t *buf;
    for (;;)
    {
        while (os_sem_take(&tx_sem, 0) == OS_OK)
        {
            /* stare sygnały „wysłano” — liczy się tylko stan deskryptorów */
        }
        buf = bsp_eth_tx_buffer();
        if (buf != NULL)
            break;
        /* Wszystkie bufory w DMA (np. lwIP wysyła serię segmentów TCP): śpij
         * do przerwania „wysłano”. Ramka 1,5 KB przy 100 Mbit/s to 120 µs. */
        if (os_sem_take(&tx_sem, 100) != OS_OK)
            return ERR_IF;              /* 100 ms i nic — kabel wyjęty w trakcie? */
    }
    pbuf_copy_partial(p, buf, p->tot_len, 0);
    bsp_eth_tx_send(p->tot_len);
    LINK_STATS_INC(link.xmit);
    return ERR_OK;
}

/* ---- Odbiór: sprzęt → lwIP ----------------------------------------------- */

static void eth_receive_all(void)
{
    const uint8_t *data;
    uint32_t len;
    while ((len = bsp_eth_rx_frame(&data)) > 0u)
    {
        /* PBUF_POOL: bufory o stałym rozmiarze z puli — szybkie i bez fragmentacji. */
        struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
        if (p != NULL)
            pbuf_take(p, data, (u16_t)len);
        bsp_eth_rx_release();           /* bufor DMA od razu wraca do sprzętu */

        if (p == NULL)
        {
            rx_no_pbuf++;               /* lwIP nie nadąża: ramka przepada */
            LINK_STATS_INC(link.memerr);
            continue;
        }
        LINK_STATS_INC(link.recv);
        /* netif.input = tcpip_input: wrzuca ramkę do skrzynki wątku tcpip.
         * Właściwe przetwarzanie (ARP, IP, TCP…) dzieje się już tam. */
        if (netif.input(p, &netif) != ERR_OK)
            pbuf_free(p);
    }
}

/* ---- Interfejs dla lwIP ---------------------------------------------------- */

/* Wołane z wątku tcpip, z blokadą lwIP: tu nie czekamy na nic (printf mógłby
 * czekać na con_mutex aplikacji, a ta czekać na lwIP = zakleszczenie).
 * Tylko odnotuj i obudź zadanie eth. */
static void status_callback(struct netif *nif)
{
    (void)nif;
    ip_changed = true;
    os_sem_give(&rx_sem);
}

static err_t eth_netif_init(struct netif *nif)
{
    nif->name[0]    = 'e';
    nif->name[1]    = 'n';
    nif->output     = etharp_output;    /* IP → ARP dopisze MAC odbiorcy → linkoutput */
    nif->linkoutput = eth_output;
    nif->mtu        = 1500;             /* najwięcej danych IP w jednej ramce Ethernet */
    nif->hwaddr_len = ETH_HWADDR_LEN;
    memcpy(nif->hwaddr, mac, sizeof mac);
    nif->flags      = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    netif_set_hostname(nif, NET_HOSTNAME);
    return ERR_OK;
}

static void notify(net_event_t ev)
{
    if (on_event != NULL)
        on_event(ev);
}

static void link_check(void)
{
    bsp_eth_link_poll(&phy_link);
    if (phy_link.up == link_up)
        return;
    link_up = phy_link.up;

    /* Zmiana stanu łącza: lwIP przy „link up” sam ponawia DHCP. */
    LOCK_TCPIP_CORE();
    if (link_up)
        netif_set_link_up(&netif);
    else
        netif_set_link_down(&netif);
    UNLOCK_TCPIP_CORE();
    notify(link_up ? NET_EV_LINK_UP : NET_EV_LINK_DOWN);
}

/* ---- Zadanie eth ----------------------------------------------------------- */

static void eth_task(void *arg)
{
    (void)arg;
    bsp_eth_default_mac(mac);
    if (!bsp_eth_init(mac, irq_prio))
    {
        notify(NET_EV_NO_HW);
        os_sem_give(&ready_sem);        /* otwórz bramkę — czekający dowiedzą się, że sieci nie ma */
        return;                         /* bez sprzętu nie ma co robić — zadanie się kończy */
    }

    /* lwip_init() + wątek tcpip. Po powrocie lwIP jest gotowy do użycia. */
    tcpip_init(NULL, NULL);

    /* Każde wywołanie lwIP spoza wątku tcpip — pod blokadą (core lock). */
    LOCK_TCPIP_CORE();
    netif_add(&netif, NULL, NULL, NULL, NULL, eth_netif_init, tcpip_input);
    netif_set_default(&netif);
    netif_set_status_callback(&netif, status_callback);
    netif_set_up(&netif);               /* „administracyjnie” włączony; link — osobno */
    dhcp_start(&netif);                 /* zapytanie poleci, gdy wstanie łącze */
    UNLOCK_TCPIP_CORE();
    hw_ok = true;                       /* od teraz net_info() może brać blokadę lwIP */
    os_sem_give(&ready_sem);

    uint32_t last_poll = os_ticks() - LINK_POLL_MS;
    for (;;)
    {
        if (os_ticks() - last_poll >= LINK_POLL_MS)
        {
            last_poll = os_ticks();
            link_check();
        }
        /* Śpij do przerwania (ramka) albo do następnego sprawdzenia kabla. */
        uint32_t left = LINK_POLL_MS - (os_ticks() - last_poll);
        os_sem_take(&rx_sem, left > LINK_POLL_MS ? 0u : left);

        eth_receive_all();
        if (ip_changed)
        {
            ip_changed = false;
            if (!ip4_addr_isany_val(*netif_ip4_addr(&netif)))
                notify(NET_EV_GOT_IP);
        }
    }
}

void net_start(uint8_t prio, uint32_t irq, net_event_fn fn)
{
    irq_prio = irq;
    on_event = fn;
    os_sem_init(&rx_sem, 0);
    os_sem_init(&tx_sem, 0);
    os_sem_init(&ready_sem, 0);
    os_task_create(&eth_tcb, "eth", eth_task, NULL, prio, eth_stack, ETH_STACK_WORDS);
}

/* Bramka z semafora: każdy, kto przejdzie (take), od razu oddaje (give),
 * więc przepuszcza dowolnie wielu czekających — także tych, którzy przyjdą później. */
bool net_wait_ready(void)
{
    os_sem_take(&ready_sem, OS_WAIT_FOREVER);
    os_sem_give(&ready_sem);
    return hw_ok;
}

/* ---- Informacje dla aplikacji ------------------------------------------- */

static void ip_bytes(uint8_t out[4], const ip4_addr_t *a)
{
    uint32_t v = ip4_addr_get_u32(a);   /* kolejność sieciowa: pierwszy bajt = pierwsza liczba */
    memcpy(out, &v, 4);
}

void net_info(net_info_t *ni)
{
    memset(ni, 0, sizeof *ni);
    ni->hw = hw_ok;
    memcpy(ni->mac, mac, sizeof mac);
    if (!hw_ok)
        return;

    ni->link        = phy_link.up;
    ni->mbps        = phy_link.mbps;
    ni->full_duplex = phy_link.full_duplex;

    bsp_eth_stats_t st;
    bsp_eth_stats(&st);
    ni->rx_frames = st.rx_frames;
    ni->rx_errors = st.rx_errors;
    ni->rx_missed = st.rx_missed;
    ni->tx_frames = st.tx_frames;
    ni->rx_no_pbuf = rx_no_pbuf;

    LOCK_TCPIP_CORE();
    ni->dhcp_bound = dhcp_supplied_address(&netif) != 0;
    ip_bytes(ni->ip, netif_ip4_addr(&netif));
    ip_bytes(ni->mask, netif_ip4_netmask(&netif));
    ip_bytes(ni->gw, netif_ip4_gw(&netif));
    ni->icmp_rx = lwip_stats.icmp.recv;
    ni->icmp_tx = lwip_stats.icmp.xmit;
    ni->tcp_rx  = lwip_stats.tcp.recv;
    ni->tcp_tx  = lwip_stats.tcp.xmit;
    UNLOCK_TCPIP_CORE();
}

const tcb_t *net_task(unsigned i)
{
    if (i == 0u)
        return eth_tcb.name != NULL ? &eth_tcb : NULL;
    if (i == 1u)
        return sys_arch_thread(0);
    return NULL;
}
