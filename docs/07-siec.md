# 07 — Sieć: Ethernet i lwIP na naszym jądrze

> **W skrócie**
> - Płytka dostała kabel sieciowy: **ping** do niej działa, adres bierze sama z routera (**DHCP**), a pod `http://<adres>/` przeglądarka pokazuje ten sam pulpit co ekran.
> - Sprzęt to trzy układy: **PHY** (sygnały w kablu), **MAC** (ramki) i **DMA** (ramki do RAM-u). DMA i procesor wymieniają się buforami przez **pierścień deskryptorów** w pamięci bez cache.
> - Protokoły (ARP, IP, ICMP, UDP, TCP, DHCP) daje gotowa biblioteka **lwIP**. Żeby zadziałała na naszym RTOS-ie, wystarczyło ok. 200 linii **portu** (`sys_arch.c`): semafor → `os_sem_t`, skrzynka → `os_queue_t` i tak dalej. Jądro nie zmieniło się ani o linijkę.
> - Przy 470 pingach na sekundę sieć zajmuje **1,6%** procesora.

**Czego się nauczysz:** jak ramka Ethernet przechodzi od kabla do zadania, czym są PHY, MAC i deskryptory DMA, jak „przyszyć” cudzą bibliotekę do własnego RTOS-a, jak napisać serwer TCP na API netconn i dlaczego zamknięcie połączenia może zakończyć się zerwaniem (RST).

**Potrzebujesz:** [05](05-synchronizacja.md) (semafor, mutex, kolejka), [06](06-sterowniki.md) (DMA, MPU, wzór sterownika).

---

## 1. Podłączenie i pierwsze uruchomienie

Kabel sieciowy z gniazda RJ45 na płytce do wolnego portu **LAN** routera (nie WAN). Kabel USB ST-Link zostaje jak był. Komputer musi być w tej samej sieci: przez kabel albo Wi-Fi.

```
=== JJ OS - etap 6: siec (lwIP na naszym jadrze) ===
plytka: STM32F746G-DISCO, rdzen: 216 MHz, ekran: pulpit (SDRAM OK)
wpisz help i Enter
siec: kabel podlaczony, 100 Mbit/s full duplex, pytam DHCP o adres...
siec: adres 10.0.0.156 od DHCP -> ping 10.0.0.156 albo http://10.0.0.156/
```

Od włączenia do pierwszej odpowiedzi na ping mijają ok. 3 sekundy. Większość tego czasu PHY dogaduje się z routerem o prędkości (autonegocjacja). Na liście urządzeń w routerze płytka widnieje jako `jjos`.

```bash
ping 10.0.0.156                     # odpowiedzi co ~2–4 ms (przez Wi-Fi laptopa)
curl http://10.0.0.156/             # pulpit jako HTML
```

## 2. Sprzęt: PHY, MAC, DMA

> [!TIP]
> **Analogia: poczta.** PHY to listonosz: nosi sygnały po kablu i nie wie, co w nich jest. MAC to sortownia: składa bity w przesyłki, sprawdza, czy nie są uszkodzone, i odrzuca te zaadresowane do kogoś innego. DMA to wózek, który wozi przesyłki z sortowni do naszej skrzynki w RAM-ie. Procesor tylko otwiera skrzynkę.

| Układ | Gdzie | Co robi | Jak z nim rozmawiamy |
|---|---|---|---|
| **PHY** LAN8742A | osobna kość obok gniazda RJ45 | sygnały w kablu, autonegocjacja 10/100 Mbit/s | **MDIO**: wolna magistrala (2 MHz) do rejestrów konfiguracji |
| **MAC** | w STM32 | ramki: CRC, filtr adresów, odstępy między ramkami | rejestry `ETH->MAC…` |
| **DMA** Ethernetu | w STM32 (własne, nie DMA1/DMA2) | ramki między MAC a RAM-em | pierścienie deskryptorów + rejestry `ETH->DMA…` |

