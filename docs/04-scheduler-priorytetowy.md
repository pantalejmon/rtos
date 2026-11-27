# 04 — Scheduler z priorytetami i czasem

Ten dokument opisuje etap 3 z planu: priorytety zadań, wybór najważniejszego gotowego zadania instrukcją `CLZ`, usypianie (`os_delay`, `os_delay_until`), listę śpiących i zadanie idle z `WFI`. Przy okazji jądro mierzy, ile czasu procesora zużywa każde zadanie, a podgląd zadań (taki mini `top`) pokazuje to na ekranie i przez UART.

Etap 2 ([03](03-przelaczanie-kontekstu.md)) miał dwie wady. Zadania czekały aktywnie i marnowały procesor, a wszystkie były równie ważne. Etap 3 usuwa obie.

## 1. Co się zmieniło

| Plik | Zmiana |
|---|---|
| `kernel/include/os.h` | `prio` działa, stan `OS_TASK_BLOCKED`, pola `wake_tick` i `run_cycles`, nowe `os_delay`, `os_delay_until`, `os_cycles`, `os_idle_task` |
| `kernel/src/task.c` | przepisany: kolejki gotowych per priorytet, bitmapa, lista śpiących, idle, pomiar cykli |
| `port/cortex-m7/include/port.h` | `port_highest_bit()` (CLZ), `port_cycles()` (DWT) |
| `port/cortex-m7/port.c` | włączenie licznika cykli DWT |
| `app/lcd_console.c` | `lcd_console_home()`, `lcd_console_clear_below()`, czyszczenie do końca linii przy `\n` |
| `app/main.c` | demo: `top`, `led`, `obciazenie` + idle |

Port przełączania kontekstu (`context_switch.S`) **się nie zmienił**. PendSV dalej woła `os_pick_next()` i zapisuje rejestry, nie wiedząc nic o priorytetach. Cała nowa logika siedzi w jądrze, w czystym C.

## 2. Zasada

**Zawsze działa gotowe zadanie o najwyższym priorytecie.** Zadania o równym priorytecie dzielą się procesorem po kwancie 10 ms, jak w etapie 2. Większa liczba oznacza ważniejsze zadanie. Priorytet 0 ma idle.

Zadanie, które czeka (`os_delay`), nie jest gotowe, więc nie bierze udziału w wyborze. Gdy wszystkie zadania aplikacji czekają, gotowe jest tylko idle.

```
czas ──►  0 ms         200 ms        500 ms       700 ms        1000 ms
top (3)   █                                                       █
led (2)   █                           █                           █
obc. (1)   ████████████                ████████████                ██…
idle (0)               ██████████████             ██████████████
```

`obciazenie` liczy aktywnie przez 200 ms. Gdy w tym czasie obudzi się `led` albo `top`, zostaje wywłaszczone na kilka mikrosekund i wraca do pracy.

## 3. Struktury jądra

```
ready_bitmap = 0b…0000_1111       bit p = 1 ⇔ jest gotowe zadanie o priorytecie p
                       ││││
ready[3]: top ─────────┘│││       kolejka FIFO gotowych zadań danego priorytetu
ready[2]: led ──────────┘││
ready[1]: obciazenie ────┘│
ready[0]: idle ───────────┘       idle zawsze gotowe → bitmapa nigdy nie jest zerem

sleep_head → led (wake 1500) → obciazenie (wake 1700) → NULL
             śpiące, posortowane: najwcześniejsze pierwsze
```

Każde zadanie jest naraz na co najwyżej jednej liście: w kolejce gotowych swojego priorytetu albo na liście śpiących. Dlatego TCB potrzebuje tylko jednego pola `next`.

### Niezmiennik: bieżące zadanie jest głową swojej kolejki

Od tego zależy prostota całego kodu:

- **`os_delay`**: bieżące wychodzi z kolejki, czyli zdejmujemy głowę, O(1),
- **koniec kwantu i `os_yield`**: głowa idzie na koniec kolejki, O(1),
- **nowe i obudzone zadania** trafiają na koniec, więc głowy nie ruszają.

Zadanie wywłaszczone przez ważniejsze zostaje głową swojej kolejki. Gdy ważniejsze zaśnie, wróci dokładnie to samo zadanie, a nie następne z kolejki.

## 4. Wybór następnego zadania: `CLZ`

```c
tcb_t *next = ready[port_highest_bit(ready_bitmap)].head;
```

`port_highest_bit(x)` to `31 - __CLZ(x)`. `CLZ` (*count leading zeros*) to jedna instrukcja Cortex-M3 i nowszych: liczy zera przed pierwszą jedynką. Dla bitmapy `0b1011` (28 zer z przodu) daje 31 − 28 = 3, czyli najwyższy gotowy priorytet.

