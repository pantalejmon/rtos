# 02 — Środowisko i pierwszy start

> **W skrócie**
> - Program na mikrokontroler kompilujemy na komputerze specjalnym kompilatorem i wgrywamy przez programator ST-LINK wbudowany w płytkę.
> - Po włączeniu zasilania nie ma żadnego systemu: procesor czyta dwa słowa z pamięci i skacze do naszego kodu. Wszystko dalej, łącznie z przygotowaniem zmiennych, robimy sami.
> - W tym rozdziale uruchamiamy zegar 216 MHz, licznik czasu SysTick, diodę i `printf` w terminalu.

**Czego się nauczysz:** jakie narzędzia są potrzebne i po co każde, jak wygląda repozytorium, co dzieje się od resetu do `main()`, czym jest linker script i mapa pamięci, skąd bierze się 216 MHz i jak `printf` trafia do terminala.

**Potrzebujesz:** [01](01-od-petli-do-rtosa.md) (wystarczy przejrzeć).

---

## 1. Narzędzia

Na komputerze kompilujemy program dla **innego** procesora (ARM zamiast x86). Taki kompilator nazywa się *cross-compiler*, a komplet narzędzi wokół niego to *toolchain*.

| Narzędzie | Do czego | Pakiet Ubuntu |
|---|---|---|
| `arm-none-eabi-gcc` | kompilator C dla Cortex-M | `gcc-arm-none-eabi` |
| newlib / newlib-nano | biblioteka C (`printf`, `memcpy`, `malloc`) w wersji dla mikrokontrolerów | `libnewlib-arm-none-eabi` |
| `objcopy`, `size`, `objdump` | `.elf` → `.bin`/`.hex`, rozmiar sekcji, podgląd asemblera | `binutils-arm-none-eabi` |
| CMake + Ninja | budowanie; presety widzi CLion | `cmake`, `ninja-build` |
| OpenOCD | wgrywanie i debugowanie przez ST-LINK | `openocd` |
| stlink-tools | `st-info --probe`: szybki test, czy płytka odpowiada | `stlink-tools` |
| QEMU | emulator Cortex-M7 do pracy bez płytki | `qemu-system-arm` |
| `gdb-multiarch` | debugger z linii poleceń (CLion ma własny) | `gdb-multiarch` |
| picocom | terminal szeregowy `/dev/ttyACM0` | `picocom` |

Instalacja, jednorazowo:

```bash
sudo ./tools/setup-host.sh
```

Skrypt instaluje pakiety, przeładowuje reguły udev (dostęp do ST-LINK-a bez roota) i dodaje użytkownika do grupy `dialout` (dostęp do `/dev/ttyACM0`).

> [!NOTE]
> **Dla dociekliwych: STM32CubeCLT.** To pakiet narzędzi od ST. Do budowania wystarczą pakiety systemowe, ale CubeCLT zawiera STM32CubeProgrammer i pliki SVD (opisy rejestrów dla debuggera). Żeby budować jego kompilatorem, podaj `-DARM_TOOLCHAIN_DIR=/opt/st/stm32cubeclt_<wersja>/GNU-tools-for-STM32/bin`.

## 2. Struktura repozytorium

```
rtos/
├── CMakeLists.txt            główny plik, wybór płytki przez RTOS_BOARD
├── CMakePresets.json         qemu-debug, f746-debug, f746-release (w CLion = profile)
├── cmake/arm-none-eabi.cmake opis toolchaina dla CMake
├── app/                      aplikacja: main.c, konsola na ekranie, cele flash / qemu
├── drivers/                  sterowniki pod RTOS-em (od etapu 5)
├── kernel/                   jądro RTOS-a — czyste C, bez rejestrów
├── port/cortex-m7/           rdzeń: PendSV, SVC, SysTick, sekcje krytyczne, HardFault
├── bsp/
│   ├── include/bsp.h         interfejs płytki (wspólny dla wszystkich płytek)
│   ├── common/               startup.c, syscalls.c, sections.ld (wspólne)
│   ├── stm32f746g-disco/     nasza płytka: zegary, piny, UART, SDRAM, ekran, linker script
│   └── qemu-mps2-an500/      emulator: UART, „dioda” w konsoli
├── third_party/              nagłówki CMSIS (ARM, ST) i font
├── tools/                    setup-host.sh, qemu.sh, flash.sh, serial.sh
├── .run/                     gotowe konfiguracje uruchomieniowe CLion
└── docs/                     ten kurs
```

