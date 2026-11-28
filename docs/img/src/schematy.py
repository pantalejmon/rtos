#!/usr/bin/env python3
"""
schematy.py — generuje schematy SVG do dokumentacji (docs/img/*.svg).

Tylko biblioteka standardowa. Uruchomienie z katalogu projektu:
    python3 docs/img/src/schematy.py
Podgląd PNG (opcjonalnie, wymaga Inkscape):
    python3 docs/img/src/schematy.py --png /tmp/podglad

Kolory warstw są wspólne dla wszystkich schematów:
  aplikacja — niebieski, sieć — morski, sterowniki — fioletowy, jądro — zielony,
  port — pomarańczowy, BSP — czerwony, sprzęt — szary.
Każdy schemat ma białe tło, żeby był czytelny także w ciemnym motywie.
"""
import os
import subprocess
import sys
from xml.sax.saxutils import escape

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")

FONT = "DejaVu Sans, Noto Sans, Liberation Sans, Arial, sans-serif"
MONO = "DejaVu Sans Mono, Noto Sans Mono, Consolas, monospace"

TXT = "#1f2328"
MUTED = "#57606a"
GRID = "#d0d7de"

# (wypełnienie, obrys)
APP = ("#dcebff", "#3b78d8")
DRV = ("#ede4ff", "#7a55d3")
KER = ("#ddf3e2", "#2e9b4f")
PORT = ("#ffe9d1", "#db7f1a")
BSP = ("#ffdcdc", "#d24b45")
HW = ("#ececec", "#7a7a7a")
YEL = ("#fff4c2", "#c9a100")
WHITE = ("#ffffff", "#8c959f")
RED = ("#ffd6d6", "#cf222e")
GREEN = ("#d4f5dc", "#1a7f37")
NET = ("#d6f2ef", "#1f8a83")


class SVG:
    def __init__(self, w, h, title=None, subtitle=None):
        self.w, self.h = w, h
        self.parts = []
        self.markers = {}
        self.rect(0, 0, w, h, "#ffffff", "#d0d7de", rx=12, sw=1)
        self.top = 20
        if title:
            self.text(24, 38, title, size=20, weight="bold")
            self.top = 56
        if subtitle:
            self.text(24, 62, subtitle, size=13, fill=MUTED)
            self.top = 80

    # ---- prymitywy ----------------------------------------------------------
    def _marker(self, color):
        if color not in self.markers:
            mid = "m%d" % len(self.markers)
            self.markers[color] = mid
        return self.markers[color]

    def rect(self, x, y, w, h, fill, stroke, rx=8, sw=1.5, dash=None, opacity=None):
        extra = ' stroke-dasharray="%s"' % dash if dash else ""
        if opacity is not None:
            extra += ' fill-opacity="%s"' % opacity
        self.parts.append(
            '<rect x="%g" y="%g" width="%g" height="%g" rx="%g" fill="%s" stroke="%s" '
            'stroke-width="%g"%s/>' % (x, y, w, h, rx, fill, stroke, sw, extra))

    def text(self, x, y, s, size=14, anchor="start", weight="normal", fill=TXT,
             mono=False, italic=False):
        style = ' font-style="italic"' if italic else ""
        self.parts.append(
            '<text x="%g" y="%g" font-family="%s" font-size="%g" text-anchor="%s" '
            'font-weight="%s" fill="%s"%s>%s</text>'
            % (x, y, MONO if mono else FONT, size, anchor, weight, fill, style, escape(s)))

    def lines(self, x, y, rows, size=14, lh=None, **kw):
        lh = lh or size * 1.35
        for i, r in enumerate(rows):
            self.text(x, y + i * lh, r, size=size, **kw)

    def line(self, x1, y1, x2, y2, color=TXT, sw=1.6, dash=None, arrow=False, arrow_start=False):
        extra = ' stroke-dasharray="%s"' % dash if dash else ""
        if arrow:
            extra += ' marker-end="url(#%s)"' % self._marker(color)
        if arrow_start:
            extra += ' marker-start="url(#%s)"' % self._marker(color)
        self.parts.append('<line x1="%g" y1="%g" x2="%g" y2="%g" stroke="%s" stroke-width="%g"%s/>'
                          % (x1, y1, x2, y2, color, sw, extra))

    def path(self, d, color=TXT, sw=1.6, fill="none", dash=None, arrow=False):
        extra = ' stroke-dasharray="%s"' % dash if dash else ""
        if arrow:
            extra += ' marker-end="url(#%s)"' % self._marker(color)
        self.parts.append('<path d="%s" fill="%s" stroke="%s" stroke-width="%g"%s/>'
                          % (d, fill, color, sw, extra))

    def circle(self, cx, cy, r, fill, stroke, sw=1.5):
        self.parts.append('<circle cx="%g" cy="%g" r="%g" fill="%s" stroke="%s" stroke-width="%g"/>'
                          % (cx, cy, r, fill, stroke, sw))

    # ---- złożone ------------------------------------------------------------
    def box(self, x, y, w, h, style, title=None, rows=(), size=14, title_size=None,
            align="center", mono=False, rx=8, sw=1.5, dash=None):
        fill, stroke = style
        self.rect(x, y, w, h, fill, stroke, rx=rx, sw=sw, dash=dash)
        n = (1 if title else 0) + len(rows)
        ts = title_size or size + 1
        lh = size * 1.35
        total = (ts * 1.3 if title else 0) + len(rows) * lh
        cy = y + h / 2 - total / 2 + ts * 0.85 if title else y + h / 2 - total / 2 + size * 0.9
        ax = x + w / 2 if align == "center" else x + 12
        anchor = "middle" if align == "center" else "start"
        if title:
            self.text(ax, cy, title, size=ts, anchor=anchor, weight="bold")
            cy += ts * 1.3
        for r in rows:
            self.text(ax, cy, r, size=size, anchor=anchor, mono=mono)
            cy += lh
        return n

    def badge(self, cx, cy, n, color="#1f2328"):
        self.circle(cx, cy, 12, color, color)
        self.text(cx, cy + 5, str(n), size=13, anchor="middle", weight="bold", fill="#ffffff")

    def save(self, name):
        defs = []
        for color, mid in self.markers.items():
            defs.append('<marker id="%s" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" '
                        'markerHeight="7" orient="auto-start-reverse"><path d="M0,0 L10,5 L0,10 z" '
                        'fill="%s"/></marker>' % (mid, color))
        svg = ('<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" viewBox="0 0 %d %d">\n'
               '<defs>%s</defs>\n%s\n</svg>\n'
               % (self.w, self.h, self.w, self.h, "".join(defs), "\n".join(self.parts)))
        with open(os.path.join(OUT, name + ".svg"), "w", encoding="utf-8") as f:
            f.write(svg)
        return name


# =============================================================================
# 00 — mapa kursu
# =============================================================================
def mapa_kursu():
    s = SVG(1030, 330, "Mapa kursu: od pętli while(1) do własnego RTOS-a",
            "każdy etap działa na płytce i dokłada jedną rzecz")
    steps = [
        ("01", "Idea", ["superloop", "→ zadania", "→ scheduler"], YEL),
        ("02", "Pierwszy start", ["reset → main()", "zegar 216 MHz", "printf przez UART"], BSP),
        ("03", "Przełączanie", ["stos zadania", "SVC, PendSV", "round-robin"], PORT),
        ("04", "Priorytety", ["bitmapa + CLZ", "os_delay", "zadanie idle"], KER),
        ("05", "Synchronizacja", ["semafor, mutex", "kolejka", "inwersja prio."], KER),
        ("06", "Sterowniki", ["UART z DMA", "SDRAM, DMA2D", "dotyk (I2C)"], DRV),
        ("07", "Sieć", ["Ethernet + DMA", "lwIP na jądrze", "ping, DHCP, www"], NET),
        ("08", "Grafika", ["LVGL, dotyk", "wykresy", "„oscyloskop”"], APP),
    ]
    x, w, gap, y = 24, 114, 11, 110
    for i, (num, name, rows, st) in enumerate(steps):
        bx = x + i * (w + gap)
        s.box(bx, y, w, 150, st, rows=rows, size=12)
        s.circle(bx + w / 2, y, 20, st[1], st[1])
        s.text(bx + w / 2, y + 6, num, size=15, anchor="middle", weight="bold", fill="#ffffff")
        s.text(bx + w / 2, y + 44, name, size=15, anchor="middle", weight="bold")
        if i < len(steps) - 1:
            s.line(bx + w + 2, y + 75, bx + w + gap - 3, y + 75, MUTED, arrow=True)
    s.box(24 + 3 * (w + gap) - 40, 280, 300, 34, APP,
          rows=["03a: dygresja — konsola na ekranie LCD"], size=13)
    s.line(24 + 3 * (w + gap) - 40 + 150, 280, 24 + 2 * (w + gap) + w / 2, 262, MUTED, dash="4 3",
           arrow=True)
    return s.save("00_mapa_kursu")


# =============================================================================
# 01 — idea
# =============================================================================
def superloop_vs_rtos():
    s = SVG(960, 470, "Kiedy program zauważy naciśnięcie przycisku?",
            "ta sama praca: miganie diodą, obsługa UART, rysowanie ekranu")
    x0, x1 = 210, 930
    scale = (x1 - x0) / 300.0  # 300 ms

    def X(ms):
        return x0 + ms * scale

    # Superloop
    y = 110
    s.text(24, y + 26, "Superloop", size=16, weight="bold")
    s.text(24, y + 46, "jedna pętla, po kolei", size=12, fill=MUTED)
    blocks = [(0, 50, "dioda", APP), (50, 70, "UART", APP), (70, 215, "rysowanie ekranu", APP),
              (215, 255, "przycisk?", YEL), (255, 300, "dioda…", APP)]
    for a, b, lab, st in blocks:
        s.box(X(a), y, X(b) - X(a), 44, st, rows=[lab], size=12)
    press = 95
    s.line(X(press), y - 18, X(press), y + 70, "#cf222e", sw=2)
    s.text(X(press), y - 24, "naciśnięcie", size=12, anchor="middle", fill="#cf222e", weight="bold")
    s.line(X(press), y + 62, X(235), y + 62, "#cf222e", sw=2, arrow=True)
    s.text((X(press) + X(235)) / 2, y + 80, "reakcja dopiero po ~140 ms — gdy pętla dojdzie do przycisku",
           size=12, anchor="middle", fill="#cf222e")

    # RTOS
    y = 250
    s.text(24, y - 22, "RTOS", size=16, weight="bold")
    s.text(80, y - 22, "— zadania z priorytetami", size=12, fill=MUTED)
    rows = [("przycisk (prio 3)", 0), ("ekran (prio 1)", 1), ("idle (prio 0)", 2)]
    for name, i in rows:
        yy = y + i * 50
        s.line(x0, yy + 40, x1, yy + 40, GRID, sw=1)
        s.text(x0 - 10, yy + 26, name, size=12, anchor="end")
    # ekran działa, przycisk wywłaszcza
    s.box(X(10), y + 50, X(95) - X(10), 34, KER, rows=["rysowanie ekranu"], size=12)
    s.box(X(95), y, X(103) - X(95), 34, RED, rows=[""], size=12)
    s.box(X(103), y + 50, X(190) - X(103), 34, KER, rows=["rysowanie (dalej)"], size=12)
    s.box(X(190), y + 100, X(300) - X(190), 34, HW, rows=["procesor śpi (WFI)"], size=12)
    s.line(X(press), y - 14, X(press), y + 140, "#cf222e", sw=2)
    s.text(X(103) + 6, y + 22, "← reakcja od razu: przycisk ważniejszy, więc wywłaszcza ekran",
           size=12, fill="#cf222e", weight="bold")
    s.text(x0, 450, "0 ms", size=11, fill=MUTED)
    s.text(x1, 450, "300 ms", size=11, fill=MUTED, anchor="end")
    s.line(x0, 438, x1, 438, MUTED, sw=1, arrow=True)
    return s.save("01_superloop_vs_rtos")


def stany_zadania():
    s = SVG(900, 470, "Stany zadania", "w każdej chwili działa dokładnie jedno zadanie")
    s.box(60, 200, 190, 70, YEL, title="GOTOWE", rows=["czeka na procesor"], size=12)
    s.box(355, 100, 190, 70, GREEN, title="DZIAŁA", rows=["wykonuje się teraz"], size=12)
    s.box(355, 340, 190, 70, APP, title="CZEKA", rows=["na czas albo zdarzenie"], size=12)
    s.box(660, 100, 200, 70, HW, title="ZAKOŃCZONE", rows=["funkcja zadania wróciła"], size=12)
    # gotowe -> działa (górą)
    s.path("M 150 198 C 170 130, 260 115, 352 122", "#1a7f37", arrow=True)
    s.text(140, 140, "scheduler wybiera", size=12, fill="#1a7f37", weight="bold")
    # działa -> gotowe (dołem)
    s.path("M 360 160 C 320 200, 290 225, 253 230", "#9a6700", arrow=True)
    s.text(300, 218, "wywłaszczenie", size=12, fill="#9a6700")
    s.text(300, 233, "albo koniec kwantu", size=12, fill="#9a6700")
    # działa -> czeka
    s.line(470, 172, 470, 337, "#3b78d8", arrow=True)
    s.lines(480, 250, ["os_delay(), semafor,", "mutex, kolejka…"], size=12, fill="#3b78d8")
    # czeka -> gotowe
    s.path("M 353 380 C 260 380, 170 340, 155 273", "#57606a", arrow=True)
    s.lines(120, 380, ["minął czas /", "przyszło zdarzenie"], size=12, fill=MUTED)
    # działa -> zakończone
    s.line(547, 135, 657, 135, "#57606a", dash="5 4", arrow=True)
    s.text(602, 127, "return", size=12, fill=MUTED, mono=True, anchor="middle")
    return s.save("01_stany_zadania")


def warstwy():
    s = SVG(900, 588, "Warstwy projektu", "każda warstwa korzysta tylko z tych pod sobą")
    rows = [
        ("app/", "aplikacja", "zadania, ekrany GUI (app/ui/), konsola, serwer www", APP),
        ("net/  gui/", "sieć, grafika", "lwIP i LVGL + ich porty na nasze jądro", NET),
        ("drivers/", "sterowniki", "UART z DMA, DMA2D, I2C, dotyk — sprzęt + obiekty RTOS-a", DRV),
        ("kernel/", "jądro RTOS-a", "zadania, scheduler, semafory, mutexy, kolejki — czyste C", KER),
        ("port/", "rdzeń Cortex-M7", "PendSV, SVC, SysTick, sekcje krytyczne — kilka stron asemblera", PORT),
        ("bsp/", "płytka", "zegary, piny, UART, SDRAM, ekran, linker script", BSP),
        ("", "sprzęt", "STM32F746G-DISCO (albo QEMU)", HW),
    ]
    y = 90
    for i, (d, name, desc, st) in enumerate(rows):
        s.rect(40, y, 640, 58, st[0], st[1])
        s.text(60, y + 25, name, size=16, weight="bold")
        if d:
            s.text(60, y + 45, d, size=12, mono=True, fill=MUTED)
        s.text(240, y + 35, desc, size=13)
        y += 68
    s.line(710, 100, 710, 528, MUTED, sw=2, arrow=True)
    s.lines(724, 160, ["wywołania", "idą w dół"], size=12, fill=MUTED)
    s.rect(718, 433, 165, 60, "#fff", "#d24b45", dash="5 3")
    s.lines(728, 456, ["zmiana płytki =", "nowy katalog w bsp/"], size=12, fill="#d24b45")
    s.line(716, 463, 683, 463, "#d24b45", dash="5 3", arrow=True)
    s.lines(724, 290, ["przerwania", "wracają w górę", "przez „callbacki”"], size=12, fill=MUTED, lh=16)
    return s.save("01_warstwy")


# =============================================================================
# 02 — pierwszy start
# =============================================================================
def od_resetu():
    s = SVG(980, 340, "Od resetu do main()", "pierwsze dwa kroki robi sam rdzeń, resztę nasz Reset_Handler")
    steps = [
        ("sprzęt", ["czyta słowo 0:", "MSP = _estack"], HW),
        ("sprzęt", ["czyta słowo 1:", "skok do", "Reset_Handler"], HW),
        ("startup.c", ["włącz FPU", "(CPACR)"], BSP),
        ("startup.c", ["VTOR =", "tablica", "wektorów"], BSP),
        ("startup.c", [".data: kopiuj", "Flash → RAM"], BSP),
        ("startup.c", [".bss: zeruj"], BSP),
        ("startup.c", ["konstruktory", "newliba"], BSP),
        ("main.c", ["main()"], APP),
    ]
    x, w, gap, y = 20, 106, 13, 120
    for i, (who, rows, st) in enumerate(steps):
        bx = x + i * (w + gap)
        s.box(bx, y, w, 110, st, rows=rows, size=12)
        s.badge(bx + 14, y + 14, i + 1)
        s.text(bx + w / 2, y + 132, who, size=11, anchor="middle", fill=MUTED, mono=True)
        if i < len(steps) - 1:
            s.line(bx + w + 1, y + 55, bx + w + gap - 1, y + 55, MUTED, arrow=True)
    s.rect(20, 280, 225, 40, HW[0], HW[1], rx=6)
    s.text(132, 305, "nie ma BIOS-u — to wszystko", size=12, anchor="middle")
    s.rect(258, 280, 700, 40, "#fff", GRID, rx=6)
    s.text(270, 305, "int x = 5;  →  adres w RAM (.data), ale wartość 5 musi przetrwać wyłączenie — leży we Flashu",
           size=12)
    return s.save("02_od_resetu_do_main")


def mapa_pamieci():
    s = SVG(980, 600, "Mapa pamięci STM32F746G-DISCO (stan po etapie 5)",
            "cztery rodzaje pamięci — każda do czegoś innego")
    cols = [
        ("Flash", "1 MB", "0x0800 0000", BSP, [
            ("tablica wektorów", 40), ("kod (.text)", 90), ("stałe (.rodata)", 60),
            ("wartości początkowe .data", 40)],
         ["nie znika po wyłączeniu", "tylko do odczytu", "(zapis = programowanie)"]),
        ("DTCM", "64 KB", "0x2000 0000", KER, [
            (".data + .bss", 50), ("TCB i stosy zadań", 90), ("sterta (malloc)", 40),
            ("stos główny MSP", 50)],
         ["najszybsza: 0 cykli czekania", "bez cache", "LTDC i DMA1 jej NIE widzą"]),
        ("SRAM1/2", "256 KB", "0x2001 0000", PORT, [
            ("bufor DMA konsoli", 40), ("(wolne)", 190)],
         ["widzą ją DMA i LTDC", "za D-cache → przed DMA:", "SCB_CleanDCache…"]),
        ("SDRAM", "8 MB", "0xC000 0000", DRV, [
            ("bufor ramki ekranu", 70), ("RGB565, 255 KB", 0), ("(wolne 7,9 MB)", 160)],
         ["zewnętrzna kość (FMC)", "MPU: zwykła pamięć", "bez cache"]),
    ]
    x, w, gap = 30, 215, 25
    for i, (name, size, addr, st, blocks, notes) in enumerate(cols):
        bx = x + i * (w + gap)
        s.text(bx + w / 2, 110, name, size=17, anchor="middle", weight="bold")
        s.text(bx + w / 2, 130, size, size=13, anchor="middle", fill=MUTED)
        top, height = 145, 300
        s.rect(bx, top, w, height, st[0], st[1])
        yy = top + 10
        for lab, hgt in blocks:
            if hgt == 0:
                s.text(bx + w / 2, yy - 10, lab, size=11, anchor="middle", fill=MUTED)
                continue
            s.rect(bx + 10, yy, w - 20, hgt - 6, "#ffffff", st[1], rx=5, sw=1)
            s.text(bx + w / 2, yy + (hgt - 6) / 2 + 5, lab, size=12, anchor="middle")
            yy += hgt
        s.text(bx + 4, top + height + 18, addr, size=11, mono=True, fill=MUTED)
        s.lines(bx, top + height + 45, notes, size=12, lh=17)
    s.path("M 236 362 C 262 362, 252 180, 278 178", "#2e9b4f", dash="5 3", arrow=True)
    s.text(150, 590, "Strzałka: Reset_Handler kopiuje wartości początkowe zmiennych z Flasha do DTCM.",
           size=12, fill=MUTED)
    return s.save("02_mapa_pamieci")


def drzewo_zegarow():
    s = SVG(980, 360, "Skąd 216 MHz? Drzewo zegarów",
            "kwarc 25 MHz → pętla PLL mnoży częstotliwość → dzielniki dla szyn i peryferiów")
    def b(x, y, w, rows, st=WHITE, h=46):
        s.box(x, y, w, h, st, rows=rows, size=12)
    b(20, 150, 110, ["kwarc HSE", "25 MHz"], YEL)
    s.line(130, 173, 160, 173, MUTED, arrow=True)
    b(160, 150, 80, ["÷ M=25", "1 MHz"])
    s.line(240, 173, 270, 173, MUTED, arrow=True)
    b(270, 150, 95, ["× N=432", "432 MHz"])
    s.line(365, 173, 380, 173, MUTED)
    b(395, 120, 90, ["÷ P=2"])
    b(395, 210, 90, ["÷ Q=9", "48 MHz"])
    s.line(380, 173, 395, 143, MUTED, arrow=True)
    s.line(380, 173, 395, 230, MUTED, arrow=True)
    s.text(495, 240, "USB, SD (na później)", size=12, fill=MUTED)
    s.line(485, 143, 520, 143, MUTED, arrow=True)
    b(520, 115, 120, ["SYSCLK", "216 MHz"], GREEN, h=56)
    s.line(640, 143, 680, 100, MUTED, arrow=True)
    s.line(640, 143, 680, 160, MUTED, arrow=True)
    s.line(640, 143, 680, 220, MUTED, arrow=True)
    b(680, 78, 140, ["rdzeń, AHB", "216 MHz"], KER)
    b(680, 138, 140, ["APB2 ÷2", "108 MHz"], WHITE)
    b(680, 198, 140, ["APB1 ÷4", "54 MHz"], WHITE)
    s.line(820, 160, 850, 160, MUTED, arrow=True)
    s.text(855, 165, "USART1", size=12)
    s.line(820, 220, 850, 220, MUTED, arrow=True)
    s.text(855, 225, "I2C3", size=12)
    # PLLSAI
    s.line(200, 196, 200, 300, MUTED, dash="4 3")
    s.line(200, 300, 270, 300, MUTED, arrow=True)
    b(270, 278, 380, ["PLLSAI: 1 MHz × 192 ÷ 5 ÷ 4 = 9,6 MHz"], PORT)
    s.line(650, 300, 680, 300, MUTED, arrow=True)
    b(680, 278, 140, ["zegar piksela", "ekranu (LTDC)"], APP)
    s.rect(20, 80, 330, 40, "#fff", "#cf222e", dash="5 3")
    s.text(30, 105, "powyżej 180 MHz: over-drive + 7 cykli flasha!", size=12, fill="#cf222e")
    return s.save("02_drzewo_zegarow")


# =============================================================================
# 03 — przełączanie kontekstu
# =============================================================================
def ramka_stosu():
    s = SVG(940, 690, "Stos nowego zadania: ramka „jakby było przerwane”",
            "adresy rosną w górę; stos rośnie w dół")
    x, w, top, hh = 250, 190, 110, 26
    words = [
        ("xPSR = 0x0100 0000", "bit Thumb — bez niego HardFault", PORT),
        ("PC = adres funkcji", "tu zadanie zacznie działać", PORT),
        ("LR = task_exit", "tu skoczy po return", PORT),
        ("R12", "", PORT), ("R3", "", PORT), ("R2", "", PORT), ("R1", "", PORT),
        ("R0 = argument", "pierwszy argument funkcji", PORT),
        ("EXC_RETURN", "0xFFFFFFFD: wątek, PSP, bez FPU", KER),
        ("R11", "", KER), ("R10", "", KER), ("R9", "", KER), ("R8", "", KER),
        ("R7", "", KER), ("R6", "", KER), ("R5", "", KER), ("R4", "", KER),
    ]
    s.text(x + w / 2, top - 8, "stack_top (koniec tablicy)", size=12, anchor="middle", fill=MUTED)
    y = top
    for lab, note, st in words:
        s.rect(x, y, w, hh, st[0], st[1], rx=3, sw=1)
        s.text(x + w / 2, y + 18, lab, size=12, anchor="middle", mono=True)
        if note:
            s.line(x + w + 6, y + 13, x + w + 26, y + 13, MUTED, sw=1)
            s.text(x + w + 30, y + 17, note, size=12, fill=MUTED)
        y += hh
    s.rect(x, y, w, 70, "#fafafa", GRID, rx=3, sw=1, dash="4 3")
    s.text(x + w / 2, y + 30, "wolne miejsce", size=12, anchor="middle", fill=MUTED)
    s.text(x + w / 2, y + 48, "0xA5A5A5A5…", size=12, anchor="middle", fill=MUTED, mono=True)
    s.text(x + w / 2, y + 88, "stack_base (początek tablicy)", size=12, anchor="middle", fill=MUTED)
    # klamry
    s.path("M %g %g q -14 0 -14 14 v %g q 0 14 -14 14 q 14 0 14 14 v %g q 0 14 14 14"
           % (x - 6, top, 8 * hh / 2 - 28, 8 * hh / 2 - 28), PORT[1], sw=2)
    s.lines(30, top + 4 * hh - 10, ["8 słów", "odkłada i zdejmuje", "SPRZĘT"], size=13, fill=PORT[1],
            weight="bold")
    y2 = top + 8 * hh
    s.path("M %g %g q -14 0 -14 14 v %g q 0 14 -14 14 q 14 0 14 14 v %g q 0 14 14 14"
           % (x - 6, y2, 9 * hh / 2 - 28, 9 * hh / 2 - 28), KER[1], sw=2)
    s.lines(30, y2 + 4 * hh, ["9 słów", "odkłada i zdejmuje", "NASZ PendSV"], size=13, fill=KER[1],
            weight="bold")
    # tcb->sp
    yy = top + 16 * hh + 13
    s.rect(720, yy - 20, 170, 40, KER[0], KER[1])
    s.text(805, yy + 5, "tcb->sp", size=14, anchor="middle", mono=True, weight="bold")
    s.line(718, yy, x + w + 4, yy, KER[1], sw=2, arrow=True)
    return s.save("03_ramka_stosu")