Dane ramek płyną między PHY a MAC przez **RMII**: po 2 bity naraz w każdą stronę, w takt zegara 50 MHz. Ten zegar wytwarza PHY. To ważne przy starcie: reset programowy MAC (`DMABMR.SR`) kończy się dopiero, gdy z PHY przychodzi zegar. Jeśli PHY nie działa, `bsp_eth_init()` dowie się o tym już tutaj.

Piny RMII (wszystkie na AF11): `PA1` REF_CLK, `PA2` MDIO, `PA7` CRS_DV, `PC1` MDC, `PC4`/`PC5` RXD0/1, `PG11` TX_EN, `PG13`/`PG14` TXD0/1.

### Ramka Ethernet

```
┌──────────────┬──────────────┬──────┬───────────────────────┬─────┐
│ MAC docelowy │ MAC źródłowy │ typ  │ dane (46–1500 B)       │ CRC │
│ 6 B          │ 6 B          │ 2 B  │ np. pakiet IP          │ 4 B │
└──────────────┴──────────────┴──────┴───────────────────────┴─────┘
                               0x0800 = IPv4, 0x0806 = ARP
```

CRC liczy i sprawdza sprzęt. Nasz kod widzi ramkę bez niego: najwyżej 1514 bajtów (`BSP_ETH_FRAME_MAX`).

**Adres MAC** płytka musi mieć własny. Nie kupowaliśmy puli od IEEE, więc składamy go z 96-bitowego numeru seryjnego układu (`UID_BASE`). Pierwszy bajt to `0x02`: bit „lokalnie administrowany” mówi, że adres nadaliśmy sami, a nie producent. Nasz egzemplarz ma `02:3a:6d:0f:bc:c6`.

### Autonegocjacja i stan łącza

Po resecie PHY sam ogłasza drugiej stronie, co potrafi (rejestr `ANAR`: 10/100, half/full duplex), i odbiera jej ofertę (`ANLPAR`). Najlepszy wspólny tryb to iloczyn bitowy obu rejestrów. Te rejestry są w normie IEEE 802.3 takie same dla każdego PHY, więc kod nie zależy od LAN8742A. Adresu PHY na magistrali MDIO też nie wpisujemy na sztywno: `bsp_eth_init()` przepytuje wszystkie 32 adresy i bierze pierwszy, który odpowiada (na tej płytce: 0).

> [!WARNING]
> **Pułapka: zatrzaśnięty bit LINK.** Bit „łącze jest” w rejestrze `BSR` po zaniku łącza **zostaje zerem**, dopóki ktoś go nie przeczyta. Ma to wychwycić krótkie zaniki, które inaczej przeszłyby niezauważone. Pierwszy odczyt mówi więc „czy łącze padło od ostatniego razu”, a dopiero drugi, „jak jest teraz”. `bsp_eth_link_poll()` czyta go dwa razy.

Gdy łącze wstaje, MAC trzeba ustawić na wynegocjowany tryb: bit `FES` (100 Mbit/s) i `DM` (full duplex) w `MACCR`. PHY i MAC pracujące w różnych trybach dają dziwne objawy: ramki giną, ale tylko czasem.

## 3. Pierścień deskryptorów

DMA Ethernetu nie dostaje jednego bufora jak DMA konsoli z rozdziału [06](06-sterowniki.md). Ramki przychodzą kiedy chcą, czasem kilka tuż po sobie, więc DMA potrzebuje **zapasu pustych buforów**. Do każdego bufora jest **deskryptor**: cztery słowa w RAM-ie z adresem bufora, jego rozmiarem, stanem i adresem następnego deskryptora.

![Pierścień deskryptorów](img/07_pierscien_deskryptorow.svg)

Najważniejszy jest bit **OWN** (właściciel): 1 = bufor ma DMA, 0 = procesor. Każda strona rusza tylko deskryptory, które są jej. Dzięki temu procesor i DMA pracują jednocześnie i nie potrzebują żadnego mutexu.

