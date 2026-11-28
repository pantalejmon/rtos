/*
 * fonts.S — plik czcionki TTF wklejony do programu (docs/08).
 *
 * Dyrektywa .incbin asemblera dołącza plik binarny bajt po bajcie, bez
 * zamiany na tablicę w C. Etykiety na początku i końcu dają adres i rozmiar.
 * Tiny TTF (LVGL) czyta z tego kształty liter wprost z flasha.
 */
    .section .rodata.gui_ttf_montserrat, "a"
    .balign 4
    .global gui_ttf_montserrat
    .global gui_ttf_montserrat_end
gui_ttf_montserrat:
    .incbin "Montserrat-Medium.ttf"
gui_ttf_montserrat_end:
