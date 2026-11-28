# Sieć (docs/07): lwIP + port na nasze jądro (sys_arch.c) + sterownik
# interfejsu (net.c). Sprzęt Ethernetu widzi wyłącznie przez bsp.h.
set(LWIP_DIR ${PROJECT_SOURCE_DIR}/third_party/lwip)

# Z lwIP bierzemy tylko to, czego używamy: rdzeń, IPv4, API netconn, Ethernet.
set(LWIP_SOURCES
    ${LWIP_DIR}/src/core/init.c
    ${LWIP_DIR}/src/core/def.c
    ${LWIP_DIR}/src/core/inet_chksum.c
    ${LWIP_DIR}/src/core/ip.c
    ${LWIP_DIR}/src/core/mem.c
    ${LWIP_DIR}/src/core/memp.c
    ${LWIP_DIR}/src/core/netif.c
    ${LWIP_DIR}/src/core/pbuf.c
    ${LWIP_DIR}/src/core/stats.c
    ${LWIP_DIR}/src/core/sys.c
    ${LWIP_DIR}/src/core/tcp.c
    ${LWIP_DIR}/src/core/tcp_in.c
    ${LWIP_DIR}/src/core/tcp_out.c
    ${LWIP_DIR}/src/core/timeouts.c
    ${LWIP_DIR}/src/core/udp.c
    ${LWIP_DIR}/src/core/ipv4/dhcp.c
    ${LWIP_DIR}/src/core/ipv4/etharp.c
    ${LWIP_DIR}/src/core/ipv4/icmp.c
    ${LWIP_DIR}/src/core/ipv4/ip4.c
    ${LWIP_DIR}/src/core/ipv4/ip4_addr.c
    ${LWIP_DIR}/src/core/ipv4/ip4_frag.c
    ${LWIP_DIR}/src/api/api_lib.c
    ${LWIP_DIR}/src/api/api_msg.c
    ${LWIP_DIR}/src/api/err.c
    ${LWIP_DIR}/src/api/netbuf.c
    ${LWIP_DIR}/src/api/tcpip.c
    ${LWIP_DIR}/src/netif/ethernet.c
)

add_library(net OBJECT
    net.c
    sys_arch.c
    ${LWIP_SOURCES}
)
target_include_directories(net PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${LWIP_DIR}/src/include
)
target_link_libraries(net PUBLIC kernel bsp)