```c
uint32_t bsp_eth_rx_frame(const uint8_t **data) {
    eth_desc_t *d = &eth_rx_desc[eth_rx_idx];
    uint32_t st = d->status;
    if (st & DESC_OWN)
        return 0;                          // DMA jeszcze nic tu nie wpisało
    __DMB();                               // dane czytamy dopiero PO bicie OWN
    *data = eth_rx_buf[eth_rx_idx];
    return ((st & RDES0_FL_Msk) >> RDES0_FL_Pos) - 4u;   // długość bez CRC
}
```

U nas: 6 buforów odbioru i 4 nadawania po 1536 B, razem z deskryptorami 15,2 KB.

### Gdzie trzymać deskryptory: pamięć bez cache

Z rozdziału [03a](03a-konsola-lcd.md) pamiętasz, że DMA nie widzi zawartości D-cache. Przy deskryptorach to podwójny kłopot: procesor **zapisuje** bit OWN (trzeba by go wypchnąć z cache: *clean*), a DMA zapisuje stan i ramkę (przed odczytem trzeba by wyrzucić starą kopię z cache: *invalidate*). Linia cache ma 32 bajty, a deskryptor 16. Unieważnienie jednego deskryptora skasowałoby więc przy okazji niezapisane zmiany w sąsiednim.

Prościej jest powiedzieć procesorowi, że ten obszar **w ogóle nie idzie przez cache**. Robi to MPU, tak samo jak dla SDRAM w rozdziale [06](06-sterowniki.md):

```c
ARM_MPU_SetRegion(ARM_MPU_RBAR(1u, SRAM2_BASE),                 // region 1: SRAM2, 16 KB
                  ARM_MPU_RASR(1u, ARM_MPU_AP_FULL, 1u, 0u, 0u, 0u, 0u,   // TEX=1 C=0 B=0: Normal, bez cache
                               ARM_MPU_REGION_SIZE_16KB));
```

Wybraliśmy **SRAM2**: osobny blok 16 KB pod `0x2004_C000`. Linker script dostał dla niego osobną pamięć i sekcję `.nocache`, więc nic innego tam nie trafi przypadkiem, a linker zgłosi błąd, gdyby bufory przestały się mieścić (teraz zajmują 95%).

> [!IMPORTANT]
> **W naszym kodzie:** `mpu_init()` w `bsp/stm32f746g-disco/bsp.c` ustawia oba regiony (SDRAM i SRAM2) **przed** włączeniem D-cache. Wtedy w cache nie ma jeszcze nic z tych obszarów i nie trzeba go czyścić. Sekcja `.nocache` jest w `STM32F746NGHx.ld`.

> [!NOTE]
> **Dla dociekliwych: po co `__DMB()`, skoro nie ma cache?** „Bez cache” nie znaczy „bez zmiany kolejności”. Cortex-M7 może przeczytać dane bufora wcześniej niż słowo stanu, a przy zapisie wyprzedzić bit OWN zapisem rozmiaru. Bariera `DMB` (*Data Memory Barrier*) wymusza kolejność: najpierw OWN, potem dane. Przed „szturchnięciem” DMA (`DMATPDR`) stoi `DSB`: wszystkie zapisy muszą dojść do pamięci, zanim DMA zacznie czytać.

### Szturchnięcie: *poll demand*

Gdy DMA nadawania nie ma nic do roboty (wszystkie deskryptory OWN = 0), zasypia. Po wpisaniu nowej ramki trzeba je obudzić zapisem czegokolwiek do `DMATPDR` (*transmit poll demand*). Przy odbiorze podobnie: gdy wszystkie bufory były zajęte, DMA staje (flaga `RBUS`) i po zwolnieniu bufora budzi je zapis do `DMARPDR`. Ramki, które przyszły w tym czasie, przepadają. Liczy je sprzęt, a pulpit pokazuje je jako „zgubione”.

## 4. lwIP: protokoły z gotowej biblioteki