Bez tej instrukcji trzeba by przejść pętlą 32 priorytety albo wszystkie zadania. Z nią czas wyboru jest **stały**, niezależny od liczby zadań. Dla systemu czasu rzeczywistego to ważniejsze niż sama szybkość: najgorszy przypadek jest równy typowemu. Stąd limit `OS_MAX_PRIORITIES = 32`, czyli jedno słowo bitmapy.

`port_highest_bit` jest w porcie, a nie w jądrze: na Cortex-M0 nie ma `CLZ` i port musiałby to zrobić inaczej.

## 5. Usypianie i budzenie

### `os_delay(ticks)`

```
zadanie                                  SysTick (co 1 ms)
  os_delay(500)                            os_sched_tick()
    sekcja krytyczna:                        dopóki sleep_head->wake_tick <= teraz:
      zdejmij głowę ready[prio]                zdejmij z listy śpiących
      stan = BLOCKED, wake_tick = t+500        stan = READY, na koniec ready[prio]
      wstaw do listy śpiących (sortując)       ważniejsze od bieżącego? → PendSV
      zgłoś PendSV
    koniec sekcji → PendSV przełącza
    …śpi…
  ◄── wraca tutaj po obudzeniu
```

Lista śpiących jest posortowana, więc SysTick sprawdza tylko jej początek. Przy wielu śpiących koszt jest przeniesiony na wstawianie (O(n) w `os_delay`), a przerwanie co milisekundę zostaje krótkie.

Porównanie ticków jest odporne na przekręcenie licznika (co ~49 dni): `(int32_t)(a - b) < 0` oznacza, że a jest przed b. Zwykłe `a < b` przestałoby działać w chwili przekręcenia.

### `os_delay_until(&t, okres)`, czyli zadania okresowe bez dryfu

```c
uint32_t t = os_ticks();
for (;;) {
    os_delay_until(&t, 1000);   // budzi się w t+1000, t+2000, t+3000…
    praca();                    // nawet gdy trwa 30 ms, następne budzenie nie przesunie się
}
```

Z `os_delay(1000)` kolejne budzenia byłyby co 1000 ms **plus czas pracy**. Po godzinie dryf urósłby do sekund. `os_delay_until` liczy od poprzedniego terminu, nie od teraz. Zadanie `top` mierzy swoje spóźnienie i wynosi ono 0 ms, podczas gdy raport w etapie 2 spóźniał się do 30 ms.

### Zadanie idle

```c
static void idle_task(void *arg) {
    for (;;)
        port_wait_for_interrupt();    // DSB + WFI: rdzeń śpi do następnego przerwania
}
```

Tworzy je `os_start()` z priorytetem 0 i własnym stosem 512 B. Musi istnieć, bo PendSV zawsze musi mieć dokąd przełączyć. Gdy wszystkie zadania czekają, idle usypia rdzeń. Następne przerwanie (SysTick) budzi go, a jeśli przy okazji obudziło się jakieś zadanie, PendSV od razu na nie przełącza.

Zasada: **idle nigdy nie może czekać** (`os_delay`), bo wtedy bitmapa byłaby pusta i `CLZ` nie miałby czego szukać.

## 6. Kwant czasu tylko dla równych priorytetów

```c
if (cur->state == OS_TASK_RUNNING && ready[cur->prio].head->next != NULL)
    if (++slice_ticks >= OS_TIME_SLICE_TICKS) { ready_rotate(cur->prio); need_switch = true; }
```

Kwant liczy się tylko wtedy, gdy w kolejce bieżącego priorytetu jest jeszcze inne gotowe zadanie. Samotne zadanie nie jest co 10 ms niepotrzebnie przerywane. Dlatego w demie jest tylko ~7 przełączeń na sekundę, a nie ~130 jak w etapie 2.

`os_yield()` też oddaje procesor tylko zadaniom o **tym samym** priorytecie. Zadanie o priorytecie 3, które w pętli woła `os_yield()`, nigdy nie odda procesora zadaniu o priorytecie 1. Do tego służy `os_delay()`.

## 7. Pomiar czasu procesora

Cortex-M7 ma licznik cykli `DWT->CYCCNT`, który rośnie o 1 z każdym taktem rdzenia (216 MHz). `port_init()` go włącza (`DEMCR.TRCENA`, odblokowanie `DWT->LAR`, `CYCCNTENA`). Jądro odczytuje go przy każdym przełączeniu:

```c
void os_pick_next(void) {
    uint32_t now = port_cycles();
    cur->run_cycles += now - last_switch_cycles;   // tyle działało zadanie, które właśnie oddaje CPU
    last_switch_cycles = now;
    …
}
```

