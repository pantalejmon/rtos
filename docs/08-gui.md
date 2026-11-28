# 08 — Interfejs graficzny: LVGL na naszym jądrze

> **W skrócie**
> - JJ OS dostał dotykowy interfejs w stylu telefonu: **pulpit** z widżetami i dokiem, **menu aplikacji** i aplikacje na pełnym ekranie: **Monitor systemu** (Przegląd, Zadania, Wykresy, Oscyloskop, Sieć), **Dziennik systemu**, gra **Rozszczepienie**, **Ustawienia**, **O systemie**. Ustawienia zmieniają działający system: dziedziczenie priorytetu, priorytety zadań, obciążenie.
> - Kontrolki daje biblioteka **LVGL**. Jak przy lwIP, biblioteka zostaje bez zmian, a my piszemy do niej **port**: czas, rysowanie przez DMA2D, dotyk, pamięć, czcionka z polskimi znakami.
> - Nowa funkcja jądra, **zapis przełączeń kontekstu**, pozwala narysować „oscyloskop” zadań. Widać na nim inwersję priorytetów: 40 ms z dziedziczeniem, 210 ms bez.
> - Płynność: rysowanie procesora i kopiowanie przez DMA2D idą równolegle, a LVGL kompilujemy z `-O2`. Animacja na cały ekran działa w 46 klatkach na sekundę, a w spoczynku GUI bierze 5% procesora.

**Czego się nauczysz:** jak „przyszyć” bibliotekę graficzną do własnego RTOS-a, dlaczego z GUI korzysta tylko jedno zadanie, jak podzielić pamięć między cache a DMA, jak zmierzyć i poprawić płynność, jak dodać do jądra nagrywanie przełączeń i jak szukać błędu, gdy ekran jest po prostu pusty.

**Potrzebujesz:** [05](05-synchronizacja.md) (inwersja priorytetów), [06](06-sterowniki.md) (DMA2D, MPU, SDRAM), [03a](03a-konsola-lcd.md) (cache).

---

## 1. Co jest na ekranie

![Ekran startowy](img/08_ekran_startowy.png)

Po włączeniu przez ~1,5 s widać ekran startowy (rozdz. 7), a potem pojawia się **pulpit**. Interfejs jest zbudowany jak w telefonie:

- **Pasek stanu** (28 px) jest zawsze u góry: czas działania, sieć i obciążenie procesora. Leży na warstwie `lv_layer_top`, nad wszystkimi ekranami, więc nie znika w trakcie animacji przejść.
- **Pulpit** to widżety (czas działania z minutą historii CPU, wskaźnik CPU, sieć) i **dok** na dole: ulubione aplikacje i przycisk menu ⠿.
- **Menu aplikacji** to siatka wszystkich aplikacji. Otwiera je przycisk ⠿ albo przesunięcie palcem w górę; przesunięcie w dół wraca na pulpit.
- **Aplikacja** wjeżdża od dołu na cały ekran. U góry ma pasek „‹ tytuł”. ‹ wraca tam, skąd aplikację otwarto (do menu albo na pulpit), a przycisk **B1** na płytce zawsze na pulpit, jak przycisk „home”.

![Pulpit](img/08_pulpit.png)

![Menu aplikacji](img/08_menu.png)

| Aplikacja | Co pokazuje |
|---|---|
| **Monitor systemu** | wszystkie pomiary, w zakładkach: **Przegląd** (wskaźnik CPU, zadania, przełączenia, stosy, sterta), **Zadania** (priorytet `1→5` = odziedziczony, stan, CPU, stos; dotknięcie otwiera szczegóły i przyciski **−/+ priorytetu**), **Wykresy** (ostatnia minuta), **Oscyloskop** (rozdz. 6), **Sieć** (adres, łącze, ramki na sekundę) |
| **Dziennik systemu** | wszystko, co idzie na konsolę UART, z kolorami i czasem (rozdz. 11) |
| **Rozszczepienie** | gra: reakcja łańcuchowa na kratce, z komputerem, w 2–4 osoby albo pokaz (rozdz. 10) |
| **Ustawienia** | dziedziczenie priorytetu, obciążenie `sredni`, miganie diody, wygaszanie ekranu, motyw |
| **O systemie** | płytka, wersje, data kompilacji; na żywo: czas, zadania, stosy, sterta, płynność GUI, MAC i IP |

![Monitor: Przegląd](img/08_przeglad.png)

![Monitor: Zadania](img/08_zadania.png)

![Monitor: Wykresy](img/08_wykresy.png)

![Ustawienia](img/08_ustawienia.png)

