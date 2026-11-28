# 01 — Od pętli `while(1)` do RTOS-a

> **W skrócie**
> - Typowy program na mikrokontroler to jedna wielka pętla. Działa, dopóki program jest mały.
> - Kiedy rośnie, reakcje robią się wolne, a kod zamienia się w gąszcz flag i stanów.
> - RTOS pozwala pisać każdą czynność jako osobną, prostą pętlę, czyli **zadanie**, a sam dba o to, żeby najważniejsze zadanie zawsze dostawało procesor.
> - Ten rozdział to sama teoria: od pętli do idei RTOS-a i planu całego projektu.

**Czego się nauczysz:** czym jest superloop i dlaczego się „sypie”, co to jest zadanie, scheduler i wywłaszczanie, jak procesor przełącza się między zadaniami (z grubsza) i z jakich warstw składa się nasz projekt.

> Źródło: dokument „Własny RTOS — STM32F746G-DISCO” z rozmowy z 2026-11-24. Wersja w repozytorium jest kanoniczna; zmiany wprowadzaj tutaj.

---

## 1. Punkt wyjścia: jedna wielka pętla (superloop)

Mikrokontroler nie ma systemu operacyjnego. Po włączeniu zasilania wykonuje nasz `main()` i nic więcej. Najprostszy program to: przygotuj sprzęt, a potem w nieskończonej pętli obsługuj po kolei wszystko, co trzeba.

```c
int main(void) {
    hw_init();

    while (1) {
        led_toggle();
        delay_ms(500);              // procesor kręci się w miejscu przez 500 ms

        if (button_pressed())
            uart_send("klik\r\n");

        if (uart_has_byte())
            handle_command(uart_read());
    }
}
```

> [!TIP]
> **Analogia: kucharz z jednym palnikiem.** Kucharz gotuje zupę, smaży kotlet i parzy herbatę, ale na jednym palniku i po kolei. Kiedy przez 10 minut pilnuje zupy, nie słyszy dzwonka do drzwi. Gość czeka, aż zupa będzie gotowa.

### Co tu jest nie tak

1. **Ślepe czekanie.** Przez 500 ms `delay_ms` program nie widzi przycisku ani UART-u. Krótkie naciśnięcie przycisku przepadnie. Drugi bajt z UART-u nadpisze pierwszy w rejestrze odbiorczym; taki błąd nazywa się *overrun*.
2. **Czas reakcji to suma wszystkiego.** Każda nowa rzecz w pętli wydłuża jej obieg. Dodasz rysowanie ekranu trwające 20 ms i wszystko inne reaguje o 20 ms wolniej.
3. **Wszystko jest splecione.** Zmiana jednej czynności wymaga sprawdzenia, czy nie zepsuła czasów pozostałych.
4. **Procesor nigdy nie śpi.** Czekanie to kręcenie się w pętli, więc prąd płynie pełną parą, nawet gdy nic się nie dzieje.

![Superloop kontra RTOS](img/01_superloop_vs_rtos.svg)

Na rysunku u góry: przycisk naciśnięto w trakcie rysowania ekranu. Program zauważy to dopiero wtedy, gdy pętla dojdzie do linijki `if (button_pressed())`, czyli po ~140 ms. Na dole ten sam program na RTOS-ie: przycisk jest ważniejszy, więc dostaje procesor od razu, a rysowanie czeka.

---

## 2. Jak programiści łatają superloop (zanim sięgną po RTOS)

Zanim ktoś napisze lub weźmie gotowy RTOS, superloop zwykle przechodzi trzy etapy. Każdy coś poprawia, ale żaden nie daje naraz szybkiej reakcji i prostego kodu.

### Krok 1: przerwania i flagi

**Przerwanie** to sygnał od sprzętu, który na chwilę odrywa procesor od bieżącej pracy. Procesor zapamiętuje, gdzie był, wykonuje krótką funkcję obsługi (*handler*) i wraca. Przerwanie od UART-u odbierze bajt natychmiast, więc dane nie giną. Pętla główna tylko sprawdza flagę.

```c
volatile bool    rx_flag;
volatile uint8_t rx_byte;

void USART1_IRQHandler(void) {      // procesor skacze tu sam, gdy przyjdzie bajt
    rx_byte = USART1->RDR;          // odczyt czyści flagę „bajt czeka”
    rx_flag = true;
}

// w while(1):
if (rx_flag) { rx_flag = false; handle_command(rx_byte); }
```