def przelaczenie():
    s = SVG(980, 600, "Jedno przełączenie kontekstu: zadanie A → zadanie B",
            "każde zadanie ma własny stos; procesor ma jeden zestaw rejestrów")
    # stosy
    def stack(x, name, saved):
        s.text(x + 80, 108, name, size=15, anchor="middle", weight="bold")
        s.rect(x, 120, 160, 300, "#fafafa", GRID)
        if saved:
            s.rect(x + 10, 140, 140, 60, PORT[0], PORT[1], rx=4)
            s.text(x + 80, 175, "R0–R3, R12, LR, PC, xPSR", size=11, anchor="middle")
            s.rect(x + 10, 200, 140, 50, KER[0], KER[1], rx=4)
            s.text(x + 80, 230, "R4–R11, EXC_RETURN", size=11, anchor="middle")
        s.rect(x + 10, 260 if saved else 140, 140, 150 if saved else 270, APP[0], APP[1], rx=4,
               opacity=0.6)
        s.text(x + 80, 330 if saved else 280, "zmienne lokalne", size=11, anchor="middle")
        s.text(x + 80, 345 if saved else 295, "funkcji zadania", size=11, anchor="middle")
    stack(40, "stos zadania A", True)
    stack(780, "stos zadania B", True)
    # CPU
    s.rect(330, 150, 320, 230, YEL[0], YEL[1])
    s.text(490, 178, "procesor", size=16, anchor="middle", weight="bold")
    s.text(490, 200, "R0 … R12, SP (PSP), LR, PC, xPSR", size=12, anchor="middle", mono=True)
    s.rect(355, 220, 270, 60, PORT[0], PORT[1])
    s.text(490, 245, "PendSV_Handler", size=14, anchor="middle", weight="bold", mono=True)
    s.text(490, 266, "context_switch.S", size=11, anchor="middle", fill=MUTED, mono=True)
    s.rect(375, 300, 230, 56, KER[0], KER[1])
    s.text(490, 324, "os_pick_next()", size=13, anchor="middle", mono=True, weight="bold")
    s.text(490, 344, "wybiera B (task.c)", size=11, anchor="middle", fill=MUTED)
    # TCB
    s.box(40, 440, 160, 46, KER, rows=["TCB A:  sp = ●"], size=12, mono=True)
    s.box(780, 440, 160, 46, KER, rows=["TCB B:  sp = ●"], size=12, mono=True)
    # kroki
    s.line(200, 170, 330, 170, PORT[1], arrow=True, arrow_start=False)
    s.badge(265, 158, 1)
    s.line(355, 250, 200, 225, KER[1], arrow=True)
    s.badge(270, 225, 2)
    s.path("M 140 252 C 140 330, 140 380, 140 438", KER[1], dash="4 3", arrow=True)
    s.badge(160, 400, 3)
    s.badge(628, 328, 4)
    s.path("M 840 438 C 840 380, 840 330, 840 252", KER[1], dash="4 3", arrow=True)
    s.badge(820, 400, 5)
    s.line(780, 225, 625, 250, KER[1], arrow=True)
    s.line(780, 170, 650, 170, PORT[1], arrow=True)
    s.badge(715, 158, 6)
    legend = [
        "1  SysTick przerywa A — sprzęt sam odkłada 8 rejestrów na stos A",
        "2  PendSV dokłada R4–R11 (i EXC_RETURN) na stos A",
        "3  zapisuje wskaźnik stosu A w TCB A",
        "4  os_pick_next() wybiera następne zadanie: B",
        "5  wczytuje wskaźnik stosu B z TCB B, zdejmuje R4–R11",
        "6  powrót z przerwania: sprzęt zdejmuje 8 rejestrów z B — B działa dalej",
    ]
    s.lines(260, 505, legend, size=12, lh=16)
    return s.save("03_przelaczenie_kontekstu")


# =============================================================================
# 03a — ekran
# =============================================================================
def ltdc():
    s = SVG(980, 470, "Jak obraz trafia na ekran",
            "procesor tylko zmienia bajty w pamięci — resztę robi kontroler LTDC, 60 razy na sekundę")
    # framebuffer
    s.rect(30, 110, 230, 150, DRV[0], DRV[1])
    s.text(145, 132, "bufor ramki w RAM", size=14, anchor="middle", weight="bold")
    for i in range(6):
        for j in range(10):
            col = "#ffffff" if (i + j) % 3 else "#b9a6ee"
            s.rect(50 + j * 19, 145 + i * 17, 17, 15, col, DRV[1], rx=1, sw=0.6)
    s.text(145, 285, "480 × 272 pikseli", size=12, anchor="middle", fill=MUTED)
    s.line(262, 185, 340, 185, MUTED, sw=2, arrow=True)
    s.text(300, 175, "czyta sam", size=11, anchor="middle", fill=MUTED)
    s.box(340, 140, 170, 90, PORT, title="LTDC", rows=["kontroler w STM32"], size=12)
    s.line(512, 185, 610, 185, MUTED, sw=3, arrow=True)
    s.lines(520, 210, ["24 linie RGB", "+ synchronizacja", "+ zegar"], size=11, fill=MUTED, lh=13)
    s.rect(610, 115, 340, 150, "#1f2328", "#1f2328")
    s.rect(624, 128, 312, 124, "#0d1117", "#57606a", rx=2)
    s.text(780, 195, "panel 4,3″", size=14, anchor="middle", fill="#c9d1d9")
    s.text(780, 215, "nie ma własnej pamięci", size=11, anchor="middle", fill="#8b949e")
    # timing
    ox, oy, W, H = 230, 310, 520, 140
    s.text(30, 330, "Jedna ramka", size=14, weight="bold")
    s.lines(30, 350, ["to 566 × 286 taktów —", "część to „puste” marginesy", "(pozostałość po kineskopach)"],
            size=12, fill=MUTED, lh=16)
    s.rect(ox, oy, W, H, "#f6f8fa", GRID, rx=2)
    hs, hb, hf = 41, 13, 32
    vs, vb, vf = 10, 2, 2
    kx, ky = W / 566.0, H / 286.0
    s.rect(ox, oy, hs * kx, H, "#ffd6d6", "none", rx=0, sw=0)
    s.rect(ox, oy, W, vs * ky * 3, "#ffd6d6", "none", rx=0, sw=0, opacity=0.6)
    s.rect(ox + (hs + hb) * kx, oy + (vs + vb) * ky * 3, 480 * kx, H - (vs + vb + vf) * ky * 3 - 6,
           GREEN[0], GREEN[1], rx=2)
    s.text(ox + (hs + hb + 240) * kx, oy + H / 2 + 5, "480 × 272 widocznych", size=13, anchor="middle",
           weight="bold")
    s.text(ox + hs * kx / 2, oy + H / 2, "HSYNC", size=10, anchor="middle", fill="#cf222e")
    s.text(ox + W - hf * kx / 2, oy + H / 2, "HFP", size=10, anchor="middle", fill=MUTED)
    s.text(ox + W / 2, oy + 14, "VSYNC + VBP", size=10, anchor="middle", fill="#cf222e")
    s.text(780, 360, "566 × 286 × 60 Hz", size=12, fill=MUTED)
    s.text(780, 378, "≈ 9,7 MHz zegara piksela", size=12, fill=MUTED)
    return s.save("03a_ltdc")


