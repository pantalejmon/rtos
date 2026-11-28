# 04 — Scheduler z priorytetami i czasem

> **W skrócie**
> - Każde zadanie dostaje **priorytet**. Zawsze działa najważniejsze zadanie, które jest gotowe; mniej ważne dostają procesor dopiero wtedy, gdy ważniejsze czekają.
> - `os_delay(500)` usypia zadanie na 500 ms bez marnowania procesora. W tym czasie działają inne zadania, a gdy wszystkie śpią, procesor też śpi (zadanie **idle**).
> - Scheduler znajduje najważniejsze zadanie **jedną instrukcją procesora** (`CLZ`), niezależnie od liczby zadań.
> - Na płytce i ekranie: podgląd zadań na żywo, taki mini `top` z Linuksa, z procentem zużycia procesora.

**Czego się nauczysz:** jak działają priorytety, kolejki gotowych zadań i bitmapa, jak zasypia i budzi się zadanie, po co jest zadanie idle, jak mierzyć zużycie procesora i jak zagłodzić system (żeby wiedzieć, jak tego nie robić).

**Potrzebujesz:** [03](03-przelaczanie-kontekstu.md) (zadania, PendSV, round-robin).

---

## 1. Co się zmieniło względem etapu 2

| Plik | Zmiana |
|---|---|
| `kernel/include/os.h` | priorytet działa, nowy stan „czeka”, pola `wake_tick` i `run_cycles`, nowe `os_delay`, `os_delay_until`, `os_cycles`, `os_idle_task` |
| `kernel/src/task.c` | przepisany: kolejki gotowych per priorytet, bitmapa, lista śpiących, idle, pomiar czasu |
| `port/cortex-m7/include/port.h` | `port_highest_bit()` (instrukcja CLZ), `port_cycles()` (licznik cykli) |
| `app/lcd_console.c` | odświeżanie ekranu w miejscu zamiast przewijania |
| `app/main.c` | demo: `top`, `led`, `obciazenie` + idle |

Port przełączania kontekstu (`context_switch.S`) **się nie zmienił**. PendSV dalej tylko woła `os_pick_next()` i nie wie nic o priorytetach. Cała nowa logika siedzi w jądrze, w czystym C.

## 2. Zasada: najważniejsze gotowe zadanie działa

**Większa liczba oznacza ważniejsze zadanie.** Priorytet 0 ma idle. Zadania o **równym** priorytecie dzielą się procesorem po 10 ms, jak w etapie 2.

> [!TIP]
> **Analogia: izba przyjęć w szpitalu.** Lekarz zawsze bierze najpilniejszego pacjenta z tych, którzy czekają w poczekalni. Pacjent, który poszedł na RTG, nie czeka w kolejce do lekarza: wraca do poczekalni dopiero z wynikiem. Pacjenci o tej samej pilności są przyjmowani po kolei. Gdy poczekalnia jest pusta, lekarz odpoczywa: to zadanie idle.

![Sekunda z życia schedulera](img/04_harmonogram.svg)

`obciazenie` liczy aktywnie przez 200 ms. Gdy w tym czasie obudzi się `led` albo `top`, `obciazenie` zostaje na chwilę wywłaszczone i wraca do pracy, gdy one skończą. Przez resztę czasu wszystkie zadania aplikacji śpią i działa idle, które usypia procesor.

## 3. Struktury jądra

Jądro trzyma trzy rzeczy:

1. **`ready[p]`**: dla każdego priorytetu p kolejkę zadań gotowych (pierwsze przyszło, pierwsze obsłużone).
2. **`ready_bitmap`**: 32-bitową liczbę, w której bit p = 1 znaczy „w `ready[p]` ktoś czeka”.
3. **`sleep_head`**: listę śpiących, posortowaną według godziny pobudki.

Każde zadanie jest naraz na co najwyżej jednej liście, dlatego TCB potrzebuje tylko jednego pola `next`. (W [05](05-synchronizacja.md) dojdzie drugie.)

> [!NOTE]
> **Dla dociekliwych: niezmiennik.** Działające zadanie zawsze jest **pierwsze** w kolejce swojego priorytetu. Dzięki temu uśpienie go (zdejmij pierwsze) i przesunięcie na koniec po kwancie (pierwsze na koniec) to operacje natychmiastowe, bez szukania. Zadanie wywłaszczone przez ważniejsze zostaje pierwsze w swojej kolejce, więc gdy ważniejsze zaśnie, wróci dokładnie to samo zadanie.

## 4. Wybór zadania w jednej instrukcji: `CLZ`

![Bitmapa i CLZ](img/04_bitmapa_clz.svg)

```c
tcb_t *next = ready[port_highest_bit(ready_bitmap)].head;
```