Jak katalogi zależą od siebie (rysunek warstw jest w [01](01-od-petli-do-rtosa.md#6-plan-projektu)):

```
app ──► drivers ──► kernel ──► port ──► cmsis_device (nagłówki CMSIS + opis płytki)
  │        └──────► bsp ──────────────►┘
  └─────────────────►
```

> [!NOTE]
> **Dla dociekliwych: dlaczego biblioteki CMake są typu `OBJECT`.** Obsługi przerwań w startupie są „słabe” (`weak`): to domyślne, puste wersje, które można zastąpić własną funkcją o tej samej nazwie. Linker nie wyciąga pliku z archiwum `.a` tylko po to, żeby zastąpić słaby symbol. Z bibliotekami `STATIC` nasz `SysTick_Handler` po cichu by przepadł. Biblioteki `OBJECT` dokładają wszystkie pliki `.o` wprost. Pułapka: zależność przechodnia przekazuje wtedy tylko nagłówki, dlatego `app/CMakeLists.txt` wymienia wszystkie biblioteki (`drivers kernel port bsp`).

## 3. Budowanie z linii poleceń

```bash
cmake --preset qemu-debug                    # konfiguracja → build/qemu-debug/
cmake --build --preset qemu-debug            # kompilacja → build/qemu-debug/app/rtos.elf
cmake --build --preset qemu-debug -t qemu    # uruchom w QEMU (wyjście: Ctrl+A, potem X)

cmake --preset f746-debug
cmake --build --preset f746-debug            # → build/f746-debug/app/rtos.{elf,bin,hex,map}
cmake --build --preset f746-debug -t flash   # wgraj przez ST-LINK
tools/serial.sh                              # terminal UART (wyjście: Ctrl+A, potem Ctrl+X)
```

Po każdym linkowaniu widać zajętość pamięci, np. `DTCM: 24816 B / 64 KB`. Plik `rtos.map` pokazuje, która funkcja ile zajmuje i gdzie leży.

| Plik | Co to |
|---|---|
| `rtos.elf` | program z informacjami dla debuggera (nazwy funkcji, numery linii) |
| `rtos.bin` | sam obraz pamięci Flash, bajt po bajcie |
| `rtos.hex` | to samo w formacie tekstowym Intel HEX |
| `rtos.map` | mapa: gdzie leży każda funkcja i zmienna |

## 4. CLion

### Otwarcie projektu

1. *File → Open* → katalog `rtos`. CLion wykryje `CMakePresets.json`.
2. *Settings → Build, Execution, Deployment → CMake*: profile `qemu-debug`, `f746-debug` i `f746-release` pochodzą z presetów. Włącz te, których używasz (*Enable profile*). Domyślny profil `Debug`, z kompilatorem komputera, możesz wyłączyć, bo dla tego projektu nie zadziała.
3. Toolchain nie wymaga ustawień. Kompilator ARM wskazuje `cmake/arm-none-eabi.cmake`, a *Bundled GDB* w CLion obsługuje ARM.

### Gotowe konfiguracje (katalog `.run/`)

| Konfiguracja | Cel CMake | Profil | Co robi |
|---|---|---|---|
| **Build: rtos** | `rtos` | dowolny | buduje `rtos.elf` (oraz `.bin`, `.hex`) |
| **QEMU: run** | `qemu` | `qemu-debug` | buduje i uruchamia w QEMU; wyjście w oknie *Build*, zatrzymanie czerwonym kwadratem |
| **F746: flash** | `flash` | `f746-debug` | buduje i wgrywa przez ST-LINK |
| **Płytka: konsola UART** | — | — | `tools/serial.sh`, picocom 115200 |

> [!WARNING]
> **Pułapka:** port `/dev/ttyACM0` może czytać tylko jeden program naraz. Jeśli konsola w CLion jest otwarta, a w terminalu działa `picocom`, oba dzielą się bajtami i każdy widzi tekst z dziurami.

### Debugowanie w QEMU

Utwórz konfigurację **Embedded GDB Server** (*Run → Edit Configurations → + → Embedded GDB Server*):

| Pole | Wartość |
|---|---|
| Target / Executable binary | `rtos` |
| Debugger | Bundled GDB |
| Upload executable | **Never** (QEMU sam ładuje ELF) |
| 'target remote' args | `tcp:localhost:1234` |
| GDB Server | `/usr/bin/qemu-system-arm` |
| GDB Server args | `-M mps2-an500 -nographic -kernel $CMakeCurrentProductFile$ -S -gdb tcp::1234` |

Profil CMake: `qemu-debug`. Debug (Shift+F9) uruchamia QEMU zatrzymane na resecie i zatrzymuje się na breakpointach.

Bez CLion: `tools/qemu.sh --debug` w jednym terminalu i `gdb-multiarch build/qemu-debug/app/rtos.elf -ex "target remote :1234"` w drugim.

### Debugowanie na płytce

Konfiguracja **OpenOCD Download & Run**: Target `rtos`, Debugger Bundled GDB, Board config file `bsp/stm32f746g-disco/openocd.cfg`, Download *If updated*, Reset *Init*. Profil `f746-debug`.

> [!NOTE]
> **Dla dociekliwych: podgląd rejestrów peryferiów.** Z plikiem SVD (`STM32F746.svd`, jest w STM32CubeCLT) CLion pokazuje rejestry RCC, GPIO czy USART z nazwami pól: w trakcie debugowania *Peripherals → Load .svd file*.

---

## 5. Od resetu do `main()`

### Co robi rdzeń sam

Po resecie procesor nie wie nic o C, zmiennych ani `main()`. Robi dokładnie dwie rzeczy:

1. czyta słowo spod adresu 0 i wpisuje je do wskaźnika stosu (MSP). To `_estack`, koniec pamięci RAM;
2. czyta słowo spod adresu 4 i skacze pod ten adres. To nasz `Reset_Handler`.

Na F746 pod adresem 0 widać początek Flasha (0x0800_0000), dzięki zworce BOOT0 = 0. **Nie ma żadnego BIOS-u**, więc od tego miejsca wszystko robi nasz kod.

![Od resetu do main()](img/02_od_resetu_do_main.svg)

### `bsp/common/startup.c`

- **Tablica wektorów** `vector_table[]` to lista adresów: pierwszy wpis to początkowy stos, dalej adresy obsługi każdego przerwania. Najpierw 16 wyjątków rdzenia, potem 98 przerwań układu (z plików `irq_*.inc` płytki).
- **Słabe obsługi przerwań.** Każda jest domyślnie aliasem `Default_Handler`. Żeby obsłużyć przerwanie, wystarczy w dowolnym pliku napisać funkcję o tej nazwie, np. `void USART1_IRQHandler(void)`, a linker weźmie ją zamiast domyślnej.
- **`Reset_Handler`** kolejno:
  1. włącza FPU (CP10/CP11 w `SCB->CPACR`). Musi to być pierwsza czynność, bo kompilujemy z `-mfloat-abi=hard` i kompilator może użyć rejestrów `s0–s31` w dowolnym kodzie,
  2. ustawia `VTOR` na tablicę wektorów,
  3. kopiuje `.data` z Flasha do RAM,
  4. zeruje `.bss`,
  5. wywołuje `__libc_init_array()` (konstruktory),
  6. wywołuje `main()`.

### Po co kopiowanie `.data` i zerowanie `.bss`

```c
int licznik = 5;    // .data: ma wartość początkową
int bufor[100];     // .bss: ma być wyzerowany
```

Zmienna `licznik` mieszka w RAM-ie, bo program ją zmienia. Ale RAM po wyłączeniu zasilania zapomina wszystko, więc **wartość 5 musi leżeć we Flashu**. `Reset_Handler` kopiuje ją do RAM-u przed `main()`. Zmienne bez wartości (`.bss`) C gwarantuje jako zera, więc trzeba je wyzerować. Tego też nikt nie zrobi za nas.

> [!NOTE]
> **Dla dociekliwych: LMA i VMA.** Zmienna `.data` ma dwa adresy: **VMA**, gdzie mieszka w czasie działania (RAM), i **LMA**, gdzie leży jej wartość początkowa (Flash). W linker scripcie zapisuje się to jako `> REGION_RAM AT> REGION_TEXT`. `Reset_Handler` kopiuje dane z `_sidata` (LMA) do `_sdata.._edata` (VMA).

> [!TIP]
> **`Default_Handler`.** Gdy program „wisi” w `Default_Handler`, w debuggerze sprawdź zmienną `active_exception`: to numer przerwania, które nie ma obsługi (16 + numer IRQ).

## 6. Linker script i mapa pamięci

**Linker** skleja skompilowane pliki w jeden program i decyduje, pod jakim adresem co leży. Instrukcję dostaje w pliku *linker script*:

- plik płytki (`STM32F746NGHx.ld`) mówi, **jakie pamięci są** i gdzie,
- wspólny `bsp/common/sections.ld` mówi, **co gdzie trafia** (kod, stałe, zmienne, sterta, stos).

![Mapa pamięci](img/02_mapa_pamieci.svg)

| Pamięć | Rozmiar | Co u nas w niej leży | Cecha |
|---|---|---|---|
| **Flash** | 1 MB | kod, stałe, wartości początkowe zmiennych | nie znika po wyłączeniu; zapis = programowanie |
| **DTCM** | 64 KB | zmienne, TCB, stosy zadań, sterta, stos przerwań | najszybsza, bez cache; LTDC i DMA1 jej nie widzą |
| **SRAM1/2** | 256 KB | bufory DMA (sekcja `.sram`) | widzą ją DMA i ekran; jest za pamięcią podręczną (cache) |
| **SDRAM** | 8 MB | bufor ramki ekranu (od etapu 5) | zewnętrzna kość; wymaga inicjalizacji |

> [!NOTE]
> **Historia zmian:** na początku cały RAM (320 KB) był jednym regionem. W dygresji [03a](03a-konsola-lcd.md) podzieliliśmy go na DTCM i SRAM, bo kontroler ekranu nie widzi DTCM. W [06](06-sterowniki.md) doszła SDRAM.

## 7. Zegar 216 MHz (`bsp/stm32f746g-disco/bsp.c`)

Po resecie rdzeń działa na wewnętrznym, niezbyt dokładnym oscylatorze HSI 16 MHz. `clock_init()` przełącza go na pętlę PLL zasilaną z kwarcu 25 MHz.

![Drzewo zegarów](img/02_drzewo_zegarow.svg)

> [!TIP]
> **Analogia: skrzynia biegów.** Kwarc to silnik o stałych obrotach. PLL to przekładnia: najpierw dzieli do 1 MHz (÷M), potem mnoży do 432 MHz (×N), potem dzieli do potrzebnych wartości (÷P, ÷Q). Szyny APB to wolniejsze biegi dla peryferiów, które nie potrzebują pełnej prędkości.

Kolejność ma znaczenie:

1. włączyć zegar modułu zasilania (PWR) i ustawić skalę napięcia 1,
2. włączyć kwarc HSE i poczekać, aż się ustabilizuje (`HSERDY`),
3. skonfigurować PLL i ją włączyć,
4. włączyć tryb **over-drive** (`ODEN` i `ODSWEN`), bez którego rdzeń nie przekroczy 180 MHz,
5. ustawić **7 cykli oczekiwania Flasha**, **zanim** zegar wzrośnie,
6. ustawić dzielniki szyn i przełączyć zegar systemowy na PLL.

> [!WARNING]
> **Pułapka:** odwrotna kolejność kroków 5 i 6 kończy się odczytem śmieci z Flasha, bo pamięć nie nadąża za szybszym procesorem. Program „wisi” albo trafia w HardFault w losowym miejscu.

Na koniec włączamy cache instrukcji i danych rdzenia M7. Bez nich kod z Flasha przy 216 MHz działa kilka razy wolniej. Cache danych daje się we znaki przy ekranie i DMA, o czym w [03a](03a-konsola-lcd.md).

> [!IMPORTANT]
> **W naszym kodzie:** rejestry piszemy nazwami z CMSIS, np. `RCC->CR |= RCC_CR_HSEON;`. `RCC` to struktura pod stałym adresem w pamięci, `CR` jej pole (rejestr sterujący), a `RCC_CR_HSEON` maska bitu „włącz HSE”. Nie używamy biblioteki HAL od ST: wszystko widać wprost.

## 8. SysTick: tick systemowy

`port_init()` ustawia SysTick, licznik w rdzeniu, tak, żeby co 1 ms (`OS_TICK_HZ` = 1000) zgłaszał przerwanie. `SysTick_Handler` (w porcie) woła `os_tick_isr()` (w jądrze), które zwiększa licznik ticków. To serce odmierzania czasu w RTOS-ie.

Od razu ustawiamy też najniższy priorytet przerwań SysTick i PendSV. Dlaczego to ważne, wyjaśnia [03](03-przelaczanie-kontekstu.md).

## 9. `printf` przez UART

```
printf("x=%d\n", x)  →  newlib formatuje tekst  →  _write()  →  bsp_console_putc()  →  USART1  →  ST-LINK  →  /dev/ttyACM0
```

- newlib-nano kończy `printf` na funkcji `_write()` w `bsp/common/syscalls.c`. To my ją piszemy: decydujemy, gdzie trafia tekst.
- `_write()` zamienia `\n` na `\r\n`, bo terminale oczekują pary znaków „powrót karetki + nowa linia”, i wysyła znaki do UART-u.
- Na F746 to USART1 (piny PA9/PB7) podłączony do ST-LINK-a, który udaje przed komputerem port szeregowy `/dev/ttyACM0`.
- Prędkość: 115200 bitów na sekundę, format 8N1. Dzielnik: `BRR = 108 MHz / 115200 ≈ 938`.

> [!NOTE]
> **Dla dociekliwych:** `printf` z newlib-nano nie formatuje `float`. Jeśli kiedyś będzie potrzebny, dodaj `-u _printf_float` do opcji linkera (kosztuje ok. 10 KB). Od etapu 5 tekst nie idzie już znak po znaku, tylko przez DMA ([06](06-sterowniki.md)).

## 10. Program etapu 1

> To opis pierwszego `app/main.c` (commit `14cd200`, `git show 14cd200:app/main.c`). Obecny `main.c` to już etap 5.

Scheduler kooperacyjny z kroku 3 rozdziału 01:

| Czynność | Co ile | Co robi |
|---|---|---|
| `led_job` | 500 ms | przełącza diodę LD1, czyli miga z częstotliwością 1 Hz |
| `heartbeat_job` | 1000 ms | wypisuje numer ticka |
| `echo_job` | 1 ms | odsyła opis odebranego znaku |

Wynik na płytce:

```
=== rtos — etap 1: bare-metal start ===
plytka: STM32F746G-DISCO, rdzen: 216 MHz, tick: 1000 Hz
tick 1000, heartbeat 1
tick 2000, heartbeat 2
```

> [!WARNING]
> **Ciekawostka z testu:** wysłane z komputera „Hi” dotarło jako samo „H”. `echo_job` sprawdza UART raz na 1 ms, a przy 115200 kolejny bajt przychodzi po 87 µs. Rejestr odbiorczy mieści jeden bajt, więc drugi nadpisuje pierwszy (overrun). Naprawiamy to w [05](05-synchronizacja.md): przerwanie i kolejka.

## 11. Gdy coś pójdzie nie tak: HardFault

**HardFault** to „błąd krytyczny”: procesor trafił na coś, czego nie może wykonać, np. skok pod zły adres. `port/cortex-m7/fault.c` przechwytuje go i zapisuje do zmiennej `port_fault`:

| Pole | Co mówi |
|---|---|
| `pc` | adres instrukcji, która spowodowała błąd. Sprawdź `arm-none-eabi-addr2line -e rtos.elf 0x...` |
| `lr` | skąd ta funkcja była wołana |
| `cfsr` | przyczyna. Najczęstsze bity: `UNDEFINSTR` (skok pod zły adres), `INVSTATE` (bit Thumb = 0, typowy błąd przy ręcznym budowaniu stosu zadania), `PRECISERR` z `bfar` (dostęp pod zły adres), `STKERR`/`UNSTKERR` (zepsuty stos) |
| `msp_used` | 1 = błąd w przerwaniu lub jądrze, 0 = w zadaniu |

Gdy debugger jest podłączony, handler sam zatrzymuje się na instrukcji `bkpt`.

## 12. Pierwsze podłączenie płytki

1. Podłącz płytkę złączem **CN14 (ST-LINK, micro-USB)**. Powinna zaświecić się dioda LD7 (zasilanie).
2. `st-info --probe` powinno pokazać układ F7 i 1024 KB Flasha.
3. `ls /dev/ttyACM*` powinno pokazać `/dev/ttyACM0`. Przy „permission denied” wyloguj się i zaloguj (grupa `dialout`).
4. `cmake --build --preset f746-debug -t flash` powinno zakończyć się `** Verified OK **`.
5. `tools/serial.sh` powinno pokazać banner. Heartbeat co ~1,35 s zamiast co sekundę oznacza zły zegar.

> [!TIP]
> **Zanim nadpiszesz fabryczne demo:** płytka przychodzi z ładnym demo od ST. Można je zrzucić przez ST-LINK (Flash i zewnętrzną pamięć QSPI) i później przywrócić. Zrobiliśmy to na początku projektu, kopia leży poza repozytorium.

Gdy pierwsze wgranie się nie uda (OpenOCD zgłasza `unable to connect`): `openocd -f bsp/stm32f746g-disco/openocd.cfg -c "init; reset halt; flash erase_sector 0 0 last; exit"` i jeszcze raz. W najgorszym razie przytrzymaj RESET (czarny przycisk) i puść go w chwili, gdy OpenOCD próbuje się połączyć.

## 13. QEMU a prawdziwa płytka

| | QEMU mps2-an500 | STM32F746G-DISCO |
|---|---|---|
| Rdzeń | Cortex-M7 z FPU | Cortex-M7 r0p1, FPv5-SP |
| Zegar | 25 MHz (umowny, czas nie jest dokładny) | 216 MHz |
| Cache | brak | instrukcji i danych, po 4 KB |
| Konsola | UART → terminal | USART1 → ST-LINK → `/dev/ttyACM0` |
| Dioda | komunikat `[LD1 *]` | LD1 na pinie PI1 |
| Ekran, DMA, dotyk | brak | są |
| Dobre do | logiki jądra: przełączanie, scheduler, synchronizacja | wszystkiego, w tym pomiarów czasu i sterowników |

---

## Sprawdź sam

1. Otwórz `build/f746-debug/app/rtos.map` i znajdź, pod jakim adresem leży `main` i ile bajtów zajmuje.
2. Zmień w `clock_init()` mnożnik `N` z 432 na 336 (168 MHz). Co się stanie z heartbeatem? Dlaczego UART dalej działa? Podpowiedź: `apb2_clock_hz`.
3. Zakomentuj zerowanie `.bss` w `Reset_Handler`. Czy program działa? (Czasem tak, czasem nie, zależnie od tego, co było w RAM-ie.)

## Słowniczek

- **toolchain / cross-compiler**: kompilator i narzędzia budujące program dla innego procesora niż ten, na którym działają.
- **ST-LINK**: programator i debugger wbudowany w płytkę; udaje też port szeregowy.
- **tablica wektorów**: lista adresów obsługi przerwań na początku Flasha.
- **linker script**: instrukcja dla linkera: jakie są pamięci i co gdzie trafia.
- **`.data` / `.bss`**: zmienne z wartością początkową / zerowane.
- **PLL**: układ mnożący częstotliwość zegara.
- **SysTick**: zegar w rdzeniu; u nas daje przerwanie co 1 ms.
- **HardFault**: błąd krytyczny procesora.

Pełny słowniczek: [docs/README.md](README.md#słowniczek).

---

[← 01 — Od pętli do RTOS-a](01-od-petli-do-rtosa.md) · [Spis treści](README.md) · [03 — Przełączanie kontekstu →](03-przelaczanie-kontekstu.md)
