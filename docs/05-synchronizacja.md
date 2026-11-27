# 05 — Synchronizacja

Ten dokument opisuje etap 4 z planu: sekcje krytyczne przez `BASEPRI`, czekanie z limitem czasu, semafory, mutexy z dziedziczeniem priorytetu i kolejki. Teoria jest w [01, „Synchronizacja i komunikacja”](01-od-petli-do-rtosa.md#synchronizacja-i-komunikacja). Tutaj opisujemy implementację i demo, które pokazuje każdy mechanizm na płytce.

Od tego etapu dwa stare problemy są rozwiązane:

- **UART nie gubi bajtów.** W etapie 1 drugi znak `Hi` przepadał. Teraz każdy bajt zabiera przerwanie i wkłada do kolejki. Linia 65 znaków dociera w całości.
- **`printf` z wielu zadań.** Mutex pilnuje, żeby naraz pisało jedno zadanie.

## 1. Co doszło w repozytorium

| Plik | Zawartość |
|---|---|
| `port/cortex-m7/include/port_config.h` | `PORT_MAX_SYSCALL_BASEPRI`: granica przerwań, które mogą wołać API RTOS-a |
| `port/cortex-m7/include/port.h` | sekcja krytyczna przez `BASEPRI`, `port_in_isr()` |
| `port/cortex-m7/context_switch.S` | PendSV: `BASEPRI` zamiast `cpsid i` |
| `kernel/include/os.h` | `os_sem_t`, `os_mutex_t`, `os_queue_t`, `OS_OK` / `OS_TIMEOUT` / `OS_ERROR`, nowe pola TCB |
| `kernel/src/task.c` | kolejki czekających, `os_sched_block`, `os_sched_wake_one`, `os_sched_set_prio` |
| `kernel/src/sync.c` | semafor, mutex, kolejka |
| `bsp/…/bsp.c` | przerwanie odbioru USART1, przycisk B1 (EXTI11), słabe callbacki |
| `app/main.c` | demo: konsola z komendami, przycisk, inwersja priorytetów, pulpit na ekranie |

## 2. Sekcja krytyczna przez BASEPRI

Do etapu 3 sekcja krytyczna wyłączała **wszystkie** przerwania (`PRIMASK`). To bezpieczne, ale opóźnia także przerwania, które z jądrem nie mają nic wspólnego, np. szybką pętlę regulacji silnika.

`BASEPRI` maskuje tylko przerwania o priorytecie liczbowo **większym lub równym** wpisanej wartości, czyli mniej pilne. Dzielimy więc priorytety NVIC na dwie strefy:

```
priorytet NVIC (F746: 0–15, mniejszy = pilniejszy)

 0 ─┐  strefa „poza RTOS-em”: nigdy nie maskowane przez jądro,
 …  │  ale NIE WOLNO im wołać żadnej funkcji os_*
 4 ─┘
 5 ─┐  ◄── PORT_MAX_SYSCALL_PRIO (BASEPRI = 0x50)
 …  │  strefa „z RTOS-em”: maskowane w sekcjach krytycznych,
15 ─┘  wolno im wołać os_sem_give, os_queue_send_isr
       (tu są też SysTick i PendSV)
```

```c
static inline uint32_t port_enter_critical(void) {
    uint32_t old = __get_BASEPRI();
    __asm volatile("cpsid i; msr basepri, %0; dsb; isb; cpsie i" :: "r"(0x50) : "memory");
    return old;                      // exit przywraca starą wartość → sekcje mogą się zagnieżdżać
}
```

`cpsid i` / `cpsie i` wokół zapisu to obejście erraty 837070 rdzenia Cortex-M7 r0p1, który jest w F746. Według niej nowa wartość BASEPRI może zacząć działać o jedną instrukcję za późno.

PendSV też przeszedł na BASEPRI wokół `os_pick_next()`. Wartość 0x50 dociera tam przez `port_config.h`: same `#define`, bez typów C, więc może go dołączyć asembler.

Najczęstszy błąd: przerwanie z priorytetem 0 (domyślnym po resecie!) woła `os_sem_give`. Sekcja krytyczna go nie zatrzyma, więc przerwanie może wejść w środek zmiany list jądra. Dlatego w `main()` każde takie przerwanie dostaje priorytet jawnie:

```c
bsp_console_rx_irq_enable(PORT_MAX_SYSCALL_PRIO);       // 5 na F746
bsp_button_irq_enable(PORT_MAX_SYSCALL_PRIO + 1u);      // 6
```

Druga konsekwencja: **SysTick też potrzebuje sekcji krytycznej**. Ma najniższy priorytet, więc przerwanie UART (5) może go przerwać w połowie budzenia zadań. Dlatego `os_sched_tick()` działa teraz w `port_enter_critical()`.

## 3. Czekanie: kolejki obiektów i limit czasu

Zadanie może czekać na dwie rzeczy naraz: na obiekt (semafor, mutex, kolejka) i na upływ czasu. TCB dostało do tego drugie pole listy:

```
                 next (kolejka obiektu, posortowana po priorytecie)
button_sem.waiters → przycisk(4) → NULL

                 sleep_next (lista śpiących, posortowana po czasie)
sleep_head → led (1500) → przycisk (1630) → niski (2500) → NULL
                          └─ to samo zadanie: czeka na semafor z limitem czasu
```

Kto pierwszy, ten budzi:

- **obiekt** (`os_sem_give`) → `os_sched_wake_one()` zdejmuje zadanie z obu list, `wait_result = OS_OK`,
- **SysTick** (minął czas) → `wake_task(…, OS_TIMEOUT)` też zdejmuje je z obu.

Kolejka czekających jest **posortowana po priorytecie**, więc obiekt zawsze budzi najważniejsze czekające zadanie. Przy równych priorytetach budzi to, które czeka dłużej.

### Jeden wzór dla wszystkich obiektów

```c
for (;;) {
    c = port_enter_critical();
    if (zasób dostępny)     { weź; port_exit_critical(c); return OS_OK; }
    if (czas minął)         { port_exit_critical(c); return OS_TIMEOUT; }
    os_sched_block(&obiekt->waiters, pozostały_czas);   // zgłasza PendSV
    port_exit_critical(c);                               // ← tu przełączenie, śpimy
    if (os_current_tcb->wait_result == OS_TIMEOUT) return OS_TIMEOUT;
    // obudził nas obiekt — spróbuj jeszcze raz
}
```

Najważniejszy moment jest w `port_exit_critical()`. PendSV był zgłoszony wewnątrz sekcji, ale BASEPRI go maskował. W chwili obniżenia BASEPRI PendSV od razu się wykonuje i przełącza na inne zadanie. Wracamy z `port_exit_critical()` dopiero po obudzeniu, czasem po kilku sekundach.

Druga próba (pętla) jest potrzebna, bo między obudzeniem a dostaniem procesora zasób mogło zabrać zadanie ważniejsze. Strona oddająca (`give`, `unlock`, `send`) tylko zwalnia zasób i budzi czekającego.

## 4. Semafor: przycisk

```c
void bsp_button_callback(void) {          // w przerwaniu EXTI
    os_sem_give(&button_sem);
}

static void button_task(void *arg) {
    for (;;) {
        os_sem_take(&button_sem, OS_WAIT_FOREVER);   // śpi, nie zużywa CPU
        …
    }
}
```

To flaga z kroku 1 dokumentu 01, ale zadanie nie sprawdza jej w kółko, tylko śpi. Przerwanie robi minimum, a cała obsługa (`printf`, opóźnienia) jest w zadaniu.

Semafor **zlicza**, więc gdy styk przycisku drga i daje 5 przerwań, licznik dojdzie do 5. Zadanie odczekuje 30 ms i zjada nadmiarowe sygnały: `while (os_sem_take(&s, 0) == OS_OK) bounces++`. Na F746G-DISCO licznik drgań zostaje na 0, bo przycisk B1 ma na płytce filtr RC.

## 5. Kolejka: bajty z UART-u

```c
void bsp_console_rx_callback(uint8_t byte) {         // w przerwaniu USART1, co ~87 µs przy 115200
    if (os_queue_send_isr(&rx_queue, &byte) != OS_OK)
        rx_dropped++;                                 // pełna — przerwanie nie może czekać
}

static void console_task(void *arg) {
    for (;;) {
        os_queue_receive(&rx_queue, &b, OS_WAIT_FOREVER);
        …składanie linii, echo, komendy…
    }
}
```

Kolejka to bufor kołowy (`read_idx`, `write_idx`, `count`) i dwie kolejki czekających: `readers` (pusta, czekamy na dane) i `writers` (pełna, czekamy na miejsce). Elementy są **kopiowane** (`memcpy`), więc nadawca może od razu użyć swojej zmiennej ponownie.

Bufor 128 B wystarcza z zapasem. Zadanie `konsola` ma priorytet 4, więc odbiera bajty na bieżąco. Wklejenie długiego tekstu do terminala nie gubi znaków: pulpit pokazuje `zgubione: kolejka 0, sprzet 0`.

## 6. Mutex i inwersja priorytetów

### Scenariusz z demo

```
ms od początku sekundy:  500      510  520                          720  750
niski  (1)  lock ███████████░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░███ unlock
wysoki (5)                 ↓ lock… czeka………………………………………………………………………………………┘ dostaje
sredni (3)                      ████████████████████████████████████
                                  200 ms liczenia, mutexu w ogóle nie używa
```

Bez dziedziczenia `wysoki` czeka, aż `sredni` skończy, choć `sredni` z mutexem nie ma nic wspólnego. Czas czekania najważniejszego zadania zależy od zadania o średnim priorytecie. W systemie czasu rzeczywistego to błąd i właśnie on restartował Mars Pathfindera.

### Dziedziczenie priorytetu

```c
os_sched_block(&m->waiters, left);                    // wysoki zasypia w kolejce mutexu
if (m->owner->prio < self->prio)
    os_sched_set_prio(m->owner, self->prio);          // niski dostaje priorytet 5
```

Teraz `sredni` (3) nie może wywłaszczyć `niski` (5). `niski` kończy pracę, a w `unlock`:

```c
os_sched_wake_one(&m->waiters);                       // budzi wysoki
os_sched_set_prio(self, inherited_prio(self));        // niski wraca do 1 → PendSV → wysoki rusza
```

`inherited_prio()` przegląda wszystkie mutexy, które zadanie dalej trzyma (lista `held` w TCB). Jeśli na któryś czeka ktoś ważny, priorytet zostaje podniesiony. Dlatego TCB ma też `base_prio`, czyli priorytet nadany przy tworzeniu.

`os_sched_set_prio()` musi przestawić zadanie w kolejce, w której akurat jest:

| Stan zadania | Co robi |
|---|---|
| RUNNING | wyjmuje z `ready[stary]`, wstawia na **początek** `ready[nowy]` (niezmiennik z docs/04), PendSV |
| READY | wyjmuje z `ready[stary]`, wstawia na koniec `ready[nowy]` |
| BLOCKED na obiekcie | przestawia w kolejce obiektu (jest posortowana po priorytecie) |

### Wynik

| | `wysoki` czekał na mutex |
|---|---|
| `OS_MUTEX_PRIO_INHERITANCE 1` (płytka i QEMU) | **40 ms**: tyle, ile `niski` jeszcze trzymał mutex |
| `OS_MUTEX_PRIO_INHERITANCE 0` (QEMU) | **210 ms**: aż `sredni` skończy liczyć |

Dlaczego 210, a nie 250 ms: `busy_ms()` liczy czas zegara (`os_ticks`), a nie czas procesora. `niski` „pracuje” do 550 ms zegara. Kiedy po 720 ms dostaje procesor z powrotem, jego 50 ms już minęło i od razu oddaje mutex.

### Ograniczenia naszego mutexu

- **Nie jest rekurencyjny.** Drugi `lock` w tym samym zadaniu zwraca `OS_ERROR` zamiast się zakleszczyć.
- **Dziedziczenie jest jednopoziomowe.** Jeśli właściciel mutexu A sam czeka na mutex B, właściciel B nie dostaje podniesionego priorytetu. Pełne, łańcuchowe dziedziczenie wymaga przejścia całego łańcucha. To dobre ćwiczenie, ale w praktyce lepiej nie zagnieżdżać mutexów.
- **Tylko z zadań.** Z przerwania `os_mutex_lock` zwraca `OS_ERROR`, bo przerwanie nie ma priorytetu zadania, które mogłoby dziedziczyć, ani nie może czekać.

## 7. Konsola na UART, pulpit na ekranie

Od tego etapu ekran i UART mają różne role:

- **Ekran** to pulpit. Rysuje go tylko zadanie `top`, przez `lcd_console_write()`. Kopiowanie `printf` na ekran jest wyłączone (`lcd_console_mirror(false)`).
- **UART** to interaktywna konsola. Zadanie `konsola` odsyła echo wpisywanych znaków i obsługuje komendy:

| Komenda | Co robi |
|---|---|
| `help` | lista komend |
| `top` | pulpit na UART: ta sama migawka, co na ekranie |
| `reset` | zeruje maksymalny czas czekania w inwersji |
| inna linia | `odebrano N znakow: "…"`, test, czy nic nie ginie |

Wszystko, co pisze na UART lub ekran, robi to pod mutexem `con_mutex`. Ten sam mutex chroni migawkę statystyk, którą `top` zapisuje, a `konsola` czyta przy komendzie `top`. Gdy `konsola` wypisuje pulpit przez UART (~40 ms), a `top` (6) chce w tym czasie odświeżyć ekran, `konsola` (4) dziedziczy priorytet 6. To drugi, mimowolny przykład dziedziczenia w demie.

Pulpit z płytki:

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
  ostatnia linia: ""
przycisk: 0 nacisniec (drgania styku: 0 przerwan)
```

Nowa kolumna **stan** rozróżnia dwa rodzaje czekania: `spi` (`os_delay`, tylko lista śpiących) i `czeka` (na obiekt: `konsola` na kolejkę, `przycisk` na semafor). `top` zużywa teraz 0,2% zamiast 3,3%, bo nie wysyła tabeli przez UART co sekundę, tylko rysuje ją w RAM-ie ekranu.

> **Uwaga przy testach:** port `/dev/ttyACM0` może czytać tylko jeden program naraz. Jeśli konsola szeregowa w CLion jest otwarta, a w drugim terminalu działa `cat` albo `picocom`, oba dzielą się bajtami i każdy widzi tekst z dziurami.

## 8. Ćwiczenia

1. **Inwersja na płytce.** Ustaw `OS_MUTEX_PRIO_INHERITANCE 0` w `os_config.h`, wgraj i obserwuj pulpit. Potem zmień `INV_MID_BUSY_MS` i sprawdź, że czas czekania `wysoki` rośnie razem z nim.
2. **Kolejka za mała.** Zmień `rx_buf` na 4 bajty i obniż priorytet `konsola` do 1, poniżej `sredni`. Wklej do terminala długi tekst w chwili, gdy `sredni` liczy: licznik `zgubione: kolejka` wzrośnie.
3. **Przerwanie w złej strefie.** Daj przerwaniu UART priorytet 0 (`bsp_console_rx_irq_enable(0)`) i wklejaj długie teksty. Prędzej czy później listy jądra się zepsują: HardFault albo zawieszenie. Taki błąd jest rzadki i losowy, dlatego tak trudno go znaleźć.
4. **Limit czasu.** Przerób `button_task` tak, żeby czekał na semafor najwyżej 5 s (`os_sem_take(&button_sem, 5000)`), a przy `OS_TIMEOUT` wypisywał „nikt nie naciska”.

## 9. Co dalej: etap 5

Sterowniki pod RTOS-em, czyli połączenie przerwań, DMA i obiektów z tego etapu:

- **UART z DMA.** Zadanie zleca wysłanie bufora i czeka na semafor, który daje przerwanie „DMA skończyło”. `printf` przestanie zjadać procesor na czekanie na każdy znak (3,3% w etapie 3).
- **SDRAM** przez FMC, a potem pełny kolor na ekranie i **DMA2D**.
- **Dotyk** (FT5336 po I2C): przerwanie od kontrolera dotyku, semafor, zadanie czyta współrzędne.
