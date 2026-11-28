# Grafika (docs/08): LVGL + port na JJ OS (gui_port.c) + czcionka TTF.
# Ekran i DMA2D widzi przez drivers/display.c, sprzęt przez bsp.h.
set(LVGL_DIR ${PROJECT_SOURCE_DIR}/third_party/lvgl)

# Wszystkie pliki .c z LVGL — to, co niepotrzebne (inne platformy, wyłączone
# kontrolki), kompiluje się do pustych plików dzięki #if LV_USE_... z lv_conf.h.
file(GLOB_RECURSE LVGL_SOURCES CONFIGURE_DEPENDS ${LVGL_DIR}/src/*.c)

add_library(gui OBJECT
    gui_port.c
    gui_font_mono.c
    fonts/fonts.S
    ${LVGL_SOURCES}
)
target_include_directories(gui PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${LVGL_DIR}
)
target_include_directories(gui PRIVATE ${PROJECT_SOURCE_DIR}/third_party/font6x12)   # glify 6×12
target_compile_definitions(gui PUBLIC LV_CONF_INCLUDE_SIMPLE)
target_link_libraries(gui PUBLIC drivers kernel bsp m)     # m: sqrtf, floorf… (Tiny TTF)

# LVGL to cudzy kod — jego ostrzeżenia nie są naszą sprawą (nasz kod dalej z -Wall -Wextra).
# -O2 także w wersji Debug: rysowanie z -Og jest kilka razy wolniejsze, a LVGL-a
# i tak nie debugujemy krok po kroku (docs/08, „Płynność”).
set_source_files_properties(${LVGL_SOURCES} gui_port.c PROPERTIES COMPILE_OPTIONS "-w;-O2")

# Tiny TTF: matematyka na float (FPU sprzętowo liczy tylko float), patrz stbtt_float.h.
set_property(SOURCE ${LVGL_DIR}/src/font/tiny_ttf/lv_tiny_ttf.c APPEND PROPERTY COMPILE_OPTIONS
    "-include" "${CMAKE_CURRENT_SOURCE_DIR}/include/stbtt_float.h")

# .incbin szuka pliku względem katalogu z -I; zmiana .ttf = ponowne złożenie fonts.S.
set_source_files_properties(fonts/fonts.S PROPERTIES
    COMPILE_OPTIONS "-I${CMAKE_CURRENT_SOURCE_DIR}/fonts"
    OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/fonts/Montserrat-Medium.ttf)
