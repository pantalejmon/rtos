# 05 — Synchronizacja

> **W skrócie**
> - Zadania i przerwania muszą się porozumiewać i dzielić zasoby (UART, ekran, wspólne zmienne) tak, żeby nic się nie popsuło.
> - Do tego RTOS daje trzy narzędzia: **semafor** (sygnał „coś się stało”), **mutex** (klucz do zasobu) i **kolejkę** (skrzynka na dane).
> - Każde z nich pozwala zadaniu **czekać bez marnowania procesora**, także z limitem czasu.
> - Na płytce: UART już nie gubi bajtów, przycisk budzi zadanie przez semafor, a na pulpicie widać klasyczny błąd zwany inwersją priorytetów i jego lekarstwo (40 ms zamiast 210 ms czekania).

**Czego się nauczysz:** sekcje krytyczne i strefy priorytetów przerwań (BASEPRI), czekanie na obiekt z limitem czasu, jak działają semafor, mutex i kolejka, czym jest inwersja priorytetów i jak ją leczy dziedziczenie priorytetu.

**Potrzebujesz:** [04](04-scheduler-priorytetowy.md) (priorytety, usypianie, lista śpiących).

---

## 1. Problem: wspólne rzeczy

Od etapu 2 zadanie może zostać przerwane w **dowolnej** instrukcji. Kłopot zaczyna się, gdy dwa zadania, albo zadanie i przerwanie, korzystają z tej samej rzeczy:

- dwa zadania wypisują tekst przez `printf`, więc linie mieszają się albo psuje się bufor biblioteki,
- przerwanie dopisuje do listy w chwili, gdy zadanie ją przegląda, więc lista się rwie,
- przerwanie odbiera bajt, a zadanie ma go obsłużyć. Jak mu go przekazać i jak je obudzić?

![Trzy narzędzia synchronizacji](img/05_narzedzia.svg)

| Narzędzie | Analogia | Kiedy | W demie |
|---|---|---|---|
| **sekcja krytyczna** | „nie przeszkadzać” na kilka sekund | kilka instrukcji, których nic nie może przerwać | wnętrze jądra |
| **semafor** | licznik żetonów | „coś się wydarzyło”, zwykle z przerwania do zadania | przycisk, koniec DMA |
| **mutex** | klucz do łazienki | wyłączny dostęp do zasobu na dłużej | UART i ekran (`con_mutex`) |
| **kolejka** | taśma w sklepie | przekazanie danych | bajty z UART-u |

## 2. Co doszło w repozytorium

| Plik | Zawartość |
|---|---|
| `port/cortex-m7/include/port_config.h` | granica przerwań, które mogą wołać API RTOS-a |
| `port/cortex-m7/include/port.h` | sekcja krytyczna przez BASEPRI, `port_in_isr()` |
| `kernel/include/os.h` | `os_sem_t`, `os_mutex_t`, `os_queue_t`, wyniki `OS_OK` / `OS_TIMEOUT` / `OS_ERROR` |
| `kernel/src/task.c` | kolejki czekających, usypianie z limitem czasu, zmiana priorytetu w locie |
| `kernel/src/sync.c` | semafor, mutex, kolejka |
| `bsp/…/bsp.c` | przerwanie odbioru UART, przycisk B1 (EXTI11) |
| `app/main.c` | konsola z komendami, przycisk, scenariusz inwersji, pulpit |

## 3. Sekcja krytyczna i dwie strefy przerwań

**Sekcja krytyczna** to fragment kodu, w którym nikt nie może przeszkodzić: na chwilę blokujemy przerwania. Do etapu 3 blokowaliśmy **wszystkie** (rejestr PRIMASK). To bezpieczne, ale opóźnia też przerwania, które z RTOS-em nie mają nic wspólnego, np. szybkie sterowanie silnikiem.

Od tego etapu używamy rejestru **BASEPRI**, który blokuje tylko przerwania **mniej pilne niż podana granica**. Priorytety przerwań dzielą się więc na dwie strefy:

![Strefy priorytetów przerwań](img/05_basepri.svg)

> [!WARNING]
> **Uwaga na kierunek!** W przerwaniach (NVIC) **mniejsza** liczba oznacza pilniejsze przerwanie: 0 jest najważniejsze. Przy zadaniach RTOS-a jest odwrotnie: większa liczba oznacza ważniejsze zadanie. To dwa różne systemy numeracji.

- **Strefa 0–4, „poza RTOS-em”:** jądro nigdy ich nie blokuje, ale **nie wolno** im wołać żadnej funkcji `os_*`.
- **Strefa 5–15, „z RTOS-em”:** w sekcji krytycznej czekają. Wolno im wołać `os_sem_give()` i `os_queue_send_isr()`.

```c
uint32_t s = port_enter_critical();     // BASEPRI = 0x50: przerwania 5–15 czekają
… kilka instrukcji, np. zmiana listy …
port_exit_critical(s);                  // przywróć — sekcje mogą się zagnieżdżać
```

> [!WARNING]
> **Pułapka nr 1:** po resecie **każde** przerwanie ma priorytet 0, czyli jest w strefie „poza RTOS-em”. Jeśli takie przerwanie zawoła `os_sem_give`, może wejść w środek zmiany list jądra. Efekt: rzadki, losowy HardFault. Dlatego w `main()` każde przerwanie, które rozmawia z RTOS-em, dostaje priorytet jawnie:
> ```c
> console_init(PORT_MAX_SYSCALL_PRIO);            // UART i DMA: 5
> bsp_button_irq_enable(PORT_MAX_SYSCALL_PRIO + 1); // przycisk: 6
> ```

> [!NOTE]
> **Dla dociekliwych:** SysTick też potrzebuje sekcji krytycznej. Ma najniższy priorytet (15), więc przerwanie UART (5) może go przerwać w połowie budzenia zadań. Dlatego `os_sched_tick()` działa w `port_enter_critical()`. A `cpsid i`/`cpsie i` wokół zapisu BASEPRI to obejście błędu rdzenia r0p1 (errata 837070), opisanego w [03](03-przelaczanie-kontekstu.md).

## 4. Czekanie: na obiekt i na czas jednocześnie

Zadanie może czekać na dwie rzeczy naraz: na obiekt (semafor, mutex, kolejka) **i** na upływ czasu („czekaj na przycisk najwyżej 5 sekund”). TCB dostało do tego drugie pole listy:

```
                 next (kolejka obiektu, posortowana po priorytecie)
button_sem.waiters → przycisk(4) → NULL

                 sleep_next (lista śpiących, posortowana po czasie)
sleep_head → led (1500) → przycisk (1630) → niski (2500) → NULL
                          └─ to samo zadanie: czeka na semafor z limitem czasu
```

Kto pierwszy, ten budzi:

- **obiekt** (np. `os_sem_give`) zdejmuje zadanie z obu list, wynik: `OS_OK`,
- **SysTick** (minął czas) też zdejmuje je z obu list, wynik: `OS_TIMEOUT`.

Kolejka czekających jest **posortowana po priorytecie**, więc obiekt zawsze budzi najważniejsze z czekających zadań. Przy równych priorytetach budzi to, które czeka dłużej.

| Parametr `timeout` | Znaczenie |
|---|---|
| `0` | nie czekaj: spróbuj i od razu wróć |
| `OS_WAIT_FOREVER` | czekaj bez limitu |
| liczba | czekaj najwyżej tyle ticków (ms) |

### Jeden wzór dla wszystkich obiektów

```c
for (;;) {
    c = port_enter_critical();
    if (zasób dostępny)  { weź; port_exit_critical(c); return OS_OK; }
    if (czas minął)      { port_exit_critical(c); return OS_TIMEOUT; }
    os_sched_block(&obiekt->waiters, pozostały_czas);   // zgłasza przełączenie
    port_exit_critical(c);                               // ← tu zadanie zasypia
    if (obudził nas limit czasu) return OS_TIMEOUT;
    // obudził nas obiekt — spróbuj jeszcze raz
}
```

