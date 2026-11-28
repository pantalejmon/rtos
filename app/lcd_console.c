/*
 * lcd_console.c — konsola tekstowa w buforze ramki (docs/03a rozdz. 5, docs/06 rozdz. 5).
 *
 * Nie zna sprzętu: dostaje od BSP bufor ramki RGB565. Znaki rysuje procesor
 * (glif 6×12: bit 1 → kolor tekstu, bit 0 → kolor tła), a duże prostokąty —
 * czyszczenie i przewijanie — akcelerator 2D przez drivers/display.c.
 *
 * Kolory: sekwencje ANSI SGR, te same, które rozumie terminal na UART:
 *   "\x1b[33m" żółty, "\x1b[1;31m" jasny czerwony, "\x1b[0m" domyślny.
 *
 * Wołać z jednego zadania naraz (w demie: pod con_mutex).
 */
#include <string.h>

#include "bsp.h"
#include "display.h"
#include "font6x12.h"
#include "lcd_console.h"
#include "syslog.h"

/* Górny wiersz glifu jest pusty we wszystkich znakach ASCII oprócz '`' — pomijamy
 * go. Wiersz tekstu ma wtedy 11 px i na 272 px mieszczą się 24 wiersze zamiast 22. */
#define GLYPH_SKIP  1
#define LINE_H      (FONT6X12_HEIGHT - GLYPH_SKIP)
#define TAB         8

/* Kolory ANSI 0–7 (czarny, czerwony, zielony, żółty, niebieski, magenta, cyjan,
 * biały) w wersji zwykłej i jasnej. */
static const uint16_t ansi_colors[2][8] = {
    { BSP_RGB(0, 0, 0),       BSP_RGB(200, 60, 60),  BSP_RGB(80, 190, 80),  BSP_RGB(220, 180, 50),
      BSP_RGB(70, 110, 220),  BSP_RGB(190, 80, 190), BSP_RGB(70, 180, 200), BSP_RGB(180, 180, 180) },
    { BSP_RGB(100, 100, 100), BSP_RGB(255, 90, 90),  BSP_RGB(120, 255, 120), BSP_RGB(255, 230, 90),
      BSP_RGB(120, 160, 255), BSP_RGB(255, 120, 255), BSP_RGB(120, 230, 255), BSP_RGB(255, 255, 255) },
};
#define FG_DEFAULT  ansi_colors[0][7]
#define BG_DEFAULT  ansi_colors[0][0]

static bsp_display_t disp;
static bool     ready;
static bool     mirror = true;  /* czy printf trafia też na ekran */
static uint16_t cols, rows;     /* rozmiar w znakach */
static uint16_t cx, cy;         /* kursor: kolumna, wiersz */
static uint16_t fg, bg;
static bool     bright;

/* Parser sekwencji ESC [ n ; n ... m */
static enum { ST_TEXT, ST_ESC, ST_CSI } esc_state;
static uint16_t esc_param;

static uint16_t *row_ptr(uint16_t row, uint16_t col)
{
    return disp.fb + (uint32_t)row * LINE_H * disp.width + col * FONT6X12_WIDTH;
}

const bsp_display_t *lcd_console_display(void)
{
    return ready ? &disp : NULL;
}

bool lcd_console_init(void)
{
    if (!bsp_display_init(&disp))
        return false;
    cols  = disp.width / FONT6X12_WIDTH;        /* 480 / 6  = 80 */
    rows  = disp.height / LINE_H;               /* 272 / 11 = 24 (8 linii pikseli zostaje na dole) */
    cx    = 0;
    cy    = 0;
    fg    = FG_DEFAULT;
    bg    = BG_DEFAULT;
    ready = true;
    return true;
}

static void draw_char(uint16_t col, uint16_t row, char c)
{
    if (c < FONT6X12_FIRST || c > FONT6X12_LAST)
        c = '?';
    const uint8_t *glyph = font6x12_glyphs[c - FONT6X12_FIRST];
    uint16_t *p = row_ptr(row, col);

    for (int y = GLYPH_SKIP; y < FONT6X12_HEIGHT; y++)
    {
        uint8_t bits = glyph[y];
        for (int x = 0; x < FONT6X12_WIDTH; x++)
            p[x] = (bits & (0x80u >> x)) ? fg : bg;
        p += disp.width;                        /* następna linia pikseli */
    }
}

/* Wyczyść wiersz `row` od kolumny `col` do końca (DMA2D). */
static void clear_row_from(uint16_t row, uint16_t col)
{
    if (col >= cols)
        return;
    display_fill(row_ptr(row, col), (uint16_t)((cols - col) * FONT6X12_WIDTH), LINE_H,
                 disp.width, BG_DEFAULT);
}