Wszystkie ekrany powstają raz, przy starcie, i czekają w pamięci. Ukryty ekran nic nie kosztuje: LVGL rysuje tylko aktywny, a zmiana etykiety na niewidocznym ekranie niczego nie unieważnia. Dlatego liczby we wszystkich aplikacjach mogą się odświeżać co sekundę. Gra w tle stoi (jak aplikacja w telefonie): jej timer sprawdza, czy plansza jest na aktywnym ekranie.

> [!IMPORTANT]
> **W naszym kodzie:** LVGL 9.6 leży w `third_party/lvgl/` bez zmian (opis w `SOURCE.txt`). Port na JJ OS to `gui/`: `gui_port.c`, konfiguracja `include/lv_conf.h` i czcionka w `fonts/`. Ekrany są w `app/ui/`: powłoka (pasek stanu, nawigacja) w `ui.c`, pulpit i menu w `ui_launcher.c`, potem po pliku na aplikację albo zakładkę Monitora.

## 2. Port LVGL na JJ OS

LVGL nie wie nic o płytce ani o systemie. Potrzebuje od nas pięciu rzeczy:

| LVGL pyta o… | Dostaje | Gdzie |
|---|---|---|
| czas w ms | `os_ticks()` przez `lv_tick_set_cb` | `gui_port.c` |
| „narysowałem fragment, wyślij go na ekran” | `flush_cb`: DMA2D kopiuje bufor do bufora ramki | `gui_port.c`, `drivers/display.c` |
| gdzie jest palec | ostatni odczyt zadania `dotyk` | `app_touch()` w `main.c` |
| pamięć na stertę | 2 MB w SDRAM | `gui_heap_alloc()`, rozdz. 4 |
| czcionkę | Montserrat z pliku `.ttf` | rozdz. 3 |

**Rysowanie w trybie „partial”.** LVGL nie potrzebuje pełnego bufora ekranu. Rysuje tylko zmieniony fragment (np. jedną etykietę z liczbą) do małego bufora (480×40 pikseli), a `flush_cb` kopiuje go w odpowiednie miejsce bufora ramki. Gdy co sekundę zmieniają się liczby, rysowanie zajmuje kilka milisekund zamiast kilkudziesięciu.

### Jedno zadanie dla LVGL

> [!WARNING]
> **Pułapka: LVGL nie jest wielowątkowy.** Gdyby zadanie `top` zmieniało tekst etykiety w chwili, gdy zadanie `gui` ją rysuje, LVGL zobaczyłby w połowie zmienioną strukturę i mógłby się wywrócić. Dlatego LVGL wołamy **tylko z zadania `gui`**, a inne zadania nigdy nie dotykają kontrolek.

Skąd więc GUI bierze liczby? Z **migawki**, tej samej, którą od etapu 4 zadanie `top` co sekundę zbiera do pulpitu tekstowego. `app_snapshot()` bierze `con_mutex` na czas jednego `memcpy` (~1 KB) i oddaje kopię. GUI pracuje potem na własnej kopii, bez żadnych blokad.

W drugą stronę, z GUI do systemu, idą zwykłe zmienne `volatile` (`app_mid_busy_ms`, `app_led_toggle_ms`) albo wywołania jądra (`os_task_set_prio`, `os_mutex_set_inheritance`). Komendy konsoli, które zmieniają ekran (`tab`, `nagraj`), też nie wołają LVGL, tylko zostawiają prośbę w zmiennej, którą zadanie `gui` odczytuje w swojej pętli:

```c
for (;;) {
    if (tab_request >= 0) { lv_tabview_set_active(...); tab_request = -1; }   // prośby z innych zadań
    uint32_t next = lv_timer_handler();   // dotyk, animacje, rysowanie
    os_delay(next > 10 ? 10 : next);      // śpij do następnej roboty
}
```

Zadanie `gui` ma priorytet 4: nad `sredni` (3), żeby liczenie demo nie zamrażało ekranu, i pod siecią i `top`, żeby animacja nie opóźniała pingu.

## 3. Polskie litery: czcionka z pliku TTF

Wbudowane czcionki LVGL mają tylko podstawowy alfabet łaciński: bez „ą”, „ł”, „ż”. Zwykle generuje się własną czcionkę narzędziem `lv_font_conv` (z Node.js). My poszliśmy inną drogą: **Tiny TTF**, część LVGL, rysuje litery na płytce prosto z pliku czcionki `.ttf`.

Plik `Montserrat-Medium.ttf` (243 KB) trafia do programu dyrektywą asemblera `.incbin`, bez zamiany na tablicę w C:

```asm
    .section .rodata.gui_ttf_montserrat, "a"
gui_ttf_montserrat:
    .incbin "Montserrat-Medium.ttf"
gui_ttf_montserrat_end:
```

Zalety: dowolny rozmiar z jednego pliku (12, 14, 16, 20, 32, 56 px), wszystkie polskie znaki, zmiana czcionki to podmiana pliku. Każdą literę Tiny TTF rysuje raz, przy pierwszym użyciu, a potem bierze ją z pamięci podręcznej.

**Ikony** (⌂, ⚙, strzałki) to osobna czcionka FontAwesome. Montserrat ich nie ma, więc każda nasza czcionka ma **czcionkę zapasową**: wbudowaną `lv_font_montserrat_14/20`, z ikonami. LVGL szuka litery najpierw w naszej, a jeśli jej nie ma, w zapasowej.

> [!NOTE]
> **Dla dociekliwych: `float` zamiast `double`.** Biblioteka `stb_truetype` (wewnątrz Tiny TTF) liczy pierwiastki i zaokrąglenia na `double`. FPU w STM32F746 liczy sprzętowo tylko `float`, a `double` jest liczony programowo, kilkadziesiąt razy wolniej. `gui/include/stbtt_float.h` podmienia `sqrt` na `sqrtf`, `floor` na `floorf` itd. Dołączamy go tylko do `lv_tiny_ttf.c` opcją kompilatora `-include`, bez zmiany pliku LVGL.

## 4. Pamięć: gdzie co mieszka

![Pamięć GUI](img/08_pamiec_gui.png)

### Diagnostyka: pusty ekran i 99,9% CPU

Pierwsze uruchomienie: ekran pokazywał nadal tekst startowy, a komenda `top` pokazała zadanie `gui` z **99,9% procesora**. Kilka razy zatrzymaliśmy procesor debuggerem i odczytaliśmy licznik programu:

```bash
openocd -f bsp/stm32f746g-disco/openocd.cfg -c init -c halt -c "reg pc" -c "reg lr" -c resume -c exit
arm-none-eabi-addr2line -f -e build/f746-debug/app/rtos.elf 0x08026a8a
# rb_create_node  lv_rb.c:342   ← za każdym razem to samo miejsce
```

W `lv_rb.c:342` jest `LV_ASSERT_MALLOC(node)`, a domyślna reakcja LVGL na złamane założenie to… `while(1);`. Zadanie kręciło się po cichu w pętli. Po podpięciu własnej obsługi błędu (`LV_ASSERT_HANDLER` → `gui_assert_failed()`, wypisuje plik, linię i stan sterty) od razu było wiadomo:

```
*** LVGL assert: lv_rb.c:342 (sterta: wolne 0 z 86648 B)
```

> [!TIP]
> **Lekcja:** pierwsza rzecz przy nowej bibliotece to sprawić, żeby **błędy było widać**. Biblioteki na mikrokontrolery domyślnie milczą: nie mają gdzie pisać.

Pomiar po każdej zakładce pokazał, że każda kontrolka LVGL zajmuje kilkaset bajtów, a sama lista zadań (16 wierszy po 8 kontrolek) zjada 34 KB. Po zbudowaniu całego interfejsu zostawało 18 KB, a pierwsze rysowanie zabierało resztę.

**Rozwiązanie: sterta w SDRAM.** Mamy 8 MB, z czego bufor ramki zajmuje 255 KB. Ale od rozdziału [06](06-sterowniki.md) **cała** SDRAM była bez cache, bo tak było najprościej dla bufora ramki, który czytają LTDC i DMA2D. Sterta bez cache byłaby wolna. Dzielimy więc SDRAM regionami MPU:

| Region MPU | Obszar | Atrybut | Dlaczego |
|---|---|---|---|
| 0 | SDRAM, całe 8 MB | Normal, **z cache** (write-back) | sterta LVGL: procesor czyta i pisze ją bez przerwy |
| 2 | pierwsze 256 KB SDRAM | Normal, **bez cache** | bufor ramki: LTDC i DMA2D muszą widzieć to samo co procesor |
| 1 | SRAM2 16 KB | Normal, bez cache | deskryptory Ethernetu ([07](07-siec.md)) |

Przy nakładających się regionach wygrywa ten o **wyższym numerze**, dlatego region 2 „wycina” bufor ramki z regionu 0. Stertę daje LVGL nasza funkcja (opcja `LV_MEM_POOL_ALLOC` w `lv_conf.h`), a SDRAM dzieli aplikacja: 2 MB dla GUI, reszta dla `memtest`.

