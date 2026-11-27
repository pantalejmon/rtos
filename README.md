# rtos

Własny system czasu rzeczywistego dla Cortex-M7, pisany od zera w celach edukacyjnych.

- **Płytka docelowa:** STM32F746G-DISCO (później STM32H7S78-DK)
- **Bez płytki:** QEMU `mps2-an500` (emulowany Cortex-M7)
- **Narzędzia:** CLion, CMake + Ninja, `arm-none-eabi-gcc`, OpenOCD

## Szybki start

```bash
sudo ./tools/setup-host.sh                    # jednorazowo: toolchain, OpenOCD, QEMU

cmake --preset qemu-debug
cmake --build --preset qemu-debug -t qemu     # zbuduj i uruchom w QEMU (wyjście: Ctrl+A, X)

cmake --preset f746-debug
cmake --build --preset f746-debug -t flash    # zbuduj i wgraj na płytkę
```

W CLion: *File → Open* na katalogu projektu, a presety pojawią się jako profile CMake. Szczegóły, w tym konfiguracje debugowania, są w [docs/02](docs/02-srodowisko-i-pierwszy-start.md#4-clion).

## Warstwy

| Katalog | Zawartość | Zależy od płytki? |
|---|---|---|
| `app/` | aplikacja, zadania | nie |
| `kernel/` | scheduler, TCB, synchronizacja — czyste C | nie |
| `port/cortex-m7/` | SysTick, PendSV, SVC, sekcje krytyczne, HardFault | nie (tylko od rdzenia) |
| `bsp/<płytka>/` | startup, zegary, piny, UART, linker script | **tak** |

## Dokumentacja

Dokumentacja to kurs dla początkujących, ze schematami: **[docs/README.md](docs/README.md)** (spis, mapa kursu, słowniczek).

1. [01 — Od pętli `while(1)` do RTOS-a](docs/01-od-petli-do-rtosa.md): koncepcja, przełączanie kontekstu na Cortex-M7, plan projektu
2. [02 — Środowisko i pierwszy start](docs/02-srodowisko-i-pierwszy-start.md): narzędzia, CLion, startup, linker script, zegar 216 MHz
3. [03 — Przełączanie kontekstu](docs/03-przelaczanie-kontekstu.md): TCB, stos nowego zadania, SVC, PendSV, round-robin
   - [03a — Konsola na ekranie](docs/03a-konsola-lcd.md): LTDC, format L8, DTCM a SRAM, D-cache, `printf` na LCD
4. [04 — Scheduler z priorytetami i czasem](docs/04-scheduler-priorytetowy.md): bitmapa + CLZ, `os_delay`, idle, pomiar CPU, podgląd zadań na ekranie
5. [05 — Synchronizacja](docs/05-synchronizacja.md): BASEPRI, semafory, mutexy z dziedziczeniem priorytetu, kolejki, UART na przerwaniach
6. [06 — Sterowniki pod RTOS-em](docs/06-sterowniki.md): warstwa `drivers/`, UART z DMA, SDRAM + MPU, DMA2D, kolory ANSI, dotyk przez I2C

## Stan

- [x] Szablon projektu, CMake, presety, QEMU
- [x] Etap 1 na płytce: miganie LD1 + `printf` przez ST-Link
- [x] Etap 2: przełączanie kontekstu, round-robin z wywłaszczaniem
- [x] Konsola na ekranie LCD (dygresja)
- [x] Etap 3: scheduler priorytetowy, `os_delay`, zadanie idle
- [x] Etap 4: semafory, mutexy, kolejki, BASEPRI
- [x] Etap 5: sterowniki pod RTOS-em (UART z DMA, SDRAM, DMA2D, dotyk)
- [ ] Etap 6: sieć (lwIP)

## Licencje

Nagłówki w `third_party/`: CMSIS 6 (ARM) i cmsis-device-f7 (STMicroelectronics), oba na licencji Apache-2.0. Font `third_party/font6x12` pochodzi z Terminus Font (SIL OFL 1.1). Pliki licencji leżą w ich katalogach.
