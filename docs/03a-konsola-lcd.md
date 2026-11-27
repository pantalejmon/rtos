# 03a — Konsola na ekranie (dygresja)

> **W skrócie**
> - Wyświetlacz na płytce nie ma własnej pamięci. Obraz to zwykła tablica w RAM-ie, *bufor ramki*, a kontroler **LTDC** sam wysyła ją na ekran 60 razy na sekundę.
> - Żeby napisać literę, wystarczy wpisać do tej tablicy kilkadziesiąt bajtów.
> - Haczyk: procesor ma pamięć podręczną (**cache**), której kontroler ekranu nie widzi. Trzeba pamiętać, żeby wypchnąć zmiany do RAM-u.
> - Efekt: wszystko, co wypisuje `printf`, pojawia się też na ekranie (80 × 24 znaki).

**Czego się nauczysz:** jak działa wyświetlacz z kontrolerem LTDC, czym jest bufor ramki i paleta kolorów, dlaczego pamięci w układzie nie są sobie równe (DTCM a SRAM) i co to jest spójność cache.

**Potrzebujesz:** [02](02-srodowisko-i-pierwszy-start.md) (mapa pamięci, zegary).

> [!NOTE]
> To dygresja: wyświetlacz był w planie dopiero na etap 5. Konsola na ekranie przydała się jednak wcześniej, bo w [04](04-scheduler-priorytetowy.md) pokazuje podgląd zadań na żywo. Opisujemy tu pierwszą wersję (8 bitów na piksel w SRAM). W [06](06-sterowniki.md) bufor przeszedł do SDRAM, w pełnym kolorze i z akceleratorem grafiki.

---

## 1. Co doszło w repozytorium

| Plik | Warstwa | Zawartość |
|---|---|---|
| `bsp/include/bsp.h` | BSP | `bsp_display_init`, `bsp_display_flush`, hak `console_mirror_write` |
| `bsp/stm32f746g-disco/bsp.c` | BSP | piny ekranu, zegar piksela, konfiguracja LTDC |
| `bsp/stm32f746g-disco/STM32F746NGHx.ld` | BSP | podział RAM na DTCM i SRAM |
| `bsp/qemu-mps2-an500/bsp.c` | BSP | zaślepki: „ta płytka nie ma ekranu” |
| `app/lcd_console.c` | aplikacja | rysowanie znaków, zawijanie, przewijanie |
| `third_party/font6x12/` | — | font 6×12 z Terminus Font (licencja SIL OFL 1.1) |
| `tools/psf2c.py` | — | zamiana fontu konsoli Linuksa na tablicę w C |

Podział jest ten sam co zawsze: BSP wie, jak włączyć **ten** wyświetlacz, i oddaje wskaźnik na bufor. Konsola nie wie nic o sprzęcie, tylko wpisuje bajty do bufora.

## 2. Jak obraz trafia na ekran

![LTDC i bufor ramki](img/03a_ltdc.svg)

Panel 4,3 cala (480 × 272 pikseli) nie ma własnej pamięci obrazu. Trzeba mu bez przerwy podawać piksele: po 24 przewodach (8 bitów czerwieni, zieleni i niebieskiego), z zegarem piksela i sygnałami „nowa linia” i „nowa ramka”. Robi to kontroler **LTDC** w STM32. Sam czyta bufor z RAM-u, bez udziału procesora.

> [!TIP]
> **Analogia: projektor i slajd.** Bufor ramki to slajd, LTDC to projektor, który bez przerwy go wyświetla. Procesor nie „rysuje na ekranie”, tylko maluje po slajdzie, a projektor pokaże zmianę przy następnym przebiegu, za mniej niż 1/60 s.

### Czasy synchronizacji

Każda linia i każda ramka ma oprócz widocznych pikseli „puste” fragmenty: impuls synchronizacji, *back porch* i *front porch*. To pozostałość po kineskopach, którą panele LCD dalej wymagają. Dla naszego panelu:

```
poziomo:  HSYNC 41 │ HBP 13 │ 480 widocznych │ HFP 32   = 566 taktów na linię
pionowo:  VSYNC 10 │ VBP  2 │ 272 widocznych │ VFP  2   = 286 linii na ramkę
```