> [!WARNING]
> **Pułapka: test pamięci, który zawsze przechodzi.** Przy starcie `sdram_init()` zapisuje kilka adresów i czyta je z powrotem (sprawdza linie adresowe). Z cache odczyt przychodzi **z cache**, a nie z kości, więc test przeszedłby nawet z uszkodzonym połączeniem. Między zapisem a odczytem jest teraz `SCB_CleanInvalidateDCache()`: wypchnij wszystko do pamięci i zapomnij.

Bufory rysowania (2 × 37,5 KB) zostały w SRAM1: są najczęściej używane, a SRAM1 jest szybsza od SDRAM. Są za D-cache, więc przed każdym kopiowaniem przez DMA2D `bsp_display_flush()` robi *clean* (rozdz. [03a](03a-konsola-lcd.md)).

## 5. Płynność

Pierwsza działająca wersja odświeżała się, ale przewijanie listy i przejścia między zakładkami „szarpały”. Poprawki, od największego efektu:

1. **`-O2` dla LVGL i ekranów, także w wersji Debug.** Domyślnie Debug to `-Og`, czyli kod łatwy do śledzenia w debuggerze, ale wolniejszy. Rysowanie to pętle po pikselach, a w nich optymalizacja daje najwięcej (ile dokładnie: ćwiczenie 3). LVGL-a i tak nie śledzimy krok po kroku. Ustawia to `set_source_files_properties(... COMPILE_OPTIONS "-O2")` w `gui/CMakeLists.txt` i `app/CMakeLists.txt`.
2. **Kopiowanie w tle.** Wcześniej `flush_cb` zlecał kopię i czekał na jej koniec. Teraz zleca i od razu wraca, więc LVGL rysuje następny fragment do drugiego bufora, a DMA2D w tym samym czasie kopiuje pierwszy:

   ![Potok rysowania](img/08_potok_rysowania.png)

3. **Czekanie na semaforze, nie w pętli.** Gdy LVGL potrzebuje bufora, który DMA2D jeszcze kopiuje, domyślnie kręci się w `while(flushing);`. Funkcja `flush_wait_cb` zamiast tego śpi na semaforze, który daje przerwanie DMA2D. Ten sam wzór co w rozdziale [06](06-sterowniki.md), tylko po stronie biblioteki.
4. **Większy bufor rysowania** (24 → 40 linii): mniej fragmentów na klatkę. **Bez kerningu** w czcionkach: Tiny TTF nie przeszukuje tabeli par liter przy każdym znaku. **Dotyk czytany 100 razy na sekundę** (było 50): przewijanie nadąża za palcem.

> [!NOTE]
> **Dla dociekliwych: semafor zamiast mutexu w sterowniku DMA2D.** Przy kopiowaniu w tle akcelerator zajmuje zadanie `gui`, a zwalnia go **przerwanie** na końcu kopiowania. Mutexu przerwanie zwolnić nie może, bo ma właściciela, który sam musi go oddać ([05](05-synchronizacja.md)). Semafor binarny może. Tracimy dziedziczenie priorytetu, ale kopia trwa poniżej 1 ms.

Pomiar (`top` w konsoli, linia „ekran”, albo Ustawienia → „o systemie”):

| Sytuacja | Klatek/s | Procesor na rysowanie |
|---|---|---|
| spoczynek (co sekundę nowe liczby) | 1–2 | ~5% |
| przewijanie palcem | ~27 | ~50% |
| ciągłe przełączanie zakładek (przesuwanie całego ekranu) | **46** | 97% |

W trzecim wierszu GUI bierze cały wolny procesor i może to robić: wszystko ważniejsze (sieć, `top`, `wysoki`) ma wyższy priorytet i dostaje procesor, kiedy go potrzebuje. Na tym polega RTOS: płynność ekranu nie kosztuje czasu reakcji.

## 6. „Oscyloskop” zadań

Do jądra doszła jedna mała funkcja: **zapis przełączeń**. `os_trace_start(bufor, n)` każe przy każdym przełączeniu kontekstu (w `os_pick_next`, wołanym z PendSV) dopisać do bufora parę *(licznik cykli, nowe zadanie)*. To kilka instrukcji, więc pomiar prawie nie zaburza systemu. Bufor (1024 zdarzenia, 8 KB) daje aplikacja, tak jak stosy zadań. Jądro nie przydziela pamięci.

```c
os_trace_start(trace, TRACE_MAX);   // 480. ms sekundy
os_delay_until(&t, 0);              // … zadanie gui śpi 320 ms, pracują inni …
n = os_trace_stop();                // 800. ms: ile zdarzeń zapisano
```