`volatile` mówi kompilatorowi: „ta zmienna może się zmienić sama, nie trzymaj jej kopii w rejestrze”.

**Co zostało do zrobienia:** sama obsługa danych (`handle_command`) nadal czeka na swój obieg pętli. Do tego dochodzą wyścigi między przerwaniem a pętlą, czyli dwa kawałki kodu zmieniające te same dane.

### Krok 2: nieblokujące czekanie i maszyny stanów

Zamiast `delay_ms`, licznik czasu: przerwanie **SysTick** co 1 ms zwiększa zmienną `ticks`. Każda czynność sprawdza, czy minął jej czas, i od razu wraca.

```c
volatile uint32_t ticks;            // ticks++ w SysTick_Handler co 1 ms

void led_job(void) {
    static uint32_t last;
    if (ticks - last >= 500) {      // odejmowanie działa też po przepełnieniu licznika
        last += 500;
        led_toggle();
    }
}
```

Kłopot pojawia się przy czynnościach wieloetapowych, np. „wyślij komendę, poczekaj na odpowiedź, a po sekundzie bez odpowiedzi ponów”. Trzeba je ręcznie pociąć na **stany**:

```c
switch (state) {
case SEND: uart_send("AT\r"); t0 = ticks; state = WAIT; break;
case WAIT: if (got_ok())               state = DONE;
           else if (ticks - t0 > 1000) state = SEND;
           break;
case DONE: break;
}
```

To, co naturalnie zapisałbyś w trzech linijkach (`send(); wait(); parse();`), rozpada się na stany i zmienne `static`. Każdy kolejny etap dokłada nowy stan.

### Krok 3: scheduler kooperacyjny

Czynności trafiają do tablicy z okresami, a pętla główna woła te, na które przyszedł czas.

```c
typedef struct { void (*fn)(void); uint32_t period, last; } job_t;

job_t jobs[] = { {led_job, 500}, {button_job, 10}, {uart_job, 1} };

while (1)
    for (int i = 0; i < N_JOBS; i++)
        if (ticks - jobs[i].last >= jobs[i].period) {
            jobs[i].last += jobs[i].period;
            jobs[i].fn();
        }
```

To prawie system operacyjny, ale **kooperacyjny**: każda funkcja musi sama szybko oddać sterowanie. Jedna, która liczy 50 ms, zatrzymuje wszystkie pozostałe. Kod nadal jest pocięty na stany.

> [!IMPORTANT]
> **W naszym kodzie:** dokładnie ten etap był pierwszym programem projektu (commit `14cd200`, `git show 14cd200:app/main.c`). Od rozdziału 03 `main.c` używa już prawdziwych zadań.

**Wniosek:** chcemy pisać `send(); wait_for_reply(); parse();` jak zwykły kod, a czekanie ma nie blokować innych. Do tego każda czynność potrzebuje **własnego stosu i własnej kopii rejestrów procesora**. Tym właśnie jest zadanie w RTOS-ie.

---

## 3. Idea RTOS-a: zadania i scheduler

**Zadanie** (ang. *task*) to zwykła funkcja z własną pętlą `while(1)`. Ma własny stos, czyli miejsce na zmienne lokalne, i własną kopię rejestrów. **Scheduler** (planista) przełącza procesor między zadaniami tak szybko, że wygląda to, jakby działały równolegle.

```c
void led_task(void *arg) {
    while (1) {
        led_toggle();
        os_delay(500);              // zadanie zasypia; procesor robi w tym czasie coś innego
    }
}

void uart_task(void *arg) {
    while (1) {
        uint8_t b = queue_receive(&rx_queue, OS_WAIT_FOREVER);  // śpi do przyjścia bajtu
        handle_command(b);
    }
}

int main(void) {
    hw_init();
    os_task_create(led_task,  NULL, PRIO_LOW);
    os_task_create(uart_task, NULL, PRIO_HIGH);
    os_start();                     // od tej chwili rządzi scheduler, main nigdy nie wraca
}
```

Kod wygląda jak superloop z początku, ale każda czynność ma **własną** pętlę. `os_delay(500)` nie kręci się w miejscu: oznacza zadanie jako „śpiące do konkretnej chwili” i oddaje procesor innym.

> [!TIP]
> **Analogia: kucharz z minutnikami.** Teraz kucharz ma notes i minutniki. Wstawia zupę, nastawia minutnik i od razu przechodzi do kotleta. Gdy zadzwoni dzwonek do drzwi (ważne!), odkłada łopatkę, zapisuje w notesie, gdzie skończył, i idzie otworzyć. Potem patrzy w notes i wraca dokładnie tam, gdzie przerwał. Notes to **TCB i stos zadania**, minutniki to **os_delay**, a decyzja „co teraz robię” to **scheduler**.