Napisanie TCP od zera to temat na osobny kurs: retransmisje, okna, kontrola przeciążenia, kilkanaście stanów połączenia. Bierzemy **lwIP** (*lightweight IP*), czyli stos TCP/IP pisany dokładnie na takie mikrokontrolery. Używa go m.in. ST w swoich przykładach i ESP32.

> [!IMPORTANT]
> **W naszym kodzie:** lwIP 2.2.1 leży w `third_party/lwip/` bez żadnych zmian. Skąd jest, opisuje `SOURCE.txt`. Wszystko, co nasze, jest w `net/`: konfiguracja (`include/lwipopts.h`), port (`sys_arch.c`) i sterownik interfejsu (`net.c`).

### Dwa tryby lwIP

| | `NO_SYS = 1` | `NO_SYS = 0` (nasz wybór) |
|---|---|---|
| system | brak, jedna pętla w `main()` | RTOS |
| kto obsługuje pakiety | pętla główna woła lwIP co chwilę | osobny wątek `tcpip` |
| API dla programu | tylko callbacki („raw API”) | też blokujące: `netconn`, gniazda BSD |
| czekanie na dane | niemożliwe, wszystko w callbackach | zadanie śpi w `netconn_recv`, jak w `os_sem_take` |

To jest ten sam wybór, co w rozdziale [01](01-od-petli-do-rtosa.md): superloop albo RTOS. Mamy RTOS, więc bierzemy tryb z wątkami.

### Port: sys_arch.c

lwIP nie wie nic o naszym jądrze. Przez plik `arch/sys_arch.h` mówimy mu, jakie typy ma używać, a w `sys_arch.c` dajemy kilkanaście funkcji:

![Port lwIP na nasze jądro](img/07_sys_arch.svg)

Przykład: czekanie na semafor. lwIP chce wiedzieć, ile czekał:

```c
u32_t sys_arch_sem_wait(sys_sem_t *sem, u32_t timeout) {
    uint32_t start = os_ticks();
    if (os_sem_take(&sem->sem, lwip_timeout(timeout)) != OS_OK)
        return SYS_ARCH_TIMEOUT;
    return elapsed_ms(start);
}
```

Skrzynka (*mbox*) to kolejka wskaźników: `os_queue_t` z elementem `void*`. Przez skrzynkę wątek `tcpip` dostaje odebrane ramki, a połączenie `netconn` dostaje dane. Skrzynki powstają i znikają razem z połączeniami, więc ich bufor bierzemy ze sterty lwIP (`mem_malloc`). Jądro nadal nie używa żadnego `malloc`.

Wątek lwIP tworzy sam tylko jeden (`tcpip_thread`) i nigdy go nie kończy. Wystarcza więc statyczny TCB i statyczny stos 2 KB.

> [!WARNING]
> **Pułapka: timeout 0.** W naszym jądrze `timeout = 0` znaczy „spróbuj i nie czekaj”. W lwIP to samo zero znaczy „**czekaj w nieskończoność**”. Funkcja `lwip_timeout()` zamienia jedno na drugie. Bez niej wątek `tcpip` kręciłby się w kółko zamiast spać, a pulpit pokazałby go z prawie 100% procesora.

### Blokada lwIP (*core lock*)

Funkcje lwIP nie są bezpieczne dla wielu wątków naraz. Są dwa sposoby, żeby zadanie aplikacji coś w lwIP zrobiło:

1. wysłać prośbę skrzynką do wątku `tcpip` i czekać na odpowiedź,
2. wziąć **jeden mutex na całe lwIP** i zrobić to samemu.

Wybraliśmy drugi (`LWIP_TCPIP_CORE_LOCKING = 1`), bo jest szybszy i mamy mutex z dziedziczeniem priorytetu. Zadanie o niskim priorytecie, które trzyma blokadę lwIP, nie zablokuje na długo wątku `tcpip` (priorytet 8). W kodzie wygląda to tak:

```c
LOCK_TCPIP_CORE();
netif_set_link_up(&netif);
UNLOCK_TCPIP_CORE();
```

> [!WARNING]
> **Pułapka: zakleszczenie przez callback.** lwIP woła nasze funkcje (np. „interfejs dostał adres”) z wątku `tcpip`, **trzymając** blokadę lwIP. Gdyby taki callback zrobił `printf`, czekałby na `con_mutex` aplikacji. A zadanie `top` trzyma `con_mutex` i chce odczytać adres IP, czyli czeka na blokadę lwIP. Oba czekają na siebie nawzajem, na zawsze. Dlatego `status_callback()` w `net/net.c` tylko ustawia flagę i budzi zadanie `eth`, a ono woła aplikację już **poza** blokadą. Ogólna zasada: nigdy nie czekaj na mutex A, trzymając mutex B, jeśli ktoś inny może robić odwrotnie.

## 5. Droga ramki przez system

![Droga ramki](img/07_droga_ramki.svg)

| Zadanie | Prio | Co robi |
|---|---|---|
| `tcpip` | 8 | cały stos: Ethernet → ARP / IP → ICMP / UDP / TCP, timery lwIP |
| `eth` | 7 | śpi na semaforze z przerwania ETH. Kopiuje ramki do `pbuf` i wrzuca je do skrzynki `tcpip`. Co 500 ms czyta stan kabla z PHY |
| `www` | 4 | serwer HTTP (rozdz. 6) |

Sieć ma priorytety **wyższe** niż demo inwersji. Zadanie `sredni` liczy 200 ms co sekundę. Gdyby `tcpip` miał niższy priorytet, co sekundę ping trwałby 200 ms dłużej.

**Kopiowanie zamiast zero-copy.** Ramkę z bufora DMA kopiujemy do `pbuf` (bufora lwIP) i od razu oddajemy bufor DMA. Szybsze sterowniki podają lwIP-owi bufory DMA wprost, ale wtedy bufor wraca do DMA dopiero, gdy lwIP go zwolni, nawet po kilku sekundach (TCP trzyma dane do potwierdzenia). Kopia 1,5 KB to ok. 2 µs przy 216 MHz, a kod jest dużo prostszy.

Nadawanie idzie odwrotnie: `netconn_write` → TCP → IP → `etharp_output` (dopisuje MAC odbiorcy, w razie potrzeby najpierw pyta ARP) → `eth_output()` w `net.c` → kopia do bufora DMA → `bsp_eth_tx_send()`. Gdy wszystkie 4 bufory nadawania są w DMA, `eth_output()` śpi na semaforze z przerwania „ramka wysłana”.

> [!NOTE]
> **Dla dociekliwych: czekanie na „którykolwiek bufor wolny”.** Semafor `tx_sem` dostaje sygnał po każdej wysłanej ramce, więc jego licznik rośnie, nawet gdy nikt nie czeka. Gdyby `eth_output()` po prostu robiło `sem_take`, przy pełnym pierścieniu dostawałoby stare sygnały i kręciło się w pętli. Dlatego najpierw **zjada** stare sygnały (`take` z timeoutem 0), potem patrzy na bit OWN i dopiero wtedy śpi. Prawdę mówi stan deskryptora, a semafor służy tylko do budzenia.

### Zadania na pulpicie

```
zadanie    prio  stan       CPU  stos [B]  uruchomien
tcpip         8  czeka     1.1%   544/2048       1741
eth           7  czeka     0.5%   548/2048       2978
top           6  dziala    0.5%   832/2048       1285
…
www           4  czeka     0.0%   760/2048         17
idle          0  gotowe   73.1%    68/512        2898
przelaczen/s: 2034   spoznienie top: 0 ms
…
siec: 10.0.0.156 (DHCP), 100 Mbit/s FD, www: 17 stron
  ramki rx/tx 1437/1354, bledy 0, zgubione 0; ICMP 1290/1292, TCP 60/52
```