def cache():
    s = SVG(980, 420, "Spójność cache: dlaczego „zapisałem, a ekran tego nie widzi”",
            "procesor ma szybką kopię pamięci (D-cache); kontroler ekranu i DMA czytają prosto z RAM-u")
    def panel(x, title, color):
        s.rect(x, 90, 300, 310, "#fafafa", color)
        s.text(x + 150, 115, title, size=14, anchor="middle", weight="bold", fill=color)
    # problem
    panel(20, "Problem", "#cf222e")
    s.box(45, 135, 110, 46, YEL, rows=["procesor"], size=12)
    s.box(45, 210, 110, 56, GREEN, rows=["D-cache", "x = NOWE"], size=12)
    s.box(45, 300, 250, 46, HW, rows=["RAM:  x = STARE"], size=12)
    s.box(190, 135, 105, 46, PORT, rows=["LTDC / DMA"], size=12)
    s.line(100, 181, 100, 208, TXT, arrow=True)
    s.line(242, 181, 242, 298, "#cf222e", arrow=True)
    s.text(250, 240, "czyta", size=11, fill="#cf222e")
    s.text(250, 255, "STARE", size=11, fill="#cf222e", weight="bold")
    s.lines(40, 370, ["zapis utknął w cache"], size=12, fill="#cf222e")
    # rozwiązanie A
    panel(340, "Rozwiązanie A: clean", "#1a7f37")
    s.box(365, 135, 110, 46, YEL, rows=["procesor"], size=12)
    s.box(365, 210, 110, 56, GREEN, rows=["D-cache", "x = NOWE"], size=12)
    s.box(365, 300, 250, 46, HW, rows=["RAM:  x = NOWE"], size=12)
    s.box(510, 135, 105, 46, PORT, rows=["LTDC / DMA"], size=12)
    s.line(420, 181, 420, 208, TXT, arrow=True)
    s.line(420, 266, 420, 298, "#1a7f37", sw=2.5, arrow=True)
    s.text(428, 288, "clean", size=11, fill="#1a7f37", weight="bold")
    s.line(562, 181, 562, 298, "#1a7f37", arrow=True)
    s.lines(355, 370, ["SCB_CleanDCache_by_Addr()", "przed startem DMA"], size=11, fill="#1a7f37", mono=True,
            lh=15)
    # rozwiązanie B
    panel(660, "Rozwiązanie B: bez cache", "#3b78d8")
    s.box(685, 135, 110, 46, YEL, rows=["procesor"], size=12)
    s.rect(685, 210, 110, 56, "#fff", GRID, dash="4 3")
    s.text(740, 243, "(pominięty)", size=11, anchor="middle", fill=MUTED)
    s.box(685, 300, 250, 46, HW, rows=["SDRAM:  x = NOWE"], size=12)
    s.box(830, 135, 105, 46, PORT, rows=["LTDC / DMA2D"], size=12)
    s.path("M 740 181 C 740 230, 740 260, 740 298", "#3b78d8", sw=2.5, arrow=True)
    s.line(882, 181, 882, 298, "#3b78d8", arrow=True)
    s.lines(675, 370, ["region MPU „bez cache”", "(tak jest bufor ramki w SDRAM)"], size=11, fill="#3b78d8",
            lh=15)
    return s.save("03a_cache")


# =============================================================================
# 04 — priorytety
# =============================================================================
def bitmapa():
    s = SVG(980, 470, "Jak scheduler w jednej instrukcji wybiera najważniejsze zadanie",
            "bitmapa gotowych priorytetów + instrukcja CLZ (count leading zeros)")
    x0, y0, cw = 40, 110, 28
    for i in range(32):
        bit = 31 - i
        on = bit in (0, 1, 2, 3)
        st = GREEN if on else WHITE
        s.rect(x0 + i * cw, y0, cw - 2, 34, st[0], st[1], rx=3, sw=1)
        s.text(x0 + i * cw + cw / 2 - 1, y0 + 23, "1" if on else "0", size=14, anchor="middle",
               weight="bold" if on else "normal", fill=TXT if on else MUTED, mono=True)
        if bit % 4 == 3 or bit == 0:
            s.text(x0 + i * cw + cw / 2 - 1, y0 + 52, str(bit), size=10, anchor="middle", fill=MUTED)
    s.text(x0, y0 - 10, "ready_bitmap (bit p = 1 ⇔ jest gotowe zadanie o priorytecie p)", size=12, fill=MUTED)
    s.path("M %g %g q 0 18 14 18 h %g q 14 0 14 18" % (x0, y0 + 62, 28 * cw / 2 - 28, ), "#cf222e", sw=1.5)
    s.path("M %g %g q 0 18 -14 18 h -%g q -14 0 -14 18" % (x0 + 28 * cw - 2, y0 + 62, 28 * cw / 2 - 28),
           "#cf222e", sw=1.5)
    s.text(x0 + 14 * cw, y0 + 120, "CLZ = 28 zer z przodu  →  priorytet = 31 − 28 = 3",
           size=14, anchor="middle", fill="#cf222e", weight="bold")
    s.path("M %g %g C %g 250, 700 260, 640 312" % (x0 + 28 * cw + 13, y0 + 62, x0 + 28 * cw + 13),
           "#1a7f37", sw=2, arrow=True)
    # kolejki
    y = 300
    queues = [("ready[3]", ["top"]), ("ready[2]", ["led"]), ("ready[1]", ["obciazenie", "licznik"]),
              ("ready[0]", ["idle"])]
    for i, (q, tasks) in enumerate(queues):
        yy = y + i * 40
        s.text(500, yy + 22, q, size=13, mono=True, anchor="end", weight="bold" if i == 0 else "normal")
        for j, t in enumerate(tasks):
            st = GREEN if i == 0 else KER
            s.box(515 + j * 135, yy, 120, 30, st, rows=[t], size=12)
            if j:
                s.line(515 + j * 135 - 15, yy + 15, 515 + j * 135 - 2, yy + 15, MUTED, arrow=True)
    s.text(660, 322, "głowa kolejki", size=12, fill="#1a7f37")
    s.text(660, 338, "= następne zadanie", size=12, fill="#1a7f37")
    s.lines(40, 320, ["Czas wyboru jest STAŁY:", "jedna instrukcja niezależnie", "od liczby zadań.",
                      "", "Dlatego 32 priorytety —", "tyle bitów ma jedno słowo."], size=13, lh=19)
    return s.save("04_bitmapa_clz")


def harmonogram():
    s = SVG(980, 400, "Sekunda z życia schedulera (demo etapu 3)",
            "zawsze działa najważniejsze GOTOWE zadanie; kto czeka, nie zajmuje procesora")
    x0, x1 = 170, 950
    def X(ms):
        return x0 + (x1 - x0) * ms / 1000.0
    rows = [("top (3)", APP), ("led (2)", APP), ("obciazenie (1)", KER), ("idle (0)", HW)]
    for i, (n, _) in enumerate(rows):
        y = 100 + i * 60
        s.line(x0, y + 40, x1, y + 40, GRID, sw=1)
        s.text(x0 - 12, y + 26, n, size=13, anchor="end")
    def blk(row, a, b, st, label=""):
        y = 100 + row * 60
        s.box(X(a), y + 6, max(X(b) - X(a), 3), 32, st, rows=[label] if label else [], size=11)
    blk(0, 0, 8, RED)
    blk(1, 8, 10, RED)
    blk(2, 10, 210, KER, "liczy 200 ms")
    blk(3, 210, 500, HW, "WFI — rdzeń śpi")
    blk(1, 500, 502, RED)
    blk(2, 502, 702, KER, "liczy 200 ms")
    blk(3, 702, 1000, HW, "WFI — rdzeń śpi")
    s.text(X(10) + 2, 92, "top i led budzą się → działają po kolei, ważniejsze pierwsze", size=11, fill=MUTED)
    s.line(X(500), 150, X(500), 362, "#cf222e", dash="4 3")
    s.text(X(500) + 6, 372, "500 ms: led się budzi — od razu, bo prio 2 > 1", size=11, fill="#cf222e")
    for ms in (0, 250, 500, 750, 1000):
        s.text(X(ms), 392, "%d ms" % ms, size=10, anchor="middle", fill=MUTED)
    return s.save("04_harmonogram")