### Co jądro wie o zadaniu: TCB

Jądro opisuje każde zadanie strukturą **TCB** (*Task Control Block*), czyli „teczką zadania”:

```c
typedef struct tcb {
    uint32_t   *sp;             // gdzie zadanie zostawiło swój stos — MUSI być pierwszym polem
    uint8_t     prio;           // priorytet
    uint8_t     state;          // gotowe / działa / czeka
    uint32_t    wake_tick;      // kiedy obudzić po os_delay
    struct tcb *next;           // następne zadanie na liście
} tcb_t;
```

`sp` jest pierwsze celowo: kod w asemblerze odczytuje je jedną instrukcją, bez liczenia przesunięć.

### Stany zadania

![Stany zadania](img/01_stany_zadania.svg)

| Stan | Znaczenie | Przykład |
|---|---|---|
| **gotowe** | może działać, czeka na procesor | dioda ma się przełączyć, ale ważniejsze zadanie właśnie liczy |
| **działa** | wykonuje się teraz; zawsze dokładnie jedno | — |
| **czeka** | na czas albo na zdarzenie | `os_delay(500)`, czekanie na bajt z UART-u |
| **zakończone** | funkcja zadania wróciła (`return`) | rzadkie, zwykle zadania mają `while(1)` |

Do stanu „działa” przenosi zadanie **wyłącznie scheduler**. Zadanie samo może tylko przejść do „czeka”: zasnąć albo poczekać na coś.

### Wywłaszczanie i priorytety

Zasada jest jedna: **zawsze działa gotowe zadanie o najwyższym priorytecie**.

Przychodzi bajt z UART-u. Przerwanie wkłada go do kolejki i `uart_task` staje się gotowe. Ma wyższy priorytet niż zadanie, które akurat działa, więc scheduler **od razu** mu je podmienia, nawet w środku obliczeń. To jest **wywłaszczenie** (ang. *preemption*).

Dzięki temu czas reakcji ważnego zadania nie zależy od mniej ważnych. Dodanie wolnego rysowania ekranu z niskim priorytetem nie opóźni obsługi UART-u. Gdy nic nie jest gotowe, działa **zadanie idle**: usypia procesor instrukcją `WFI` (*wait for interrupt*) do najbliższego przerwania.

### Porównanie podejść

| | Superloop | Scheduler kooperacyjny | RTOS z wywłaszczaniem |
|---|---|---|---|
| Czas reakcji | suma całej pętli | najdłuższa funkcja | jedno przełączenie, jeśli zadanie jest najważniejsze |
| Styl kodu | prosty, dopóki mały | maszyny stanów | zwykły kod z czekaniem |
| RAM | jeden stos | jeden stos | osobny stos dla każdego zadania |
| Nowe rodzaje błędów | mało | mało | wyścigi, zakleszczenia, przepełnienie stosu, inwersja priorytetów |

RTOS nie jest za darmo. Każde zadanie zajmuje RAM na stos, przełączenie kosztuje kilkadziesiąt cykli zegara, a wspólne dane trzeba chronić.

---

## 4. Jak to działa w procesorze Cortex-M7 (z lotu ptaka)

Przełączenie zadania to zapisanie rejestrów jednego zadania na **jego** stosie i wczytanie rejestrów drugiego z **jego** stosu. Procesory Cortex-M mają do tego wsparcie sprzętowe, więc cały mechanizm to kilkanaście instrukcji asemblera. Szczegóły są w rozdziale [03](03-przelaczanie-kontekstu.md), tu tylko idea.

### Cztery klocki

| Klocek | Co to jest | Do czego nam służy |
|---|---|---|
| **SysTick** | prosty zegar w rdzeniu | co 1 ms przerwanie (tick): odmierza czas, budzi śpiące zadania |
| **PendSV** | przerwanie, które wywołujemy sami | w nim przełączamy zadania. Ma najniższy priorytet, więc nigdy nie przerywa innej obsługi przerwania w połowie |
| **SVC** | instrukcja „wywołanie systemowe” | raz, do uruchomienia pierwszego zadania |
| **dwa wskaźniki stosu** | MSP i PSP | MSP dla przerwań i jądra, PSP dla zadań. Dzięki temu stos zadania jest „nietknięty” i łatwo go zapisać |

### Co robi sprzęt, a co my

