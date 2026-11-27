# 03a — Konsola na ekranie (dygresja)

Wyświetlacz zaplanowany jest na etap 5. Ten dokument to dygresja: najprostsza możliwa konsola tekstowa na ekranie płytki, bez SDRAM, bez DMA2D i bez dotyku. Wszystko, co wypisuje `printf`, trafia równocześnie na UART i na ekran: 80 kolumn × 24 wiersze, jasnoszary tekst na czarnym tle.

W etapie 3 ta sama konsola przyda się do podglądu zadań na żywo.

## 1. Co doszło w repozytorium

| Plik | Warstwa | Zawartość |
|---|---|---|
| `bsp/include/bsp.h` | BSP | `bsp_display_init`, `bsp_display_flush`, paleta `BSP_COLOR_*`, hak `console_mirror_write` |
| `bsp/stm32f746g-disco/bsp.c` | BSP | piny LCD, zegar piksela (PLLSAI), konfiguracja LTDC |
| `bsp/stm32f746g-disco/STM32F746NGHx.ld` | BSP | podział RAM na DTCM i SRAM, sekcja `.sram` |
| `bsp/qemu-mps2-an500/bsp.c` | BSP | zaślepki: „ta płytka nie ma ekranu” |
| `bsp/common/syscalls.c` | BSP | `_write` woła słabe `console_mirror_write` |
| `app/lcd_console.c` | aplikacja | rysowanie znaków, zawijanie, przewijanie |
| `third_party/font6x12/` | — | font 6×12 (ASCII) z Terminus Font, licencja SIL OFL 1.1 |
| `tools/psf2c.py` | — | konwersja fontu konsoli Linuksa (PSF) na tablicę C |

Podział warstw jest ten sam co zawsze. BSP wie, jak włączyć **ten** wyświetlacz, i oddaje wskaźnik na bufor ramki. Konsola nie wie nic o sprzęcie, tylko wpisuje bajty do bufora i woła `bsp_display_flush()`. Na nowej płytce wystarczy napisać jej `bsp_display_init`.

## 2. Jak działa ekran z kontrolerem LTDC

Panel RK043FN48H (4,3 cala, 480×272) nie ma własnej pamięci obrazu. Trzeba mu bez przerwy, ok. 60 razy na sekundę, podawać piksele po 24 liniach danych (8 bitów R, G, B), z zegarem piksela i sygnałami synchronizacji. Robi to kontroler **LTDC** w STM32. Sam czyta bufor ramki z RAM-u, przez własny port magistrali, bez udziału procesora.

```
         ┌─────────── bufor ramki w SRAM1 (130 560 B) ──────────┐
         │  1 bajt/piksel = numer koloru (format L8)             │
         └───────────────────────┬──────────────────────────────┘
                                 │ LTDC czyta sam (master magistrali)
                                 ▼
  LTDC: paleta CLUT (numer → RGB) ─► 24 linie RGB + HSYNC/VSYNC/DE/CLK ─► panel
```

Procesor tylko zmienia bajty w buforze. Ekran pokazuje to, co jest w RAM-ie, przy następnym odświeżeniu.

### Czasy synchronizacji

Każda linia i każda ramka ma oprócz pikseli widocznych „puste” fragmenty: impuls synchronizacji, back porch i front porch. To pozostałość po kineskopach, którą panele LCD dalej wymagają. Dla RK043FN48H:

```
poziomo:  HSYNC 41 │ HBP 13 │ 480 widocznych │ HFP 32   = 566 taktów na linię
pionowo:  VSYNC 10 │ VBP  2 │ 272 widocznych │ VFP  2   = 286 linii na ramkę
```

566 × 286 × 60 Hz ≈ 9,7 MHz, więc zegar piksela to 9,6 MHz. Bierze się go z osobnej pętli PLL, **PLLSAI**: 1 MHz × 192 / 5 / 4 = 9,6 MHz.

Rejestry LTDC (`SSCR`, `BPCR`, `AWCR`, `TWCR`) przyjmują te wartości **skumulowane**: każdy to suma wszystkich poprzednich odcinków minus 1. W `bsp.c` wzory są wypisane wprost, np. `AWCR = HSYNC + HBP + 480 − 1 = 533`.

### Format L8 i paleta

| Format | Bajtów na piksel | Bufor 480×272 | Mieści się w wewnętrznym RAM? |
|---|---|---|---|
| ARGB8888 | 4 | 522 KB | nie |
| RGB565 | 2 | 261 KB | tylko obok niczego innego |
| **L8** | **1** | **130 KB** | **tak, w SRAM1** |

W L8 piksel to numer koloru (0–255), a kolor RGB bierze się z tablicy **CLUT** w kontrolerze. Używamy 8 kolorów z `BSP_COLOR_*`. To ten sam pomysł co tryby VGA z paletą. Dla konsoli tekstowej wystarcza w zupełności, a w etapie 5, z SDRAM, można przejść na pełny kolor.

### Piny

28 pinów na portach E, G, I, J i K, prawie wszystkie z funkcją alternatywną AF14. Wyjątek to PG12 (B4), który ma AF9, łatwo to przeoczyć. Do tego dwa zwykłe wyjścia: **PI12 `LCD_DISP`** włącza panel, a **PK3 `LCD_BL_CTRL`** włącza podświetlenie. Bez nich LTDC działa poprawnie, ale ekran jest czarny.

## 3. Dlaczego bufor ramki w SRAM1, a reszta w DTCM