# =============================================================================
# 05 — synchronizacja
# =============================================================================
def basepri():
    s = SVG(900, 560, "Dwie strefy priorytetów przerwań (BASEPRI = 0x50)",
            "STM32F746: 16 poziomów, mniejsza liczba = pilniejsze przerwanie")
    x, y0, h = 230, 100, 26
    for p in range(16):
        y = y0 + p * h
        st = RED if p < 5 else GREEN
        s.rect(x, y, 80, h - 2, st[0], st[1], rx=3, sw=1)
        s.text(x + 40, y + 18, str(p), size=13, anchor="middle", mono=True)
    s.line(x - 20, y0 + 5 * h - 1, x + 600, y0 + 5 * h - 1, "#1f2328", sw=2.5, dash="8 4")
    s.text(x + 95, y0 + 5 * h - 8, "granica: PORT_MAX_SYSCALL_PRIO = 5", size=13, weight="bold")
    s.lines(x + 100, y0 + 30, ["poza RTOS-em:", "• sekcja krytyczna jądra ich NIE blokuje",
                               "• NIE WOLNO wołać żadnej funkcji os_*"], size=13, fill="#cf222e", lh=19)
    s.lines(x + 100, y0 + 175, ["z RTOS-em:", "• w sekcji krytycznej czekają",
                                "• wolno: os_sem_give, os_queue_send_isr"], size=13, fill="#1a7f37", lh=19)
    marks = [(5, "UART (odbiór), DMA, DMA2D, I2C"), (6, "przycisk"), (15, "SysTick, PendSV")]
    for p, lab in marks:
        y = y0 + p * h + 12
        s.line(x - 10, y, x - 2, y, MUTED, arrow=True)
        s.text(x - 14, y + 4, lab, size=12, anchor="end")
    s.text(x + 40, y0 - 10, "priorytet", size=12, anchor="middle", fill=MUTED)
    s.text(40, 540, "Pułapka: po resecie każde przerwanie ma priorytet 0 — trzeba go jawnie ustawić!",
           size=13, fill="#cf222e", weight="bold")
    return s.save("05_basepri")


def narzedzia():
    s = SVG(980, 420, "Trzy narzędzia synchronizacji", "każde do czegoś innego")
    def panel(x, title, sub, st):
        s.rect(x, 90, 300, 310, st[0], st[1])
        s.text(x + 150, 118, title, size=17, anchor="middle", weight="bold")
        s.text(x + 150, 138, sub, size=12, anchor="middle", fill=MUTED, italic=True)
    # semafor
    panel(20, "Semafor", "jak licznik żetonów", YEL)
    for i in range(3):
        s.circle(110 + i * 40, 185, 15, "#ffd33d", "#9a6700")
    s.text(170, 225, "count = 3", size=13, anchor="middle", mono=True)
    s.lines(40, 258, ["give: dołóż żeton (+1)", "  — wolno z przerwania", "take: weź żeton (−1)",
                      "  — brak żetonu? czekaj", "", "„coś się wydarzyło”: przycisk,",
                      "DMA skończyło"], size=12, lh=17)
    # mutex
    panel(340, "Mutex", "jak klucz do łazienki", APP)
    s.rect(455, 165, 70, 40, "#fff", APP[1])
    s.circle(475, 185, 9, "#fff", APP[1], sw=2)
    s.line(484, 185, 515, 185, APP[1], sw=3)
    s.text(490, 225, "owner = niski", size=13, anchor="middle", mono=True)
    s.lines(360, 258, ["lock: weź klucz — zajęty? czekaj", "unlock: oddaj — tylko właściciel",
                       "jeden użytkownik naraz", "", "wyłączny dostęp do zasobu:",
                       "UART, ekran, wspólne dane", "+ dziedziczenie priorytetu"], size=12, lh=17)
    # kolejka
    panel(660, "Kolejka", "jak taśma w sklepie", KER)
    for i in range(4):
        st = KER if i < 3 else WHITE
        s.rect(700 + i * 50, 170, 44, 34, st[0], st[1], rx=4)
        if i < 3:
            s.text(722 + i * 50, 192, "'%s'" % "abc"[i], size=12, anchor="middle", mono=True)
    s.line(680, 187, 698, 187, MUTED, arrow=True)
    s.line(900, 187, 925, 187, MUTED, arrow=True)
    s.text(810, 225, "count = 3 / 4", size=13, anchor="middle", mono=True)
    s.lines(680, 258, ["send: włóż kopię — pełna? czekaj", "receive: wyjmij — pusta? czekaj",
                       "kolejność zachowana (FIFO)", "", "przekazanie danych:",
                       "bajty z UART → zadanie"], size=12, lh=17)
    return s.save("05_narzedzia")


def inwersja():
    s = SVG(980, 520, "Inwersja priorytetów i jej lekarstwo",
            "niski trzyma mutex, wysoki go chce, a średni — który mutexu wcale nie używa — wpycha się między nich")
    x0, x1 = 160, 950
    def X(ms):
        return x0 + (x1 - x0) * (ms - 490) / 290.0
    def timeline(y0, label, segs, wait_end, inh):
        s.text(24, y0 - 12, label, size=15, weight="bold")
        names = ["wysoki (5)", "średni (3)", "niski (1)"]
        for i, n in enumerate(names):
            y = y0 + i * 44
            s.line(x0, y + 34, x1, y + 34, GRID, sw=1)
            s.text(x0 - 10, y + 24, n, size=12, anchor="end")
        for row, a, b, st, lab in segs:
            y = y0 + row * 44
            s.box(X(a), y + 4, X(b) - X(a), 28, st, rows=[lab] if lab else [], size=11)
        y = y0
        s.rect(X(510), y + 10, X(wait_end) - X(510), 16, "#fff", "#cf222e", rx=3, dash="4 2")
        lab = "czeka na mutex: %d ms" % (wait_end - 510)
        if X(wait_end) - X(510) > 200:
            s.text((X(510) + X(wait_end)) / 2, y + 23, lab, size=11, anchor="middle", fill="#cf222e",
                   weight="bold")
        else:
            s.text(X(wait_end) + 14, y + 23, lab, size=11, fill="#cf222e", weight="bold")
    timeline(120, "Bez dziedziczenia priorytetu",
             [(2, 500, 520, BSP, "mutex"), (1, 520, 720, YEL, "średni liczy 200 ms"),
              (2, 720, 723, BSP, ""), (0, 720, 725, GREEN, "")], 720, False)
    timeline(330, "Z dziedziczeniem (OS_MUTEX_PRIO_INHERITANCE 1)",
             [(2, 500, 510, BSP, ""), (2, 510, 550, RED, "niski z prio 5"),
              (0, 550, 555, GREEN, ""), (1, 555, 755, YEL, "średni liczy 200 ms")], 550, True)
    for ms in (500, 550, 600, 650, 700, 750):
        s.text(X(ms), 508, "%d ms" % ms, size=10, anchor="middle", fill=MUTED)
    s.text(X(512), 486, "↑ niski dostał priorytet wysokiego — średni nie może mu przerwać, dopóki niski nie odda mutexu",
           size=11, fill="#1a7f37")
    return s.save("05_inwersja")


# =============================================================================
# 06 — sterowniki
# =============================================================================
def wzorzec():
    s = SVG(980, 470, "Wzór sterownika pod RTOS-em", "na przykładzie wysyłania tekstu przez UART z DMA")
    lanes = [("zadanie", APP), ("sterownik", DRV), ("DMA + UART", HW), ("przerwanie", PORT)]
    ys = [120, 200, 280, 360]
    for (n, st), y in zip(lanes, ys):
        s.rect(20, y - 25, 940, 60, st[0], st[1], rx=6, opacity=0.5)
        s.text(35, y + 8, n, size=14, weight="bold")

    def step(xx, y, lab, st=WHITE, w=120):
        s.box(xx, y - 18, w, 36, st, rows=[lab], size=11)
    step(150, 120, "console_write()", APP, 130)
    s.line(215, 138, 215, 182, MUTED, arrow=True)
    step(150, 200, "mutex_lock", DRV, 120)
    step(285, 200, "start DMA", DRV, 105)
    s.line(337, 218, 337, 262, MUTED, arrow=True)
    step(405, 200, "sem_take", DRV, 95)
    s.rect(300, 262, 400, 36, "#ffffff", HW[1])
    s.text(500, 285, "DMA sam przepisuje bajty do UART (≈ 22 ms na 256 B)", size=11, anchor="middle")
    s.rect(415, 105, 265, 30, GREEN[0], GREEN[1], rx=6)
    s.text(547, 125, "zadanie ŚPI — procesor wolny", size=11, anchor="middle", weight="bold")
    s.line(700, 298, 715, 342, PORT[1], arrow=True)
    step(690, 360, "koniec → sem_give", PORT, 150)
    s.line(765, 342, 765, 218, PORT[1], arrow=True)
    step(715, 200, "obudzone", DRV, 100)
    step(825, 200, "mutex_unlock", DRV, 120)
    s.line(885, 182, 885, 138, MUTED, arrow=True)
    step(830, 120, "wraca", APP, 110)
    s.text(490, 440, "Dla zadania to wygląda jak zwykłe wywołanie funkcji, która „trwa”. "
           "W tym czasie procesor robi coś innego.", size=12, anchor="middle", fill=MUTED)
    return s.save("06_wzorzec_sterownika")


