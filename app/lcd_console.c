/*
 * lcd_console.c — konsola tekstowa w buforze ramki (docs/03a, rozdz. 5).
 *
 * Nie zna sprzętu: dostaje od BSP bufor ramki (1 bajt na piksel = numer koloru)
 * i po każdym zapisie woła bsp_display_flush(). Rysowanie znaku to przepisanie
 * glifu 6×12 z fontu: bit 1 → kolor tekstu, bit 0 → kolor tła.
 *
 * Wywoływana z _write() (przez console_mirror_write), czyli z tego zadania,
 * które woła printf. Tak jak printf — tylko z jednego zadania naraz (docs/03, rozdz. 10).
 */
#include <string.h>

#include "bsp.h"
#include "font6x12.h"
#include "lcd_console.h"

/* Górny wiersz glifu jest pusty we wszystkich znakach ASCII oprócz '`' — pomijamy
 * go. Wiersz tekstu ma wtedy 11 px i na 272 px mieszczą się 24 wiersze zamiast 22. */
#define GLYPH_SKIP  1
#define LINE_H      (FONT6X12_HEIGHT - GLYPH_SKIP)

#define FG  BSP_COLOR_GRAY
#define BG  BSP_COLOR_BLACK
#define TAB 8

static bsp_display_t disp;
static bool     ready;
static bool     mirror = true;  /* czy printf trafia też na ekran */
static uint16_t cols, rows;     /* rozmiar w znakach */
static uint16_t cx, cy;         /* kursor: kolumna, wiersz */

/* Zakres wierszy tekstu zmienionych w bieżącym lcd_console_write() — tylko je
 * trzeba wypchnąć z D-cache. */
static uint16_t dirty_first, dirty_last;
static bool     dirty_all;

bool lcd_console_init(void)
{
    if (!bsp_display_init(&disp))
        return false;
    cols  = disp.width / FONT6X12_WIDTH;        /* 480 / 6  = 80 */
    rows  = disp.height / LINE_H;               /* 272 / 11 = 24 (8 linii pikseli zostaje na dole) */
    cx    = 0;
    cy    = 0;
    ready = true;
    return true;
}

static void draw_char(uint16_t col, uint16_t row, char c)
{
    if (c < FONT6X12_FIRST || c > FONT6X12_LAST)
        c = '?';
    const uint8_t *glyph = font6x12_glyphs[c - FONT6X12_FIRST];
    uint8_t *p = disp.fb + (uint32_t)row * LINE_H * disp.width + col * FONT6X12_WIDTH;

    for (int y = GLYPH_SKIP; y < FONT6X12_HEIGHT; y++)
    {
        uint8_t bits = glyph[y];
        for (int x = 0; x < FONT6X12_WIDTH; x++)
            p[x] = (bits & (0x80u >> x)) ? FG : BG;
        p += disp.width;                        /* następna linia pikseli */
    }
}

/* Przesuwa cały tekst o jeden wiersz w górę i czyści ostatni wiersz. */
static void scroll(void)
{
    const uint32_t row_bytes = (uint32_t)LINE_H * disp.width;
    memmove(disp.fb, disp.fb + row_bytes, (uint32_t)(rows - 1) * row_bytes);
    memset(disp.fb + (uint32_t)(rows - 1) * row_bytes, BG, row_bytes);
    dirty_all = true;
}

static void mark_dirty(uint16_t row);

/* Wyczyść wiersz `row` od kolumny `col` do końca. */
static void clear_row_from(uint16_t row, uint16_t col)
{
    if (col >= cols)
        return;
    uint8_t *p = disp.fb + (uint32_t)row * LINE_H * disp.width + col * FONT6X12_WIDTH;
    for (int y = 0; y < LINE_H; y++)
    {
        memset(p, BG, (size_t)(cols - col) * FONT6X12_WIDTH);
        p += disp.width;
    }
    mark_dirty(row);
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

static void mark_dirty(uint16_t row)
{
    if (row < dirty_first)
        dirty_first = row;
    if (row > dirty_last)
        dirty_last = row;
}

static void put_printable(char c)
{
    if (cx >= cols)                             /* za długa linia: zawijamy */
        newline();
    draw_char(cx, cy, c);
    mark_dirty(cy);
    cx++;
}

void lcd_console_write(const char *buf, size_t len)
{
    if (!ready)
        return;

    dirty_first = rows;
    dirty_last  = 0;
    dirty_all   = false;

    for (size_t i = 0; i < len; i++)
    {
        char c = buf[i];
        if (c == '\n')
        {
            newline();
        }
        else if (c == '\r')
        {
            cx = 0;
        }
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
        {
            put_printable(c);
        }
    }

    /* Jeden flush na całe wywołanie, nie na każdy znak. */
    if (dirty_all)
    {
        bsp_display_flush(disp.fb, (size_t)rows * LINE_H * disp.width);
    }
    else if (dirty_first <= dirty_last)
    {
        const uint32_t row_bytes = (uint32_t)LINE_H * disp.width;
        bsp_display_flush(disp.fb + dirty_first * row_bytes,
                          (size_t)(dirty_last - dirty_first + 1u) * row_bytes);
    }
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
    dirty_first = rows;
    dirty_last  = 0;
    dirty_all   = false;
    clear_row_from(cy, cx);
    for (uint16_t r = cy + 1u; r < rows; r++)
        clear_row_from(r, 0);
    if (dirty_first <= dirty_last)
    {
        const uint32_t row_bytes = (uint32_t)LINE_H * disp.width;
        bsp_display_flush(disp.fb + dirty_first * row_bytes,
                          (size_t)(dirty_last - dirty_first + 1u) * row_bytes);
    }
}

/* Podpięcie pod printf: zastępuje słabą funkcję z bsp/common/syscalls.c. */
void console_mirror_write(const char *buf, int len)
{
    if (mirror)
        lcd_console_write(buf, (size_t)len);
}

void lcd_console_mirror(bool on)
{
    mirror = on;
}