Do tej pory cały RAM (320 KB od 0x2000_0000) był jednym regionem, a `.bss` zaczynał się w DTCM. LTDC nie ma dostępu do DTCM: ta pamięć jest podpięta prosto do rdzenia. Linker script ma teraz dwa regiony:

| Region | Adres | Co tam jest | Cechy |
|---|---|---|---|
| DTCM 64 KB | 0x2000_0000 | `.data`, `.bss`, sterta, stosy zadań i MSP | zero cykli oczekiwania, bez cache, niewidoczny dla LTDC i DMA1 |
| SRAM 256 KB | 0x2001_0000 | sekcja `.sram`: bufor ramki | widoczny dla LTDC i DMA, za D-cache |

Zmienna trafia do SRAM przez atrybut:

```c
static uint8_t lcd_fb[480 * 272] __attribute__((section(".sram"), aligned(32)));
```

Sekcja `.sram` jest `NOLOAD`, więc `Reset_Handler` jej nie zeruje. Czyści ją dopiero `bsp_display_init()`. Gdy dane w DTCM przekroczą 64 KB, linker zgłosi błąd i trzeba będzie przenieść coś większego, np. stosy, do `.sram`.

## 4. D-cache: dlaczego `bsp_display_flush()`

Cortex-M7 ma cache danych w trybie *write-back*. Zapis `fb[i] = 1` może zostać tylko w cache, a RAM dostanie nową wartość dopiero przy wyrzucaniu linii z cache, czyli nie wiadomo kiedy. LTDC czyta prosto z RAM-u, więc nie widzi zmian procesora. Objaw: część tekstu się nie pojawia albo pojawia się z opóźnieniem, losowo.

Rozwiązanie: po zapisie wołamy `SCB_CleanDCache_by_Addr()`, czyli wypchnij te linie cache do RAM-u. Konsola robi to raz na każde wywołanie `printf`, tylko dla zmienionych wierszy tekstu. Po przewinięciu robi to dla całego bufora (~4000 linii po 32 B, kilkadziesiąt µs).

To pierwszy przypadek **spójności cache**. W etapie 5 wróci przy DMA, w drugą stronę: tam, gdzie DMA zapisuje, a procesor czyta, trzeba robić *invalidate*. Alternatywą jest oznaczenie regionu jako niekeszowalny przez MPU.

## 5. Konsola (`app/lcd_console.c`)

- **Znak** to glif 6×12 z fontu: 12 bajtów, w każdym 6 najstarszych bitów to piksele. Rysowanie to zapisy bajtów: `bit ? FG : BG`.
- **Wiersz ma 11 px, nie 12.** Górny wiersz glifu jest pusty we wszystkich znakach ASCII oprócz `` ` ``, więc go pomijamy. Na 272 px mieszczą się wtedy 24 wiersze tekstu zamiast 22.
- **Kursor** `cx, cy` w znakach. `\n` przenosi do nowej linii, `\r` na początek wiersza, `\t` do najbliższej wielokrotności 8. Linia dłuższa niż 80 znaków się zawija.
- **Przewijanie** to `memmove` całego bufora o 12 linii pikseli w górę i wyczyszczenie ostatniego wiersza.
- **UTF-8**: font ma tylko ASCII. Polska litera to w UTF-8 2 bajty, więc rysujemy jeden `?` i pomijamy bajty kontynuacji.

### Podpięcie pod `printf`

`_write()` w `bsp/common/syscalls.c` woła po wysłaniu na UART:

```c
__attribute__((weak)) void console_mirror_write(const char *buf, int len) { }   // syscalls.c
void console_mirror_write(const char *buf, int len) { lcd_console_write(...); } // lcd_console.c
```

To ten sam mechanizm słabych symboli co przy handlerach przerwań (docs/02). Linker bierze definicję mocną, jeśli istnieje, a słabą w przeciwnym razie. W QEMU `bsp_display_init()` zwraca `false`, więc konsola nic nie robi.

Konsola ma te same ograniczenia co `printf`: wołać ją wolno tylko z jednego zadania naraz (docs/03, rozdz. 10).

## 6. Weryfikacja bez patrzenia na ekran

Przez ST-Link można odczytać pamięć i rejestry działającego układu. Tak sprawdzaliśmy tę konsolę:

```bash
openocd -f bsp/stm32f746g-disco/openocd.cfg -c "init" \
  -c "mdw 0x40016838 1"  `# LTDC_ISR: 0 = brak niedoboru FIFO i błędów transferu` \
  -c "mdw 0x40016844 1"  `# LTDC_CPSR: bieżąca pozycja X/Y — zmienia się, gdy LTDC pracuje` \
  -c "halt" -c "dump_image fb.bin 0x20010000 130560" -c "resume" -c "shutdown"
```

`fb.bin` to surowy bufor: 480×272 bajtów z numerami kolorów. Kilka linijek Pythona zamienia go na PNG z paletą z `bsp.c`. Rdzeń trzeba zatrzymać (`halt`) na czas zrzutu. Inaczej odczyt trwa ~1 s, w tym czasie konsola zdąży przewinąć ekran, a zrzut pokaże dwie linie nałożone na siebie.

## 7. Co dalej z ekranem

- **etap 3** (zrobione, [docs/04](04-scheduler-priorytetowy.md)): podgląd zadań na żywo, czyli tabela stanów, zużycia CPU i stosów odświeżana w miejscu zamiast przewijania,
- **etap 5**: SDRAM (FMC), pełny kolor RGB565, DMA2D do szybkiego wypełniania i kopiowania prostokątów, dotyk (FT5336 po I2C).