Odcinek *i* to: od `trace[i].cycles` do `trace[i+1].cycles` procesor miał `trace[i].task`. Z tego rysujemy paski, jeden wiersz na zadanie, ważniejsze wyżej. W czasie nagrania samo zadanie `gui` śpi, żeby nie zaśmiecać pomiaru, więc ekran zamiera na ~0,3 s.

Okno 480–800 ms obejmuje scenariusz inwersji z rozdziału [05](05-synchronizacja.md): 500 `niski` bierze mutex, 510 `wysoki` go chce, 520 `sredni` zaczyna liczyć. Ustaw `sredni` na 200 ms (suwak w Ustawieniach albo komenda `sredni 200`) i nagraj:

![Oscyloskop z dziedziczeniem](img/08_oscyloskop_z_dziedziczeniem.png)

**Z dziedziczeniem:** `niski` (niebieski) trzyma mutex od 500 ms z podniesionym priorytetem. `sredni` (pomarańczowy) budzi się w 520, ale nie może go wywłaszczyć i rusza dopiero w 550, gdy `niski` odda mutex, a `wysoki` (czerwona kreska) go weźmie. `wysoki` czekał 40 ms.

![Oscyloskop bez dziedziczenia](img/08_oscyloskop_bez_dziedziczenia.png)

**Bez dziedziczenia:** w 520 `sredni` wywłaszcza `niskiego` w środku pracy na mutexie i liczy aż do 720. Dopiero potem `niski` kończy i oddaje mutex. `wysoki` czekał **210 ms**, czyli tyle, ile liczył ktoś, kto mutexu w ogóle nie potrzebował. To jest inwersja priorytetów, narysowana z prawdziwego pomiaru.

**Przełączanie w biegu.** Dziedziczenie było dotąd stałą kompilacji (`OS_MUTEX_PRIO_INHERITANCE`). Teraz to wartość startowa, a `os_mutex_set_inheritance()` przełącza je w trakcie działania. Druga nowa funkcja, `os_task_set_prio()`, zmienia priorytet bazowy zadania. Jest w `sync.c`, a nie w `task.c`, bo nowy bieżący priorytet zależy od trzymanych mutexów: zadanie może nadal dziedziczyć wyższy.

## 7. Ekran startowy zamiast białego

Po resecie i w trakcie wgrywania programu ekran świecił na biało. Przyczyna: po resecie wszystkie piny procesora są **wejściami**. Linia włączająca podświetlenie (PK3) „wisi” i podświetlenie się zapala, a panel bez sygnału z LTDC jest biały. Trwa to do chwili, gdy program ustawi piny. Przy wgrywaniu trwa to przez całe programowanie flasha, bo procesor wtedy stoi.

Poprawka w dwóch miejscach:

- **Program:** pierwsza instrukcja `bsp_init()` to `lcd_dark()`: PK3 i PI12 (włącznik panelu) jako wyjścia w stanie 0. `bsp_display_init()` już nie zapala podświetlenia. Robi to zadanie `gui` dopiero wtedy, gdy na ekranie jest narysowane logo. Logo widać przez ~1,5 s (sieć w tym czasie bierze adres), a w tle buduje się pulpit, który potem płynnie się wyłania (`lv_screen_load_anim`, przejście *fade*).
- **Wgrywanie:** w `bsp/stm32f746g-disco/openocd.cfg` zdarzenie `reset-end` ustawia te same piny **z debuggera**, zapisem do rejestrów GPIO (`mww`), zanim zacznie się programowanie flasha. Tylko gdy procesor stoi: działającemu programowi debugger nie powinien zmieniać pinów.

## 8. Diagnostyka: trzy kolejne pułapki

> [!WARNING]
> **Pułapka 1: pusta zakładka.** Oscyloskop był zupełnie czarny, bez przycisków, a LVGL nie zgłaszał błędu. Wypisanie współrzędnych kontrolek pokazało przycisk na y = 332 (ekran ma 272) i wykres o wysokości 0. Przyczyna: wiersz o szerokości „według zawartości” (`LV_SIZE_CONTENT`), w którym jedna kontrolka miała „rozciągnij się na resztę” (`flex_grow`). Rozmiar wiersza zależy od kontrolki, a rozmiar kontrolki od wiersza, czyli zależność w kółko. Po przejściu na stałe rozmiary układ wrócił na miejsce.