def dma_vs_poll():
    s = SVG(980, 330, "Czym zajęty jest procesor, gdy wysyła 1540 bajtów (133 ms)",
            "pomiar z płytki: komendy bench i bench poll")
    x0, x1 = 210, 950
    def X(ms):
        return x0 + (x1 - x0) * ms / 133.0
    s.text(24, 135, "odpytywanie", size=14, weight="bold")
    s.text(24, 153, "znak po znaku", size=12, fill=MUTED)
    s.box(X(0), 115, X(133) - X(0), 44, RED,
          rows=["czeka na każdy znak: while (!(USART1->ISR & TXE)) — 133,58 ms"], size=12)
    s.text(24, 225, "DMA", size=14, weight="bold")
    s.text(24, 243, "sterownik console", size=12, fill=MUTED)
    s.rect(X(0), 205, X(133) - X(0), 44, GREEN[0], GREEN[1])
    for k in range(7):
        ms = k * 19
        s.rect(X(ms) + 1, 206, 3, 42, "#cf222e", "#cf222e", rx=0, sw=0)
    s.text(X(0), 272, "zielone: procesor wolny dla innych zadań", size=12, fill="#1a7f37")
    s.text(X(0), 290, "czerwone kreski: 7 krótkich chwil (przygotuj porcję, start DMA) — razem 0,16 ms",
           size=12, fill="#cf222e")
    for ms in (0, 33, 66, 100, 133):
        s.text(X(ms), 190, "%d ms" % ms, size=10, anchor="middle", fill=MUTED)
    return s.save("06_dma_vs_odpytywanie")


def i2c():
    s = SVG(980, 300, "Transakcja I2C: odczyt identyfikatora dotyku (rejestr 0xA8)",
            "dwa przewody (SCL zegar, SDA dane); procesor reaguje tylko na flagi w przerwaniu")
    frames = [("S", 34, YEL), ("0x38 + W", 110, APP), ("A", 30, KER), ("0xA8", 80, APP), ("A", 30, KER),
              ("Sr", 38, YEL), ("0x38 + R", 110, APP), ("A", 30, KER), ("0x51", 80, KER), ("N", 30, APP),
              ("P", 34, YEL)]
    x, y, centers = 40, 110, []
    for lab, w, st in frames:
        s.box(x, y, w, 40, st, rows=[lab], size=12, mono=True)
        centers.append(x + w / 2)
        x += w + 4
    events = [(1, "start: zapis CR2", 0), (3, "TXIS → TXDR = 0xA8", 1), (5, "TC → powtórzony START", 0),
              (8, "RXNE → odczyt RXDR", 1), (10, "STOPF → sem_give", 0)]
    for idx, lab, lvl in events:
        ex = centers[idx]
        yy = 175 + lvl * 22
        s.line(ex, 152, ex, yy - 12, PORT[1])
        s.text(ex, yy, lab, size=11, anchor="middle", fill=PORT[1])
    leg = [("nadaje procesor (master)", APP), ("nadaje dotyk (slave)", KER), ("START / STOP", YEL)]
    lx = 40
    for lab, st in leg:
        s.rect(lx, 250, 18, 18, st[0], st[1], rx=3)
        s.text(lx + 26, 264, lab, size=12)
        lx += 260
    return s.save("06_i2c")


# =============================================================================
# 07 — sieć
# =============================================================================
def droga_ramki():
    s = SVG(980, 560, "Droga ramki: od kabla do zadania www",
            "odbiór pingu albo zapytania HTTP — kto co robi i kto na kogo czeka")
    # pasy warstw
    bands = [("sprzęt", HW, 95), ("BSP", BSP, 185), ("net/", NET, 275), ("lwIP", KER, 365),
             ("app/", APP, 455)]
    for name, st, y in bands:
        s.rect(20, y, 940, 70, st[0], st[1], rx=6, opacity=0.45)
        s.text(35, y + 40, name, size=14, weight="bold")
    def step(x, y, w, label, st, n=None, rows=None):
        s.box(x, y, w, 46, st, rows=rows or [label], size=11)
        if n is not None:
            s.badge(x + 2, y + 2, n)
    step(120, 107, 120, "", HW, 1, ["kabel → PHY", "(LAN8742A)"])
    step(275, 107, 120, "", HW, 2, ["RMII → MAC", "sprawdza CRC"])
    step(430, 107, 150, "", HW, 3, ["DMA wpisuje ramkę", "do bufora, OWN = 0"])
    s.line(240, 130, 273, 130, MUTED, arrow=True)
    s.line(395, 130, 428, 130, MUTED, arrow=True)
    step(430, 197, 150, "", BSP, 4, ["przerwanie ETH", "→ rx_callback"])
    s.line(505, 153, 505, 195, PORT[1], arrow=True)
    step(430, 287, 150, "", NET, 5, ["zadanie eth budzi się", "(os_sem_give)"])
    s.line(505, 243, 505, 285, PORT[1], arrow=True)
    step(610, 287, 160, "", NET, 6, ["kopia do pbuf,", "bufor wraca do DMA"])
    s.line(580, 310, 608, 310, MUTED, arrow=True)
    s.line(690, 287, 600, 153, MUTED, dash="4 3", arrow=True)
    s.text(668, 210, "bsp_eth_rx_release()", size=10, mono=True, fill=MUTED)
    step(610, 377, 160, "", KER, 7, ["tcpip_input:", "do skrzynki tcpip"])
    s.line(690, 333, 690, 375, MUTED, arrow=True)
    step(790, 377, 160, "", KER, 8, ["wątek tcpip: Ethernet", "→ IP → ICMP / TCP"])
    s.line(770, 400, 788, 400, MUTED, arrow=True)
    s.box(120, 377, 270, 46, YEL, rows=["ping: odpowiedź wraca od razu", "z wątku tcpip (krok 8 → BSP)"],
          size=11)
    s.path("M 830 423 L 830 431 L 255 431 L 255 425", MUTED, dash="4 3", arrow=True)
    step(790, 467, 160, "", APP, 9, ["www: netconn_recv", "budzi się z danymi"])
    s.line(870, 423, 870, 465, MUTED, arrow=True)
    s.text(490, 540, "Każda strzałka w dół z przerwania to semafor albo kolejka z etapu 4 — "
           "nikt nie kręci się w pętli, czekając.", size=12, anchor="middle", fill=MUTED)
    return s.save("07_droga_ramki")


