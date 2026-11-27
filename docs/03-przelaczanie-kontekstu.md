# 03 — Przełączanie kontekstu

> **W skrócie**
> - Procesor ma jeden komplet rejestrów. Żeby „naraz” działało kilka zadań, trzeba co chwilę odłożyć rejestry jednego zadania na **jego** stos i wczytać rejestry drugiego z **jego** stosu.
> - Robi to krótka procedura w asemblerze (`PendSV_Handler`). Połowę pracy wykonuje za nas sprzęt.
> - Pierwsze zadanie startuje sztuczką: przygotowujemy mu stos tak, jakby kiedyś zostało przerwane.
> - Efekt na płytce: dwa zadania, które same nigdy nie oddają procesora, dostają go po równo.

**Czego się nauczysz:** czym jest kontekst i stos zadania, jak wygląda ramka na stosie, jak działa PendSV i SVC, jak startuje pierwsze zadanie i jak to wszystko debugować.

**Potrzebujesz:** [01](01-od-petli-do-rtosa.md) (idea zadań), [02](02-srodowisko-i-pierwszy-start.md) (przerwania, SysTick).

---

## 1. Kontekst, czyli co trzeba zapamiętać

Funkcja w trakcie działania trzyma swój stan w **rejestrach procesora**: R0–R12 (liczby, wskaźniki), SP (wskaźnik stosu), LR (adres powrotu), PC (która instrukcja teraz) i xPSR (flagi, np. „wynik był zerem”). Do tego zmienne lokalne na **stosie**.

Ten komplet to **kontekst** zadania. Jeśli go zapiszemy, a potem wczytamy z powrotem, zadanie „nie zauważy”, że ktoś mu przerwał.

> [!TIP]
> **Analogia: zakładka w książce.** Czytasz trzy książki na zmianę. Przed odłożeniem każdej wkładasz zakładkę i zapisujesz na niej, w której linijce jesteś i co sobie myślałeś. Książka to stos zadania, zakładka to TCB, notatki na niej to rejestry. Dopóki zakładki są w porządku, możesz skakać między książkami dowolnie często.

Każde zadanie ma **własny stos**: tablicę w RAM-ie, np. 1 KB. Zmienne lokalne jednego zadania nie mieszają się z cudzymi, a zapisany kontekst leży właśnie tam.

## 2. Co doszło w repozytorium

| Plik | Warstwa | Zawartość |
|---|---|---|
| `kernel/include/os.h` | jądro | `tcb_t`, `os_task_create`, `os_start`, `os_yield` |
| `kernel/src/task.c` | jądro | lista zadań, wybór następnego, kwant czasu, koniec zadania |
| `port/cortex-m7/port.c` | port | `port_stack_init` (ramka nowego zadania), `port_start_first_task` |
| `port/cortex-m7/context_switch.S` | port | `SVC_Handler`, `PendSV_Handler` (asembler) |

Jądro nie zna rejestrów rdzenia, tylko woła funkcje z `port.h`. Port zna jądro w dwóch punktach: zmienną `os_current_tcb` (bieżące zadanie) i funkcję `os_pick_next()` (wybierz następne).

### TCB i stos przydziela aplikacja

```c
static tcb_t    led_tcb;
static uint32_t led_stack[256] OS_STACK_ALIGN;     // 1 KB, wyrównany do 8 bajtów
os_task_create(&led_tcb, "led", led_task, NULL, 1, led_stack, 256);
```

Jądro nie używa `malloc`. Cała pamięć systemu jest widoczna w `rtos.map` już po linkowaniu, więc nic nie zabraknie „w trakcie”.

W etapie 2 wszystkie zadania są zawsze gotowe, więc wystarcza **pierścień**: lista, w której ostatni element wskazuje na pierwszy. Scheduler „następny w kolejce” to jedna linijka: `os_current_tcb = os_current_tcb->next`. Taki sposób dzielenia procesora po kolei nazywa się **round-robin**.

```
            ┌──────────────────────────────────────────────────┐
            ▼                                                  │
           led ──► licznik A ──► licznik B ──► raport ─────────┘
```

## 3. Stos nowego zadania

Zadanie, które nigdy nie działało, startuje tą samą drogą co każde inne: przez **powrót z przerwania**. `port_stack_init()` układa więc na pustym stosie ramkę, która wygląda tak, **jakby zadanie zostało przerwane tuż przed pierwszą instrukcją**.

![Ramka stosu nowego zadania](img/03_ramka_stosu.svg)