Raport co sekundę liczy różnice: `CPU% = Δrun_cycles / Δcykli_ogółem`. Licznik 32-bitowy przekręca się co ~20 s, ale różnice liczone w `uint32_t` są poprawne, dopóki okres pomiaru jest krótszy.

Dlaczego nie prościej, co tick: `os_current_tcb->ticks++`? Bo zadania budzone przez SysTick wykonują się zaraz po nim i zasypiają przed następnym tickiem. Próbkowanie co tick zawsze trafiałoby wtedy w idle i pokazywało 0% dla `led` czy `top`, niezależnie od tego, ile naprawdę liczą.

Czas obsługi przerwań wlicza się zadaniu, które przerwały. QEMU nie emuluje DWT, więc tam w kolumnie CPU są kreski.

## 8. Wynik na płytce

```
=== rtos - etap 3: scheduler priorytetowy ===   t = 16 s
zadanie     prio  stan       CPU  stos [B]  uruchomien
top            3  dziala    3.3%   504/2048         17
led            2  czeka     0.0%   108/1024         32
obciazenie     1  czeka    39.9%   108/1024         32
idle           0  gotowe   56.6%    68/512          32
przelaczen/s: 7   spoznienie top: 0 ms
```

Jak czytać te liczby:

- **obciazenie 39,9%**: zgodnie z założeniem, 200 ms pracy na 500 ms okresu.
- **top 3,3%**, choć tylko formatuje kilka linii tekstu. Prawie cały ten czas to `printf` przez UART z aktywnym czekaniem na każdy znak (`while (!(USART1->ISR & TXE))`): ~7 linii × ~60 znaków × 87 µs ≈ 36 ms na sekundę. Procesor nic nie liczy, tylko czeka na UART. To argument za UART z DMA w etapie 5: transmisja w tle, a zadanie czeka na semafor.
- **led 0,0%**: przełączenie diody to kilkadziesiąt cykli na pół sekundy.
- **idle 56,6%**: tyle czasu rdzeń śpi w `WFI`.
- **uruchomien**: `led` i `obciazenie` 2 razy na sekundę, `top` raz, `idle` po każdym zaśnięciu zadań aplikacji.
- **stan**: `top` zawsze `dziala`, bo to on wypisuje tabelę.

Na ekranie ta sama tabela odświeża się w miejscu. `top` przed wypisaniem woła `lcd_console_home()`, a po nim `lcd_console_clear_below()`. Konsola przy każdym `\n` czyści resztę wiersza, więc krótsza linia nie zostawia śmieci po poprzedniej.

Sprawdzone dodatkowo w QEMU, tymczasowym zadaniem:
- zadanie o priorytecie 5 utworzone z `top` (priorytet 3) startuje w tym samym ticku, czyli od razu wywłaszcza twórcę,
- po trzech przebiegach jego funkcja wraca, a zadanie przechodzi w stan `koniec`.

Stare demo etapu 2 (wszystko na jednym priorytecie) działa na nowym jądrze bez zmian. Liczniki są równe, a przełączeń jest ~132 na sekundę.

## 9. Ćwiczenia

1. **Zagłodzenie.** Zmień w `obciazenie` `os_delay(300)` na pustą pętlę bez końca. Dioda dalej miga, tabela dalej się odświeża, ale idle spada do 0%. Teraz daj `obciazenie` priorytet 3 (wyższy niż `led`). Dioda staje, bo zadanie, które nigdy nie czeka, zagładza wszystko poniżej siebie. To najważniejsza reguła projektowania pod RTOS: **im wyższy priorytet, tym krócej zadanie może działać bez czekania**.
2. **Dwa zadania o równym priorytecie.** Dodaj drugie `obciazenie` z tym samym priorytetem. Kiedy oba liczą naraz, dzielą się procesorem po 10 ms. Liczba przełączeń na sekundę wyraźnie wzrośnie.
3. **Koszt przełączenia.** `os_cycles()` daje licznik cykli. Zmierz, ile trwa `os_yield()` tam i z powrotem między dwoma zadaniami o tym samym priorytecie.

## 10. Co dalej: etap 4

- **Synchronizacja.** Semafory (UART „skończył wysyłać”), mutexy z dziedziczeniem priorytetu (wspólny `printf`) i kolejki (bajty z UART-u bez gubienia, które widzieliśmy w etapie 1).
- **BASEPRI zamiast PRIMASK** w sekcjach krytycznych.
- Lista śpiących dostanie drugie zastosowanie: czekanie na semafor z limitem czasu. Zadanie będzie wtedy naraz w kolejce oczekujących na semafor i na liście śpiących, więc TCB dostanie drugie pole listy.
