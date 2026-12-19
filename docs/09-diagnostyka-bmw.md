# 09 — Diagnostyka BMW: xDrive po HSFZ na naszym jądrze

> **W skrócie**
> - JJ OS dostaje pierwszą prawdziwą aplikację: **xDrive** — moment przekazywany na przednią oś BMW (G21 320d), czytany ze skrzyni rozdzielczej **LMV** przez gniazdo diagnostyczne **ENET** (Ethernet w złączu OBD).
> - Protokół to **HSFZ** (ramki BMW na TCP 6801) z **UDS** w środku. Kod protokołu leży w osobnym repo `~/projekty/xdrive` — tam jest też **symulator auta** w Pythonie i testy na PC. JJ OS kompiluje te same pliki u siebie (biblioteka `bmw/`), dokłada transport na lwIP i zadanie `xdrive`.
> - **Tylko odczyt.** Do auta wysyła bajty jedna funkcja, a ta przepuszcza wyłącznie usługi UDS 0x22, 0x19 i 0x3E. Zasady: `../xdrive/docs/00-zalozenia.md`.
> - Sprzątanie: zadania demonstracyjne z etapów 4–5 (`wysoki`, `sredni`, `niski`, `led`) zniknęły. Zostało 10 zadań zamiast 14, a DTCM ma 4,4 KB więcej wolnego.

**Czego się nauczysz:** jak zamienić blokujący kod „wyślij, poczekaj, odczytaj” w zadanie RTOS-a, jak złożyć ramki ze strumienia TCP, jak jeden kod protokołu działa na PC (gniazda) i na płytce (netconn), i jak w kodzie postawić blokadę, której nie da się obejść przez pomyłkę.

**Potrzebujesz:** [07](07-siec.md) (lwIP, netconn), [08](08-gui.md) (aplikacje LVGL, oscyloskop), [05](05-synchronizacja.md) (mutex).

---

## 1. Co jest na ekranie

![xDrive: dane z symulatora po HSFZ](img/09_xdrive_hsfz.png)

Aplikacja **xDrive** (menu → xDrive, konsola `app 5`):

- **Schemat napędu z góry**, przód po lewej: silnik, skrzynia 8HP, LMV, wał i oś przednia, wał i oś tylna, koła.
- **Tył niebieski** — zawsze napędzany. **Przód pomarańczowy** — im większy moment, tym grubszy i jaśniejszy. Kropki na wałach pokazują przepływ momentu.
- **Tarcze sprzęgła w LMV** zbliżają się wraz z momentem. To ilustracja, nie odczyt: LMV nie mówi, jak blisko są tarcze.
- Na dole **moment w Nm** i **wykres z ostatnich 30 s**.

![280 Nm na przód: gruby, jasny wał, ściśnięte tarcze](img/09_xdrive_280nm.png)

> [!WARNING]
> **Pułapka: stara wartość udająca świeżą.** Jeśli odczyty przestaną przychodzić, a ekran dalej pokazuje „47 Nm”, kierowca wierzy w liczbę sprzed minuty. Dlatego odczyt starszy niż 500 ms (`XDRIVE_STALE_MS`) to **„Brak danych”**: kreska zamiast liczby, wygaszony przepływ, dziura na wykresie i powód na dole.

![Brak danych z powodem: odczyt wymaga innej sesji](img/09_xdrive_stop.png)

## 2. HSFZ i UDS w trzech zdaniach

BMW od serii F ma w złączu OBD Ethernet. Tester (my, adres 0xF4) łączy się po TCP z **bramką** (0x10), a ta przekazuje zapytania do sterowników — tu do LMV (0x19). Każda ramka to:

```
długość 4 B | control 2 B | source | target | UDS…
00 00 00 05 | 00 01       | F4     | 19     | 22 DB 32     ← „odczytaj DID DB32”
```

W środku jest **UDS**: `22 DB 32` = „podaj identyfikator DB32”, odpowiedź `62 DB 32 …` = „proszę, oto 8 bajtów”. `7F 22 78` znaczy „pracuję, czekaj”, a `7F 22 31` — „nie znam takiego identyfikatora”. Szczegóły i układ bajtów DB32 (hipoteza z projektu M Vitals, do sprawdzenia na naszym aucie): `../xdrive/docs/00-zalozenia.md`.

> [!TIP]
> **Analogia.** HSFZ to koperta z adresem nadawcy i odbiorcy, UDS to list w środku. Bramka to recepcja: bierze kopertę, potwierdza odbiór (ramka *ack*) i zanosi list do właściwego pokoju.

## 3. Jeden kod, dwie platformy

