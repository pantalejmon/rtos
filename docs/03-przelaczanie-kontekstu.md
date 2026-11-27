# 03 — Przełączanie kontekstu

Ten dokument opisuje etap 2 z planu: pierwsze zadania z własnymi stosami, start pierwszego zadania przez SVC, przełączanie w PendSV i round-robin z wywłaszczaniem. Teoria jest w [01, „Jak to działa na Cortex-M7”](01-od-petli-do-rtosa.md#jak-to-działa-na-cortex-m7). Tutaj opisujemy, jak wygląda prawdziwy kod i dlaczego różni się od szkicu.

Na końcu etapu cztery zadania dzielą procesor po 10 ms. Dwa z nich to pętle `for (;;) counter++`, które nigdy same nie oddają procesora. Jeśli oba liczniki rosną, wywłaszczanie działa.

## 1. Co doszło w repozytorium

| Plik | Warstwa | Zawartość |
|---|---|---|
| `kernel/include/os.h` | jądro | `tcb_t`, `os_task_create`, `os_start`, `os_yield`, statystyki |
| `kernel/include/os_config.h` | jądro | `OS_TIME_SLICE_TICKS`, `OS_MIN_STACK_WORDS`, `OS_STACK_FILL` |
| `kernel/src/task.c` | jądro | pierścień zadań, wybór następnego, kwant czasu, koniec zadania |
| `kernel/src/tick.c` | jądro | co tick woła `os_sched_tick()` |
| `port/cortex-m7/port.c` | port | `port_stack_init`, `port_start_first_task` |
| `port/cortex-m7/context_switch.S` | port | `SVC_Handler`, `PendSV_Handler` |
| `app/main.c` | aplikacja | cztery zadania i raport na UART |

Podział warstw się nie zmienił. Jądro nie zna rejestrów rdzenia, tylko woła funkcje z `port.h`. Port zna jądro w dwóch punktach: zmienną `os_current_tcb` i funkcję `os_pick_next()`. Obie są w `os.h` w sekcji „Tylko dla portu”.

## 2. TCB i pierścień zadań

```c
typedef struct tcb {
    uint32_t   *sp;           // MUSI być pierwsze: PendSV czyta [tcb + 0]
    struct tcb *next;         // następne zadanie na pierścieniu
    const char *name;
    uint8_t     prio;         // zapamiętany, używany od etapu 3
    uint8_t     state;        // READY, RUNNING, EXITED
    uint32_t   *stack_base;   // najniższy adres stosu
    uint32_t    stack_words;
    uint32_t    run_count;    // ile razy zadanie dostało procesor
} tcb_t;
```

TCB i stos przydziela aplikacja, statycznie. Jądro nie używa `malloc`. Dzięki temu cała pamięć systemu jest widoczna w `rtos.map` już po linkowaniu.

```c
static tcb_t    led_tcb;
static uint32_t led_stack[256] OS_STACK_ALIGN;     // 1 KB, wyrównany do 8
os_task_create(&led_tcb, "led", led_task, NULL, 1, led_stack, 256);
```

W etapie 2 wszystkie zadania są zawsze gotowe, więc wystarcza **pierścień**, czyli lista jednokierunkowa, w której ostatni element wskazuje na pierwszy:

```
            ┌──────────────────────────────────────────────────┐
            ▼                                                  │
           led ──► licznik A ──► licznik B ──► raport ─────────┘
                                                 ▲
                                             ring_tail
```

Nowe zadanie trafia za `ring_tail`. Scheduler round-robin to jedna linijka: `os_current_tcb = os_current_tcb->next`.

## 3. Stos nowego zadania

Zadanie, które jeszcze nigdy nie działało, startuje tą samą drogą co każde inne: przez powrót z wyjątku. `port_stack_init()` układa więc na pustym stosie ramkę, która wygląda tak, **jakby zadanie zostało przerwane tuż przed pierwszą instrukcją**:

```
adres rośnie ▲
             │  stack_top (wyrównany do 8)
             │  xPSR = 0x01000000     ┐
             │  PC   = fn             │
             │  LR   = task_exit      │ 8 słów — zdejmuje SPRZĘT
             │  R12, R3, R2, R1       │ przy powrocie z wyjątku
             │  R0   = arg            ┘
             │  EXC_RETURN = 0xFFFFFFFD ┐
             │  R11 … R4               ┘ 9 słów — zdejmuje NASZ kod (ldmia)
   tcb->sp ──┘
```

Na każdą wartość warto spojrzeć:

- **xPSR = 0x01000000**: ustawiony bit T (Thumb). Cortex-M wykonuje wyłącznie kod Thumb. Z T = 0 pierwsza instrukcja kończy się UsageFault z flagą `INVSTATE` w `CFSR`, eskalowanym do HardFault.
- **PC = fn & ~1**: wskaźnik na funkcję w Thumb ma ustawiony najmłodszy bit, ale w ramce wyjątku PC musi być parzysty.
- **LR = task_exit**: gdy funkcja zadania zrobi `return`, skoczy pod ten adres (rozdz. 7).
- **R0 = arg**: według AAPCS pierwszy argument funkcji jest w R0. Dlatego jedna funkcja `counter_task` może być dwoma zadaniami z różnymi licznikami.
- **EXC_RETURN = 0xFFFFFFFD**: „wróć do trybu wątku, na stos PSP, ramka bez FPU”.
- **R1–R12 = 0x01010101 … 0x12121212**: wartości nie mają znaczenia, więc wpisujemy numer rejestru. Jeśli w debuggerze R7 = 0x07070707, zadanie wystartowało z tej ramki i jeszcze nie ruszyło R7.

Przed ułożeniem ramki `os_task_create()` wypełnia cały stos wzorem `0xA5A5A5A5`. `os_task_stack_unused()` liczy potem od dołu, ile słów zostało nietkniętych. To najprostszy pomiar maksymalnego zużycia stosu (*high-water mark*).

## 4. Start pierwszego zadania

```
main()
  └─ os_start()                    jądro: wybiera pierwsze zadanie, PRIMASK = 1
       └─ port_start_first_task()  port: MSP, CONTROL, BASEPRI, cpsie, svc 0
            └─ SVC_Handler          asm: zdejmuje R4–R11 + EXC_RETURN, PSP, bx lr
                 └─ led_task(NULL)  sprzęt zdjął resztę ramki — zadanie działa
```

`port_start_first_task()` (`port/cortex-m7/port.c`) robi cztery rzeczy przed `svc`:

1. **MSP wraca na szczyt stosu głównego.** Wartość bierze ze słowa 0 tablicy wektorów. Ramki `main()` i `os_start()` już się nie przydadzą, a przerwania dostaną cały stos główny (4 KB).
2. **CONTROL = 0**: tryb uprzywilejowany, SP = MSP, FPCA = 0. Ostatni bit oznacza „nie ma aktywnego kontekstu FPU”, więc wejście w SVC nie odłoży rejestrów FPU na stos.
3. **BASEPRI maskuje najniższy priorytet**, czyli SysTick i PendSV. Ten punkt jest najmniej oczywisty:
   - SysTick działa od `port_init()`, czyli od chwili przed utworzeniem zadań,
   - gdyby SysTick wszedł między `cpsie i` a `svc`, mógłby zgłosić PendSV,
   - PendSV zapisałby wtedy „bieżące zadanie” spod PSP, który jeszcze nie wskazuje na żadne zadanie, i nadpisał `tcb->sp` przygotowanej ramki. Efekt to HardFault albo zadanie startujące w losowym miejscu.

   SVC ma priorytet 0, więc BASEPRI go nie blokuje. Maskowanie zdejmuje dopiero `SVC_Handler`, gdy PSP jest już poprawny.

   Kolejność `cpsid i` → zapis BASEPRI → `cpsie i` omija przy okazji erratę 837070 rdzenia Cortex-M7 **r0p1**, który jest w naszym F746. Według niej podniesienie BASEPRI może zadziałać o jedną instrukcję za późno.
4. **`svc #0`**: wywołanie systemowe, procesor wchodzi do `SVC_Handler`.

Dlaczego w ogóle SVC, a nie zwykły skok do `fn`? Bo zadanie ma działać na PSP w trybie wątku, z dokładnie taką ramką, jaką potem będzie zapisywać i odtwarzać PendSV. Powrót z wyjątku z EXC_RETURN = 0xFFFFFFFD ustawia to wszystko jedną instrukcją `bx lr`. Pierwsze zadanie startuje więc identycznie jak każde następne.

## 5. PendSV krok po kroku

`port/cortex-m7/context_switch.S`, w trzech częściach:

```asm
PendSV_Handler:
    @ 1. zapis bieżącego zadania
    mrs     r0, psp                 @ sprzęt odłożył już 8 słów na PSP
    isb
    tst     lr, #0x10               @ bit 4 EXC_RETURN == 0 → zadanie używało FPU
    it      eq
    vstmdbeq r0!, {s16-s31}
    stmdb   r0!, {r4-r11, lr}       @ R4–R11 i EXC_RETURN
    ldr     r1, =os_current_tcb
    ldr     r1, [r1]
    str     r0, [r1]                @ os_current_tcb->sp = r0

    @ 2. wybór następnego (C)
    cpsid   i
    dsb
    isb
    bl      os_pick_next
    cpsie   i

    @ 3. odtworzenie nowego zadania
    ldr     r1, =os_current_tcb
    ldr     r1, [r1]
    ldr     r0, [r1]
    ldmia   r0!, {r4-r11, lr}
    tst     lr, #0x10
    it      eq
    vldmiaeq r0!, {s16-s31}
    msr     psp, r0
    isb
    bx      lr
```

Czym to się różni od szkicu z dokumentu 01:

- **EXC_RETURN zapisujemy w ramce** razem z R4–R11 (`lr` na liście `stmdb`). Każde zadanie może mieć inną wartość: bit 4 mówi, czy przy przerwaniu zadanie miało aktywny kontekst FPU. Po `bl os_pick_next` rejestr LR jest i tak zniszczony, więc i tak trzeba go skądś odtworzyć.
- **FPU tylko wtedy, gdy trzeba.** Procesor ustawia FPCA w chwili, gdy zadanie wykona pierwszą instrukcję zmiennoprzecinkową. Zadania liczące na `int` nie płacą za zapis 34 rejestrów FPU (S0–S15, FPSCR i S16–S31).
- **Leniwe odkładanie (lazy stacking).** Przy wejściu w wyjątek sprzęt tylko rezerwuje miejsce na S0–S15 i FPSCR, ale ich nie zapisuje. Dopiero pierwsza instrukcja FPU w handlerze, u nas `vstmdb`, wymusza faktyczny zapis. Handler, który nie dotyka FPU, oszczędza w ten sposób kilkanaście cykli.
- **Bariery `isb`/`dsb`** po `msr psp` i przed wywołaniem C gwarantują, że zmiana rejestru specjalnego jest widoczna dla następnej instrukcji. Na Cortex-M7 z potokiem ma to realne znaczenie.

`os_pick_next()` (`kernel/src/task.c`) działa przy wyłączonych przerwaniach. Przestawia stany, liczy przełączenia, zeruje licznik kwantu i ustawia `os_current_tcb = cur->next`.

## 6. Kiedy następuje przełączenie

Są dwie drogi i obie kończą się w PendSV:

```
SysTick (co 1 ms)                         zadanie woła os_yield()
  os_tick_isr()                             port_request_context_switch()
    os_sched_tick()                           (bit PENDSVSET w SCB->ICSR)
      ++slice_ticks >= 10 ?                         │
        port_request_context_switch() ──┐           │
                                        ▼           ▼
                         PendSV_Handler (najniższy priorytet)
```

Po zakończeniu SysTick procesor nie wraca do zadania, tylko od razu wchodzi w PendSV (*tail-chaining*). Przy `os_yield()` z trybu wątku PendSV ma wyższy priorytet niż kod zadania, więc wykona się zaraz po zapisie do `ICSR`.

Licznik kwantu zeruje `os_pick_next()`, więc zadanie, które przejęło procesor po `os_yield()`, dostaje pełne 10 ms. SysTick i PendSV mają ten sam (najniższy) priorytet i nie przerywają się nawzajem, więc `slice_ticks` nie potrzebuje dodatkowej ochrony.

## 7. Koniec zadania

Funkcja zadania zwykle ma `for (;;)`. Gdyby jednak wróciła, skoczy do adresu z LR, czyli do `task_exit()`:

1. w sekcji krytycznej szuka swojego poprzednika w pierścieniu i wypina się z niego,
2. ustawia stan `OS_TASK_EXITED`,
3. woła `os_yield()`.

`os_pick_next()` przechodzi wtedy do `cur->next`. Wypięte zadanie nadal ma poprawny wskaźnik `next`, więc scheduler trafia z powrotem do pierścienia. Jeśli kończy się ostatnie zadanie, nie ma dokąd przełączyć i system staje. W etapie 3 zawsze będzie jeszcze zadanie idle.

Sprawdzone w QEMU zadaniem, które wraca po 2,5 s. Ma potem stan 2 (`EXITED`) i stały `run_count`, a reszta działa dalej.

## 8. Program etapu 2 i wynik na płytce

| Zadanie | Co robi | Jak czeka |
|---|---|---|
| `led` | przełącza LD1 co 500 ms | aktywnie (`busy_wait`), zużywa cały kwant |
| `licznik A`, `licznik B` | `for (;;) (*counter)++` | nigdy, wywłaszcza je tylko SysTick |
| `raport` | co sekundę wypisuje statystyki, co 5 s tabelę stosów | `os_yield()` w pętli |

Wynik na STM32F746G-DISCO:

```
=== rtos — etap 2: przelaczanie kontekstu (round-robin) ===
plytka: STM32F746G-DISCO, rdzen: 216 MHz, tick: 1000 Hz, kwant: 10 ms
[  1061 ms] licznik A: +12596699  licznik B: +12596727  przelaczen: +139
[  2057 ms] licznik A: +11876906  licznik B: +11876906  przelaczen: +132
[  3053 ms] licznik A: +11876898  licznik B: +11876914  przelaczen: +132
[  4049 ms] licznik A: +11876899  licznik B: +11876913  przelaczen: +132
[  5045 ms] licznik A: +11876899  licznik B: +11876912  przelaczen: +132
  zadanie    stos [B]  uruchomien
  led          92/1024        167
  licznik A    68/1024        168
  licznik B    68/1024        168
  raport      420/2048        168
```

Jak czytać te liczby:

- **Liczniki A i B są równe co do kilkunastu.** Oba dostają dokładnie tyle samo kwantów. Na płytce wynik jest powtarzalny co do pojedynczych sztuk, a w QEMU skacze o kilka procent, bo emulator nie trzyma czasu.
- **132 przełączenia na sekundę.** Jeden obieg pierścienia to `led` (10 ms) → A (10 ms) → B (10 ms) → `raport` (kilka µs, zaraz oddaje). Daje to 4 przełączenia na ~30 ms, czyli ~133/s.
- **Raport „spóźnia się”** (1061, 2057, 3053 ms…). Zadanie sprawdza czas tylko wtedy, gdy dostanie procesor, czyli raz na ~30 ms. Tę niedokładność usunie `os_delay()` w etapie 3: zadanie obudzi się dokładnie w swoim ticku.
- **~11,9 mln inkrementacji na sekundę na zadanie.** Każdy licznik ma 1/3 czasu, czyli ~72 mln cykli na sekundę. Wychodzi ok. 6 cykli na `(*counter)++` (odczyt `volatile`, dodawanie, zapis, skok w pętli przy `-Og`).
- **Stosy**: liczniki zużywają 68 B (sama ramka to 17 słów = 68 B), `raport` z `printf` 420 B. Przydzielone 1–2 KB to duży zapas. Te same liczby pozwolą świadomie zmniejszyć stosy, gdy zabraknie RAM-u.

## 9. Debugowanie przełączania kontekstu

Przydatne polecenia GDB (w CLion: zakładka *GDB*):

```
p *os_current_tcb                  # bieżące zadanie
p *os_current_tcb->next            # następne w kolejce
x/17wx os_current_tcb->sp          # zapisana ramka: R4..R11, EXC_RETURN, R0..xPSR
p/x $psp                           # stos zadania (w handlerze)
p port_fault                       # po HardFaulcie, patrz docs/02 rozdz. 7
```

Typowe błędy i ich objawy:

| Objaw | Przyczyna |
|---|---|
| HardFault zaraz po `svc`, `CFSR` = `INVSTATE` | xPSR w ramce bez bitu T albo PC/LR pomylone miejscami |
| HardFault, `CFSR` = `UNSTKERR` lub `STKERR` | `tcb->sp` wskazuje nie tam, gdzie trzeba, np. przesunięcie o jedno słowo albo stos niewyrównany do 8 |
| zadanie startuje, ale ma śmieci w argumencie | R0 nie jest na właściwej pozycji w ramce |
| HardFault losowo, rzadko | PendSV nie ma najniższego priorytetu i przerywa inne przerwanie w połowie |
| wszystko działa, dopóki zadanie nie użyje `float` | brak zapisu S16–S31 albo EXC_RETURN niezapisany w ramce |
| poszatkowany tekst z kilku zadań | `printf` wołany z kilku zadań naraz (rozdz. 10) |

## 10. Ograniczenia etapu 2

- **Brak priorytetów.** Pole `prio` jest zapamiętywane, ale scheduler go nie używa. Etap 3: bitmapa gotowych zadań i `CLZ`.
- **Czekanie marnuje procesor.** `busy_wait` zjada cały kwant, a `os_yield` w pętli budzi zadanie co obieg. Etap 3 doda `os_delay()`, listę śpiących i zadanie idle z `WFI`. Procesor będzie wtedy spał, gdy nikt nic nie robi.
- **`printf` tylko z jednego zadania.** newlib ma jeden wspólny bufor stdout. W QEMU widać, jak `[LD1 *]` z zadania `led` (pisane prosto do UART-u) wcina się w linię raportu. Ze stdio z dwóch zadań byłoby gorzej, bo mógłby się zepsuć sam bufor. Etap 4 doda mutex.
- **Sekcja krytyczna przez PRIMASK** w `PendSV` i jądrze wyłącza wszystkie przerwania. Etap 4 przejdzie na BASEPRI.

**Ćwiczenie:** zmierz koszt jednego przełączenia kontekstu licznikiem cykli `DWT->CYCCNT`. Zapisz wartość na początku `PendSV_Handler` i po `bl os_pick_next`. Pomiar przyda się w etapie 3, kiedy scheduler zrobi się bardziej skomplikowany.
