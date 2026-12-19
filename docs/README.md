# Kurs: JJ OS — własny RTOS na Cortex-M7

Ten katalog to kurs, w którym krok po kroku powstaje **JJ OS**: mały system operacyjny czasu rzeczywistego (RTOS) dla mikrokontrolera STM32F746. Każdy rozdział kończy się działającym programem na płytce STM32F746G-DISCO albo w emulatorze QEMU.

![Mapa kursu](img/00_mapa_kursu.svg)

## Dla kogo

- **Wystarczy:** podstawy C (zmienne, funkcje, wskaźniki, `struct`) i chęć grzebania w sprzęcie.
- **Nie musisz znać:** asemblera, rejestrów procesora ani żadnego systemu operacyjnego. Wszystko jest wyjaśnione po drodze. Gdy pojawia się nowe słowo, szukaj go w [słowniczku](#słowniczek) na dole tej strony.

## Jak czytać

Rozdziały są po kolei i każdy korzysta z poprzednich. Każdy zaczyna się od ramki **W skrócie**, a kończy sekcjami **Sprawdź sam** (ćwiczenia) i **Słowniczek**.

W tekście są cztery rodzaje ramek:

> [!TIP]
> **Analogia** — porównanie z życia codziennego. Pomaga złapać ideę, zanim przyjdą szczegóły.

> [!NOTE]
> **Dla dociekliwych** — szczegóły techniczne. Za pierwszym razem możesz je pominąć.

> [!WARNING]
> **Pułapka** — błąd, który łatwo popełnić. Najczęściej taki, na który sami trafiliśmy.

> [!IMPORTANT]
> **W naszym kodzie** — gdzie w repozytorium leży to, o czym mowa.

## Spis rozdziałów

| Nr | Rozdział | O czym | Program na płytce |
|---|---|---|---|
| 01 | [Od pętli `while(1)` do RTOS-a](01-od-petli-do-rtosa.md) | po co RTOS, zadania, scheduler, plan projektu | — (sama teoria) |
| 02 | [Środowisko i pierwszy start](02-srodowisko-i-pierwszy-start.md) | narzędzia, co się dzieje od resetu do `main()`, zegar, UART | dioda miga, `printf` w terminalu |
| 03 | [Przełączanie kontekstu](03-przelaczanie-kontekstu.md) | stos zadania, jak procesor „przeskakuje” między zadaniami | dwa liczniki dzielą procesor po równo |
| 03a | [Konsola na ekranie](03a-konsola-lcd.md) | jak działa wyświetlacz, pamięć podręczna (cache) | tekst z UART na ekranie |
| 04 | [Scheduler z priorytetami](04-scheduler-priorytetowy.md) | priorytety, usypianie zadań, zadanie bezczynności | podgląd zadań i zużycia procesora |
| 05 | [Synchronizacja](05-synchronizacja.md) | semafor, mutex, kolejka, inwersja priorytetów | konsola z komendami, przycisk |
| 06 | [Sterowniki pod RTOS-em](06-sterowniki.md) | DMA, pamięć SDRAM, akcelerator grafiki, dotyk | kolorowy pulpit, dotyk, `bench` |
| 07 | [Sieć: Ethernet i lwIP](07-siec.md) | PHY, MAC, deskryptory DMA, port lwIP na nasze jądro, TCP | ping, DHCP, pulpit w przeglądarce |
| 08 | [Interfejs graficzny](08-gui.md) | LVGL na naszym jądrze, czcionka TTF, pamięć i cache, płynność, zapis przełączeń | dotykowy pulpit, wykresy, „oscyloskop” zadań |
| 09 | [Diagnostyka BMW](09-diagnostyka-bmw.md) | HSFZ/UDS przez ENET, jeden kod na PC i płytce, zadanie z blokującym klientem, biała lista, skan błędów, PID-y OBD | xDrive, Błędy i Odczyty z symulatora po sieci |

## Jak uruchomić

```bash
# bez płytki — emulator
cmake --preset qemu-debug && cmake --build --preset qemu-debug -t qemu

# z płytką
cmake --preset f746-debug && cmake --build --preset f746-debug -t flash
tools/serial.sh        # terminal: wpisz help i Enter
```

Szczegóły, także konfiguracja CLion, są w rozdziale [02](02-srodowisko-i-pierwszy-start.md).

## Schematy

Wszystkie rysunki w `img/` generuje skrypt `img/src/schematy.py` (sam Python, bez dodatkowych bibliotek). Po zmianie skryptu uruchom `python3 docs/img/src/schematy.py`.

## Słowniczek

| Pojęcie | Znaczenie |
|---|---|
| **BASEPRI** | rejestr procesora: „nie przyjmuj przerwań o priorytecie słabszym niż X”. Nasze sekcje krytyczne go używają ([05](05-synchronizacja.md)). |
| **BSP** | *Board Support Package*, czyli kod znający konkretną płytkę: piny, zegary, pamięci. U nas katalog `bsp/`. |
| **cache (pamięć podręczna)** | mała, bardzo szybka kopia fragmentów pamięci w procesorze. Przyspiesza, ale inne układy jej nie widzą ([03a](03a-konsola-lcd.md)). |
| **CLZ** | instrukcja „policz zera z przodu liczby”. Dzięki niej scheduler w jednym kroku znajduje najważniejsze zadanie ([04](04-scheduler-priorytetowy.md)). |
| **DHCP** | protokół, w którym router przydziela urządzeniu adres IP ([07](07-siec.md)). |
| **CMSIS** | nagłówki od ARM i ST z nazwami rejestrów, np. `USART1->ISR`. Dzięki nim nie piszemy adresów liczbami. |
| **Cortex-M7** | rdzeń procesora zaprojektowany przez firmę ARM. ST wbudowało go w układ STM32F746. |
| **DMA** | układ, który sam przenosi dane (np. z pamięci do UART-u), a procesor w tym czasie robi coś innego ([06](06-sterowniki.md)). |
| **DMA2D** | DMA dla grafiki: wypełnia i kopiuje prostokąty na ekranie. |
| **DTCM, SRAM, SDRAM, Flash** | rodzaje pamięci w naszym układzie ([02](02-srodowisko-i-pierwszy-start.md), schemat mapy pamięci). |
| **dziedziczenie priorytetu** | mutex na chwilę podnosi priorytet zadania, które go trzyma, żeby nikt pośredni mu nie przeszkadzał ([05](05-synchronizacja.md)). |
| **FPU** | jednostka liczb zmiennoprzecinkowych (`float`) w procesorze. |
| **HardFault** | „błąd krytyczny” procesora, np. skok pod zły adres. Nasz handler zapisuje, co się stało ([02](02-srodowisko-i-pierwszy-start.md)). |
| **idle** | zadanie bezczynności: działa, gdy nic innego nie ma do roboty, i usypia procesor ([04](04-scheduler-priorytetowy.md)). |
| **I2C** | dwuprzewodowa magistrala do rozmowy z małymi układami, u nas z kontrolerem dotyku ([06](06-sterowniki.md)). |
| **inwersja priorytetów** | sytuacja, w której ważne zadanie czeka na mniej ważne ([05](05-synchronizacja.md)). |
| **kolejka** | skrzynka na dane między zadaniami albo z przerwania do zadania ([05](05-synchronizacja.md)). |
| **kontekst** | komplet rejestrów procesora należący do jednego zadania. „Przełączenie kontekstu” to zamiana jednego kompletu na drugi. |
| **kwant czasu** | ile najwyżej działa zadanie, zanim odda procesor innemu o tym samym priorytecie (u nas 10 ms). |
| **LVGL** | biblioteka interfejsów graficznych: kontrolki, wykresy, dotyk; u nas działa na naszym jądrze ([08](08-gui.md)). |
| **lwIP** | mały stos TCP/IP dla mikrokontrolerów; u nas działa na naszym jądrze ([07](07-siec.md)). |
| **LTDC** | kontroler ekranu w STM32: sam wysyła obraz z pamięci na wyświetlacz ([03a](03a-konsola-lcd.md)). |
| **MPU** | układ ochrony pamięci; u nas ustawia, że SDRAM i SRAM2 są „bez cache” ([06](06-sterowniki.md), [07](07-siec.md)). |
| **mutex** | klucz do wspólnego zasobu: tylko jedno zadanie naraz ([05](05-synchronizacja.md)). |
| **netconn** | API lwIP dla zadań: `netconn_accept`, `netconn_recv` blokują jak `os_sem_take` ([07](07-siec.md)). |
| **NVIC** | kontroler przerwań w rdzeniu: decyduje, które przerwanie i kiedy dostaje procesor. |
| **PHY / MAC** | układ, który nadaje i odbiera sygnały w kablu / układ, który składa z nich ramki Ethernet ([07](07-siec.md)). |
| **PendSV** | przerwanie, które wywołujemy sami, kiedy trzeba przełączyć zadanie ([03](03-przelaczanie-kontekstu.md)). |
| **port** | część RTOS-a zależna od rdzenia (Cortex-M7), ale nie od płytki. Katalog `port/`. |
| **priorytet** | ważność zadania. U nas większa liczba oznacza ważniejsze zadanie. (W przerwaniach NVIC jest odwrotnie: mniejsza liczba = pilniejsze.) |
| **przerwanie** | sygnał od sprzętu („przyszedł bajt”, „minęła 1 ms”), który na chwilę odrywa procesor od bieżącej pracy. |
| **QEMU** | emulator: udaje procesor Cortex-M7 na komputerze. Pozwala testować bez płytki. |
| **rejestr** | (1) komórka wewnątrz procesora, np. R0–R12; (2) komórka sterująca układem peryferyjnym, np. `USART1->BRR`. |
| **RTOS** | *Real-Time Operating System*, czyli system, który gwarantuje szybką i przewidywalną reakcję najważniejszych zadań. |
| **scheduler** | część RTOS-a, która decyduje, które zadanie ma teraz działać. |
| **sekcja krytyczna** | kilka instrukcji, których nic nie może przerwać ([05](05-synchronizacja.md)). |
| **semafor** | licznik zdarzeń: „coś się stało” ([05](05-synchronizacja.md)). |
| **stos** | obszar pamięci na zmienne lokalne i adresy powrotu z funkcji. Każde zadanie ma własny ([03](03-przelaczanie-kontekstu.md)). |
| **superloop** | program jako jedna wielka pętla `while(1)`, bez RTOS-a ([01](01-od-petli-do-rtosa.md)). |
| **SVC** | instrukcja „wywołanie systemowe”. Używamy jej raz, do startu pierwszego zadania ([03](03-przelaczanie-kontekstu.md)). |
| **SysTick** | prosty zegar w rdzeniu. U nas co 1 ms daje przerwanie, czyli tick systemu. |
| **TCP / IP** | protokoły internetu: IP dostarcza pakiety pod adres, TCP robi z nich niezawodne połączenie ([07](07-siec.md)). |
| **TCB** | *Task Control Block*, czyli „teczka” zadania: wszystko, co jądro o nim wie ([03](03-przelaczanie-kontekstu.md)). |
| **tick** | podstawowa jednostka czasu RTOS-a; u nas 1 ms. |
| **UART** | port szeregowy: wysyła tekst bajt po bajcie. Na płytce trafia przez ST-LINK do `/dev/ttyACM0`. |
| **wywłaszczenie** | odebranie procesora zadaniu w dowolnym momencie, bo ważniejsze ma coś do zrobienia. |
| **zadanie (task)** | funkcja z własną pętlą `while(1)` i własnym stosem. RTOS uruchamia wiele zadań „naraz”. |