/* Cały tekst o wiersz w górę (DMA2D kopiuje ~240 KB) i pusty ostatni wiersz. */
static void scroll(void)
{
    display_copy(row_ptr(0, 0), row_ptr(1, 0), disp.width, (uint16_t)((rows - 1u) * LINE_H),
                 disp.width);
    clear_row_from(rows - 1u, 0);
}

static void newline(void)
{
    /* Reszta wiersza za tekstem mogła zostać po poprzedniej zawartości
     * (po lcd_console_home()) — czyścimy ją, jak „erase to end of line” w terminalu. */
    clear_row_from(cy, cx);
    cx = 0;
    if (cy + 1 < rows)
        cy++;
    else
        scroll();
}

static void put_printable(char c)
{
    if (cx >= cols)                             /* za długa linia: zawijamy */
        newline();
    draw_char(cx, cy, c);
    cx++;
}

/* Kod SGR: 0 reset, 1 jasny, 30–37 kolor tekstu, 90–97 jasny kolor tekstu. */
static void apply_sgr(uint16_t code)
{
    if (code == 0u)
    {
        fg = FG_DEFAULT;
        bright = false;
    }
    else if (code == 1u)
    {
        bright = true;
    }
    else if (code >= 30u && code <= 37u)
    {
        fg = ansi_colors[bright ? 1 : 0][code - 30u];
    }
    else if (code >= 90u && code <= 97u)
    {
        fg = ansi_colors[1][code - 90u];
    }
}

void lcd_console_write(const char *buf, size_t len)
{
    if (!ready)
        return;

    for (size_t i = 0; i < len; i++)
    {
        char c = buf[i];

        if (esc_state == ST_ESC)
        {
            esc_state = (c == '[') ? ST_CSI : ST_TEXT;
            esc_param = 0;
            continue;
        }
        if (esc_state == ST_CSI)
        {
            if (c >= '0' && c <= '9')
            {
                esc_param = (uint16_t)(esc_param * 10u + (uint16_t)(c - '0'));
            }
            else
            {
                if (c == ';' || c == 'm')
                    apply_sgr(esc_param);
                esc_param = 0;
                if (c != ';')
                    esc_state = ST_TEXT;    /* 'm' albo nieznana komenda: koniec sekwencji */
            }
            continue;
        }

        if (c == '\x1b')
            esc_state = ST_ESC;
        else if (c == '\n')
            newline();
        else if (c == '\r')
            cx = 0;
        else if (c == '\t')
        {
            do
                put_printable(' ');
            while (cx % TAB != 0);
        }
        else if ((uint8_t)c >= 0x80)
        {
            /* UTF-8 (np. polskie litery): font ma tylko ASCII. Bajt początkowy
             * (11xxxxxx) rysujemy jako '?', bajty kontynuacji (10xxxxxx) pomijamy. */
            if ((uint8_t)c >= 0xC0)
                put_printable('?');
        }
        else
            put_printable(c);
    }
    bsp_display_flush(disp.fb, 0);              /* bariera: zapisy procesora dochodzą do SDRAM */
}

void lcd_console_dot(uint16_t x, uint16_t y, uint16_t color)
{
    if (!ready)
        return;
    /* Kwadrat 9×9 wokół punktu, przycięty do ekranu. */
    int x0 = (int)x - 4, y0 = (int)y - 4, x1 = (int)x + 4, y1 = (int)y + 4;
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 >= (int)disp.width)
        x1 = (int)disp.width - 1;
    if (y1 >= (int)disp.height)
        y1 = (int)disp.height - 1;
    if (x0 > x1 || y0 > y1)
        return;
    display_fill(disp.fb + y0 * (int)disp.width + x0, (uint16_t)(x1 - x0 + 1),
                 (uint16_t)(y1 - y0 + 1), disp.width, color);
}

void lcd_console_home(void)
{
    cx = 0;
    cy = 0;
}

void lcd_console_clear_below(void)
{
    if (!ready)
        return;
    clear_row_from(cy, cx);
    if (cy + 1u < rows)
        display_fill(row_ptr(cy + 1u, 0), disp.width,
                     (uint16_t)(disp.height - (cy + 1u) * LINE_H), disp.width, BG_DEFAULT);
}

/* Podpięcie pod printf: zastępuje słabą funkcję z bsp/common/syscalls.c. */
/* Mocna wersja słabej funkcji z bsp/common/syscalls.c: printf trafia tu po UART-cie. */
void console_mirror_write(const char *buf, int len)
{
    syslog_write(buf, (size_t)len);     /* dziennik systemu: aplikacja Dziennik (docs/08) */
    if (mirror)
        lcd_console_write(buf, (size_t)len);
}

void lcd_console_mirror(bool on)
{
    mirror = on;
}
