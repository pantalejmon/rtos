# CLAUDE.md

Edukacyjny projekt: własny RTOS na Cortex-M7, pisany od zera (bez FreeRTOS, bez HAL).
Użytkownik uczy się — kod ma być czytelny i skomentowany po polsku, z odwołaniami do docs/.

## Budowanie

- `cmake --preset qemu-debug && cmake --build --preset qemu-debug -t qemu` — test w QEMU (bez płytki)
- `cmake --preset f746-debug && cmake --build --preset f746-debug [-t flash]` — STM32F746G-DISCO
- Test nieinteraktywny w QEMU: `timeout 5 qemu-system-arm -M mps2-an500 -nographic -kernel build/qemu-debug/app/rtos.elf`

## Zasady architektury

- Warstwy: app → bmw → net/gui/drivers → kernel → port → bsp. `kernel/` nie dotyka rejestrów (tylko `port.h`), `port/` nie zna płytki (tylko `cmsis_device.h`), `drivers/` łączy obiekty jądra z BSP (sprzęt tylko przez `bsp.h`), BSP nie zna RTOS-a (słabe callbacki).
- `net/`: lwIP (niezmieniony, `third_party/lwip/`) + port `sys_arch.c` + sterownik interfejsu `net.c`. Callbacki lwIP działają z blokadą lwIP — nie czekać w nich na mutexy aplikacji. Test sieci: płytka bierze adres z DHCP (komenda `net`), potem `ping` i `curl http://<adres>/`.
- `bmw/`: diagnostyka BMW (HSFZ/UDS przez ENET, TYLKO odczyt). Kod przenośny w osobnym repo `../xdrive` (`XDRIVE_DIR`), tu tylko kompilowany; zasady bezpieczeństwa w `../xdrive/docs/00-zalozenia.md` (biała lista 0x22/0x19/0x3E — nie rozszerzać bez zgody właściciela). Zadanie `bmw` (łącze, zlecenia aplikacji: xDrive, Błędy, Odczyty): `app/bmw_link.c`; dane xDrive: `app/xdrive_src.c`. Duże bufory w `.sram` (NOLOAD — zerować ręcznie), DTCM prawie pełny. Test: `python3 ../xdrive/sim/hsfz_sim.py --host 0.0.0.0` na laptopie, na płytce `bmw ip <laptop>`.
- `gui/`: LVGL 9.6 (niezmieniony, `third_party/lvgl/`) + port `gui_port.c` + `lv_conf.h` + czcionka TTF (`.incbin`) + czcionka mono 6×12 (`gui_font_mono.c`). LVGL woła WYŁĄCZNIE zadanie `gui` (ekrany w `app/ui/`: powłoka `ui.c`, pulpit/menu `ui_launcher.c`, po pliku na aplikację); dane z innych zadań przez `app_snapshot()`. Sterta LVGL 2 MB w SDRAM (z cache), bufor ramki w pierwszych 256 KB SDRAM (bez cache, MPU).
- Ekran bez patrzenia: `python3 tools/screenshot.py plik.png` (zrzut bufora ramki przez OpenOCD); konsola UART: `home`, `menu`, `wstecz`, `app N`, `tab N` (Monitor), `nagraj`, `gra` (pokaz gry), `bmw ip A.B.C.D|szukaj|rozlacz|stan|skan|bledy|odczyty` (łącze z autem), `xdrive sym|brak|tyl|4x4|moment N` (symulator xDrive), `top`.
- Nowa płytka = nowy katalog w `bsp/` z `board.cmake`, `CMakeLists.txt`, `include/cmsis_device.h`, `include/irq_*.inc`, linker scriptem.
- Biblioteki CMake są `OBJECT` (słabe handlery przerwań + archiwa .a = zgubione handlery).
- Bez HAL — rejestry przez nazwy z CMSIS (`RCC->CR`, `USART1->ISR`).
- IDE: CLion (formatowanie: klamry w nowej linii).

## Dokumentacja

`docs/NN-*.md` — po polsku, jeden dokument na etap. Plan etapów: docs/01, sekcja „Plan projektu”.