Najciekawszy moment to `port_exit_critical()`. Przełączenie zgłoszone wewnątrz sekcji czekało, bo BASEPRI blokował PendSV. W chwili wyjścia z sekcji PendSV od razu się wykonuje i przełącza na inne zadanie. Z `port_exit_critical()` wracamy dopiero po obudzeniu, czasem po kilku sekundach.

Druga próba (pętla) jest potrzebna, bo między obudzeniem a dostaniem procesora zasób mogło zabrać ważniejsze zadanie.

## 5. Semafor: przycisk

```c
void bsp_button_callback(void) {          // w przerwaniu od przycisku
    os_sem_give(&button_sem);             // „ktoś nacisnął” — i tyle
}

static void button_task(void *arg) {
    for (;;) {
        os_sem_take(&button_sem, OS_WAIT_FOREVER);   // śpi, nie zużywa procesora
        … cała obsługa: licznik, printf, opóźnienia …
    }
}
```

> [!TIP]
> **Analogia: licznik żetonów.** `give` dokłada żeton, `take` zabiera. Gdy żetonów nie ma, `take` czeka, aż ktoś doda. Przerwanie tylko wrzuca żeton (to trwa mikrosekundy), a całą robotę wykonuje zadanie w swoim tempie.

To ta sama flaga co w kroku 1 rozdziału [01](01-od-petli-do-rtosa.md), ale zadanie nie sprawdza jej w kółko, tylko śpi, dopóki przerwanie go nie obudzi.

Semafor **zlicza**. Gdy styk przycisku drga i daje 5 przerwań, licznik dojdzie do 5. Zadanie odczekuje 30 ms i „zjada” nadmiarowe żetony: `while (os_sem_take(&s, 0) == OS_OK) drgania++`. Na F746G-DISCO licznik drgań zostaje na 0, bo przycisk ma na płytce filtr RC.

## 6. Kolejka: bajty z UART-u

```c
void bsp_console_rx_callback(uint8_t byte) {        // przerwanie UART, co ~87 µs
    if (os_queue_send_isr(&rx_queue, &byte) != OS_OK)
        rx_dropped++;                                // pełna — przerwanie nie może czekać
}

static void console_task(void *arg) {
    for (;;) {
        os_queue_receive(&rx_queue, &b, OS_WAIT_FOREVER);   // śpi, dopóki nic nie przyszło
        …składanie linii, echo, komendy…
    }
}
```

> [!TIP]
> **Analogia: taśma przy kasie.** Klient (przerwanie) kładzie towary na taśmę, kasjer (zadanie) zdejmuje je w tej samej kolejności. Gdy taśma jest pusta, kasjer czeka. Gdy jest pełna, klient czeka, a przerwanie czekać nie może, więc bajt przepada (licznik `zgubione`).

> [!IMPORTANT]
> **W naszym kodzie:** w etapie 4 ten kod był w `app/main.c`. Od etapu 5 kolejka odbioru i callback przerwania są w sterowniku `drivers/console.c`, a zadanie woła `console_getc()` ([06](06-sterowniki.md)).

Kolejka to bufor kołowy: wskaźnik czytania, wskaźnik pisania i licznik. Do tego dwie kolejki czekających: `readers` (pusta, czekamy na dane) i `writers` (pełna, czekamy na miejsce). Elementy są **kopiowane**, więc nadawca może od razu użyć swojej zmiennej ponownie.

Efekt: wklejenie długiego tekstu do terminala nie gubi znaków. W etapie 1 ginął już drugi bajt.

## 7. Mutex i inwersja priorytetów

> [!TIP]
> **Analogia: klucz do łazienki.** Jest jeden klucz. Kto go weźmie, ten korzysta; reszta czeka przy drzwiach. Oddać klucz może tylko ten, kto go wziął (mutex ma **właściciela**, semafor nie ma).