566 × 286 × 60 Hz ≈ 9,7 MHz, więc zegar piksela to 9,6 MHz. Bierze się go z osobnej pętli PLL, **PLLSAI**: 1 MHz × 192 ÷ 5 ÷ 4 = 9,6 MHz (rysunek drzewa zegarów w [02](02-srodowisko-i-pierwszy-start.md#7-zegar-216-mhz-bspstm32f746g-discobspc)).

> [!NOTE]
> **Dla dociekliwych:** rejestry LTDC (`SSCR`, `BPCR`, `AWCR`, `TWCR`) przyjmują te wartości **skumulowane**: każdy to suma wszystkich poprzednich odcinków minus 1. W `bsp.c` wzory są wypisane wprost, np. `AWCR = 41 + 13 + 480 − 1 = 533`.

### Format piksela i paleta

| Format | Bajtów na piksel | Bufor 480×272 | Mieści się w wewnętrznym RAM? |
|---|---|---|---|
| ARGB8888 | 4 | 522 KB | nie |
| RGB565 | 2 | 261 KB | ledwo, kosztem wszystkiego innego |
| **L8** (pierwsza wersja) | **1** | **130 KB** | **tak** |

W formacie **L8** piksel to nie kolor, tylko **numer koloru** (0–255), a sam kolor bierze się z tablicy **CLUT** (palety) w kontrolerze. Używaliśmy 8 kolorów. To ten sam pomysł co tryby VGA z paletą. W [06](06-sterowniki.md) przeszliśmy na RGB565 (65 536 kolorów, bez palety), bo bufor zamieszkał w 8 MB zewnętrznej SDRAM.

### Piny

28 pinów na portach E, G, I, J i K w trybie „funkcja alternatywna” AF14. Wyjątek to PG12 (kolor B4), który ma AF9, i łatwo to przeoczyć. Do tego dwa zwykłe wyjścia: **PI12 `LCD_DISP`** włącza panel, a **PK3 `LCD_BL_CTRL`** włącza podświetlenie. Bez nich LTDC działa poprawnie, ale ekran jest czarny.

## 3. Nie każda pamięć jest dla każdego

Do tej pory cały RAM był jednym regionem, a zmienne zaczynały się w **DTCM**. Okazuje się, że **LTDC nie ma dostępu do DTCM**: ta pamięć jest podpięta prosto do rdzenia procesora. Linker script ma więc teraz dwa regiony:

| Region | Adres | Co tam jest | Cechy |
|---|---|---|---|
| DTCM 64 KB | 0x2000_0000 | zmienne, sterta, stosy | najszybsza, bez cache; niewidoczna dla LTDC i DMA1 |
| SRAM 256 KB | 0x2001_0000 | sekcja `.sram`: bufory dla innych układów | widoczna dla LTDC i DMA; za pamięcią podręczną |

Zmienną do SRAM kieruje atrybut:

```c
static uint8_t lcd_fb[480 * 272] __attribute__((section(".sram"), aligned(32)));
```

> [!TIP]
> **Analogia:** DTCM to szuflada w biurku procesora: najszybsza, ale nikt inny do niej nie sięga. SRAM to wspólna półka w biurze: trochę dalej, ale widzą ją wszyscy (LTDC, DMA).

## 4. Pamięć podręczna (cache): dlaczego „zapisałem, a ekran tego nie widzi”

Cortex-M7 ma **cache danych**: małą, bardzo szybką kopię ostatnio używanych fragmentów pamięci. Działa w trybie *write-back*: zapis `fb[i] = 1` może zostać tylko w cache, a do RAM-u trafi dopiero wtedy, gdy cache zechce zrobić miejsce. Nie wiadomo kiedy.

LTDC czyta prosto z RAM-u, więc nie widzi zmian procesora. Objaw: część tekstu się nie pojawia albo pojawia się z opóźnieniem, losowo.

![Spójność cache](img/03a_cache.svg)

**Rozwiązanie A (tu, w 03a):** po zapisie wołamy `SCB_CleanDCache_by_Addr()`, czyli „wypchnij te linie cache do RAM-u”. Konsola robi to raz na każde wywołanie `printf`, tylko dla zmienionych wierszy tekstu.

**Rozwiązanie B (w 06):** region pamięci oznaczony jako „bez cache” przez MPU. Procesor pisze wtedy od razu do pamięci. Tak jest z buforem w SDRAM.

> [!WARNING]
> **Pułapka:** ten sam problem wraca przy każdym DMA ([06](06-sterowniki.md)), w obie strony. Gdy procesor pisze, a DMA czyta, trzeba zrobić *clean*. Gdy DMA pisze, a procesor czyta, trzeba zrobić *invalidate* (wyrzucić starą kopię z cache).

## 5. Konsola (`app/lcd_console.c`)

- **Znak** to glif 6 × 12 pikseli z fontu, zapisany jako 12 bajtów (jeden na linię). Bit 1 oznacza kolor tekstu, bit 0 kolor tła. Rysowanie to przepisanie tych bitów do bufora.
- **Wiersz ma 11 pikseli, nie 12.** Górna linia glifu jest pusta we wszystkich znakach ASCII oprócz `` ` ``, więc ją pomijamy. Na 272 pikselach mieszczą się wtedy 24 wiersze zamiast 22.
- **Kursor** `cx, cy` w znakach. `\n` przenosi do nowej linii, `\r` na początek wiersza, `\t` do najbliższej wielokrotności 8. Linia dłuższa niż 80 znaków się zawija.
- **Przewijanie**: cały bufor przesuwa się o jeden wiersz w górę, a ostatni się czyści.
- **Polskie litery** zajmują w UTF-8 po 2 bajty, a font ma tylko ASCII. Rysujemy więc jeden `?` i pomijamy drugi bajt.

### Podpięcie pod `printf`

`_write()` w `bsp/common/syscalls.c`, po wysłaniu tekstu na UART, woła:

```c
__attribute__((weak)) void console_mirror_write(const char *buf, int len) { }   // syscalls.c: nic
void console_mirror_write(const char *buf, int len) { lcd_console_write(...); } // lcd_console.c
```

To mechanizm **słabych symboli** z rozdziału [02](02-srodowisko-i-pierwszy-start.md): linker bierze wersję „mocną”, jeśli istnieje, a słabą w przeciwnym razie. W QEMU `bsp_display_init()` zwraca `false`, więc konsola nic nie robi.

> [!IMPORTANT]
> **W naszym kodzie (stan po etapie 5):** od etapu 4 ekran jest „pulpitem”, który rysuje tylko zadanie `top`, a `printf` idzie już tylko na UART (`lcd_console_mirror(false)`). Od etapu 5 piksele są w RGB565, kolory pochodzą z sekwencji ANSI, a czyszczenie i przewijanie robi akcelerator DMA2D.

## 6. Weryfikacja bez patrzenia na ekran

Przez ST-LINK można czytać pamięć i rejestry **działającego** układu. Tak sprawdzaliśmy konsolę, zanim ktokolwiek spojrzał na ekran:

```bash
openocd -f bsp/stm32f746g-disco/openocd.cfg -c "init" \
  -c "mdw 0x40016838 1"  `# LTDC_ISR: 0 = brak błędów` \
  -c "mdw 0x40016844 1"  `# LTDC_CPSR: bieżąca pozycja X/Y — zmienia się, gdy LTDC pracuje` \
  -c "halt" -c "dump_image fb.bin 0x20010000 130560" -c "resume" -c "shutdown"
```

`fb.bin` to surowy bufor. Kilka linijek Pythona zamienia go na obrazek PNG.

> [!WARNING]
> **Pułapka:** rdzeń trzeba zatrzymać (`halt`) na czas zrzutu. Inaczej odczyt trwa ~1 s, w tym czasie konsola zdąży przewinąć ekran, a zrzut pokaże dwie linie nałożone na siebie. Wygląda to jak błąd konsoli, ale jest błędem pomiaru.

---

## Sprawdź sam

1. W `lcd_console.c` zmień kolor tekstu. W pierwszej wersji (L8) był to numer z palety, w obecnej to wartość RGB565: `BSP_RGB(r, g, b)`.
2. Wyłącz `SCB_CleanDCache_by_Addr` w pierwszej wersji (commit `9477e16`) i obserwuj ekran. Jak często tekst się nie pojawia?
3. Policz: ile bajtów zajmowałby bufor ramki 800 × 480 w ARGB8888? Czy zmieściłby się w SDRAM na płytce?

## Słowniczek

- **bufor ramki**: tablica w RAM-ie z kolorami wszystkich pikseli ekranu.
- **LTDC**: kontroler ekranu w STM32; sam wysyła bufor na wyświetlacz.
- **zegar piksela**: tempo, w jakim LTDC podaje kolejne piksele (9,6 MHz).
- **paleta (CLUT)**: tablica „numer koloru → kolor RGB”.
- **cache**: szybka kopia fragmentów pamięci w procesorze; inne układy jej nie widzą.
- **clean / invalidate**: wypchnij zmiany z cache do RAM-u / wyrzuć starą kopię z cache.
- **DTCM / SRAM**: pamięć tylko dla procesora / pamięć wspólna dla procesora, DMA i LTDC.

Pełny słowniczek: [docs/README.md](README.md#słowniczek).

---

[← 03 — Przełączanie kontekstu](03-przelaczanie-kontekstu.md) · [Spis treści](README.md) · [04 — Scheduler z priorytetami →](04-scheduler-priorytetowy.md)