| Słowo | Wartość | Dlaczego |
|---|---|---|
| **xPSR** | `0x01000000` | bit **T** (Thumb). Cortex-M wykonuje tylko kod Thumb; z T = 0 pierwsza instrukcja kończy się HardFaultem (`INVSTATE`) |
| **PC** | adres funkcji zadania | tu zadanie zacznie działać. Bez najmłodszego bitu: w ramce PC musi być parzysty |
| **LR** | `task_exit` | gdyby funkcja zadania zrobiła `return`, skoczy tutaj (rozdz. 7) |
| **R0** | argument | według konwencji wywołań ARM pierwszy argument funkcji jest w R0. Dlatego jedna funkcja `counter_task` może być dwoma zadaniami z różnymi licznikami |
| **EXC_RETURN** | `0xFFFFFFFD` | „wróć do zwykłego trybu, na stos zadania (PSP), bez rejestrów FPU” |
| **R1–R12** | `0x01010101 … 0x12121212` | wartość nie ma znaczenia, więc wpisujemy numer rejestru. Gdy w debuggerze R7 = `0x07070707`, wiesz, że zadanie właśnie wystartowało z tej ramki |

Przed ułożeniem ramki `os_task_create()` wypełnia cały stos wzorem `0xA5A5A5A5`. Później `os_task_stack_unused()` liczy od dołu, ile słów zostało nietkniętych. To najprostszy pomiar maksymalnego zużycia stosu (*high-water mark*).

## 4. Start pierwszego zadania

```
main()
  └─ os_start()                    jądro: wybiera pierwsze zadanie
       └─ port_start_first_task()  port: przygotowuje rejestry, potem instrukcja svc
            └─ SVC_Handler          asembler: zdejmuje R4–R11, ustawia PSP, „wraca z przerwania”
                 └─ led_task(NULL)  sprzęt zdjął resztę ramki — zadanie działa
```

Dlaczego przez instrukcję `svc` (wywołanie systemowe), a nie zwykłym skokiem? Bo zadanie ma działać w trybie wątku, na swoim stosie PSP, z dokładnie taką ramką, jaką potem będzie zapisywać i odtwarzać PendSV. Powrót z wyjątku ustawia to wszystko jedną instrukcją `bx lr`. Pierwsze zadanie startuje więc identycznie jak każde następne.

`port_start_first_task()` przed `svc` robi cztery rzeczy:

1. **Oddaje przerwaniom cały stos główny.** Wskaźnik MSP wraca na szczyt, bo ramki `main()` i `os_start()` już się nie przydadzą.
2. **Czyści rejestr CONTROL**: tryb uprzywilejowany, stos MSP, brak aktywnego kontekstu FPU.
3. **Maskuje SysTick i PendSV** rejestrem BASEPRI. To punkt najmniej oczywisty, opisany niżej.
4. **`svc #0`**: procesor wchodzi do `SVC_Handler`.

> [!WARNING]
> **Pułapka, na którą łatwo trafić: SysTick tuż przed startem.** SysTick działa od `port_init()`, czyli zanim powstało jakiekolwiek zadanie. Gdyby wszedł między włączeniem przerwań a `svc`, mógłby zgłosić przełączenie. PendSV zapisałby wtedy „bieżące zadanie” ze stosu, który jeszcze nie należy do żadnego zadania, i zepsuł przygotowaną ramkę. Dlatego do chwili startu SysTick i PendSV są zamaskowane, a odmaskowuje je dopiero `SVC_Handler`. SVC ma najwyższy priorytet, więc maska go nie blokuje.

> [!NOTE]
> **Dla dociekliwych: errata 837070.** Nasz F746 ma rdzeń Cortex-M7 w rewizji r0p1. Ta rewizja ma błąd: po zapisie BASEPRI nowa wartość może zadziałać o jedną instrukcję za późno. Obejście: zapis BASEPRI otoczony `cpsid i` / `cpsie i`. Tak robimy wszędzie, gdzie podnosimy BASEPRI.

## 5. PendSV krok po kroku

![Przełączenie kontekstu](img/03_przelaczenie_kontekstu.svg)

`port/cortex-m7/context_switch.S`, w trzech częściach:

```asm
PendSV_Handler:
    @ 1. zapis bieżącego zadania
    mrs     r0, psp                 @ r0 = stos zadania; sprzęt odłożył już na nim 8 słów
    isb
    tst     lr, #0x10               @ czy zadanie używało FPU? (bit 4 EXC_RETURN == 0)
    it      eq
    vstmdbeq r0!, {s16-s31}         @ jeśli tak: zapisz górne rejestry FPU
    stmdb   r0!, {r4-r11, lr}       @ zapisz R4–R11 i EXC_RETURN
    ldr     r1, =os_current_tcb
    ldr     r1, [r1]
    str     r0, [r1]                @ os_current_tcb->sp = r0

    @ 2. wybór następnego (kod w C)
    …maskowanie przerwań (BASEPRI)…
    bl      os_pick_next            @ ustawia nowe os_current_tcb
    …odmaskowanie…

    @ 3. odtworzenie nowego zadania
    ldr     r1, =os_current_tcb
    ldr     r1, [r1]
    ldr     r0, [r1]                @ r0 = os_current_tcb->sp
    ldmia   r0!, {r4-r11, lr}       @ R4–R11 i EXC_RETURN nowego zadania
    tst     lr, #0x10
    it      eq
    vldmiaeq r0!, {s16-s31}
    msr     psp, r0
    isb
    bx      lr                      @ „powrót z przerwania” — sprzęt zdejmuje resztę z nowego stosu
```

Słowniczek instrukcji:

| Instrukcja | Znaczenie |
|---|---|
| `mrs r0, psp` / `msr psp, r0` | odczytaj / zapisz rejestr specjalny (tu: wskaźnik stosu zadania) |
| `stmdb r0!, {…}` | zapisz kilka rejestrów pod adres r0, zmniejszając go (stos rośnie w dół) |
| `ldmia r0!, {…}` | wczytaj kilka rejestrów spod r0, zwiększając go |
| `tst` + `it eq` | sprawdź bit i wykonaj następną instrukcję tylko, jeśli wyszło zero |
| `bl` | wywołaj funkcję (tu: kod w C) |
| `isb`, `dsb` | bariery: poczekaj, aż poprzednie zmiany naprawdę zadziałają |

> [!NOTE]
> **Dla dociekliwych: FPU tylko wtedy, gdy trzeba.** Procesor zapamiętuje, czy zadanie użyło liczb zmiennoprzecinkowych (bit 4 w EXC_RETURN). Zadania liczące tylko na `int` nie płacą za zapis 34 rejestrów FPU. Dodatkowo sprzęt odkłada rejestry FPU „leniwie”: przy wejściu w przerwanie tylko rezerwuje na nie miejsce, a zapisuje je dopiero wtedy, gdy ktoś (u nas `vstmdb`) ich dotknie. Dlatego EXC_RETURN zapisujemy w ramce: każde zadanie może mieć inny.

## 6. Kiedy następuje przełączenie

Są dwie drogi i obie kończą się w PendSV:

```
SysTick (co 1 ms)                         zadanie woła os_yield()
  os_tick_isr()                             port_request_context_switch()
    minęło 10 ms tego zadania?                (bit „PendSV czeka” w SCB->ICSR)
      port_request_context_switch() ──┐           │
                                      ▼           ▼
                       PendSV_Handler (najniższy priorytet)
```

- **Kwant czasu (10 ms)**: zadanie, które samo nie oddaje procesora, i tak zostanie wywłaszczone przez SysTick. Stąd nazwa: round-robin **z wywłaszczaniem**.
- **`os_yield()`**: zadanie samo oddaje procesor przed końcem kwantu.

PendSV ma **najniższy** priorytet ze wszystkich przerwań. Dzięki temu nigdy nie przerwie obsługi innego przerwania w połowie. Po zakończeniu SysTick procesor nie wraca do zadania, tylko od razu wchodzi w PendSV. Ten skrót nazywa się *tail-chaining*.

## 7. Koniec zadania

Funkcja zadania zwykle ma pętlę bez końca. Gdyby jednak wróciła (`return`), skoczy pod adres z LR, czyli do `task_exit()`. Ta wypina zadanie z listy, ustawia stan „zakończone” i oddaje procesor. Sprawdzone w QEMU: zadanie, które wraca po 2,5 s, ma potem stan „koniec”, a reszta działa dalej.

## 8. Program etapu 2 i wynik na płytce

| Zadanie | Co robi | Jak czeka |
|---|---|---|
| `led` | przełącza diodę co 500 ms | aktywnie (kręci się w pętli), zjada cały kwant |
| `licznik A`, `licznik B` | `for (;;) (*counter)++` | nigdy; wywłaszcza je tylko SysTick |
| `raport` | co sekundę wypisuje statystyki | `os_yield()` w pętli |

```
=== rtos — etap 2: przelaczanie kontekstu (round-robin) ===
plytka: STM32F746G-DISCO, rdzen: 216 MHz, tick: 1000 Hz, kwant: 10 ms
[  2057 ms] licznik A: +11876906  licznik B: +11876906  przelaczen: +132
[  3053 ms] licznik A: +11876898  licznik B: +11876914  przelaczen: +132
  zadanie    stos [B]  uruchomien
  led          92/1024        167
  licznik A    68/1024        168
  licznik B    68/1024        168
  raport      420/2048        168
```

Jak czytać te liczby:

- **Liczniki A i B są równe co do kilkunastu sztuk.** Oba dostają dokładnie tyle samo kwantów. Gdyby wywłaszczanie nie działało, jeden licznik stałby w miejscu: żadne z nich samo nie oddaje procesora.
- **132 przełączenia na sekundę.** Jeden obieg to `led` (10 ms) → A (10 ms) → B (10 ms) → `raport` (kilka µs, zaraz oddaje). To 4 przełączenia na ~30 ms.
- **Raport „spóźnia się”** (2057, 3053 ms…), bo sprawdza czas tylko wtedy, gdy dostanie procesor, czyli raz na ~30 ms. Naprawi to `os_delay_until()` w [04](04-scheduler-priorytetowy.md).
- **~11,9 mln zwiększeń na sekundę na zadanie.** Każdy licznik ma 1/3 czasu, czyli ~72 mln cykli. Wychodzi ok. 6 cykli na `(*counter)++`.
- **Stosy:** liczniki zużywają 68 B. To dokładnie sama ramka przełączenia: 17 słów po 4 bajty.

## 9. Debugowanie przełączania kontekstu

Polecenia GDB (w CLion: zakładka *GDB*):

```
p *os_current_tcb                  # bieżące zadanie
p *os_current_tcb->next            # następne w kolejce
x/17wx os_current_tcb->sp          # zapisana ramka: R4..R11, EXC_RETURN, R0..xPSR
p/x $psp                           # stos zadania (w przerwaniu)
p port_fault                       # po HardFaulcie, patrz rozdz. 02
```

| Objaw | Przyczyna |
|---|---|
| HardFault zaraz po `svc`, w `cfsr` bit `INVSTATE` | xPSR w ramce bez bitu T albo PC i LR pomylone miejscami |
| HardFault, `UNSTKERR` lub `STKERR` | `tcb->sp` wskazuje nie tam, gdzie trzeba: przesunięcie o jedno słowo albo stos niewyrównany do 8 |
| zadanie startuje, ale ma śmieci w argumencie | R0 nie jest na właściwej pozycji w ramce |
| HardFault losowo, rzadko | PendSV nie ma najniższego priorytetu i przerywa inne przerwanie w połowie |
| działa, dopóki zadanie nie użyje `float` | brak zapisu S16–S31 albo EXC_RETURN niezapisany w ramce |
| poszatkowany tekst z kilku zadań | `printf` wołany z kilku zadań naraz (rozdz. 10) |

## 10. Ograniczenia etapu 2

- **Brak priorytetów.** Pole `prio` jest zapamiętywane, ale nieużywane. Naprawia to [04](04-scheduler-priorytetowy.md).
- **Czekanie marnuje procesor.** Pętla czekania zjada cały kwant. W [04](04-scheduler-priorytetowy.md) dojdą `os_delay()` i zadanie idle.
- **`printf` tylko z jednego zadania.** Biblioteka C ma jeden wspólny bufor wyjścia. Mutex dochodzi w [05](05-synchronizacja.md).

---

## Sprawdź sam

1. **Koszt przełączenia.** Licznik cykli `DWT->CYCCNT` (włączony od etapu 3) rośnie o 1 z każdym taktem. Zmierz, ile cykli zajmuje `PendSV_Handler`.
2. **Zepsuj ramkę.** W `port_stack_init` zmień `0x01000000` na `0`. Uruchom w QEMU z debuggerem i sprawdź `port_fault.cfsr`. Który bit się zapalił?
3. **Mniejszy stos.** Zmniejsz stos liczników do 64 słów (`OS_MIN_STACK_WORDS`). Ile zużywają? Co by się stało przy 32?

## Słowniczek

- **kontekst**: rejestry procesora i stos należące do jednego zadania.
- **ramka stosu**: blok rejestrów zapisany na stosie przy przerwaniu.
- **MSP / PSP**: dwa wskaźniki stosu: dla przerwań i jądra / dla zadań.
- **PendSV**: przerwanie, które wywołujemy sami, żeby przełączyć zadanie.
- **SVC**: instrukcja „wywołanie systemowe”; u nas startuje pierwsze zadanie.
- **EXC_RETURN**: specjalna wartość w LR, która mówi, dokąd i jak wrócić z przerwania.
- **round-robin**: dzielenie procesora po kolei, każdemu tyle samo.
- **high-water mark**: największe zużycie stosu od startu.

Pełny słowniczek: [docs/README.md](README.md#słowniczek).

---

[← 02 — Środowisko i pierwszy start](02-srodowisko-i-pierwszy-start.md) · [Spis treści](README.md) · [03a — Konsola na ekranie →](03a-konsola-lcd.md)