### Scenariusz z dema

W każdej sekundzie, w 500 ms, rozgrywa się klasyczna sytuacja:

1. **niski** (priorytet 1) bierze mutex i ma pracę na 50 ms,
2. po 10 ms budzi się **wysoki** (priorytet 5) i chce ten sam mutex, więc czeka,
3. po kolejnych 10 ms budzi się **średni** (priorytet 3) i liczy 200 ms. Mutexu w ogóle nie potrzebuje, ale ma wyższy priorytet niż niski, więc go wywłaszcza.

![Inwersja priorytetów](img/05_inwersja.svg)

**Bez dziedziczenia** wysoki czeka, aż średni skończy liczyć, choć średni z mutexem nie ma nic wspólnego. Czas czekania najważniejszego zadania zależy od mniej ważnego. W systemie czasu rzeczywistego to poważny błąd: właśnie on w 1997 roku restartował sondę Mars Pathfinder.

### Lekarstwo: dziedziczenie priorytetu

```c
os_sched_block(&m->waiters, left);                    // wysoki zasypia w kolejce mutexu
if (m->owner->prio < self->prio)
    os_sched_set_prio(m->owner, self->prio);          // niski dostaje priorytet 5
```

Teraz średni (3) nie może wywłaszczyć niskiego, który ma chwilowo priorytet 5. Niski kończy pracę, a w `unlock`:

```c
os_sched_wake_one(&m->waiters);                       // budzi wysokiego
os_sched_set_prio(self, inherited_prio(self));        // niski wraca do 1 → przełączenie na wysokiego
```

| Ustawienie w `os_config.h` | Wysoki czekał na mutex |
|---|---|
| `OS_MUTEX_PRIO_INHERITANCE 1` | **40 ms**: tyle, ile niski jeszcze trzymał mutex |
| `OS_MUTEX_PRIO_INHERITANCE 0` | **210 ms**: aż średni skończy liczyć |

> [!NOTE]
> **Dla dociekliwych: dlaczego 210, a nie 250 ms?** `busy_ms()` liczy czas zegara, a nie czas procesora. Niski „pracuje” do 550 ms zegara. Kiedy po 720 ms dostaje procesor z powrotem, jego 50 ms już minęło, więc od razu oddaje mutex. Wysoki czeka od 510 do 720 ms.

> [!NOTE]
> **Dla dociekliwych: co robi `os_sched_set_prio()`.** Zmiana priorytetu musi przestawić zadanie w kolejce, w której akurat jest. Działające zadanie idzie na **początek** kolejki nowego priorytetu (niezmiennik z [04](04-scheduler-priorytetowy.md)). Gotowe idzie na koniec. Czekające na obiekt jest przestawiane w kolejce obiektu, bo ta jest posortowana po priorytecie. TCB ma też `base_prio`, czyli priorytet nadany przy tworzeniu, i listę trzymanych mutexów `held`: po oddaniu jednego mutexu zadanie może wciąż mieć podniesiony priorytet przez inny.

### Ograniczenia naszego mutexu

- **Nie jest rekurencyjny.** Drugi `lock` w tym samym zadaniu zwraca `OS_ERROR`, zamiast się zawiesić.
- **Dziedziczenie jest jednopoziomowe.** Jeśli właściciel mutexu A sam czeka na mutex B, właściciel B nie dostaje podniesionego priorytetu. W praktyce lepiej nie zagnieżdżać mutexów.
- **Tylko z zadań.** Z przerwania `os_mutex_lock` zwraca `OS_ERROR`, bo przerwanie nie może czekać.

## 8. Konsola na UART, pulpit na ekranie

Od tego etapu ekran i UART mają różne role:

- **Ekran** to pulpit. Rysuje go tylko zadanie `top`, co sekundę.
- **UART** to interaktywna konsola. Zadanie `konsola` odsyła echo wpisywanych znaków i obsługuje komendy:

| Komenda | Co robi |
|---|---|
| `help` | lista komend |
| `top` | pulpit na UART, ta sama migawka, co na ekranie |
| `reset` | zeruje maksymalny czas czekania w inwersji |
| inna linia | `odebrano N znakow: "…"`, czyli test, czy nic nie ginie |

Wszystko, co pisze na UART lub ekran, robi to pod mutexem `con_mutex`. Gdy `konsola` wypisuje pulpit przez UART (~40 ms), a `top` (priorytet 6) chce w tym czasie odświeżyć ekran, `konsola` (4) dziedziczy priorytet 6. To drugi, mimowolny przykład dziedziczenia w demie.

```
=== rtos - etap 4: synchronizacja ===               t = 4 s
zadanie    prio  stan       CPU  stos [B]  uruchomien
top           6  dziala    0.2%   700/2048          5
wysoki        5  spi       0.0%   132/1024          9
konsola       4  czeka     0.0%   212/2048          1
przycisk      4  czeka     0.0%   108/2048          1
sredni        3  spi      19.9%   100/1024          5
led           2  spi       0.0%    92/1024          8
niski         1  spi       4.9%   100/1024         13
idle          0  gotowe   74.7%    68/512          11
przelaczen/s: 12   spoznienie top: 0 ms

inwersja priorytetow (dziedziczenie: wlaczone)
  wysoki czekal na mutex: 40 ms (max 40 ms)
uart: odebrano 0 B, zgubione: kolejka 0, sprzet 0
przycisk: 0 nacisniec (drgania styku: 0 przerwan)
```

Kolumna **stan** rozróżnia dwa rodzaje czekania: `spi` (czeka tylko na czas, `os_delay`) i `czeka` (na obiekt: `konsola` na kolejkę, `przycisk` na semafor).

---

## Sprawdź sam

1. **Inwersja na płytce.** Ustaw `OS_MUTEX_PRIO_INHERITANCE 0` w `os_config.h`, wgraj i obserwuj pulpit. Potem zmień `INV_MID_BUSY_MS` w `main.c` i sprawdź, że czas czekania wysokiego rośnie razem z nim.
2. **Za mała kolejka.** Zmień bufor odbioru na 4 bajty i obniż priorytet `konsola` do 1, poniżej `sredni`. Wklej do terminala długi tekst w chwili, gdy `sredni` liczy. Licznik „zgubione: kolejka” wzrośnie.
3. **Przerwanie w złej strefie.** Daj przerwaniu UART priorytet 0 i wklejaj długie teksty. Prędzej czy później listy jądra się zepsują: HardFault albo zawieszenie. Taki błąd jest rzadki i losowy, dlatego tak trudno go znaleźć.
4. **Limit czasu.** Przerób `button_task`, żeby czekał na semafor najwyżej 5 s (`os_sem_take(&button_sem, 5000)`), a przy `OS_TIMEOUT` wypisywał „nikt nie naciska”.

## Słowniczek

- **sekcja krytyczna**: kilka instrukcji, których nic nie może przerwać.
- **BASEPRI**: rejestr „blokuj przerwania słabsze niż X”.
- **semafor**: licznik żetonów; sygnał „coś się stało”.
- **mutex**: klucz do zasobu; ma właściciela.
- **kolejka**: skrzynka na kopie danych, w kolejności przyjścia.
- **timeout**: limit czasu czekania.
- **inwersja priorytetów**: ważne zadanie czeka przez mniej ważne.
- **dziedziczenie priorytetu**: właściciel mutexu chwilowo dostaje priorytet czekającego.

Pełny słowniczek: [docs/README.md](README.md#słowniczek).

---

[← 04 — Scheduler z priorytetami](04-scheduler-priorytetowy.md) · [Spis treści](README.md) · [06 — Sterowniki pod RTOS-em →](06-sterowniki.md)