Przy wejściu w przerwanie procesor **sam** odkłada na stos zadania 8 rejestrów: R0–R3, R12, LR, PC i xPSR. Resztę (R4–R11) dokłada nasz kod w PendSV. Połowa pracy jest więc zrobiona automatycznie.

![Przełączenie kontekstu](img/03_przelaczenie_kontekstu.svg)

### Jak wystartować zadanie, które nigdy nie działało

Trik: stos nowego zadania przygotowujemy tak, **jakby to zadanie zostało już kiedyś przerwane**. Pierwszy „powrót z przerwania” skacze wtedy na początek funkcji zadania. Dokładny układ tej ramki jest w [03, rozdz. 3](03-przelaczanie-kontekstu.md#3-stos-nowego-zadania).

> [!WARNING]
> **Pułapka:** pomyłka o jedno słowo w tej ramce kończy się błędem HardFault. To pierwsza rzecz do sprawdzenia w debuggerze, gdy zadanie nie startuje.

---

## 5. Synchronizacja i komunikacja

Skoro zadanie może zostać przerwane **w dowolnej instrukcji**, wspólne dane trzeba chronić.

### Problem: wyścig

```c
volatile uint32_t counter;

void task_a(void *arg) { while (1) counter++; }
void task_b(void *arg) { while (1) counter++; }
```

`counter++` to dla procesora trzy kroki: odczytaj, dodaj 1, zapisz. Jeśli przełączenie wypadnie między odczytem a zapisem, jedno zwiększenie zginie. Taki błąd pojawia się rzadko i losowo, więc bardzo trudno go złapać.

> [!TIP]
> **Analogia:** dwie osoby jednocześnie dopisują się na listę obecności w tej samej kratce. Każda przeczytała „12 osób”, każda wpisała „13”. Ktoś zniknął z listy.

### Narzędzia

![Trzy narzędzia synchronizacji](img/05_narzedzia.svg)

| Mechanizm | Do czego | Przykład w projekcie |
|---|---|---|
| **sekcja krytyczna** | kilka instrukcji, których nic nie może przerwać | zmiana list schedulera |
| **semafor** | sygnał „coś się stało”, zwykle z przerwania do zadania | przycisk naciśnięty, DMA skończyło |
| **mutex** | wyłączny dostęp do zasobu na dłużej | dwa zadania chcą pisać na ten sam UART |
| **kolejka** | przekazanie danych | bajty z UART-u do zadania konsoli |

### Inwersja priorytetów

Klasyczna pułapka przy mutexach. Zadanie **niskie** bierze mutex. Budzi się zadanie **wysokie**, chce ten sam mutex i musi czekać. Wtedy zadanie **średnie**, które mutexu wcale nie potrzebuje, wywłaszcza niskie. Wysokie czeka więc na średnie!

Lekarstwo to **dziedziczenie priorytetu**: na czas trzymania mutexu niskie dostaje priorytet wysokiego, więc średnie nie może mu przeszkodzić. Ten błąd słynnie restartował sondę Mars Pathfinder w 1997 roku. Nasz mutex od początku ma dziedziczenie, a demo w rozdziale [05](05-synchronizacja.md) pokazuje różnicę na żywo: 40 ms zamiast 210 ms.

### Zasada dla przerwań

**Przerwanie nigdy nie może czekać.** Z obsługi przerwania wolno tylko dać sygnał semaforowi albo włożyć coś do kolejki. Branie mutexu czy czekanie w przerwaniu to błąd projektowy.

---

## 6. Plan projektu

Kod dzielimy na warstwy, żeby jądro RTOS-a nie wiedziało nic o płytce. Przejście na inną płytkę (planowo STM32H7S78-DK) to wymiana tylko jednej warstwy.

![Warstwy projektu](img/01_warstwy.svg)

> [!NOTE]
> **Dla dociekliwych:** warstwa `drivers/` doszła w etapie 5. Sterowniki łączą sprzęt (przez `bsp.h`) z obiektami RTOS-a (semafory, mutexy). BSP nie wie nic o RTOS-ie: o zdarzeniach informuje przez tzw. słabe funkcje (*weak callbacks*), które sterownik może nadpisać. Warstwa `net/` doszła w etapie 6: biblioteka lwIP, jej port na nasze jądro i sterownik interfejsu Ethernet. W etapie 7 tak samo doszła `gui/`: biblioteka LVGL i jej port.

### Etapy

- [x] **Bare-metal start:** startup, linker script, zegar 216 MHz, SysTick, dioda LD1, `printf` przez UART z ST-Linka. *(przetestowane na płytce 2026-11-27, [docs/02](02-srodowisko-i-pierwszy-start.md))*
- [x] **Przełączanie kontekstu:** TCB, stosy, PendSV, start pierwszego zadania przez SVC, round-robin dla 2–3 zadań. *(przetestowane na płytce 2026-11-27, [docs/03](03-przelaczanie-kontekstu.md))*
- [x] **Scheduler priorytetowy:** bitmapa gotowych zadań z instrukcją `CLZ`, `os_delay`, lista śpiących, zadanie idle z `WFI`. *(przetestowane na płytce 2026-11-27, [docs/04](04-scheduler-priorytetowy.md))*
- [x] **Synchronizacja:** sekcje krytyczne przez `BASEPRI`, semafory, mutexy z dziedziczeniem priorytetu, kolejki. *(przetestowane na płytce 2026-11-27, [docs/05](05-synchronizacja.md))*
- [x] **Sterowniki pod RTOS-em:** UART z DMA, SDRAM, ekran (LTDC + DMA2D), dotyk. *(przetestowane na płytce 2026-11-27, [docs/06](06-sterowniki.md))*
- [x] **Sieć:** Ethernet (PHY, MAC, deskryptory DMA), stos lwIP na naszym jądrze, DHCP, ping, serwer www. *(przetestowane na płytce 2026-11-28, [docs/07](07-siec.md))*
- [x] **Interfejs graficzny:** LVGL na naszym jądrze, ekran dotykowy z zakładkami, wykresy, zmiana priorytetów w biegu, „oscyloskop” zadań (zapis przełączeń w jądrze). *(przetestowane na płytce 2026-11-28, [docs/08](08-gui.md))*
- [ ] **Dodatki:** MPU, wykrywanie przepełnienia stosu, tickless idle, statystyki obciążenia CPU.

### Narzędzia

Linux, CLion, kompilator `arm-none-eabi-gcc`, OpenOCD do wgrywania i debugowania przez ST-Link, CMake. Szczegóły w [02 — Środowisko i pierwszy start](02-srodowisko-i-pierwszy-start.md).

### Kolejne dokumenty

1. **[02 — Środowisko i pierwszy start](02-srodowisko-i-pierwszy-start.md):** narzędzia, startup, linker script, miganie diodą.
2. **[03 — Przełączanie kontekstu](03-przelaczanie-kontekstu.md):** pierwsze zadania na round-robin.
3. **[04 — Scheduler z priorytetami i czasem](04-scheduler-priorytetowy.md).**
4. **[05 — Synchronizacja](05-synchronizacja.md).**
5. **[06 — Sterowniki pod RTOS-em](06-sterowniki.md):** UART z DMA, SDRAM, DMA2D, dotyk.
6. **[07 — Sieć](07-siec.md):** Ethernet, lwIP, DHCP, serwer www.
7. **[08 — Interfejs graficzny](08-gui.md):** LVGL, dotyk, wykresy, „oscyloskop” zadań.

---

## Sprawdź sam

1. Weź pierwszy program z rozdz. 1 (superloop z `delay_ms(500)`). Ile najdłużej trzeba trzymać przycisk, żeby program go na pewno zauważył?
2. W kroku 2 `ticks - last >= 500` działa też wtedy, gdy `ticks` przekręci się z `0xFFFFFFFF` na 0. Sprawdź to na kartce dla `last = 0xFFFFFF00` i `ticks = 0x00000010`.
3. Wymyśl przykład inwersji priorytetów z życia (kolejka do kasy, jedna łazienka w domu…). Kto jest „niskim”, „średnim” i „wysokim”?

## Słowniczek

Pełny słowniczek jest w [docs/README.md](README.md#słowniczek). Najważniejsze z tego rozdziału:

- **superloop**: program jako jedna pętla `while(1)` obsługująca wszystko po kolei.
- **przerwanie**: sygnał od sprzętu, który na chwilę odrywa procesor od bieżącej pracy.
- **zadanie**: funkcja z własną pętlą i własnym stosem.
- **scheduler**: część RTOS-a, która wybiera, które zadanie ma działać.
- **wywłaszczenie**: odebranie procesora zadaniu, bo ważniejsze ma coś do zrobienia.
- **TCB**: „teczka zadania” w jądrze.

---

[Spis treści](README.md) · następny: [02 — Środowisko i pierwszy start →](02-srodowisko-i-pierwszy-start.md)