> [!WARNING]
> **Pułapka 2: stos.** Przy 8 KB stosu `gui` pomiar pokazał 6824 B zajęte (LVGL rysuje rekurencyjnie: kontrolka w kontrolce w kontrolce). Na innej zakładce stos najpewniej się przepełnił i nadpisał sąsiednie dane w DTCM. Skutki pojawiły się zupełnie gdzie indziej: „kabel odłączony”, a potem restart płytki. Po powiększeniu stosu objawy już nie wróciły. Teraz stos ma 16 KB, a kolumna „stos” w zakładce Zadania pokazuje zapas na bieżąco. Wykrywanie przepełnienia przez MPU jest w planie (etap „Dodatki”).

> [!WARNING]
> **Pułapka 3: krawędź ekranu.** W logu LVGL pojawiało się `Y is 279 which is greater than ver. res`. Kontroler dotyku przy dolnej krawędzi zgłasza trochę więcej niż 271, a LVGL takie punkty odrzuca, więc dotknięcia paska zakładek czasem ginęły. `app_touch()` obcina teraz współrzędne do rozmiaru ekranu.

> [!NOTE]
> **Dla dociekliwych: napis „znika” z rysunku.** W LVGL 9 rysowanie jest odroczone: `lv_draw_label()` tylko dopisuje zadanie do kolejki, a litery powstają później. Jeśli tekst leży w buforze na stosie funkcji, która już wróciła, LVGL czyta śmieci. Dla takich napisów trzeba ustawić `text_local = 1`, wtedy LVGL robi własną kopię (podpisy osi w Oscyloskopie).

## 9. Narzędzia i komendy

**Zrzut ekranu przez debugger:** `python3 tools/screenshot.py ekran.png`. OpenOCD na chwilę zatrzymuje procesor, czyta bufor ramki z SDRAM (480 × 272 × 2 B) i zapisuje go jako PNG. Tak powstały wszystkie obrazki w tym rozdziale. Zatrzymanie jest potrzebne, bo odczyt trwa ~2,5 s, a bez niego etykiety zmieniające się w trakcie wyszłyby „ukośne”.

Nowe komendy konsoli (przydają się do pokazów i testów bez dotykania ekranu):

| Komenda | Co robi |
|---|---|
| `home` / `menu` / `wstecz` | pulpit / menu aplikacji / jak przycisk ‹ |
| `app N` | otwórz aplikację: 0 Monitor, 1 Dziennik, 2 Rozszczepienie, 3 Ustawienia, 4 O systemie |
| `tab N` | Monitor, zakładka N: 0 Przegląd, 1 Zadania, 2 Wykresy, 3 Oscyloskop, 4 Sieć |
| `gra` | Gra: pokaz, komputer gra sam ze sobą (nowa partia co 5 s po wygranej) |
| `nagraj` | Oscyloskop: nagraj najbliższe okno 480–800 ms |
| `sredni N` | zadanie `sredni` liczy N ms na sekundę (domyślnie 0) |
| `dziedziczenie 0` / `1` | wyłącz / włącz dziedziczenie priorytetu |

Pamięć po etapie 7 (Release): flash 620 KB z 1 MB (w tym czcionka 243 KB i LVGL ~250 KB), DTCM 52 KB z 64 KB, SRAM1 131 KB z 240 KB, SDRAM: 255 KB bufor ramki + 2 MB sterta LVGL.

## 10. Gra: „Rozszczepienie”

![Gra: reakcja łańcuchowa w trakcie](img/08_gra.png)

Kratka 9 × 6. Gracze na zmianę kładą kulkę na pustym polu albo na swoim. Każde pole ma **masę krytyczną** równą liczbie sąsiadów: róg 2, brzeg 3, środek 4. Pole, które ją osiągnie, **rozpada się**: oddaje po kulce każdemu sąsiadowi, a sąsiedzi, także cudzy, przechodzą na stronę wybuchającego. Przepełniony sąsiad rozpada się w następnej fali, i tak dalej. Kto po swoim pierwszym ruchu straci wszystkie kulki, odpada.

Na ekranie: kolor kratki pokazuje, czyj jest ruch. Obwódka oznacza pole o krok od wybuchu, błysk — pole, które rozpadło się w tej fali, a jasny róg — ostatni ruch. Przycisk trybu przełącza: **z komputerem → 2, 3, 4 graczy → pokaz** (komputer kontra komputer).

| Plik | Co robi |
|---|---|
| `app/game/fission.c` | cała logika i komputer. Czyste C bez LVGL i RTOS-a, więc da się ją skompilować i przetestować na PC |
| `app/ui/ui_game.c` | rysowanie planszy (jeden obiekt z własnym `draw_cb`, jak Oscyloskop), dotyk → pole, timer LVGL |