`port_highest_bit(x)` to `31 - __CLZ(x)`. `CLZ` (*count leading zeros*) to instrukcja procesora: liczy zera przed pierwszą jedynką. Dla bitmapy `...0000 1111` daje 28, więc najwyższy gotowy priorytet to 31 − 28 = 3.

Bez tej instrukcji trzeba by przejść pętlą po 32 priorytetach albo po wszystkich zadaniach. Z nią czas wyboru jest **stały**, niezależny od liczby zadań. W systemie czasu rzeczywistego to ważniejsze niż sama szybkość: najgorszy przypadek jest równy typowemu. Stąd limit 32 priorytetów, czyli tyle bitów, ile ma jedno słowo.

> [!NOTE]
> **Dla dociekliwych:** `port_highest_bit` jest w porcie, a nie w jądrze. Cortex-M0 nie ma instrukcji `CLZ` i port dla niego musiałby to zrobić inaczej (np. tablicą). Jądro dalej by działało.

## 5. Usypianie i budzenie

### `os_delay(ticks)`

```
zadanie                                  SysTick (co 1 ms)
  os_delay(500)                            dla każdego, komu minął czas:
    zdejmij mnie z kolejki gotowych            zdejmij z listy śpiących
    stan = czeka, pobudka = teraz + 500        stan = gotowe, na koniec swojej kolejki
    wpisz na listę śpiących (w porządku)       ważniejsze od tego, co działa? → przełącz
    przełącz na kogoś innego
    …śpię…
  ◄── wracam tutaj po pobudce
```

Lista śpiących jest posortowana, więc SysTick co milisekundę sprawdza tylko jej początek. Koszt sortowania ponosi `os_delay` (raz), a nie przerwanie co 1 ms.

> [!WARNING]
> **Pułapka: przekręcenie licznika.** Licznik ticków to 32 bity, więc przekręca się po ~49 dniach. Porównanie „czy już pora?” musi to wytrzymać: `(int32_t)(teraz - pobudka) >= 0`, a nie `teraz >= pobudka`. To drugie przestaje działać w chwili przekręcenia, czyli po 49 dniach pracy urządzenia, w najmniej spodziewanym momencie.

### `os_delay_until`: zadania okresowe bez „pływania”

```c
uint32_t t = os_ticks();
for (;;) {
    os_delay_until(&t, 1000);   // pobudka w t+1000, t+2000, t+3000…
    praca();                    // nawet gdy trwa 30 ms, następna pobudka się nie przesunie
}
```

Z `os_delay(1000)` pobudki byłyby co 1000 ms **plus czas pracy**, więc po godzinie zegar odjechałby o sekundy. `os_delay_until` liczy od poprzedniego **terminu**, nie od „teraz”. Zadanie `top` mierzy swoje spóźnienie: 0 ms. W etapie 2 raport spóźniał się do 30 ms.

### Zadanie idle

```c
static void idle_task(void *arg) {
    for (;;)
        port_wait_for_interrupt();    // WFI: procesor śpi do następnego przerwania
}
```

`os_start()` tworzy je samo, z priorytetem 0. Musi istnieć, bo PendSV zawsze musi mieć dokąd przełączyć. Gdy wszystkie zadania czekają, idle usypia procesor. SysTick go budzi; jeśli przy okazji obudziło się jakieś zadanie, PendSV od razu na nie przełącza.

> [!WARNING]
> **Pułapka:** idle nigdy nie może czekać (`os_delay`). Wtedy bitmapa byłaby pusta i `CLZ` nie miałby czego szukać.

## 6. Kwant czasu tylko dla równych

Kwant 10 ms liczy się tylko wtedy, gdy w kolejce bieżącego priorytetu jest jeszcze ktoś gotowy. Samotne zadanie nie jest co 10 ms niepotrzebnie przerywane. Dlatego w demie jest tylko ~7 przełączeń na sekundę, a nie ~130 jak w etapie 2.

`os_yield()` też oddaje procesor tylko zadaniom o **tym samym** priorytecie. Zadanie o priorytecie 3, które w pętli woła `os_yield()`, nigdy nie odda procesora zadaniu o priorytecie 1. Do tego służy `os_delay()`.

## 7. Pomiar zużycia procesora

Cortex-M7 ma licznik `DWT->CYCCNT`, który rośnie o 1 z każdym taktem (216 mln na sekundę). Przy każdym przełączeniu jądro dopisuje zadaniu, które właśnie oddaje procesor, ile cykli działało:

```c
uint32_t now = port_cycles();
cur->run_cycles += now - last_switch_cycles;
last_switch_cycles = now;
```

`top` co sekundę liczy różnice: zużycie = przyrost cykli zadania ÷ przyrost wszystkich cykli.