```
~/projekty/xdrive                         ~/projekty/rtos
  core/hsfz.c  uds.c  lmv.c   ─┐            bmw/CMakeLists.txt   ← kompiluje pliki z ../xdrive
  transport/whitelist.c        ├─────────►  app/xdrive_src.c     ← zadanie xdrive + źródło danych ekranu
  app/diag.c                  ─┘            app/ui/ui_xdrive.c   ← ekran
  transport/transport_posix.c   (PC)
  transport/transport_lwip.c    (płytka)  ─► też w bmw/
  sim/hsfz_sim.py, tests/       (PC)
```

`core/` to **czyste C na buforach**: bez gniazd, bez systemu. Dlatego testuje się je na PC w milisekundy, a na płytce działa bez zmian. Różni się tylko **transport** (`transport.h`: wykryj, połącz, wyślij, odbierz): na PC gniazda BSD, na płytce **netconn** z lwIP.

> [!IMPORTANT]
> **W naszym kodzie:** warstwy to teraz `app → bmw → net → kernel`. Ścieżkę do repo xdrive ustawia zmienna CMake `XDRIVE_DIR` (domyślnie `../xdrive`).

### Strumień TCP nie zna ramek

`recv()` (albo `netconn_recv()`) może oddać pół ramki albo dwie naraz. `hsfz_rx_t` zbiera bajty, a `hsfz_rx_next()` oddaje po jednej pełnej ramce. Symulator ma do tego awarie `kawalki` (ramka po 1–5 bajtów) i `podwojne` (ack i odpowiedź w jednym pakiecie) — płytka przechodzi obie.

## 4. Zadanie xdrive: blokujący kod, który nikogo nie blokuje

Rozdział [01](01-od-petli-do-rtosa.md) obiecywał: chcemy pisać `send(); wait_for_reply(); parse();` jak zwykły kod. Tu się to spełnia:

```c
for (;;)                                   /* app/xdrive_src.c, poll_db32() w skrócie */
{
    diag_request(HSFZ_ADDR_LMV, "22 DB 32", &odp);   /* śpi w netconn_recv, aż przyjdzie odpowiedź */
    lmv_decode_db32(...);                             /* → moment, stan 4x4 / sam tył */
    wpisz_pod_mutexem(...);                           /* gui weźmie kopię */
    os_delay_until(&wake, 100);                       /* równo co 100 ms */
}
```

`diag_request()` czeka na odpowiedź, pomija ramki *ack*, przy `7F 22 78` czeka dłużej (najwyżej 10 razy), a spóźnione odpowiedzi na stare zapytania odrzuca. W superloopie trzeba by to pociąć na maszynę stanów; tu zadanie po prostu śpi, a procesor robi w tym czasie co innego.

![Oscyloskop: co ~100 ms eth → tcpip → xdrive, reszta to idle](img/09_oscyloskop_hsfz.png)

Na oscyloskopie (Monitor → Oscyloskop, konsola `nagraj`) widać cały cykl: przerwanie Ethernetu budzi `eth`, ten oddaje ramkę wątkowi `tcpip`, a ten budzi `xdrive` czekające w `netconn_recv`. Wszystko trwa ułamek milisekundy — `xdrive` bierze 0,0% procesora.

| Zadanie | Prio | Co robi |
|---|---|---|
| tcpip | 8 | lwIP: TCP, odbiór i wysyłka |
| eth | 7 | ramki z Ethernetu |
| top | 6 | statystyki co sekundę, miga LD1 |
| **xdrive** | 5 | klient HSFZ: VIN, potem DB32 co 100 ms, 3E 80 co 2 s |
| konsola, przycisk, dotyk, www, gui | 4 | jak w rozdziale [08](08-gui.md) |
| idle | 0 | `WFI` |

> [!NOTE]
> **Dla dociekliwych: dlaczego xdrive ma priorytet wyższy niż gui?** Rysowanie bierze 25% procesora i trwa po kilkanaście ms. Gdyby xdrive miało ten sam priorytet, odpowiedź z auta czekałaby na koniec klatki. Z wyższym priorytetem xdrive wywłaszcza gui od razu — a że samo prawie nic nie liczy, ekranowi to nie przeszkadza.

## 5. Blokada: co wolno wysłać do auta

Zasada projektu: **jedna funkcja** wysyła bajty do auta — `send_to_car()` (osobno w `transport_posix.c` i `transport_lwip.c`) — i zanim cokolwiek wyśle, pyta `whitelist_frame_allowed()`:

- sprawdza **gotowe bajty ramki**, a nie parametry funkcji, która ją budowała — błąd w budowaniu nie przemyci zakazanej usługi,
- długość z nagłówka musi opisywać dokładnie te bajty (nie da się dokleić drugiej ramki),
- usługa UDS (bajt 8) musi być 0x22, 0x19 albo 0x3E. Bajt 7 to adres — LMV ma adres 0x19, równy usłudze „odczyt błędów”, i test pilnuje, żeby tego nie pomylić.

> [!WARNING]
> **Pułapka: „przełączę sesję i odczytam”.** Niektóre identyfikatory odpowiadają `7F 22 7F` — „nie w tej sesji”. Kusi, żeby wysłać `10 03` (sesja rozszerzona). Tego nie robimy: zadanie staje z napisem **STOP** i czeka na decyzję człowieka.

## 6. Sprzątanie po demach

Zadania `wysoki`, `sredni`, `niski` (scenariusz inwersji priorytetów z [05](05-synchronizacja.md)) i `led` spełniły swoje zadanie dydaktyczne i zniknęły razem z suwakami w Ustawieniach i komendami `sredni`, `dziedziczenie`, `reset`. Mechanizmy jądra zostały: mutex dalej dziedziczy priorytet, a oscyloskop nagrywa teraz najbliższe 320 ms zamiast okna 480–800 ms ze scenariusza.

> [!WARNING]
> **Pułapka, na którą trafiliśmy: nagranie w środku animacji.** Po zmianie okna komenda `nagraj` od razu usypiała gui na 320 ms — akurat gdy przewijały się zakładki Monitora. Po przebudzeniu animacja kończyła się w złym miejscu: zamiast Oscyloskopu pokazywała się Sieć albo menu. Teraz nagranie czeka 400 ms (`SETTLE_MS`), aż ekran się uspokoi.

Dioda LD1 dalej miga — co sekundę przełącza ją zadanie `top`, bez osobnego zadania.

## 7. Komendy

| Komenda | Co robi |
|---|---|
| `xdrive sym` | dane z symulatora liczonego na płytce (domyślnie po starcie) |
| `xdrive brak` / `tyl` / `4x4` / `moment N` | awarie i stany symulatora na płytce |
| `xdrive ip A.B.C.D [port]` | HSFZ pod wskazany adres (laptop z `sim/hsfz_sim.py` albo auto) |
| `xdrive szukaj` | znajdź auto broadcastem UDP na port 6811 |
| `xdrive stan` | źródło, wiek ostatniego odczytu, status |
| `app 5` | ekran xDrive |
| `nagraj` | oscyloskop: najbliższe 320 ms |

## Sprawdź sam

1. Uruchom na laptopie `python3 ../xdrive/sim/hsfz_sim.py --host 0.0.0.0`, na płytce `xdrive ip <adres laptopa>`. W konsoli symulatora wpisz `moment 300`, potem `stan tyl`. Co się dzieje z wałem przednim?
2. W symulatorze `awaria nrc78 3`. Ile zapytań DB32 na sekundę widzi teraz symulator? Dlaczego mniej niż 10?
3. `awaria zerwij`: ile czasu mija między „połączenie zerwane” a kolejną próbą? Gdzie jest ta stała?
4. Zmniejsz `XDRIVE_STACK_WORDS` i sprawdź w `top`, ile stosu naprawdę zużywa xdrive. Ile zapasu zostawić i dlaczego (wskazówka: ścieżka wykrywania UDP ma większy bufor)?
5. Dopisz w `test_whitelist.c` (repo xdrive) ramkę, która ma poprawną usługę 0x22, ale nadawcę 0xF1. Czy przejdzie?

## Słowniczek

| Pojęcie | Znaczenie |
|---|---|
| **ENET** | Ethernet w złączu OBD aut BMW (od serii F); kabel OBD → RJ45. |
| **HSFZ** | protokół BMW: ramki diagnostyczne na TCP 6801, wykrywanie auta na UDP 6811. |
| **UDS** | ISO 14229, język diagnostyki: usługa (np. 0x22 „odczytaj DID”) + parametry. |
| **DID** | identyfikator danych w UDS, np. F190 = VIN, DB32 = moment w LMV. |
| **NRC** | kod odpowiedzi negatywnej `7F usługa NRC`, np. 0x31 „nie znam”, 0x78 „czekaj”. |
| **LMV** | skrzynia rozdzielcza xDrive (sprzęgło wielopłytkowe kierujące moment na przód). |
| **netconn** | proste API lwIP dla zadań RTOS-a: funkcje śpią do zdarzenia ([07](07-siec.md)). |
| **biała lista** | lista dozwolonych usług; wszystko spoza niej odrzucane przed wysłaniem. |