**Reakcja fala po fali.** `fis_step()` najpierw spisuje *wszystkie* przepełnione pola, a dopiero potem je rozkłada, czyli wszystkie wybuchają „naraz”. Timer LVGL woła ją co 110 ms i przerysowuje planszę, więc łańcuch widać krok po kroku. Po każdej fali sprawdzamy, czy nie został jeden gracz. Bez tego reakcja na planszy pełnej kulek jednego koloru krążyłaby bez końca. Ostatni bezpiecznik to limit 500 fal.

**Komputer** to minimax na dwa posunięcia. Dla każdego swojego ruchu sprawdza każdą odpowiedź przeciwnika (za każdym razem z całą reakcją łańcuchową) i wybiera ruch o najlepszym „najgorszym przypadku”. Ocena pozycji: kulki plus premie za bezpieczne rogi i brzegi, minus kara za pola stojące obok cudzego pola o krok od wybuchu. Cięcie alfa przerywa sprawdzanie odpowiedzi, gdy ruch i tak jest już gorszy od najlepszego znalezionego. Na płytce to kilkaset–kilka tysięcy pozycji w 3–40 ms (panel pokazuje obie liczby). Liczy zadanie `gui`, bo tylko ono może dotykać LVGL. Zadania o tym samym priorytecie (konsola, dotyk, www) dzielą się z nim procesorem co kwant 10 ms ([04](04-scheduler-priorytetowy.md)), a wyższe w ogóle tego nie odczuwają.

Losowość: początek przeszukiwania ustala sprzętowy generator `bsp_random()`, dlatego przy równych ocenach komputer nie gra zawsze tak samo.

Na PC (200 partii przeciw losowemu graczowi): komputer wygrywa każdą. Test sprawdza też, że po każdym ruchu suma kulek na planszy równa się liczbie ruchów: rozpad nic nie gubi i nic nie dodaje.

## 11. Dziennik systemu: konsola UART na ekranie

![Dziennik systemu](img/08_dziennik.png)

Wszystko, co system wypisuje przez `printf`, było dotąd widać tylko w terminalu na UART. Teraz to samo pokazuje aplikacja **Dziennik systemu**, razem z wpisanymi komendami.

```
printf → _write → console_output_write   → UART (DMA)
                → console_mirror_write   → syslog_write → pierścień 256 linii (SRAM1)
                                                             │ syslog_get(nr), co 100 ms
                                   aplikacja Dziennik (gui) ◄┘
```

- **Bufor** (`app/syslog.c`): pierścień 256 linii po 128 B. Linia powstaje po `'\n'` i dostaje kolejny numer oraz czas pierwszego znaku. Czytelnik pamięta numer ostatniej pokazanej linii i prosi o następne. Gdy nie nadąży, najstarsze linie przepadają (Dziennik pisze wtedy „pominięto N linii”), ale **piszący nigdy nie czeka**. `printf` wołają różne zadania, nie zawsze pod `con_mutex`, więc bufor chroni krótka sekcja krytyczna (BASEPRI, [05](05-synchronizacja.md)).
- **Podpięcie**: `console_mirror_write` to słaba funkcja z `syscalls.c`, którą `app/lcd_console.c` już zastępował (lustro konsoli na LCD z etapu 3a). Wystarczyło dopisać w niej jedno wywołanie. Wpisane komendy dopisuje `syslog_input()`, bo UART ich nie powtarza: echo robi konsola znak po znaku.
- **Kolory**: konsola koloruje tekst sekwencjami ANSI (`ESC[1;31m` = pogrubiony czerwony, `ESC[0m` = koniec). Etykieta LVGL z włączonym *recolor* rozumie inny zapis: `#ff6b6b tekst#`. Dziennik tłumaczy jedno na drugie, inne sekwencje wyrzuca, a znak `#` w tekście podwaja. Linie z komendą, uwagą („odlaczony”) albo błędem („***”, „blad”) mają z lewej kolorowy znacznik.
- **Przewijanie**: nowe linie przewijają widok na koniec. Przesunięcie palcem w górę zatrzymuje to śledzenie, a w rogu pojawia się „↓ N nowych”; dotknięcie wraca na koniec. Na ekranie mieści się najwyżej 150 linii, starsze etykiety są usuwane.

**Własna czcionka LVGL.** Tabela z komendy `top` w czcionce proporcjonalnej się rozjeżdża, bo spacja jest węższa niż cyfra. Terminal potrzebuje czcionki o stałej szerokości, a taką już mamy: 6 × 12 z konsoli LCD ([03a](03a-konsola-lcd.md)). `gui/gui_font_mono.c` robi z niej czcionkę LVGL. W LVGL czcionka to struktura `lv_font_t` z dwiema funkcjami:

- `get_glyph_dsc`: wymiary znaku i jego położenie względem linii bazowej (u nas zawsze 6 × 12, 2 px pod linią na ogonki liter g, p, y),
- `get_glyph_bitmap`: piksele znaku jako 8-bitowa przezroczystość (A8). U nas bit z tablicy `font6x12_glyphs` → 0x00 albo 0xFF.

Znaki spoza ASCII (polskie litery, ikony) LVGL bierze z czcionki zapasowej (`fallback`), czyli z Montserrat 12.

> [!WARNING]
> **Pułapka: napis nagle mały.** Po dodaniu pulpitu tytuł w „O systemie” narysował się czcionką 14 px zamiast 36. `gui_font()` trzymała tylko 6 rozmiarów, a interfejs używa teraz 8 (12–56 px), więc siódmy i ósmy rozmiar dostawały po cichu czcionkę domyślną. Tablica ma teraz 12 miejsc, a brak miejsca wypisuje ostrzeżenie: w Dzienniku widać je od razu.

---

## Sprawdź sam

1. **Priorytet z palca.** Wpisz w konsoli `sredni 200`, potem w zakładce Zadania otwórz `sredni` i przyciskiem + podnieś mu priorytet do 6. Co się dzieje z płynnością ekranu, z czasem czekania `wysokiego` i z obrazem w Oscyloskopie? Dlaczego?
2. **Bez kopiowania w tle.** Zamień w `flush_cb` wywołanie `display_blit_async` na `display_blit` (i od razu `lv_display_flush_ready`). Porównaj liczbę klatek na sekundę przy przełączaniu zakładek (`top`, linia „ekran”).
3. **`-Og`.** Usuń `-O2` z `gui/CMakeLists.txt` i zmierz to samo. Ile razy wolniej?
4. **Nowa aplikacja.** Dodaj aplikację z dużym zegarem albo z suwakiem, który miga diodą LD1 z wybraną częstotliwością: wpis w `ui_app_t` (`ui.h`), ekran przez `ui_app_screen()` i ikona w `ui_launcher.c`. Pamiętaj: LVGL tylko z zadania `gui`.
5. **Nagrywanie na żądanie.** Zmień Oscyloskop tak, żeby nagrywał okno zaczynające się w chwili dotknięcia przycisku przez użytkownika. Co widać w pierwszych milisekundach i dlaczego?
6. **Tańsza reakcja.** W pokazie (`gra`) `gui` bierze ~24% CPU, bo każda fala przerysowuje całą planszę. Zamiast `lv_obj_invalidate(board)` unieważniaj tylko pola, które się zmieniły (`lv_obj_invalidate_area`). Ile procent zostanie?
7. **Mądrzejszy komputer.** Dodaj trzecie posunięcie do minimaksu w `fis_ai_move()`. Zmierz czas myślenia na płytce i zobacz, co dzieje się wtedy z płynnością ekranu i z konsolą.

## Słowniczek

- **LVGL**: biblioteka interfejsów graficznych dla mikrokontrolerów (kontrolki, style, animacje, dotyk).
- **kontrolka (widget)**: element interfejsu: etykieta, przycisk, suwak, wykres.
- **port (biblioteki)**: kod dopasowujący bibliotekę do naszego systemu i sprzętu; tu `gui/gui_port.c`.
- **flush**: przeniesienie narysowanego fragmentu z bufora rysowania do bufora ramki.
- **tryb partial**: rysowanie tylko zmienionych fragmentów ekranu do małego bufora.
- **TTF / Tiny TTF**: format pliku czcionki z kształtami liter / moduł LVGL rysujący litery z takiego pliku.
- **czcionka zapasowa (fallback)**: czcionka, w której LVGL szuka znaku, gdy w głównej go nie ma.
- **`.incbin`**: dyrektywa asemblera dołączająca plik binarny do programu bajt po bajcie.
- **write-back cache**: zapisy trafiają najpierw do cache, a do pamięci dopiero przy wypchnięciu (*clean*).
- **klatki na sekundę (FPS)**: ile razy na sekundę ekran zostaje przerysowany.
- **zapis przełączeń (trace)**: lista „kto i od kiedy miał procesor”, zbierana przez jądro.

Pełny słowniczek: [docs/README.md](README.md#słowniczek).

---

[← 07 — Sieć](07-siec.md) · [Spis treści](README.md)