> [!NOTE]
> **Dla dociekliwych: dlaczego nie prościej, licząc ticki?** Kusi rozwiązanie „co tick dopisz 1 temu, kto teraz działa”. Ale zadania budzone przez SysTick wykonują się zaraz po nim i zasypiają przed następnym tickiem. Próbkowanie co tick zawsze trafiałoby wtedy w idle i pokazywało 0% dla `led` czy `top`, niezależnie od tego, ile naprawdę liczą. Licznik cykli przy przełączeniu jest dokładny.

QEMU nie emuluje licznika cykli, więc tam w kolumnie CPU są kreski. Czas obsługi przerwań wlicza się zadaniu, które przerwały.

> [!WARNING]
> **Licznik cykli śpi razem z rdzeniem.** W `WFI` STM32 wyłącza zegar rdzenia, a z nim staje `DWT->CYCCNT`. Idle śpi prawie cały czas, więc jego czas by się nie liczył. Wtedy „wszystkie cykle” to tylko te, w których rdzeń nie spał, i `top` pokazuje ~99% CPU podzielone między budzące się zadania, przy idle ~0%. Zegar w uśpieniu zostawia bit `DBGMCU->CR` DBG_SLEEP. Ustawia go OpenOCD przy każdym podłączeniu (flash, `tools/screenshot.py`), a kasuje dopiero **odłączenie zasilania**, bo zwykły reset go nie zeruje. Bez tej poprawki pomiar był więc poprawny po wgraniu programu i błędny po wyjęciu i włożeniu kabla USB. Teraz `bsp_init()` ustawia ten bit sam (trochę więcej prądu w uśpieniu w zamian za uczciwy pomiar). Inne wyjście to licznik czasu na zwykłym timerze, który w uśpieniu chodzi dalej. Tak robi np. FreeRTOS w statystykach czasu działania.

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

| Wartość | Co znaczy |
|---|---|
| **obciazenie 39,9%** | zgodnie z założeniem: 200 ms pracy na 500 ms |
| **top 3,3%** | tylko formatuje kilka linii tekstu, a jednak 3,3%. To `printf` przez UART z czekaniem na każdy znak: ~7 linii × 60 znaków × 87 µs ≈ 36 ms na sekundę. Procesor nic nie liczy, tylko czeka. Naprawi to DMA w [06](06-sterowniki.md) |
| **led 0,0%** | przełączenie diody to kilkadziesiąt cykli na pół sekundy |
| **idle 56,6%** | tyle czasu procesor śpi |
| **stan** | `top` zawsze „dziala”, bo to on wypisuje tabelę |

Na ekranie ta sama tabela odświeża się w miejscu: `top` przed wypisaniem woła `lcd_console_home()`, a po nim `lcd_console_clear_below()`.

Sprawdziliśmy też w QEMU zadanie o priorytecie 5 tworzone z `top` (priorytet 3). Startuje w tym samym ticku, czyli od razu wywłaszcza zadanie, które je utworzyło. Po trzech przebiegach jego funkcja wraca, a zadanie przechodzi w stan „koniec”.

---

## Sprawdź sam

1. **Zagłodzenie.** Zmień w `obciazenie` `os_delay(300)` na pustą pętlę bez końca. Dioda dalej miga, tabela dalej się odświeża, ale idle spada do 0%. Teraz daj `obciazenie` priorytet 3, wyższy niż `led`. Dioda staje. Wniosek, najważniejsza reguła RTOS-a: **im wyższy priorytet, tym krócej zadanie może działać bez czekania.**
2. **Dwa zadania o równym priorytecie.** Dodaj drugie `obciazenie` z tym samym priorytetem. Kiedy oba liczą naraz, dzielą się procesorem po 10 ms. Liczba przełączeń na sekundę wyraźnie wzrośnie.
3. **Koszt przełączenia.** `os_cycles()` daje licznik cykli. Zmierz, ile trwa `os_yield()` tam i z powrotem między dwoma zadaniami o tym samym priorytecie.

## Słowniczek

- **priorytet**: ważność zadania; większa liczba = ważniejsze.
- **kolejka gotowych**: zadania, które mogą działać, posortowane według priorytetu i kolejności przyjścia.
- **bitmapa**: liczba, w której każdy bit coś znaczy (tu: „jest gotowe zadanie o tym priorytecie”).
- **CLZ**: instrukcja „policz zera z przodu”.
- **zadanie idle**: zadanie bezczynności; usypia procesor.
- **WFI**: instrukcja „śpij do przerwania”.
- **zagłodzenie**: zadanie nigdy nie dostaje procesora, bo ważniejsze nie oddają go dobrowolnie.

Pełny słowniczek: [docs/README.md](README.md#słowniczek).

---

[← 03a — Konsola na ekranie](03a-konsola-lcd.md) · [Spis treści](README.md) · [05 — Synchronizacja →](05-synchronizacja.md)