To migawka z testu `ping -i 0.002` (ok. 470 zapytań na sekundę): 2500 pakietów, **0 zgubionych**, sieć bierze 1,6% procesora. Przełączeń kontekstu jest 2000 na sekundę, bo każdy ping to cztery: przerwanie → `eth` → `tcpip` → z powrotem.

## 6. Serwer www na API netconn (`app/www.c`)

API **netconn** to warstwa lwIP dla zadań: każde wywołanie blokuje tylko to zadanie, które je wywołało, tak jak `os_sem_take`.

```c
struct netconn *listener = netconn_new(NETCONN_TCP);
netconn_bind(listener, IP_ADDR_ANY, 80);
netconn_listen(listener);
for (;;) {
    struct netconn *client;
    netconn_accept(listener, &client);    // śpi do połączenia
    serve(client, page);                  // netconn_recv → zapytanie, netconn_write → odpowiedź
    netconn_close(client);
    netconn_delete(client);
}
```

Strona to ten sam pulpit co na ekranie i w komendzie `top`. Funkcja `render()` w `main.c` pisze tekst z kolorami ANSI, a `www.c` zamienia sekwencje typu `\x1b[1;31m` na `<span class="b c31">`. `<meta http-equiv="refresh" content="1">` każe przeglądarce pobierać stronę co sekundę. Odpowiedź trwa ok. 6 ms.

**Czekanie na lwIP.** Zadanie `www` rusza razem z innymi, a lwIP startuje dopiero w zadaniu `eth`. `net_wait_ready()` to **bramka z semafora**: `eth` daje sygnał, gdy lwIP działa, a każdy, kto przez nią przejdzie (`take`), od razu oddaje sygnał (`give`). Bramka przepuszcza więc dowolnie wielu czekających, także tych, którzy przyjdą później.

**Tryb `NOCOPY`.** `netconn_write(..., NETCONN_NOCOPY)` nie kopiuje danych, tylko zapamiętuje wskaźnik. Dane muszą istnieć, dopóki druga strona nie potwierdzi odbioru, a to może trwać dłużej niż samo `netconn_write`. Używamy go tylko ze stałymi we flashu (nagłówek HTML). Stronę, która zmienia się co zapytanie, lwIP kopiuje (`NETCONN_COPY`).

### Diagnostyka: test 10 równoległych klientów

Pierwszy test, 100 zapytań po kolei, przeszedł bez błędu. Test „8 przeglądarek naraz” (`xargs -P 8 curl …`) dał 1 błąd na 40, a przy 10 naraz już 15 na 180:

```
curl: Recv failure: Connection reset by peer
```

Połączenie było **nawiązane** i zapytanie wysłane, a potem płytka je zerwała (RST). Znaleźliśmy trzy przyczyny:

> [!WARNING]
> **Pułapka 1: pełna kolejka do `accept`.** Serwer obsługuje jedno połączenie naraz, a pozostałe czekają w skrzynce `acceptmbox` (było 4 miejsca). Gdy lwIP ma nowe połączenie, a skrzynka jest pełna, nie ma go gdzie odłożyć i zrywa je (RST).
>
> **Pułapka 2: brak pamięci na połączenie.** Serwer, który zamyka połączenie pierwszy, trzyma je potem przez 2 minuty w stanie **TIME_WAIT** (wymóg TCP: przyjąć ewentualne spóźnione pakiety). Gdy pula `MEMP_NUM_TCP_PCB` się kończy, lwIP zabija najpierw połączenia w TIME_WAIT, a potem **aktywne**, w tym te czekające na `accept`.
>
> **Lekarstwo: backlog.** `TCP_LISTEN_BACKLOG = 1` z limitem 4: gdy na `accept` czeka już 4 klientów, lwIP **ignoruje** kolejne zgłoszenie (SYN), zamiast je przyjąć i potem zrywać. Klient po ~1 s sam ponawia SYN. Zamiast błędu jest więc chwila opóźnienia. Skrzynka ma teraz 8 miejsc, a pula 10 połączeń, więc z backlogiem 4 obie mają zapas.
>
> **Pułapka 3: nieprzeczytane dane.** Serwer czytał tylko pierwszy kawałek zapytania (`GET / …`). Jeśli reszta nagłówków przyszła w drugim segmencie i nikt jej nie odebrał, `netconn_close` kończy się **RST zamiast FIN**. Tak robi każdy stos TCP: zamykający połączenie z nieodczytanymi danymi sygnalizuje drugiej stronie, że dane przepadły. `read_request()` czyta teraz do pustej linii (`\r\n\r\n`), która kończy nagłówki HTTP.

