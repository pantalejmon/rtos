/*
 * lv_conf.h — konfiguracja LVGL dla JJ OS (docs/08).
 *
 * Jak przy lwIP (lwipopts.h): LVGL ma setki opcji z wartościami domyślnymi
 * (third_party/lvgl/include/lvgl/config/lv_conf_internal.h). Tu tylko to,
 * co zmieniamy, z komentarzem „dlaczego”. Pełna lista z opisami:
 * third_party/lvgl/lv_conf_template.h.
 */
#ifndef LV_CONF_H
#define LV_CONF_H

/* ---- Kolor i ekran ---------------------------------------------------------- */

/* RGB565 jak bufor ramki LTDC: LVGL rysuje dokładnie w formacie ekranu,
 * więc kopiowanie na ekran to zwykłe DMA2D bez konwersji. */
#define LV_COLOR_FORMAT_DEFAULT     LV_COLOR_FORMAT_RGB565

/* Panel 4,3" 480×272 → ok. 128 pikseli na cal. Od tego LVGL liczy domyślne
 * odstępy i rozmiary kontrolek. */
#define LV_DPI_DEF                  128

/* Co ile ms odświeżać ekran (o ile coś się zmieniło): do 60 klatek na sekundę.
 * Co tyle też LVGL pyta o dotyk. */
#define LV_DEF_REFR_PERIOD          16

/* ---- Pamięć i system ----------------------------------------------------------- */

/* Własna sterta LVGL (algorytm TLSF): kontrolki, style, pamięć podręczna liter.
 * Każda kontrolka to kilkaset bajtów, a interfejs ma ich setki — 96 KB w SRAM1
 * nie wystarczyło (docs/08). Sterta to 2 MB w SDRAM (z cache): miejsce daje
 * gui_heap_alloc() z gui/gui_port.c, a SDRAM — aplikacja (bsp_ext_ram). */
#define LV_USE_STDLIB_MALLOC        LV_STDLIB_BUILTIN
#define LV_USE_STDLIB_STRING        LV_STDLIB_BUILTIN
#define LV_USE_STDLIB_SPRINTF       LV_STDLIB_BUILTIN
#define LV_MEM_SIZE                 (2u * 1024u * 1024u)
#ifndef __ASSEMBLER__
#include <stddef.h>
void *gui_heap_alloc(size_t size);
#endif
#define LV_MEM_POOL_ALLOC           gui_heap_alloc

/* LVGL woła tylko jedno zadanie (gui, app/ui/), więc nie potrzebuje
 * własnych mutexów — dane z innych zadań przychodzą migawką (docs/08). */
#define LV_USE_OS                   LV_OS_NONE

/* ---- Rysowanie ----------------------------------------------------------------- */

/* Programowe rysowanie (procesorem). Wyłączamy formaty pikseli, których
 * nie używamy — mniej kodu we flashu. */
#define LV_USE_DRAW_SW              1
#define LV_DRAW_SW_SUPPORT_RGB565   1
#define LV_DRAW_SW_SUPPORT_RGB565_SWAPPED 0
#define LV_DRAW_SW_SUPPORT_RGB565A8 0
#define LV_DRAW_SW_SUPPORT_RGB888   0
#define LV_DRAW_SW_SUPPORT_XRGB8888 0
#define LV_DRAW_SW_SUPPORT_ARGB8888 1          /* warstwy z przezroczystością */
#define LV_DRAW_SW_SUPPORT_ARGB8888_PREMULTIPLIED 0
#define LV_DRAW_SW_SUPPORT_L8       0
#define LV_DRAW_SW_SUPPORT_AL88     0
#define LV_DRAW_SW_SUPPORT_A8       1          /* litery i maski */
#define LV_DRAW_SW_SUPPORT_I1       0
#define LV_DRAW_SW_COMPLEX          1          /* zaokrąglenia, łuki, cienie, gradienty */

/* ---- Czcionki ------------------------------------------------------------------ */

/* Tiny TTF: litery rysowane na płytce prosto z pliku Montserrat-Medium.ttf
 * (gui/fonts/), w dowolnym rozmiarze i z polskimi znakami. Narysowana litera
 * trafia do pamięci podręcznej, więc każdą rysujemy raz. */
#define LV_USE_TINY_TTF             1
#define LV_TINY_TTF_CACHE_GLYPH_CNT 192

/* Wbudowane czcionki LVGL tylko jako zapasowe: mają ikony (LV_SYMBOL_*),
 * których w Montserrat nie ma. */
#define LV_FONT_MONTSERRAT_14       1
#define LV_FONT_MONTSERRAT_20       1
#define LV_FONT_DEFAULT             &lv_font_montserrat_14

/* ---- Kontrolki i motyw ---------------------------------------------------------- */

#define LV_USE_THEME_DEFAULT        1
#define LV_THEME_DEFAULT_DARK       1

/* Nieużywane kontrolki — wyłączone. */
#define LV_USE_CALENDAR             0
#define LV_USE_KEYBOARD             0
#define LV_USE_TEXTAREA             0
#define LV_USE_SPINBOX              0
#define LV_USE_IMAGEBUTTON          0
#define LV_USE_MENU                 0
#define LV_USE_ROLLER               0
#define LV_USE_SPAN                 0
#define LV_USE_WIN                  0
#define LV_USE_LED                  0
#define LV_USE_CANVAS               0
#define LV_USE_ANIMIMG              0
#define LV_USE_TILEVIEW             0
#define LV_USE_LOTTIE               0
#define LV_USE_3DTEXTURE            0
#define LV_USE_ARCLABEL             0
#define LV_USE_IME_PINYIN           0
#define LV_USE_FILE_EXPLORER        0
#define LV_USE_XML                  0

/* ---- Diagnostyka -------------------------------------------------------------- */

/* Sprawdzanie błędów użycia (NULL, brak pamięci) — tanie, a oszczędza godzin szukania. */
#define LV_USE_ASSERT_NULL          1
#define LV_USE_ASSERT_MALLOC        1

/* Ostrzeżenia LVGL na konsolę (printf) — np. o braku pamięci albo złym użyciu API. */
#define LV_USE_LOG                  1
#define LV_LOG_LEVEL                LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF               0       /* nie printf wprost: app/ui/ui.c podaje funkcję z con_mutex */

/* Złamane założenie w LVGL (np. brak pamięci): zamiast cichego while(1)
 * wypisz, gdzie i ile pamięci zostało (gui/gui_port.c). */
#ifndef __ASSEMBLER__
void gui_assert_failed(const char *file, int line);
#endif
#define LV_ASSERT_HANDLER           gui_assert_failed(__FILE__, __LINE__);

#endif /* LV_CONF_H */
