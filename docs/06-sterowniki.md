# 06 — Sterowniki pod RTOS-em

> **W skrócie**
> - Sterownik w RTOS-ie zleca pracę sprzętowi (np. „wyślij te 256 bajtów”), a zadanie **zasypia**, dopóki sprzęt nie skończy. Procesor w tym czasie robi coś innego.
> - Wszystkie nasze sterowniki działają według jednego wzoru: **mutex → start → semafor → przerwanie**.
> - Powstały trzy: UART z **DMA** (wysyłanie tekstu prawie nie kosztuje procesora), **DMA2D** (sprzętowe rysowanie prostokątów) i **dotyk** przez I2C.
> - Przy okazji ekran przeniósł się do zewnętrznej pamięci **SDRAM** (8 MB) i dostał pełny kolor.

**Czego się nauczysz:** czym jest DMA i dlaczego oszczędza procesor, jak wygląda wzór sterownika pod RTOS-em, jak uruchomić zewnętrzną pamięć SDRAM i po co jest MPU, jak działa akcelerator grafiki DMA2D, jak rozmawia się z układem przez I2C i jak zdiagnozować sterownik, który „nie działa”.

**Potrzebujesz:** [05](05-synchronizacja.md) (semafor, mutex, strefy przerwań), [03a](03a-konsola-lcd.md) (ekran, cache).

---

## 1. Co to jest DMA i po co

Do tej pory wysyłanie tekstu wyglądało tak: procesor wpisuje znak do UART-u, **czeka** ~87 µs, aż UART go wyśle, wpisuje następny, czeka… Przez cały czas transmisji procesor nie robi nic pożytecznego.

**DMA** (*Direct Memory Access*) to osobny układ w mikrokontrolerze, który sam przenosi dane, np. z pamięci do UART-u, bajt po bajcie, w tempie, jakie UART wyznacza. Procesor tylko mówi: „stąd, tyle bajtów, dokąd” i jest wolny.

> [!TIP]
> **Analogia: kurier.** Zamiast samemu zanosić 1500 listów jeden po drugim (odpytywanie), dajesz paczkę kurierowi (DMA) i wracasz do pracy. Kurier dzwoni (przerwanie), gdy skończy.

![DMA kontra odpytywanie](img/06_dma_vs_odpytywanie.svg)

Pomiar z płytki, komenda `bench`, 1540 bajtów:

| Tryb | Czas na linii | Procesor zajęty |
|---|---|---|
| odpytywanie (`bench poll`) | 133 ms | **133,58 ms**, cały czas |
| DMA (`bench`) | 133 ms | **0,16 ms** |

Czas transmisji jest ten sam, bo 115200 bitów na sekundę to fizyczny limit. Ale z DMA przez 99,9% tego czasu procesor robi coś innego.

## 2. Nowa warstwa: `drivers/`

```
app ──► drivers ──► kernel ──► port
  │        └──────► bsp
  └─────────────────────────────────►
```

| Warstwa | Co wie | Przykład |
|---|---|---|
| **BSP** | zna rejestry. Uruchamia DMA, obsługuje przerwanie i woła „słaby” callback. **O RTOS-ie nic nie wie** | `bsp_console_tx_dma_start()`, `bsp_console_tx_done_callback()` |
| **sterownik** | zna RTOS i sprzęt (ten tylko przez `bsp.h`). Ma mutex i semafor, nadpisuje callbacki BSP | `drivers/console.c` |
| **aplikacja** | woła zwykłe funkcje, które „po prostu trwają” | `console_write()`, `printf` |

W QEMU BSP udaje sprzęt: „DMA” wysyła od razu i od razu woła callback, a I2C i DMA2D zgłaszają brak. Sterowniki nie potrzebują osobnych `#ifdef`.

## 3. Wzór sterownika: mutex, start, semafor, przerwanie

![Wzór sterownika](img/06_wzorzec_sterownika.svg)