Po poprawkach: 3 × 60 zapytań, po 10 naraz, **180/180** odpowiedzi 200.

## 7. Konfiguracja i pamięć

Najważniejsze opcje z `net/include/lwipopts.h`, każda z komentarzem w pliku:

| Opcja | Wartość | Dlaczego |
|---|---|---|
| `NO_SYS` | 0 | mamy RTOS (rozdz. 4) |
| `LWIP_TCPIP_CORE_LOCKING` | 1 | zadania biorą mutex zamiast pisać do wątku `tcpip` |
| `TCPIP_THREAD_PRIO` | 8 | nad zadaniami aplikacji |
| `MEM_SIZE` | 16 KB | sterta lwIP: pakiety wysyłane, skrzynki |
| `PBUF_POOL_SIZE` | 12 | bufory na odebrane ramki, po ~1,5 KB |
| `LWIP_DHCP_DOES_ACD_CHECK` | 0 | bez sprawdzania konfliktu adresów: adres o kilka sekund szybciej |
| `TCP_LISTEN_BACKLOG` | 1 (limit 4) | rozdz. 6 |
| `LWIP_NETIF_HOSTNAME` | 1 | nazwa `jjos` widoczna w routerze |

Pamięć po etapie 6:

| Pamięć | Zajęte | Co tam jest |
|---|---|---|
| Flash | 84 KB z 1 MB | kod, w tym ok. 60 KB lwIP |
| DTCM | 33 KB z 64 KB | stosy (w tym `tcpip` i `eth` po 2 KB), zmienne jądra |
| SRAM1 | 48 KB z 240 KB | sterta i pule lwIP (`LWIP_DECLARE_MEMORY_ALIGNED` → sekcja `.sram`), bufory strony www |
| SRAM2 | 15 KB z 16 KB | deskryptory i bufory DMA Ethernetu, bez cache |

> [!NOTE]
> **Dla dociekliwych: pamięć lwIP nie jest zerowana.** Sekcja `.sram` jest `NOLOAD`: `Reset_Handler` jej nie zeruje. lwIP to nie przeszkadza, bo `mem_init()` i `memp_init()` same układają w niej swoje struktury. Zwykła zmienna `static int x;` w tej sekcji miałaby jednak po starcie przypadkową wartość.

W QEMU BSP zgłasza brak Ethernetu (`bsp_eth_init()` zwraca `false`). Zadanie `eth` wypisuje `siec: brak Ethernetu` i się kończy, a reszta programu działa jak w etapie 5, bez żadnego `#ifdef`.

## 8. Komendy

| Komenda | Co robi |
|---|---|
| `net` | MAC, stan łącza, IP / maska / brama, liczniki ramek, ICMP i TCP |
| `top` | pulpit: doszły zadania `tcpip`, `eth`, `www` i dwie linie „siec” |

