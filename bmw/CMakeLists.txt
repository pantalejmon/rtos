# Diagnostyka BMW (HSFZ/UDS przez ENET) — tylko odczyt.
#
# Przenośny kod mieszka w osobnym repo ~/projekty/xdrive (tam są też symulator auta
# i testy na PC). Tu go tylko kompilujemy, bez kopiowania, razem z transportem lwIP.
# Zasady bezpieczeństwa: xdrive/docs/00-zalozenia.md i xdrive/CLAUDE.md.
#
# Warstwy: app → bmw → net → kernel. Do auta wysyła wyłącznie send_to_car()
# w transport_lwip.c, po sprawdzeniu białej listy (whitelist.c).

set(XDRIVE_DIR "${PROJECT_SOURCE_DIR}/../xdrive" CACHE PATH "Repo xdrive: przenośny kod HSFZ/UDS")
if(NOT EXISTS "${XDRIVE_DIR}/transport/whitelist.c")
    message(FATAL_ERROR "Nie ma repo xdrive w XDRIVE_DIR='${XDRIVE_DIR}' (sklonuj je obok rtos/ "
                        "albo ustaw -DXDRIVE_DIR=...)")
endif()

add_library(bmw OBJECT
    ${XDRIVE_DIR}/core/hsfz.c
    ${XDRIVE_DIR}/core/uds.c
    ${XDRIVE_DIR}/core/lmv.c
    ${XDRIVE_DIR}/core/dtc.c
    ${XDRIVE_DIR}/core/obd.c
    ${XDRIVE_DIR}/core/bmwdid.c
    ${XDRIVE_DIR}/transport/whitelist.c
    ${XDRIVE_DIR}/transport/transport_lwip.c
    ${XDRIVE_DIR}/app/diag.c
    ${XDRIVE_DIR}/app/scan.c
    ${XDRIVE_DIR}/app/live.c
)
target_include_directories(bmw PUBLIC
    ${XDRIVE_DIR}/core
    ${XDRIVE_DIR}/transport
    ${XDRIVE_DIR}/app
)
target_link_libraries(bmw PUBLIC net kernel)