```c
void console_write(const char *buf, size_t len) {
    os_mutex_lock(&tx_mutex, OS_WAIT_FOREVER);   // 1. jeden użytkownik sprzętu naraz
    while (len > 0) {
        …skopiuj porcję do tx_buf, zamieniając '\n' na "\r\n"…
        bsp_console_tx_dma_start(tx_buf, n);     // 2. start: DMA pracuje samo
        os_sem_take(&tx_done, OS_WAIT_FOREVER);  // 3. zadanie zasypia
    }
    os_mutex_unlock(&tx_mutex);
}

void bsp_console_tx_done_callback(void) {        // 4. przerwanie DMA: koniec
    os_sem_give(&tx_done);                       //    → budzi zadanie
}
```

Ten sam kształt mają wszystkie trzy sterowniki. Dla zadania wywołanie wygląda zwyczajnie: `console_write()` wraca, gdy wszystko wysłane. W środku zadanie śpi, a procesor dostają inne zadania albo idle.

### Szczegóły UART z DMA (`drivers/console.c`)

- **Pod `printf`** sterownik podpina się przez słabą funkcję `console_output_write()` w `syscalls.c`, tym samym mechanizmem `weak` co od początku projektu.
- **Bufor DMA leży w SRAM1** (`BSP_DMA_MEM`), nie w DTCM. Przed startem robimy `SCB_CleanDCache_by_Addr`: drugi raz spotykamy problem cache z [03a](03a-konsola-lcd.md#4-pamięć-podręczna-cache-dlaczego-zapisałem-a-ekran-tego-nie-widzi).
- **Przed `os_start()` i w przerwaniu** sterownik pisze po staremu, znak po znaku, bo nie ma kogo uśpić. Dlatego banner w `main()` działa.
- **Odbiór** przeszedł z `main.c` do sterownika: przerwanie wkłada bajty do kolejki, `console_getc()` je wyjmuje.

> [!NOTE]
> **Dla dociekliwych: skąd DMA wie, że UART jest gotowy?** UART zgłasza DMA sygnał „rejestr nadawczy pusty, daj następny bajt” (bit `DMAT`). Na F746 to DMA2, strumień 7, kanał 4. Mapowanie „który strumień dla którego układu” jest w tabeli w dokumentacji układu (RM0385, „DMA2 request mapping”).

### Ciekawostka: czasem 170 ms zamiast 133

```
bench (DMA, start w 335 ms sekundy): 1540 B w 133 ms
bench (DMA, start w 441 ms sekundy): 1540 B w 169 ms
bench (DMA, start w 453 ms sekundy): 1540 B w 170 ms
bench (DMA, start w 661 ms sekundy): 1540 B w 133 ms
```

Wolniej jest zawsze wtedy, gdy wysyłanie nakłada się na okno 500–550 ms sekundy. To wtedy zadanie `niski` ze scenariusza inwersji ([05](05-synchronizacja.md#7-mutex-i-inwersja-priorytetów)) trzyma mutex i **dziedziczy priorytet 5**. Przez ~40 ms liczy z priorytetem wyższym niż `konsola` (4). Przerwanie DMA daje semafor, ale `konsola` nie może się wykonać i zlecić następnej porcji, więc UART stoi.

> [!TIP]
> **Lekcja:** dziedziczenie priorytetu rozwiązuje inwersję, ale podniesione zadanie na chwilę wyprzedza **wszystkich** pośrednich, nie tylko winowajcę. Dlatego fragmenty pod mutexem mają być krótkie. Po stronie sterownika lekarstwem jest zlecanie kolejnej porcji prosto z przerwania (ćwiczenie 2).

## 4. SDRAM: 8 MB zewnętrznej pamięci

Na płytce obok mikrokontrolera jest osobna kość pamięci, MT48LC4M32B2. Podłączona jest przez kontroler **FMC**, ma 16-bitową szynę i 8 MB widocznych pod adresem `0xC000_0000`. Przechowuje bufor ramki w pełnym kolorze (255 KB), na który w wewnętrznej pamięci nie było miejsca.

**SDRAM to pamięć dynamiczna:** każda komórka to mały kondensator, który się rozładowuje. Kontroler musi co chwilę odświeżać każdy wiersz, inaczej dane znikają po kilkudziesięciu milisekundach.

Uruchomienie (`sdram_init` w `bsp.c`):

1. **39 pinów** w trybie AF12, z najwyższą szybkością zboczy, bo zegar pamięci to 108 MHz.
2. **Opis kości** (`SDCR1`): liczba kolumn, wierszy i banków, szerokość szyny, opóźnienie CAS.
3. **Czasy** (`SDTR1`): ile taktów musi minąć między poleceniami. Wartości z noty kości, przeliczone na takty zegara.
4. **Sekwencja startowa** z noty kości: włącz zegar, odczekaj 100 µs, „precharge” wszystkich banków, 8 odświeżeń, zapis trybu pracy.
5. **Częstotliwość odświeżania** (`SDRTR`): każdy z 4096 wierszy co 64 ms.
6. **Szybki test** na adresach będących potęgami dwójki. Wykrywa zwarte albo przerwane linie adresowe.

Pełny test robi komenda `memtest`:

```
memtest: 7936 KB, bledow: 0, zapis 47 ms, odczyt 196 ms
```

### MPU: dlaczego bez niego nie działa nawet `memset`

> [!WARNING]
> **Pułapka:** w domyślnej mapie pamięci Cortex-M7 obszar `0xA000_0000–0xDFFF_FFFF` to **pamięć urządzenia** (*Device*), przeznaczona na rejestry. Nie ma tam cache, ale nie są też dozwolone dostępy niewyrównane, a `memcpy` i `memset` ich używają. Efekt: UsageFault przy pierwszym `memset` na SDRAM.

**MPU** (*Memory Protection Unit*) pozwala zmienić „typ” wybranego obszaru pamięci. Jeden region robi z SDRAM zwykłą pamięć bez cache:

```c
ARM_MPU_SetRegion(ARM_MPU_RBAR(0, 0xC0000000),
                  ARM_MPU_RASR(1,            /* nie wykonujemy stąd kodu */
                               ARM_MPU_AP_FULL,
                               1, 0, 0, 0,   /* zwykła pamięć, bez cache */
                               0, ARM_MPU_REGION_SIZE_8MB));
ARM_MPU_Enable(MPU_CTRL_PRIVDEFENA_Msk);     /* reszta pamięci: mapa domyślna */
```

To trzecie podejście do spójności cache (rysunek w [03a](03a-konsola-lcd.md#4-pamięć-podręczna-cache-dlaczego-zapisałem-a-ekran-tego-nie-widzi), „rozwiązanie B”): **nie keszować wcale**. Procesor, DMA2D i ekran zawsze widzą to samo. Ceną jest wolniejszy odczyt: 40 MB/s zamiast kilkuset, co widać w `memtest`. Dla bufora ramki to bez znaczenia.

## 5. DMA2D: akcelerator grafiki (`drivers/display.c`)

**DMA2D** (ST nazywa go Chrom-ART) to DMA, które rozumie prostokąty i formaty pikseli:

| Tryb | Do czego | Przykład |
|---|---|---|
| **wypełnij** (R2M) | prostokąt jednym kolorem | czyszczenie wiersza, kwadracik pod palcem |
| **skopiuj** (M2M) | prostokąt z jednego miejsca w drugie | przewijanie: 23 wiersze tekstu (~240 KB) o wiersz w górę |

Jeden rozkaz potrafi wypełnić okienko 9 × 9 w środku ekranu 480 × 272. Wystarczy podać, ile pikseli pominąć na końcu każdej linii (rejestr `OOR`): `szerokość_ekranu − szerokość_okienka`.

Znaki dalej rysuje procesor. Glif ma 66 pikseli, a konfiguracja DMA2D i przełączenie zadania kosztowałyby więcej niż samo rysowanie.

> [!NOTE]
> **Dla dociekliwych: semafor „na zapas”.** `display_fill()` jest używane już przed `os_start()`, przy czyszczeniu ekranu na starcie. Wtedy sterownik nie śpi, tylko sprawdza w pętli bit `START`. Ale przerwanie DMA2D i tak przychodzi. Gdyby dało semafor, ten zostałby „naładowany na zapas” i pierwsze prawdziwe czekanie skończyłoby się, zanim DMA2D skończy pracę. Flaga `sem_mode` mówi przerwaniu, czy ktoś naprawdę czeka.

### Kolory: sekwencje ANSI

Pulpit jest kolorowy na ekranie i w terminalu jednocześnie. `render()` wstawia standardowe kody terminali:

```c
#define C_TITLE  "\x1b[1;33m"     // jasny żółty
#define C_HOT    "\x1b[1;31m"     // jasny czerwony: zadanie zużywa ≥ 10% procesora
#define C_OFF    "\x1b[0m"        // kolor domyślny
```

Terminal rozumie je sam, a konsola LCD ma mały parser (ESC → `[` → liczby → `m`), który zamienia je na kolory RGB565. Jeden kod daje kolorowe wyjście w obu miejscach.

## 6. Dotyk: I2C na przerwaniach (`drivers/i2c.c`, `touch.c`)

### I2C w pigułce

**I2C** to magistrala na dwóch przewodach: **SCL** (zegar) i **SDA** (dane). Jeden układ, *master* (u nas mikrokontroler), zaczyna rozmowę, a pozostałe (*slave*) mają adresy i odpowiadają, gdy ktoś je zawoła. Na naszej magistrali są dwa: kodek audio (adres 0x1A) i kontroler dotyku FT5336 (0x38).

![Transakcja I2C](img/06_i2c.svg)

Odczyt rejestru to: START, adres + „piszę”, numer rejestru, powtórzony START, adres + „czytam”, dane, STOP. Po każdym bajcie odbiorca potwierdza (**A**ck). Ostatni bajt odczytu master celowo kwituje **N**ack: „wystarczy”.

Układ I2C w STM32F7 sam generuje START, adres, potwierdzenia i STOP. Program podaje tylko adres i liczbę bajtów, a potem reaguje na flagi: „wyślij następny bajt” (`TXIS`), „przyszedł bajt” (`RXNE`), „koniec zapisu” (`TC`), „STOP” (`STOPF`). Cała transakcja dzieje się w przerwaniu, które jest małą maszyną stanów w `bsp.c`. Po STOP-ie przerwanie daje semafor, a zadanie się budzi.

### Kontroler dotyku FT5336

| Rejestr | Zawartość |
|---|---|
| `0x02` | liczba palców na ekranie (0–5) |
| `0x03–0x06` | pozycja pierwszego palca: 12 bitów na oś |
| `0xA8` | identyfikator układu: `0x51` |

Gdy ktoś dotknie ekranu, kontroler ściąga w dół linię **INT** (pin PI13). Przerwanie od tej linii daje semafor, a zadanie `dotyk` budzi się i czyta pozycję przez I2C. Bez dotyku zadanie śpi.

### Diagnostyka: dwie pułapki, na które trafiliśmy

> [!WARNING]
> **Pułapka 1: kontroler potrzebuje czasu na start.** Pierwsze uruchomienie: `dotyk: brak (I2C blad)`. Rejestry I2C wyglądały poprawnie, więc dodaliśmy komendę `i2cscan`, która pyta każdy adres po kolei:
> ```
> i2c: 0x1a 0x38          ← kodek audio i kontroler dotyku — oba odpowiadają!
> ```
> Kontroler był na miejscu, ale **kilka sekund po starcie**. Jego reset jest połączony z resetem płytki, a po resecie potrzebuje ~200 ms na start. `touch_init()` próbuje więc do 10 razy co 50 ms. W RTOS-ie to nic nie kosztuje, bo zadanie śpi między próbami.

> [!WARNING]
> **Pułapka 2: osie zamienione miejscami.** Ślad palca rysował się „w lustrzanym odbiciu”. Panel jest zamontowany na boku: rejestry „X” kontrolera (0–271) biegną wzdłuż **krótszego** boku ekranu, a „Y” (0–479) wzdłuż dłuższego. Wskazówka była w liczbach: dotyk w x = 268, a ekran ma w poziomie 480 pikseli. Po zamianie osi ślad jest pod palcem. Sterownik ST dla tej płytki robi to samo (`TS_SWAP_XY`).

Ślad palca (fioletowy kwadracik) znika przy najbliższym odświeżeniu pulpitu, co sekundę, a nie po puszczeniu palca: `top` przerysowuje ekran, nie wiedząc nic o śladach.

## 7. Pulpit i komendy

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

`top` uruchamia się kilkadziesiąt razy na sekundę, a nie raz: każda operacja DMA2D przy rysowaniu pulpitu to uśpienie i obudzenie na semaforze. Mimo to zużywa tylko 0,4% procesora, bo w etapie 3 było to 3,3%: nie wysyła już tabeli przez UART znak po znaku.

| Komenda | Co robi |
|---|---|
| `help` | lista komend |
| `top` | pulpit na UART (kolorowy w terminalu) |
| `bench` / `bench poll` | 1540 B przez DMA / znak po znaku, z pomiarem zajętości procesora |
| `memtest` | zapis i sprawdzenie całej wolnej SDRAM |
| `i2cscan` | które adresy odpowiadają na magistrali I2C |
| `reset` | zeruje maksimum w scenariuszu inwersji |

---

## Sprawdź sam

1. **Zgubione przerwanie.** Zakomentuj `os_sem_give` w `bsp_console_tx_done_callback`. Pierwszy `printf` z zadania zawiesi je na zawsze, a pulpit pokaże `konsola` w stanie `czeka`. Teraz zmień `OS_WAIT_FOREVER` w `console_write` na 100 ms i zobacz, że system przeżywa. Tak się zabezpiecza sterowniki w produkcji.
2. **Podwójne buforowanie.** Daj sterownikowi konsoli dwa bufory: zadanie wypełnia jeden, a DMA wysyła drugi. Następną porcję zleca przerwanie. Sprawdź `bench` startujący ok. 450 ms sekundy: czas nie powinien już rosnąć do 170 ms.
3. **Keszowalna SDRAM.** Zmień region MPU na keszowalny (`C=1, B=1`) i uruchom `memtest`: odczyt przyspieszy kilka razy. Potem zobacz, co się dzieje z ekranem: DMA2D i LTDC nie widzą zmian z cache. Dopisz `SCB_CleanDCache_by_Addr` w `bsp_display_flush()`.
4. **Rysowanie palcem.** Zrób zadanie „tablica”, które przy dotyku przełącza ekran na pusty i rysuje linie między kolejnymi pozycjami palca, a po 5 s bez dotyku wraca do pulpitu.

## Słowniczek

- **DMA**: układ, który sam przenosi dane, gdy procesor robi co innego.
- **sterownik**: kod łączący sprzęt z obiektami RTOS-a (mutex, semafor).
- **callback**: funkcja, którą niższa warstwa woła, żeby powiadomić wyższą (np. „DMA skończyło”).
- **SDRAM / FMC**: zewnętrzna pamięć dynamiczna / kontroler, przez który się z nią rozmawia.
- **MPU**: układ, który ustala typ i prawa dostępu dla obszarów pamięci.
- **DMA2D**: DMA dla grafiki (prostokąty, formaty pikseli).
- **I2C / master / slave / ACK**: dwuprzewodowa magistrala / układ, który zaczyna rozmowę / układ, który odpowiada / potwierdzenie odebrania bajtu.
- **RGB565**: kolor zapisany w 16 bitach: 5 bitów czerwieni, 6 zieleni, 5 niebieskiego.

Pełny słowniczek: [docs/README.md](README.md#słowniczek).

---

[← 05 — Synchronizacja](05-synchronizacja.md) · [Spis treści](README.md) · [07 — Sieć →](07-siec.md)
