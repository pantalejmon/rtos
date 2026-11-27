# Sterowniki pod RTOS-em (docs/06): łączą BSP (rejestry, przerwania, DMA)
# z obiektami jądra (semafory, mutexy, kolejki). Nie zależą od płytki —
# sprzęt widzą wyłącznie przez bsp.h.
add_library(drivers OBJECT
    console.c
    display.c
    i2c.c
    touch.c
)
target_include_directories(drivers PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(drivers PUBLIC kernel bsp)