Pozostałe komendy bez zmian, patrz [06](06-sterowniki.md#7-pulpit-i-komendy).

```
siec: MAC 02:3a:6d:0f:bc:c6, lacze 100 Mbit/s full duplex
  IP 10.0.0.156  maska 255.255.255.0  brama 10.0.0.1  (z DHCP)
  ramki: odebrane 1230 (z bledem 0, brak bufora DMA 0, brak pbuf 0), wyslane 1006
  ICMP: odebrane 2, wyslane 4;  TCP: segmenty odebrane 1162, wyslane 992
  sprobuj: ping 10.0.0.156   albo w przegladarce: http://10.0.0.156/
```

---

## Sprawdź sam

1. **Wyjmij kabel.** W trakcie `ping` wyjmij kabel z płytki na kilka sekund. Konsola powinna wypisać `kabel odlaczony`, a po włożeniu `kabel podlaczony` i ponownie adres od DHCP. Ile sekund trwa przerwa w pingach? Skąd się bierze (podpowiedź: `LINK_POLL_MS` i autonegocjacja)?
2. **Za mało buforów.** Zmień `ETH_RX_BUFS` na 2 i puść `ping -i 0.002 -s 1400`. Zobacz licznik „zgubione” na pulpicie. Potem obniż priorytet zadania `eth` poniżej `sredni` (3) i porównaj.
3. **Statyczny adres.** Dopisz w `net.c` opcję: jeśli DHCP nie odpowie w 10 s, ustaw adres 192.168.1.200 (`netif_set_addr`). Przetestuj z kablem wpiętym prosto w komputer.
4. **Echo TCP.** Napisz zadanie, które słucha na porcie 7 i odsyła wszystko, co dostanie. Test: `nc 10.0.0.156 7`. Ile stosu zużywa? Co się stanie, gdy klient wyśle 100 KB naraz?
5. **Sprzętowe sumy kontrolne.** MAC w STM32 umie sam liczyć sumy kontrolne IP/TCP/UDP/ICMP (`MACCR.IPCO` przy odbiorze, pole `CIC` w deskryptorze nadawania). Włącz je i wyłącz liczenie w lwIP (`CHECKSUM_GEN_*`, `CHECKSUM_CHECK_*` = 0). Zmierz różnicę w CPU przy dużym ruchu.

## Słowniczek

- **Ethernet / ramka**: standard sieci przewodowej / porcja danych w nim, z adresami MAC i CRC.
- **PHY / MAC**: układ warstwy fizycznej (sygnały w kablu) / układ składający bity w ramki.
- **RMII / MDIO**: szybka magistrala danych między MAC a PHY / wolna magistrala do rejestrów PHY.
- **adres MAC**: 6-bajtowy adres karty sieciowej w sieci lokalnej.
- **autonegocjacja**: PHY i druga strona kabla same ustalają prędkość i tryb dupleksu.
- **full / half duplex**: nadawanie i odbiór jednocześnie / na zmianę.
- **deskryptor / bit OWN**: opis bufora dla DMA / znacznik, czy bufor ma teraz DMA, czy procesor.
- **lwIP**: mały stos TCP/IP dla mikrokontrolerów.
- **port (biblioteki)**: kod, który dopasowuje bibliotekę do konkretnego systemu, u nas `sys_arch.c`.
- **pbuf**: bufor pakietu w lwIP. Pakiet może być łańcuchem kilku pbufów.
- **ARP**: protokół „kto ma adres IP X? podaj swój MAC”.
- **ICMP / ping**: komunikaty kontrolne IP / zapytanie „czy żyjesz?” i odpowiedź.
- **DHCP**: protokół, w którym router przydziela urządzeniu adres IP, maskę i bramę.
- **TCP / RST / TIME_WAIT**: niezawodne połączenie strumieniowe / natychmiastowe zerwanie połączenia / stan po zamknięciu, w którym połączenie czeka 2 minuty na spóźnione pakiety.
- **backlog**: limit połączeń czekających na przyjęcie przez serwer.
- **netconn**: API lwIP dla zadań, z wywołaniami, które blokują.

Pełny słowniczek: [docs/README.md](README.md#słowniczek).

---

[← 06 — Sterowniki pod RTOS-em](06-sterowniki.md) · [Spis treści](README.md) · [08 — Interfejs graficzny →](08-gui.md)
