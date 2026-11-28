/*
 * STM32F746NGH6 — mapa pamięci (RM0385, rozdz. 2.2).
 *
 *   0x0000_0000  ITCM RAM   16 KB   (szybki kod, na razie nieużywany)
 *   0x0800_0000  Flash    1024 KB   (przez magistralę AXIM, z cache L1)
 *   0x2000_0000  DTCM RAM   64 KB   ◄ .data, .bss, sterta, stosy (REGION_RAM)
 *   0x2001_0000  SRAM1     240 KB   ◄ sekcja .sram: bufory DMA, pamięć lwIP
 *   0x2004_C000  SRAM2      16 KB   ◄ sekcja .nocache: deskryptory i ramki Ethernetu (docs/07)
 *   0xC000_0000  SDRAM       8 MB   (zewnętrzna, wymaga FMC — etap 5)
 *
 * Dlaczego dwa regiony:
 *   DTCM jest podpięty prosto do rdzenia: zero cykli oczekiwania i bez cache,
 *   idealny na stosy i zmienne jądra. Ale kontroler LCD (LTDC) i DMA1 go nie
 *   widzą — bufor ramki musi leżeć w SRAM1/2.
 *   SRAM1 jest za D-cache rdzenia. Po zapisie bufora trzeba go wypchnąć z cache
 *   (SCB_CleanDCache_by_Addr), inaczej DMA czyta stare dane.
 *   SRAM2 region MPU oznacza jako „bez cache” (bsp.c, mpu_init): procesor
 *   i DMA Ethernetu zawsze widzą to samo, bez ręcznego czyszczenia cache.
 */

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 1024K
    DTCM  (xrw) : ORIGIN = 0x20000000, LENGTH = 64K
    SRAM  (xrw) : ORIGIN = 0x20010000, LENGTH = 240K
    SRAM2 (xrw) : ORIGIN = 0x2004C000, LENGTH = 16K
    ITCM  (xrw) : ORIGIN = 0x00000000, LENGTH = 16K
}

REGION_ALIAS("REGION_TEXT", FLASH);
REGION_ALIAS("REGION_RAM",  DTCM);

_Min_Heap_Size   = 0x2000;   /*  8 KB na malloc */
_Main_Stack_Size = 0x1000;   /*  4 KB: przerwania + main() przed startem schedulera */

INCLUDE sections.ld

/* Zmienne z __attribute__((section(".sram"))). NOLOAD: Reset_Handler ich nie
 * zeruje — kod, który ich używa, sam je inicjalizuje. */
SECTIONS
{
    .sram (NOLOAD) :
    {
        . = ALIGN(32);
        *(.sram)
        *(.sram*)
        . = ALIGN(32);
    } > SRAM

    /* Zmienne z __attribute__((section(".nocache"))). Cały SRAM2 = jeden region
     * MPU, dlatego sekcja ma osobną pamięć i nie może jej przekroczyć. */
    .nocache (NOLOAD) :
    {
        . = ALIGN(32);
        *(.nocache)
        *(.nocache*)
    } > SRAM2
}
