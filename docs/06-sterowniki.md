# 06 — Sterowniki pod RTOS-em

Ten dokument opisuje etap 5 z planu: sterowniki, które łączą sprzęt (DMA, przerwania, akceleratory) z obiektami RTOS-a z etapu 4. Powstały trzy:

| Sterownik | Sprzęt | Co daje |
|---|---|---|
| `drivers/console.c` | USART1 + DMA2 | `printf` nie zajmuje procesora w czasie wysyłania (0,16 ms zamiast 133 ms na 1,5 KB) |
| `drivers/display.c` | DMA2D (Chrom-ART) | czyszczenie i przewijanie ekranu sprzętowo |
| `drivers/i2c.c` + `touch.c` | I2C3 + FT5336 | dotyk: zadanie śpi, dopóki nikt nie dotknie ekranu |

Przy okazji ekran przeszedł na **SDRAM** (8 MB przez FMC) i **pełny kolor** RGB565.

## 1. Nowa warstwa: `drivers/`

```
app ──► drivers ──► kernel ──► port
  │        └──────► bsp
  └─────────────────────────────────►
```

- **BSP** zna rejestry: uruchamia transfer DMA, obsługuje przerwanie i woła słaby callback (`bsp_console_tx_done_callback`, `bsp_gfx_done_callback`, `bsp_i2c_done_callback`). O RTOS-ie nic nie wie.
- **Sterownik** zna RTOS i płytkę wyłącznie przez `bsp.h`. Ma mutex, semafor i nadpisuje callbacki BSP. Działa bez zmian na każdej płytce, która ma te funkcje w BSP.
- **Aplikacja** woła `console_write()` czy `display_fill()` jak zwykłe funkcje, które „po prostu trwają”.

Na QEMU BSP udaje sprzęt: „DMA” wysyła od razu i od razu woła callback, a I2C i DMA2D zgłaszają brak. Sterowniki nie potrzebują osobnych `#ifdef`.

## 2. Wzór sterownika: mutex, start, semafor, przerwanie

```
zadanie                          sprzęt                     przerwanie
───────                          ──────                     ──────────
mutex_lock        (jeden użytkownik sprzętu naraz)
przygotuj bufor
start ─────────────────────────► pracuje sam ──┐
sem_take … śpi, CPU wolny …                    └──────────► koniec: sem_give
     ◄─────────────────────────────────────────────────────┘
mutex_unlock
```

Ten sam kształt mają wszystkie trzy sterowniki. Dla zadania wywołanie wygląda jak synchroniczne: `console_write()` wraca, gdy wszystko wysłane. Ale w trakcie zadanie śpi, a procesor dostają inne zadania albo idle.

### UART z DMA (`drivers/console.c`)

```c
void console_write(const char *buf, size_t len) {
    os_mutex_lock(&tx_mutex, OS_WAIT_FOREVER);
    while (len > 0) {
        …kopiuj do tx_buf, zamieniając '\n' na "\r\n"…
        bsp_console_tx_dma_start(tx_buf, n);       // DMA2 strumień 7, kanał 4 → USART1->TDR
        os_sem_take(&tx_done, OS_WAIT_FOREVER);    // ← śpimy
    }
    os_mutex_unlock(&tx_mutex);
}
void bsp_console_tx_done_callback(void) { os_sem_give(&tx_done); }   // przerwanie DMA
```

Pod `printf` podpina się przez słabą funkcję `console_output_write()` w `syscalls.c`. Ten sam mechanizm `weak` co od początku projektu.

Trzy szczegóły:

- **Bufor DMA w SRAM1** (`BSP_DMA_MEM`), nie w DTCM, i z `SCB_CleanDCache_by_Addr` przed startem. To drugi raz problem spójności cache (pierwszy był w [03a](03a-konsola-lcd.md#4-d-cache-dlaczego-bsp_display_flush)): DMA czyta z RAM-u, a świeżo zapisany bufor może jeszcze siedzieć w cache.
- **Przed `os_start()` i w przerwaniu** sterownik pisze po staremu, znak po znaku, bo nie ma czego uśpić. Dlatego banner w `main()` działa.
- **Odbiór** przeszedł z `main.c` do sterownika: przerwanie wkłada bajty do kolejki, a `console_getc(timeout)` je wyjmuje.

### Pomiar: komenda `bench`

`bench` wysyła 20 linii (1540 B na linii) i mierzy czas oraz cykle procesora zużyte przez zadanie `konsola` (`run_cycles` z etapu 3). `bench poll` robi to samo znak po znaku.

```
bench (DMA, start w 216 ms sekundy): 1540 B w 133 ms, procesor zajety przez zadanie: 0.16 ms
bench (odpytywanie):                 1540 B w 133 ms, procesor zajety przez zadanie: 133.58 ms
```

Czas na linii jest ten sam, bo 115200 bit/s to fizyczny limit. Różnica jest w procesorze: 0,16 ms to 7 przełączeń i kopiowanie do bufora, a przez pozostałe 99,9% czasu procesor robi coś innego.

### Ciekawostka: czasem 170 ms zamiast 133

```
bench (DMA, start w 335 ms sekundy): 1540 B w 133 ms
bench (DMA, start w 441 ms sekundy): 1540 B w 169 ms
bench (DMA, start w 453 ms sekundy): 1540 B w 170 ms
bench (DMA, start w 661 ms sekundy): 1540 B w 133 ms
```

Wolniej jest zawsze wtedy, gdy transfer zachodzi na okno 500–550 ms sekundy. Wtedy zadanie `niski` ze scenariusza inwersji ([05](05-synchronizacja.md#6-mutex-i-inwersja-priorytetów)) trzyma mutex i dziedziczy priorytet 5 od `wysoki`. Przez ~40 ms aktywnie liczy z priorytetem wyższym niż `konsola` (4). Przerwanie DMA daje semafor, ale `konsola` nie może się wykonać i zlecić następnej porcji, więc UART stoi.

To dobra lekcja o dziedziczeniu priorytetu. Rozwiązuje inwersję, ale podniesione zadanie na chwilę wyprzedza **wszystkich** pośrednich, nie tylko tego, który powodował problem. Dlatego sekcje pod mutexem mają być krótkie. Lekarstwo po stronie sterownika: zlecać następną porcję prosto z przerwania (podwójne buforowanie), żeby DMA nie czekało na zadanie (ćwiczenie 2).

## 3. SDRAM (`bsp.c`, `sdram_init`)

Na płytce jest kość MT48LC4M32B2 podłączona przez FMC. Szyna ma 16 bitów, więc widać 8 MB pod adresem `0xC000_0000`.

1. **39 pinów** w trybie AF12 (porty C–H), z najwyższą szybkością zboczy, bo SDCLK to 108 MHz.
2. **`SDCR1`**: geometria kości (8 bitów kolumny, 12 wiersza, 4 banki, 16 bitów danych), CAS 2, SDCLK = HCLK/2.
3. **`SDTR1`**: czasy w taktach SDCLK (`TRCD`, `TRP`, `TWR`…), wartości jak w BSP od ST.
4. **Sekwencja startowa** z noty kości: zegar, 100 µs, precharge wszystkich banków, 8× auto-refresh, zapis rejestru trybu.
5. **`SDRTR`**: częstotliwość odświeżania. Dynamiczna pamięć traci dane po kilkudziesięciu ms, jeśli każdy z 4096 wierszy nie jest odświeżany co 64 ms.
6. **Szybki test** na adresach będących potęgami dwójki. Wykrywa zwarte lub przerwane linie adresowe.

### MPU: dlaczego bez tego nie działa `memset`

W domyślnej mapie pamięci Cortex-M7 obszar `0xA000_0000–0xDFFF_FFFF` to **pamięć urządzenia** (Device). Nie ma tam cache, ale też nie są dozwolone dostępy niewyrównane. `memcpy` czy `memset` z newliba ich używają, co kończy się UsageFault.

Jeden region MPU zmienia typ tego obszaru:

```c
ARM_MPU_SetRegion(ARM_MPU_RBAR(0, 0xC0000000),
                  ARM_MPU_RASR(1,            /* XN: z SDRAM nie wykonujemy kodu */
                               ARM_MPU_AP_FULL,
                               1, 0, 0, 0,   /* TEX=1, C=0, B=0: Normal, bez cache */
                               0, ARM_MPU_REGION_SIZE_8MB));
ARM_MPU_Enable(MPU_CTRL_PRIVDEFENA_Msk);     /* reszta pamięci: mapa domyślna */
```

To **zwykła pamięć bez cache**. Procesor, DMA2D i LTDC zawsze widzą to samo, więc `bsp_display_flush()` sprowadza się do bariery `DSB`. Trzecie podejście do spójności cache (po `SCB_CleanDCache` w 03a i w UART DMA): nie keszować wcale. Kosztuje to wydajność odczytów, co pokazuje `memtest`:

```
memtest: 7936 KB, bledow: 0, zapis 47 ms, odczyt 196 ms
```

Zapis idzie przez bufor zapisu rdzenia (~170 MB/s). Odczyt bez cache czeka na każde słowo (~40 MB/s). Na bufor ramki to nie ma znaczenia, ale do dużych danych liczonych przez procesor lepszy byłby region keszowalny z ręcznym clean/invalidate.

## 4. DMA2D (`drivers/display.c`)

DMA2D (Chrom-ART) to DMA, które rozumie prostokąty i formaty pikseli:

| Tryb | Użycie | Rejestry |
|---|---|---|
| R2M (rejestr → pamięć) | wypełnij prostokąt kolorem | `OCOLR`, `OMAR`, `OOR`, `NLR` |
| M2M (pamięć → pamięć) | skopiuj prostokąt | `FGMAR`, `FGOR`, `OMAR`, `OOR`, `NLR` |

`OOR` / `FGOR` (offset) to liczba pikseli do pominięcia na końcu każdej linii prostokąta, czyli `szerokość_bufora − szerokość_prostokąta`. Dzięki temu jeden rozkaz wypełnia okienko 9×9 w środku ekranu 480×272.

Konsola LCD używa DMA2D do:

- **czyszczenia** reszty wiersza i ekranu (R2M),
- **przewijania**, czyli kopii 23 wierszy tekstu (~240 KB) o wiersz w górę (M2M). Źródło jest za celem, więc DMA2D, który czyta przed zapisem, może kopiować w nakładających się obszarach.

Znaki rysuje dalej procesor. Glif ma 66 pikseli, a konfiguracja DMA2D i przełączenie zadania kosztowałyby więcej niż samo rysowanie.

Jedna różnica względem konsoli: `display_fill()` jest używane już przed `os_start()`, do czyszczenia ekranu przy starcie. Wtedy sterownik odpytuje bit `START`, a flaga `sem_mode` mówi przerwaniu, czy dać semafor. Bez niej semafor zostałby „naładowany na zapas” i pierwsze prawdziwe czekanie skończyłoby się, zanim DMA2D skończy.

## 5. Kolory: sekwencje ANSI

Pulpit jest kolorowy na ekranie i w terminalu jednocześnie. `render()` wstawia standardowe sekwencje ANSI:

```c
#define C_TITLE  "\x1b[1;33m"     // jasny żółty
#define C_HOT    "\x1b[1;31m"     // jasny czerwony: zadanie zużywa >= 10% CPU
#define C_OFF    "\x1b[0m"
```

Terminal (CLion, picocom) rozumie je sam, a `lcd_console` ma mały parser stanów (`ESC` → `[` → liczby → `m`), który zamienia je na kolory RGB565. Jeden kod daje kolorowe wyjście w obu miejscach.

## 6. Dotyk: I2C na przerwaniach (`drivers/i2c.c`, `touch.c`)

### I2C w STM32F7

Układ I2C w F7 sam generuje START, adres, potwierdzenia i STOP. Program podaje tylko adres, liczbę bajtów (`NBYTES`) i reaguje na flagi:

```
zapis numeru rejestru, potem odczyt (powtórzony START):

START 0x38+W │ 0xA8 │ START 0x38+R │ dane │ STOP
      CR2: NBYTES=1   TC → CR2: RD_WRN, NBYTES=1, AUTOEND   STOPF → koniec
      TXIS → TXDR = 0xA8             RXNE → dane = RXDR
```

Cała transakcja dzieje się w `I2C3_EV_IRQHandler`, który jest małą maszyną stanów w `bsp.c`. Po STOP woła callback, a ten daje semafor. Przy 100 kHz bajt trwa ~90 µs, więc odczyt pozycji palca (~0,7 ms) to dla zadania jedno uśpienie.

`NACK` (nikt nie potwierdził adresu) też kończy się STOP-em, a `i2c_transfer()` zwraca `OS_ERROR`. Komenda `i2cscan` próbuje odczytać bajt z każdego adresu i pokazuje, kto odpowiada:

```
i2c: 0x1a 0x38          ← kodek audio WM8994 i kontroler dotyku FT5336
```

### FT5336

| Rejestr | Zawartość |
|---|---|
| `0x02` | liczba palców (0–5) |
| `0x03–0x06` | pozycja pierwszego palca, 12 bitów na oś |
| `0xA8` | identyfikator: `0x51` |

Dwie pułapki, na które trafiliśmy:

1. **Kontroler startuje ~200 ms po resecie.** Jego reset jest połączony z resetem płytki. Pierwsze zapytanie zaraz po starcie dostawało NACK, choć `i2cscan` kilka sekund później znajdował układ. `touch_init()` próbuje więc do 10 razy co 50 ms. W RTOS-ie to nic nie kosztuje, bo zadanie śpi.
2. **Osie są zamienione.** Panel jest zamontowany „na boku”: rejestry „X” kontrolera (0–271) biegną wzdłuż krótszego boku ekranu, a „Y” (0–479) wzdłuż dłuższego. Bez zamiany ślad palca rysował się w odbiciu względem przekątnej. Sterownik ST dla tej płytki robi to samo (`TS_SWAP_XY`).

### Zadanie `dotyk`

```c
for (;;) {
    touch_wait(prev ? 20 : 200);     // semafor od linii INT (PI13 → EXTI13)
    touch_read(&st);                 // I2C: liczba palców i pozycja
    …ślad palca: lcd_console_dot(x, y, fiolet)…
}
```

Ślad palca znika przy najbliższym odświeżeniu pulpitu (co sekundę), a nie po puszczeniu palca. `top` przerysowuje tekst i czyści resztę ekranu, nie wiedząc nic o śladach. Trwałe rysowanie to ćwiczenie 4.

Bez dotyku zadanie śpi do przerwania. Limit 200 ms to zabezpieczenie na wypadek zgubionego zbocza. W trakcie dotyku czyta co 20 ms, żeby śledzić ruch. Linia INT ma wspólny wektor z przyciskiem (EXTI 10–15), więc `EXTI15_10_IRQHandler` sprawdza obie flagi.

## 7. Pulpit

Pulpit z płytki (kolory na ekranie i w terminalu):

```
=== rtos - etap 5: sterowniki ===                   t = 3 s
zadanie    prio  stan       CPU  stos [B]  uruchomien
top           6  dziala    0.4%   716/2048         48
wysoki        5  spi       0.0%   116/1024          7
konsola       4  czeka     0.0%   196/2048          1
przycisk      4  czeka     0.0%   100/2048          1
dotyk         4  czeka     0.0%   172/1024         32
sredni        3  spi      19.9%   100/1024         10
led           2  spi       0.0%    92/1024          6
niski         1  spi       4.9%   100/1024         10
idle          0  gotowe   74.5%    68/512          77
…
dotyk: FT5336, x=0 y=0 palcow 0, dotkniec 0, przerwan INT 0, bledow I2C 0
ekran: RGB565 w SDRAM (wolne 7936 KB), DMA2D: 67 operacji
```

`top` uruchamia się kilkadziesiąt razy na sekundę, a nie raz. Każda operacja DMA2D przy rysowaniu pulpitu to uśpienie i obudzenie na semaforze.

Komendy konsoli (`help`): `top`, `bench`, `bench poll`, `memtest`, `i2cscan`, `reset`.

## 8. Ćwiczenia

1. **Zgubione przerwanie.** Zakomentuj `os_sem_give` w `bsp_console_tx_done_callback`. Pierwszy `printf` z zadania zawiesi zadanie na zawsze, a pulpit pokaże `konsola` w stanie `czeka`. Teraz zmień `OS_WAIT_FOREVER` w `console_write` na 100 ms i zobacz, że system przeżywa. Tak się zabezpiecza sterowniki w produkcji.
2. **Podwójne buforowanie.** Daj sterownikowi konsoli dwa bufory: zadanie wypełnia jeden, a DMA wysyła drugi. Następną porcję zleca przerwanie. Sprawdź `bench` startujący ok. 450 ms sekundy: czas nie powinien już rosnąć do 170 ms.
3. **Keszowalna SDRAM.** Zmień region MPU na keszowalny (`C=1, B=1`) i uruchom `memtest`: odczyt przyspieszy kilka razy. Potem zobacz, co się dzieje z ekranem: DMA2D i LTDC nie widzą zmian z cache. Dopisz `SCB_CleanDCache_by_Addr` w `bsp_display_flush()`.
4. **Rysowanie palcem.** Zrób osobne zadanie „tablica”, które przy dotyku przełącza ekran na pusty i rysuje linie między kolejnymi pozycjami palca, a po 5 s bez dotyku wraca do pulpitu.