def pierscien():
    s = SVG(980, 470, "Pierścień deskryptorów odbioru",
            "6 „karteczek” w pamięci bez cache; bit OWN mówi, kto ma teraz bufor")
    import math
    cx, cy, r = 300, 270, 140
    owners = [1, 1, 0, 0, 1, 1]          # 1 = DMA, 0 = procesor
    labels = ["pusty", "pusty", "ramka 98 B", "ramka 590 B", "pusty", "pusty"]
    pts = []
    for i in range(6):
        a = -math.pi / 2 + i * 2 * math.pi / 6
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    for i in range(6):
        x1, y1 = pts[i]
        x2, y2 = pts[(i + 1) % 6]
        mx, my = (x1 + x2) / 2, (y1 + y2) / 2
        dx, dy = x2 - x1, y2 - y1
        d = math.hypot(dx, dy)
        k = 52 / d
        s.line(x1 + dx * k, y1 + dy * k, x2 - dx * k, y2 - dy * k, MUTED, arrow=True)
    for i, (x, y) in enumerate(pts):
        st = HW if owners[i] else GREEN
        s.box(x - 62, y - 30, 124, 60, st, title="DES %d" % i,
              rows=["OWN=%d %s" % (owners[i], "DMA" if owners[i] else "CPU"), labels[i]],
              size=11, title_size=12)
    s.text(cx, cy - 6, "next → next → …", size=12, anchor="middle", fill=MUTED, mono=True)
    s.text(cx, cy + 14, "ostatni wskazuje pierwszy", size=12, anchor="middle", fill=MUTED)
    # strzałki: kto gdzie jest
    s.box(430, 405, 150, 40, BSP, rows=["eth_rx_idx = 2", "procesor czyta stąd"], size=11)
    s.line(pts[2][0] + 40, 405, pts[2][0] + 40, pts[2][1] + 32, BSP[1], arrow=True)
    s.box(30, 405, 150, 40, HW, rows=["DMA pisze", "następną ramkę tu"], size=11)
    s.line(pts[4][0] - 20, 405, pts[4][0] - 20, pts[4][1] + 32, MUTED, arrow=True)
    # opis kroków
    s.box(600, 95, 360, 350, WHITE, title="Jeden obrót", align="left", size=12, rows=[
        "1. Start: wszystkie OWN = 1 — DMA ma",
        "   6 pustych buforów po 1536 B.",
        "2. Przychodzi ramka: DMA wpisuje ją do",
        "   bufora, długość do DES0, OWN = 0,",
        "   przerwanie, następny deskryptor.",
        "3. Zadanie eth: OWN = 0? → kopiuje",
        "   ramkę do pbuf, ustawia OWN = 1",
        "   (bsp_eth_rx_release).",
        "4. Wszystkie OWN = 0 (procesor nie",
        "   nadąża)? DMA staje (RBUS), ramki",
        "   przepadają — licznik rx_missed.",
        "",
        "Nadawanie: taki sam pierścień 4 buforów,",
        "tylko role odwrotne: procesor wpisuje",
        "ramkę i ustawia OWN = 1, DMA wysyła.",
    ])
    return s.save("07_pierscien_deskryptorow")


def sys_arch():
    s = SVG(980, 450, "Port lwIP na nasze jądro (net/sys_arch.c)",
            "lwIP prosi system o kilka prostych rzeczy — wszystkie mamy już z etapów 3 i 4")
    rows = [
        ("sys_sem_t", "semafor", "os_sem_t", "„ramka wysłana”, „połączenie gotowe”"),
        ("sys_mutex_t", "mutex", "os_mutex_t", "core lock: jedno zadanie w lwIP naraz"),
        ("sys_mbox_t", "skrzynka", "os_queue_t (void*)", "ramki i prośby do wątku tcpip"),
        ("sys_thread_new", "wątek", "os_task_create", "tcpip_thread, priorytet 8"),
        ("SYS_ARCH_PROTECT", "sekcja krytyczna", "port_enter_critical", "BASEPRI — kilka instrukcji"),
        ("sys_now()", "czas w ms", "os_ticks()", "timery TCP, DHCP, ARP"),
    ]
    s.text(40, 112, "lwIP chce", size=13, weight="bold", fill=MUTED)
    s.text(430, 112, "dostaje", size=13, weight="bold", fill=MUTED)
    s.text(690, 112, "do czego", size=13, weight="bold", fill=MUTED)
    y = 124
    for lw, what, ours, use in rows:
        s.box(40, y, 230, 40, KER, rows=[lw], size=12, mono=True)
        s.text(285, y + 25, what, size=11, fill=MUTED)
        s.line(392, y + 20, 428, y + 20, MUTED, arrow=True)
        s.box(430, y, 230, 40, KER, rows=[ours], size=12, mono=True)
        s.text(690, y + 25, use, size=12)
        y += 48
    s.text(490, 432, "Uwaga na konwencje: lwIP liczy w ms, a timeout 0 znaczy u niego "
           "„czekaj w nieskończoność” (u nas: „nie czekaj”).", size=12, anchor="middle",
           fill="#cf222e")
    return s.save("07_sys_arch")


# =============================================================================
# 08 — grafika
# =============================================================================
def potok():
    s = SVG(980, 400, "Potok rysowania: procesor i DMA2D pracują naraz",
            "LVGL rysuje fragment ekranu do bufora, DMA2D kopiuje go do bufora ramki")
    s.box(30, 100, 190, 70, APP, title="LVGL (procesor)", rows=["rysuje do bufora A lub B", "SRAM1, z cache"], size=12)
    s.box(395, 100, 190, 70, DRV, title="DMA2D", rows=["kopiuje fragment", "przerwanie na końcu"], size=12)
    s.box(760, 100, 190, 70, HW, title="bufor ramki", rows=["SDRAM, bez cache", "czyta go LTDC → panel"], size=12)
    s.line(220, 135, 393, 135, MUTED, arrow=True)
    s.text(306, 126, "flush_cb", size=12, anchor="middle", mono=True)
    s.text(306, 154, "clean D-cache", size=11, anchor="middle", fill=MUTED)
    s.line(585, 135, 758, 135, MUTED, arrow=True)
    # oś czasu
    y0, h = 225, 34
    s.text(30, y0 + 22, "procesor", size=13, weight="bold")
    s.text(30, y0 + 22 + 50, "DMA2D", size=13, weight="bold")
    x = 130
    for i, (lab, w) in enumerate([("rysuj A", 150), ("rysuj B", 150), ("rysuj A", 150), ("rysuj B", 150)]):
        s.box(x, y0, w - 6, h, APP, rows=[lab], size=12)
        s.box(x + w, y0 + 50, 110, h, DRV, rows=["kopiuj " + lab[-1]], size=12)
        x += w
    s.text(490, y0 + 120, "Bez kopiowania w tle procesor czekałby na każdą kopię. Teraz czeka tylko wtedy,",
           size=12, anchor="middle", fill=MUTED)
    s.text(490, y0 + 138, "gdy chce bufor, którego DMA2D jeszcze nie skończył — i to na semaforze, nie w pętli.",
           size=12, anchor="middle", fill=MUTED)
    return s.save("08_potok_rysowania")


def pamiec_gui():
    s = SVG(980, 380, "Gdzie mieszka interfejs graficzny",
            "każdy rodzaj danych tam, gdzie jest dla niego najlepiej")
    cols = [
        ("DTCM 64 KB", KER, ["stos zadania gui: 16 KB", "(LVGL rysuje rekurencyjnie)"]),
        ("SRAM1 240 KB", PORT, ["2 bufory rysowania", "po 37,5 KB, z cache;", "przed DMA2D: clean"]),
        ("SDRAM 0–256 KB", DRV, ["bufor ramki", "480×272, RGB565", "MPU: BEZ cache", "(LTDC i DMA2D)"]),
        ("SDRAM 256 KB–", APP, ["sterta LVGL: 2 MB", "kontrolki, litery TTF", "MPU: Z cache (write-back)"]),
        ("Flash 1 MB", BSP, ["kod LVGL ~250 KB", "czcionka .ttf 243 KB", "(.incbin)"]),
    ]
    x, w, gap = 24, 178, 10
    for i, (name, st, rows) in enumerate(cols):
        bx = x + i * (w + gap)
        s.box(bx, 100, w, 160, st, title=name, rows=rows, size=12, title_size=14)
    s.text(490, 300, "Na początku sterta LVGL (96 KB) była w SRAM1 i skończyła się przy pierwszym rysowaniu:",
           size=12, anchor="middle", fill=MUTED)
    s.text(490, 318, "każda kontrolka to kilkaset bajtów, a pulpit ma ich setki. W SDRAM z cache jest miejsce i szybkość.",
           size=12, anchor="middle", fill=MUTED)
    return s.save("08_pamiec_gui")


ALL = [mapa_kursu, superloop_vs_rtos, stany_zadania, warstwy, od_resetu, mapa_pamieci, drzewo_zegarow,
       ramka_stosu, przelaczenie, ltdc, cache, bitmapa, harmonogram, basepri, narzedzia, inwersja,
       wzorzec, dma_vs_poll, i2c, droga_ramki, pierscien, sys_arch,
       potok, pamiec_gui]

if __name__ == "__main__":
    names = [f() for f in ALL]
    print("zapisano %d schematów w %s" % (len(names), os.path.abspath(OUT)))
    if len(sys.argv) == 3 and sys.argv[1] == "--png":
        os.makedirs(sys.argv[2], exist_ok=True)
        for n in names:
            subprocess.run(["inkscape", os.path.join(OUT, n + ".svg"), "--export-type=png",
                            "--export-filename=" + os.path.join(sys.argv[2], n + ".png")],
                           check=True, stderr=subprocess.DEVNULL)
        print("PNG w", sys.argv[2])
