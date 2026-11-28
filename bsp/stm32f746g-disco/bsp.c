/*
 * bsp.c — STM32F746G-DISCO, bez HAL-a, bezpośrednio na rejestrach (nazwy z CMSIS).
 *
 * Zasoby płytki (UM1907):
 *   HSE   25 MHz kwarc X2
 *   LD1   zielona dioda, PI1 (aktywna stanem wysokim)
 *   VCP   USART1: TX = PA9, RX = PB7 (AF7) → ST-Link → /dev/ttyACM0
 *   LCD   RK043FN48H 480×272, równoległe RGB przez LTDC (docs/03a)
 *   B1    niebieski przycisk USER, PI11 (wciśnięty = 1), przerwanie EXTI11
 *   TS    dotyk FT5336: I2C3 (SCL PH7, SDA PH8), INT PI13 → EXTI13
 *   SDRAM MT48LC4M32B2, 8 MB pod 0xC000_0000 (FMC)
 *   ETH   PHY LAN8742A przez RMII (PA1 PA2 PA7 PC1 PC4 PC5 PG11 PG13 PG14), docs/07
 */
#include <string.h>

#include "bsp.h"
#include "cmsis_device.h"

#define CONSOLE_BAUD 115200u

/* Zmienna CMSIS (zadeklarowana w system_stm32f7xx.h). Po resecie rdzeń działa na HSI 16 MHz. */
uint32_t SystemCoreClock = 16000000u;

static uint32_t apb2_clock_hz = 16000000u;

/*
 * SYSCLK = HSE / M * N / P = 25 MHz / 25 * 432 / 2 = 216 MHz
 * PLL48  = 25 MHz / 25 * 432 / 9 = 48 MHz (USB, SDMMC — na później)
 * AHB 216 MHz, APB1 = /4 = 54 MHz, APB2 = /2 = 108 MHz
 *
 * 216 MHz wymaga trybu over-drive regulatora i 7 cykli oczekiwania flasha (RM0385, tab. 7).
 */
static void clock_init(void)
{
    RCC->APB1ENR |= RCC_APB1ENR_PWREN;
    (void)RCC->APB1ENR;                                  /* odczyt = opóźnienie po włączeniu zegara */
    PWR->CR1 |= PWR_CR1_VOS;                             /* skala napięcia 1 (najwyższa wydajność) */

    RCC->CR |= RCC_CR_HSEON;
    while (!(RCC->CR & RCC_CR_HSERDY)) { }

    RCC->PLLCFGR = (RCC->PLLCFGR & ~(RCC_PLLCFGR_PLLM | RCC_PLLCFGR_PLLN | RCC_PLLCFGR_PLLP |
                                     RCC_PLLCFGR_PLLSRC | RCC_PLLCFGR_PLLQ))
                 | (25u  << RCC_PLLCFGR_PLLM_Pos)
                 | (432u << RCC_PLLCFGR_PLLN_Pos)
                 | (0u   << RCC_PLLCFGR_PLLP_Pos)       /* 0 oznacza P = 2 */
                 | (9u   << RCC_PLLCFGR_PLLQ_Pos)
                 | RCC_PLLCFGR_PLLSRC_HSE;
    RCC->CR |= RCC_CR_PLLON;

    PWR->CR1 |= PWR_CR1_ODEN;
    while (!(PWR->CSR1 & PWR_CSR1_ODRDY)) { }
    PWR->CR1 |= PWR_CR1_ODSWEN;
    while (!(PWR->CSR1 & PWR_CSR1_ODSWRDY)) { }

    while (!(RCC->CR & RCC_CR_PLLRDY)) { }

    FLASH->ACR = FLASH_ACR_LATENCY_7WS | FLASH_ACR_PRFTEN | FLASH_ACR_ARTEN;
    while ((FLASH->ACR & FLASH_ACR_LATENCY) != FLASH_ACR_LATENCY_7WS) { }

    RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2))
              | RCC_CFGR_HPRE_DIV1 | RCC_CFGR_PPRE1_DIV4 | RCC_CFGR_PPRE2_DIV2;

    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) { }

    SystemCoreClock = 216000000u;
    apb2_clock_hz   = 108000000u;
}

/*
 * MPU (Memory Protection Unit) — tu nie do ochrony, tylko do zmiany atrybutów
 * pamięci. Przy nakładaniu się regionów wygrywa ten o wyższym numerze:
 *
 *   region 0: SDRAM 0xC000_0000, 8 MB — zwykła pamięć (Normal) Z cache
 *             (write-back). W domyślnej mapie Cortex-M7 to „pamięć urządzenia”:
 *             bez cache i bez dostępów niewyrównanych — memcpy/memset by się
 *             wywróciły (UsageFault, docs/06). Z cache sterta LVGL w SDRAM
 *             jest kilka razy szybsza (docs/08).
 *   region 2: początek SDRAM, 256 KB — bufor ramki BEZ cache: czyta go LTDC,
 *             pisze DMA2D, więc procesor musi zawsze widzieć to samo co one.
 *   region 1: SRAM2 0x2004_C000, 16 KB, bez cache (docs/07): deskryptory
 *             i bufory Ethernetu. DMA zapisuje tam ramki i znaczniki „gotowe”,
 *             a procesor musi je widzieć od razu — bez SCB_InvalidateDCache
 *             przed każdym odczytem i SCB_CleanDCache po każdym zapisie.
 *
 * Wołać przed włączeniem D-cache: wtedy w cache nie ma jeszcze nic z tych obszarów.
 */
#define SDRAM_BASE   0xC0000000u      /* SRAM2_BASE (0x2004_C000) jest w stm32f746xx.h */

static void mpu_init(void)
{
    ARM_MPU_Disable();
    ARM_MPU_SetRegion(ARM_MPU_RBAR(0u, SDRAM_BASE),
                      ARM_MPU_RASR(1u,                 /* XN: z SDRAM nie wykonujemy kodu */
                                   ARM_MPU_AP_FULL,    /* odczyt i zapis */
                                   1u, 0u, 1u, 1u,     /* TEX=1, S=0, C=1, B=1: Normal, write-back */
                                   0u,                 /* wszystkie podregiony włączone */
                                   ARM_MPU_REGION_SIZE_8MB));
    ARM_MPU_SetRegion(ARM_MPU_RBAR(2u, SDRAM_BASE),
                      ARM_MPU_RASR(1u, ARM_MPU_AP_FULL,
                                   1u, 0u, 0u, 0u,     /* TEX=1, C=0, B=0: Normal, bez cache */
                                   0u, ARM_MPU_REGION_SIZE_256KB));
    ARM_MPU_SetRegion(ARM_MPU_RBAR(1u, SRAM2_BASE),    /* adres musi być wielokrotnością rozmiaru */
                      ARM_MPU_RASR(1u, ARM_MPU_AP_FULL, 1u, 0u, 0u, 0u, 0u,
                                   ARM_MPU_REGION_SIZE_16KB));
    ARM_MPU_Enable(MPU_CTRL_PRIVDEFENA_Msk);           /* poza regionami: mapa domyślna */
}

/* Cache L1 rdzenia M7. Bez nich kod z flasha przy 216 MHz jest kilka razy wolniejszy.
 * D-cache wymaga uwagi przy DMA (docs/03a, docs/06, docs/07). */
static void cache_init(void)
{
    SCB_EnableICache();
    SCB_EnableDCache();
}

static void gpio_set_af(GPIO_TypeDef *port, uint32_t pin, uint32_t af)
{
    port->MODER   = (port->MODER & ~(3u << (pin * 2))) | (2u << (pin * 2));   /* tryb alternatywny */
    port->OSPEEDR |= (2u << (pin * 2));                                        /* szybkie zbocza */
    port->AFR[pin / 8] = (port->AFR[pin / 8] & ~(0xFu << ((pin % 8) * 4))) | (af << ((pin % 8) * 4));
}

static void gpio_set_af_mask(GPIO_TypeDef *port, uint32_t pins, uint32_t af)
{
    for (uint32_t pin = 0; pin < 16; pin++)
        if (pins & (1u << pin))
            gpio_set_af(port, pin, af);
}

static void gpio_set_output(GPIO_TypeDef *port, uint32_t pin)
{
    port->BSRR  = 1u << (pin + 16);                                            /* najpierw stan niski */
    port->MODER = (port->MODER & ~(3u << (pin * 2))) | (1u << (pin * 2));
}

static void led_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOIEN;
    (void)RCC->AHB1ENR;
    GPIOI->MODER = (GPIOI->MODER & ~(3u << (1 * 2))) | (1u << (1 * 2));       /* PI1 wyjście */
    GPIOI->BSRR  = 1u << (1 + 16);                                             /* zgaszona */
}

static void console_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOBEN;
    RCC->APB2ENR |= RCC_APB2ENR_USART1EN;                /* zegar USART1 = PCLK2 (domyślnie) */
    (void)RCC->APB2ENR;

    gpio_set_af(GPIOA, 9, 7);                            /* PA9 = USART1_TX */
    gpio_set_af(GPIOB, 7, 7);                            /* PB7 = USART1_RX */

    USART1->CR1 = 0;
    USART1->BRR = (apb2_clock_hz + CONSOLE_BAUD / 2) / CONSOLE_BAUD;   /* oversampling 16 */
    USART1->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_UE;
}

/* Po resecie piny są wejściami: podświetlenie (PK3) „wisi” i się zapala, a panel
 * bez sygnału świeci na biało. Pierwsza rzecz po starcie: zgaś je (docs/08).
 * Zapali je dopiero GUI, gdy narysuje ekran startowy. */
static void lcd_dark(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOIEN | RCC_AHB1ENR_GPIOKEN;
    (void)RCC->AHB1ENR;
    gpio_set_output(GPIOK, 3);          /* LCD_BL_CTRL = 0: podświetlenie wył. */
    gpio_set_output(GPIOI, 12);         /* LCD_DISP = 0: panel wył. */
}

void bsp_init(void)
{
    lcd_dark();                         /* przed zegarem: kilka µs po resecie */

    /* Zegar rdzenia ma działać także w WFI (zadanie idle). Bez tego w uśpieniu
     * staje licznik cykli DWT->CYCCNT, którym jądro mierzy czas zadań: idle
     * „nie zużywa” prawie nic, a gui i reszta pokazują razem ~99% CPU (docs/04,
     * rozdz. 7). OpenOCD ustawia ten bit przy każdym podłączeniu, a kasuje go
     * dopiero odłączenie zasilania — bez tej linii pomiar zależałby od tego, czy
     * od włączenia płytki był podłączony debugger. Koszt: w WFI rdzeń dostaje
     * zegar, więc pobiera trochę więcej prądu (dla płytki na USB bez znaczenia). */
    DBGMCU->CR |= DBGMCU_CR_DBG_SLEEP;

    clock_init();
    mpu_init();
    cache_init();
    led_init();
    console_init();
}

const char *bsp_board_name(void) { return "STM32F746G-DISCO"; }
uint32_t bsp_core_clock_hz(void) { return SystemCoreClock; }

void bsp_led_set(bool on)
{
    GPIOI->BSRR = on ? (1u << 1) : (1u << (1 + 16));     /* BSRR: atomowe ustawienie/kasowanie */
}

void bsp_led_toggle(void)
{
    bsp_led_set(!(GPIOI->ODR & (1u << 1)));
}

void bsp_console_putc(char c)
{
    while (!(USART1->ISR & USART_ISR_TXE)) { }
    USART1->TDR = (uint8_t)c;
}

void bsp_console_write(const char *buf, size_t len)
{
    for (size_t i = 0; i < len; i++)
        bsp_console_putc(buf[i]);
}

/* ---- Wysyłanie UART przez DMA (docs/06) ---------------------------------- */

/* USART1_TX = DMA2, strumień 7, kanał 4 (RM0385, tab. 28 „DMA2 request mapping”). */
#define CONSOLE_TX_DMA        DMA2_Stream7
#define CONSOLE_TX_DMA_CH     4u
#define CONSOLE_TX_DMA_FLAGS  (DMA_HIFCR_CTCIF7 | DMA_HIFCR_CHTIF7 | DMA_HIFCR_CTEIF7 \
                               | DMA_HIFCR_CDMEIF7 | DMA_HIFCR_CFEIF7)

__attribute__((weak)) void bsp_console_tx_done_callback(void)
{
}

void bsp_console_tx_dma_init(uint32_t nvic_prio)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_DMA2EN;
    (void)RCC->AHB1ENR;

    CONSOLE_TX_DMA->CR = 0;
    while (CONSOLE_TX_DMA->CR & DMA_SxCR_EN) { }
    CONSOLE_TX_DMA->PAR = (uint32_t)&USART1->TDR;       /* cel: rejestr nadawczy UART */
    CONSOLE_TX_DMA->CR  = (CONSOLE_TX_DMA_CH << DMA_SxCR_CHSEL_Pos)
                        | (1u << DMA_SxCR_DIR_Pos)      /* pamięć → układ peryferyjny */
                        | DMA_SxCR_MINC                 /* adres w pamięci rośnie, w UART stały */
                        | DMA_SxCR_TCIE | DMA_SxCR_TEIE;/* przerwanie: koniec i błąd */
    CONSOLE_TX_DMA->FCR = 0;                            /* tryb bezpośredni, bez FIFO */
    DMA2->HIFCR = CONSOLE_TX_DMA_FLAGS;

    USART1->CR3 |= USART_CR3_DMAT;      /* UART zgłasza DMA „TDR pusty, daj następny bajt” */

    NVIC_SetPriority(DMA2_Stream7_IRQn, nvic_prio);
    NVIC_EnableIRQ(DMA2_Stream7_IRQn);
}

void bsp_console_tx_dma_start(const void *buf, size_t len)
{
    /* DMA czyta z RAM-u, a świeżo zapisany bufor może jeszcze siedzieć w D-cache
     * (ten sam problem co z buforem ramki, docs/03a rozdz. 4). */
    SCB_CleanDCache_by_Addr((volatile void *)buf, (int32_t)len);

    DMA2->HIFCR = CONSOLE_TX_DMA_FLAGS;                 /* flagi z poprzedniego transferu */
    CONSOLE_TX_DMA->M0AR = (uint32_t)buf;
    CONSOLE_TX_DMA->NDTR = len;
    CONSOLE_TX_DMA->CR  |= DMA_SxCR_EN;                 /* start: od teraz pracuje sam */
}

void DMA2_Stream7_IRQHandler(void)
{
    if (DMA2->HISR & (DMA_HISR_TCIF7 | DMA_HISR_TEIF7))
    {
        DMA2->HIFCR = CONSOLE_TX_DMA_FLAGS;
        bsp_console_tx_done_callback();                 /* ostatni bajt jest w UART */
    }
}

/* ---- Przerwania: odbiór UART i przycisk (docs/05) ------------------------ */

static volatile uint32_t rx_overruns;

__attribute__((weak)) void bsp_console_rx_callback(uint8_t byte)
{
    (void)byte;
}

__attribute__((weak)) void bsp_button_callback(void)
{
}

void bsp_console_rx_irq_enable(uint32_t nvic_prio)
{
    NVIC_SetPriority(USART1_IRQn, nvic_prio);
    USART1->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NCF;
    USART1->CR1 |= USART_CR1_RXNEIE;     /* przerwanie przy RXNE (i przy overrun) */
    NVIC_EnableIRQ(USART1_IRQn);
}

/* Bajt przy 115200 przychodzi co ~87 µs. Przerwanie zabiera go od razu, więc
 * nic nie ginie — w przeciwieństwie do odpytywania co 1 ms w etapie 1. */
void USART1_IRQHandler(void)
{
    uint32_t isr = USART1->ISR;
    if (isr & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE))
    {
        if (isr & USART_ISR_ORE)
            rx_overruns++;
        USART1->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NCF;
    }
    if (isr & USART_ISR_RXNE)
        bsp_console_rx_callback((uint8_t)USART1->RDR);   /* odczyt RDR kasuje RXNE */
}

uint32_t bsp_console_rx_overruns(void)
{
    return rx_overruns;
}

bool bsp_button_irq_enable(uint32_t nvic_prio)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOIEN;
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    (void)RCC->APB2ENR;

    GPIOI->MODER &= ~(3u << (11 * 2));   /* PI11: wejście (na płytce jest rezystor w dół) */

    /* EXTI11 ← port I. SYSCFG->EXTICR[2] obsługuje linie 8–11, po 4 bity na linię. */
    SYSCFG->EXTICR[2] = (SYSCFG->EXTICR[2] & ~(0xFu << 12)) | (8u << 12);
    EXTI->RTSR |= 1u << 11;              /* zbocze narastające = naciśnięcie */
    EXTI->PR    = 1u << 11;              /* skasuj ewentualne stare zgłoszenie */
    EXTI->IMR  |= 1u << 11;

    NVIC_SetPriority(EXTI15_10_IRQn, nvic_prio);
    NVIC_EnableIRQ(EXTI15_10_IRQn);
    return true;
}

/* Linie EXTI 10–15 mają jeden wspólny wektor: przycisk (11) i dotyk (13). */
void EXTI15_10_IRQHandler(void)
{
    if (EXTI->PR & (1u << 11))
    {
        EXTI->PR = 1u << 11;             /* kasowanie: zapis jedynki */
        bsp_button_callback();
    }
    if (EXTI->PR & (1u << 13))
    {
        EXTI->PR = 1u << 13;
        bsp_touch_int_callback();
    }
}

bool bsp_button_pressed(void)
{
    return (GPIOI->IDR & (1u << 11)) != 0u;
}

/* ---- I2C3 na przerwaniach (dotyk FT5336), docs/06 rozdz. 6 ---------------- */

/*
 * Jedna transakcja „zapisz wlen bajtów, potem odczytaj rlen bajtów” prowadzona
 * w całości przez przerwania (I2C w F7, RM0385 rozdz. 30):
 *
 *   START+adres(W) → TXIS: kolejne bajty → TC: wszystko wysłane
 *   → powtórzony START+adres(R) → RXNE: kolejne bajty → automatyczny STOP → STOPF: koniec
 *
 * NACK (nikt nie odpowiada pod adresem) też kończy się STOP-em i wynikiem false.
 */
static struct {
    uint8_t        addr;
    const uint8_t *wbuf;
    uint8_t       *rbuf;
    uint32_t       wlen, rlen, wi, ri;
    volatile bool  busy;
    bool           ok;
} i2c;

__attribute__((weak)) void bsp_i2c_done_callback(bool ok)
{
    (void)ok;
}

__attribute__((weak)) void bsp_touch_int_callback(void)
{
}

bool bsp_i2c_available(void)
{
    return true;
}

void bsp_i2c_init(uint32_t nvic_prio)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOHEN;
    RCC->APB1ENR |= RCC_APB1ENR_I2C3EN;  /* zegar I2C3 = PCLK1 = 54 MHz (domyślny wybór) */
    (void)RCC->APB1ENR;

    /* PH7 = SCL, PH8 = SDA: AF4, wyjście otwarty dren (I2C tylko ściąga linię w dół). */
    for (uint32_t pin = 7; pin <= 8; pin++)
    {
        gpio_set_af(GPIOH, pin, 4);
        GPIOH->OTYPER |= 1u << pin;
        GPIOH->PUPDR = (GPIOH->PUPDR & ~(3u << (pin * 2))) | (1u << (pin * 2));
    }

    I2C3->CR1 = 0;
    /* 100 kHz przy 54 MHz: PRESC=9 → takt 185 ns; SCLL=28, SCLH=24 taktów;
     * SDADEL=2, SCLDEL=4 (czasy ustalenia danych). RM0385 rozdz. 30.4.9. */
    I2C3->TIMINGR = (9u << 28) | (4u << 20) | (2u << 16) | (23u << 8) | 27u;
    I2C3->CR1 = I2C_CR1_TXIE | I2C_CR1_RXIE | I2C_CR1_TCIE | I2C_CR1_STOPIE
              | I2C_CR1_NACKIE | I2C_CR1_ERRIE | I2C_CR1_PE;

    NVIC_SetPriority(I2C3_EV_IRQn, nvic_prio);
    NVIC_SetPriority(I2C3_ER_IRQn, nvic_prio);
    NVIC_EnableIRQ(I2C3_EV_IRQn);
    NVIC_EnableIRQ(I2C3_ER_IRQn);

    /* INT z kontrolera dotyku: PI13 → EXTI13, oba zbocza (interesuje nas każda zmiana). */
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOIEN;
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    (void)RCC->APB2ENR;
    GPIOI->MODER &= ~(3u << (13 * 2));
    SYSCFG->EXTICR[3] = (SYSCFG->EXTICR[3] & ~(0xFu << 4)) | (8u << 4);   /* linia 13 ← port I */
    EXTI->RTSR |= 1u << 13;
    EXTI->FTSR |= 1u << 13;
    EXTI->PR    = 1u << 13;
    EXTI->IMR  |= 1u << 13;
    NVIC_SetPriority(EXTI15_10_IRQn, nvic_prio);
    NVIC_EnableIRQ(EXTI15_10_IRQn);
}

static void i2c_start_cr2(bool read, uint32_t nbytes, bool autoend)
{
    I2C3->CR2 = ((uint32_t)i2c.addr << 1)              /* adres 7-bitowy w bitach 7:1 */
              | (read ? I2C_CR2_RD_WRN : 0u)
              | (nbytes << I2C_CR2_NBYTES_Pos)
              | (autoend ? I2C_CR2_AUTOEND : 0u)       /* STOP sam po ostatnim bajcie */
              | I2C_CR2_START;
}

void bsp_i2c_start(uint8_t addr, const uint8_t *w, uint32_t wlen, uint8_t *r, uint32_t rlen)
{
    i2c.addr = addr;
    i2c.wbuf = w;
    i2c.rbuf = r;
    i2c.wlen = wlen;
    i2c.rlen = rlen;
    i2c.wi = i2c.ri = 0;
    i2c.ok = true;
    i2c.busy = true;
    if (wlen > 0u)
        i2c_start_cr2(false, wlen, rlen == 0u);
    else
        i2c_start_cr2(true, rlen, true);
}

bool bsp_i2c_busy(void)
{
    return i2c.busy;
}

void I2C3_EV_IRQHandler(void)
{
    uint32_t isr = I2C3->ISR;

    if (isr & I2C_ISR_NACKF)
    {
        I2C3->ICR = I2C_ICR_NACKCF;      /* urządzenie nie potwierdziło — sprzęt wyśle STOP */
        i2c.ok = false;
    }
    if (isr & I2C_ISR_TXIS)
        I2C3->TXDR = i2c.wbuf[i2c.wi++];
    if (isr & I2C_ISR_RXNE)
    {
        uint8_t b = (uint8_t)I2C3->RXDR;
        if (i2c.ri < i2c.rlen)
            i2c.rbuf[i2c.ri++] = b;
    }
    if (isr & I2C_ISR_TC)
        i2c_start_cr2(true, i2c.rlen, true);   /* zapis skończony → powtórzony START, odczyt */
    if (isr & I2C_ISR_STOPF)
    {
        I2C3->ICR = I2C_ICR_STOPCF;
        i2c.busy = false;
        bsp_i2c_done_callback(i2c.ok && i2c.ri == i2c.rlen);
    }
}

void I2C3_ER_IRQHandler(void)
{
    I2C3->ICR = I2C_ICR_BERRCF | I2C_ICR_ARLOCF;   /* błąd magistrali / utrata arbitrażu */
    i2c.ok = false;
    I2C3->CR1 &= ~I2C_CR1_PE;            /* reset układu I2C: PE=0, potem 1 */
    I2C3->CR1 |= I2C_CR1_PE;
    i2c.busy = false;
    bsp_i2c_done_callback(false);
}

bool bsp_touch_int_active(void)
{
    return !(GPIOI->IDR & (1u << 13));   /* FT5336 ściąga INT w dół, gdy ma dane */
}

int bsp_console_getc(void)
{
    uint32_t isr = USART1->ISR;
    if (isr & USART_ISR_ORE)
        USART1->ICR = USART_ICR_ORECF;                   /* overrun: bajt zginął, czyścimy flagę */
    if (!(isr & USART_ISR_RXNE))
        return -1;
    return (int)(USART1->RDR & 0xFFu);
}

/* ---- SDRAM: MT48LC4M32B2 przez FMC (docs/06, rozdz. 3) ------------------- */

/* Kość ma 32-bitową szynę, ale na płytce podłączono 16 bitów → widać 8 MB:
 * 4 banki × 4096 wierszy × 256 kolumn × 2 bajty. FMC bank 5 (SDRAM 1) → 0xC000_0000. */
#define SDRAM_NOCACHE (256u * 1024u)  /* początek SDRAM bez cache: bufor ramki (mpu_init) */
#define SDRAM_SIZE   (8u * 1024u * 1024u)

/* Pin FMC: funkcja AF12, najwyższa szybkość zboczy (SDCLK = 108 MHz), podciąganie w górę. */
static void gpio_set_fmc(GPIO_TypeDef *port, uint32_t pins)
{
    for (uint32_t pin = 0; pin < 16; pin++)
    {
        if (!(pins & (1u << pin)))
            continue;
        gpio_set_af(port, pin, 12);
        port->OSPEEDR |= 3u << (pin * 2);
        port->PUPDR = (port->PUPDR & ~(3u << (pin * 2))) | (1u << (pin * 2));
    }
}

static void sdram_command(uint32_t mode, uint32_t refresh_count, uint32_t mode_reg)
{
    while (FMC_Bank5_6->SDSR & FMC_SDSR_BUSY) { }
    FMC_Bank5_6->SDCMR = mode                       /* MODE: rodzaj komendy */
                       | (1u << 4)                  /* CTB1: dla banku SDRAM 1 */
                       | ((refresh_count - 1u) << 5)
                       | (mode_reg << 9);
    while (FMC_Bank5_6->SDSR & FMC_SDSR_BUSY) { }
}

static bool sdram_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOCEN | RCC_AHB1ENR_GPIODEN | RCC_AHB1ENR_GPIOEEN
                  | RCC_AHB1ENR_GPIOFEN | RCC_AHB1ENR_GPIOGEN | RCC_AHB1ENR_GPIOHEN;
    RCC->AHB3ENR |= RCC_AHB3ENR_FMCEN;
    (void)RCC->AHB3ENR;

    /* 39 linii: 16 danych, 12 adresu, 2 banku, sterujące (UM1907; ST BSP). */
    gpio_set_fmc(GPIOC, 1u << 3);                                   /* SDCKE0 */
    gpio_set_fmc(GPIOD, (1u << 0) | (1u << 1) | (1u << 8) | (1u << 9) | (1u << 10)
                      | (1u << 14) | (1u << 15));                   /* D2 D3 D13 D14 D15 D0 D1 */
    gpio_set_fmc(GPIOE, (1u << 0) | (1u << 1) | 0xFF80u);           /* NBL0 NBL1, D4–D12 (PE7–15) */
    gpio_set_fmc(GPIOF, 0x003Fu | 0xF800u);                         /* A0–A5, SDNRAS, A6–A9 */
    gpio_set_fmc(GPIOG, (1u << 0) | (1u << 1) | (1u << 4) | (1u << 5) | (1u << 8)
                      | (1u << 15));                                /* A10 A11 BA0 BA1 SDCLK SDNCAS */
    gpio_set_fmc(GPIOH, (1u << 3) | (1u << 5));                     /* SDNE0 SDNWE */

    /* SDCR1: 8 bitów kolumny, 12 wiersza, szyna 16 bitów, 4 banki, CAS 2,
     * SDCLK = HCLK/2 = 108 MHz, odczyty seryjne. Wartości jak w BSP od ST. */
    FMC_Bank5_6->SDCR[0] = (0u << 0)        /* NC: 8 bitów kolumny */
                         | (1u << 2)        /* NR: 12 bitów wiersza */
                         | (1u << 4)        /* MWID: 16 bitów */
                         | (1u << 6)        /* NB: 4 banki */
                         | (2u << 7)        /* CAS: 2 takty */
                         | (2u << 10)       /* SDCLK: HCLK / 2 */
                         | (1u << 12);      /* RBURST */
    /* SDTR1: czasy w taktach SDCLK minus 1 (9,26 ns na takt). */
    FMC_Bank5_6->SDTR[0] = (1u << 0)        /* TMRD = 2: load mode → aktywacja */
                         | (6u << 4)        /* TXSR = 7: wyjście z self-refresh */
                         | (3u << 8)        /* TRAS = 4: minimalny czas self-refresh */
                         | (6u << 12)       /* TRC  = 7: odstęp między aktywacjami wierszy */
                         | (1u << 16)       /* TWR  = 2: odzyskanie po zapisie */
                         | (1u << 20)       /* TRP  = 2: precharge */
                         | (1u << 24);      /* TRCD = 2: aktywacja → odczyt/zapis */

    /* Sekwencja startowa z noty kości: zegar, 100 µs, precharge, 8× odświeżanie,
     * zapis rejestru trybu (burst 1, CAS 2, zapis pojedynczy = 0x220). */
    sdram_command(1u, 1u, 0u);              /* clock configuration enable */
    for (volatile uint32_t i = 0; i < 216u * 200u; i++) { }   /* > 100 µs */
    sdram_command(2u, 1u, 0u);              /* PALL: precharge all */
    sdram_command(3u, 8u, 0u);              /* auto-refresh × 8 */
    sdram_command(4u, 1u, 0x220u);          /* load mode register */

    /* Odświeżanie: każdy z 4096 wierszy co 64 ms → co 15,6 µs; ST używa 1539
     * taktów (zapas). Bez tego dane gubią się po kilkudziesięciu ms. */
    FMC_Bank5_6->SDRTR = 1539u << 1;

    /* Szybki test: początek, koniec i kilka adresów (wykrywa złe linie adresowe). */
    volatile uint32_t *m = (volatile uint32_t *)SDRAM_BASE;
    for (uint32_t off = 1; off < SDRAM_SIZE / 4u; off <<= 1)
        m[off] = off ^ 0xA5A5A5A5u;
    m[0] = 0x12345678u;
    /* Większość SDRAM jest za D-cache (mpu_init): bez tego czytalibyśmy z cache
     * to, co przed chwilą zapisaliśmy, a nie z kości. Wypchnij i zapomnij. */
    SCB_CleanInvalidateDCache();
    for (uint32_t off = 1; off < SDRAM_SIZE / 4u; off <<= 1)
        if (m[off] != (off ^ 0xA5A5A5A5u))
            return false;
    return m[0] == 0x12345678u;
}

/* ---- Wyświetlacz: LTDC + RK043FN48H, bufor RGB565 w SDRAM ---------------- */

#define LCD_WIDTH   480u
#define LCD_HEIGHT  272u

/* Czasy synchronizacji panelu RK043FN48H (w pikselach / liniach), te same,
 * których używa BSP od ST (rk043fn48h.h). Ramka ma więc 41+13+480+32 = 566
 * pikseli na linię i 10+2+272+2 = 286 linii. */
#define LCD_HSYNC   41u
#define LCD_HBP     13u
#define LCD_HFP     32u
#define LCD_VSYNC   10u
#define LCD_VBP      2u
#define LCD_VFP      2u

/* RGB565: 2 bajty na piksel, 65 536 kolorów, bez palety. 480 × 272 × 2 = 261 120 B
 * — do SRAM1 by się nie zmieściło, w 8 MB SDRAM to drobiazg. */
#define LTDC_PF_RGB565  2u

static uint16_t *const lcd_fb = (uint16_t *)SDRAM_BASE;
static bool sdram_ok;

static void lcd_gpio_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOEEN | RCC_AHB1ENR_GPIOGEN | RCC_AHB1ENR_GPIOIEN
                  | RCC_AHB1ENR_GPIOJEN | RCC_AHB1ENR_GPIOKEN;
    (void)RCC->AHB1ENR;

    /* 24 linie danych + HSYNC, VSYNC, DE, CLK (UM1907, schemat; ST BSP). */
    gpio_set_af(GPIOE, 4, 14);                                     /* B0 */
    gpio_set_af(GPIOG, 12, 9);                                     /* B4 — jedyny pin LTDC na AF9 */
    gpio_set_af_mask(GPIOI, (1u << 9) | (1u << 10) | (1u << 14) | (1u << 15), 14);
                                                                   /* VSYNC, HSYNC, CLK, R0 */
    gpio_set_af_mask(GPIOJ, 0xEFFFu, 14);                          /* PJ0–11, PJ13–15: R1–R7, G0–G4, B1–B3 */
    gpio_set_af_mask(GPIOK, 0x00F7u, 14);                          /* PK0–2, PK4–7: G5–G7, B5–B7, DE */

    gpio_set_output(GPIOI, 12);                                    /* LCD_DISP: panel wyłączony */
    gpio_set_output(GPIOK, 3);                                     /* LCD_BL_CTRL: podświetlenie zgaszone */
}

/* Zegar piksela z PLLSAI: wejście 1 MHz (HSE / PLLM, wspólne z głównym PLL)
 * × N=192 = 192 MHz / R=5 = 38,4 MHz / PLLSAIDIVR=4 = 9,6 MHz.
 * Panel chce ok. 9 MHz: 566 × 286 × 60 Hz ≈ 9,7 MHz. */
static void lcd_clock_init(void)
{
    RCC->PLLSAICFGR = (RCC->PLLSAICFGR & ~(RCC_PLLSAICFGR_PLLSAIN | RCC_PLLSAICFGR_PLLSAIR))
                    | (192u << RCC_PLLSAICFGR_PLLSAIN_Pos)
                    | (5u   << RCC_PLLSAICFGR_PLLSAIR_Pos);
    RCC->DCKCFGR1 = (RCC->DCKCFGR1 & ~RCC_DCKCFGR1_PLLSAIDIVR)
                  | (1u << RCC_DCKCFGR1_PLLSAIDIVR_Pos);            /* 01 = dzielnik 4 */
    RCC->CR |= RCC_CR_PLLSAION;
    while (!(RCC->CR & RCC_CR_PLLSAIRDY)) { }

    RCC->APB2ENR |= RCC_APB2ENR_LTDCEN;
    (void)RCC->APB2ENR;
}

bool bsp_display_init(bsp_display_t *disp)
{
    sdram_ok = sdram_init();
    if (!sdram_ok)
        return false;                   /* bez SDRAM nie ma gdzie trzymać obrazu */

    lcd_gpio_init();
    lcd_clock_init();

    /* Rejestry czasu LTDC są „skumulowane”: każdy to suma poprzednich minus 1
     * (RM0385, rozdz. 18.7). Górne pole = poziomo (piksele), dolne = pionowo (linie). */
    LTDC->SSCR = ((LCD_HSYNC - 1u) << 16) | (LCD_VSYNC - 1u);
    LTDC->BPCR = ((LCD_HSYNC + LCD_HBP - 1u) << 16) | (LCD_VSYNC + LCD_VBP - 1u);
    LTDC->AWCR = ((LCD_HSYNC + LCD_HBP + LCD_WIDTH - 1u) << 16)
               | (LCD_VSYNC + LCD_VBP + LCD_HEIGHT - 1u);
    LTDC->TWCR = ((LCD_HSYNC + LCD_HBP + LCD_WIDTH + LCD_HFP - 1u) << 16)
               | (LCD_VSYNC + LCD_VBP + LCD_HEIGHT + LCD_VFP - 1u);
    LTDC->GCR  = 0;                     /* HSYNC, VSYNC, DE aktywne stanem niskim, zegar nieodwrócony */
    LTDC->BCCR = 0;                     /* tło pod warstwami: czarne */
    LTDC->GCR |= LTDC_GCR_LTDCEN;

    for (uint32_t i = 0; i < LCD_WIDTH * LCD_HEIGHT; i++)
        lcd_fb[i] = 0;                  /* czarny ekran (DMA2D włączy się później) */

    /* Warstwa 1 na cały ekran. Okno liczy się od końca back porch (BPCR) + 1. */
    LTDC_Layer1->WHPCR  = ((LCD_HSYNC + LCD_HBP + LCD_WIDTH - 1u) << 16) | (LCD_HSYNC + LCD_HBP);
    LTDC_Layer1->WVPCR  = ((LCD_VSYNC + LCD_VBP + LCD_HEIGHT - 1u) << 16) | (LCD_VSYNC + LCD_VBP);
    LTDC_Layer1->PFCR   = LTDC_PF_RGB565;
    LTDC_Layer1->CACR   = 255;          /* stała przezroczystość: nieprzezroczysta */
    LTDC_Layer1->DCCR   = 0;
    LTDC_Layer1->BFCR   = (4u << 8) | 5u;               /* mieszanie: tylko stała alfa */
    LTDC_Layer1->CFBAR  = (uint32_t)lcd_fb;
    LTDC_Layer1->CFBLR  = ((LCD_WIDTH * 2u) << 16) | (LCD_WIDTH * 2u + 3u);  /* odstęp | długość + 3 (F7), w bajtach */
    LTDC_Layer1->CFBLNR = LCD_HEIGHT;
    LTDC_Layer1->CR     = LTDC_LxCR_LEN;
    LTDC->SRCR = LTDC_SRCR_IMR;         /* rejestry warstwy są buforowane: przeładuj od razu */

    GPIOI->BSRR = 1u << 12;             /* LCD_DISP = 1: panel włączony */
    /* Podświetlenie zostaje zgaszone: zapali je bsp_display_backlight(true), gdy
     * na ekranie będzie coś gotowego (ekran startowy GUI, docs/08). */

    disp->fb     = lcd_fb;
    disp->width  = LCD_WIDTH;
    disp->height = LCD_HEIGHT;
    return true;
}

void bsp_display_flush(const void *addr, size_t len)
{
    /* Bufor ramki (początek SDRAM) i SRAM2 są niekeszowalne (mpu_init): wystarczy
     * bariera, żeby zapisy procesora doszły do pamięci, zanim DMA2D/LTDC je
     * przeczyta. Reszta (SRAM1, dalsza SDRAM) jest za D-cache — tam trzeba
     * wypchnąć zmienione linie cache do pamięci (clean). */
    uint32_t a = (uint32_t)addr;
    bool uncached = (a >= SDRAM_BASE && a < SDRAM_BASE + SDRAM_NOCACHE)
                 || (a >= SRAM2_BASE && a < SRAM2_BASE + 16u * 1024u);
    if (!uncached && len > 0u)
        SCB_CleanDCache_by_Addr((volatile void *)addr, (int32_t)len);   /* zawiera DSB */
    else
        __DSB();
}

void bsp_display_backlight(bool on)
{
    /* LCD_BL_CTRL (PK3) włącza przetwornicę podświetlenia: tylko wł./wył.
     * (na tej płytce pin nie ma wyjścia timera, więc bez płynnej jasności). */
    GPIOK->BSRR = on ? (1u << 3) : (1u << (3 + 16));
}

void *bsp_ext_ram(size_t *size)
{
    /* Wolna część SDRAM: za obszarem bez cache, w którym jest bufor ramki.
     * Ta część jest za D-cache — dla procesora szybka, ale przed użyciem przez
     * DMA2D/LTDC trzeba ją wypchnąć z cache (bsp_display_flush). */
    _Static_assert(LCD_WIDTH * LCD_HEIGHT * 2u <= SDRAM_NOCACHE, "bufor ramki musi być w obszarze bez cache");
    const uint32_t used = SDRAM_NOCACHE;
    if (!sdram_ok)
    {
        *size = 0;
        return NULL;
    }
    *size = SDRAM_SIZE - used;
    return (void *)(SDRAM_BASE + used);
}

/* ---- DMA2D (Chrom-ART): sprzętowe wypełnianie i kopiowanie prostokątów ----- */

#define DMA2D_MODE_M2M  (0u << 16)
#define DMA2D_MODE_R2M  (3u << 16)
#define DMA2D_CM_RGB565 2u
#define DMA2D_FLAGS     (DMA2D_IFCR_CTCIF | DMA2D_IFCR_CTEIF | DMA2D_IFCR_CCEIF)

__attribute__((weak)) void bsp_gfx_done_callback(void)
{
}

bool bsp_gfx_available(void)
{
    return true;
}

void bsp_gfx_init(uint32_t nvic_prio)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_DMA2DEN;
    (void)RCC->AHB1ENR;
    DMA2D->IFCR = DMA2D_FLAGS;
    NVIC_SetPriority(DMA2D_IRQn, nvic_prio);
    NVIC_EnableIRQ(DMA2D_IRQn);
}

void bsp_gfx_fill_start(uint16_t *dst, uint16_t w, uint16_t h, uint16_t stride, uint16_t color)
{
    DMA2D->IFCR    = DMA2D_FLAGS;
    DMA2D->OPFCCR  = DMA2D_CM_RGB565;
    DMA2D->OCOLR   = color;
    DMA2D->OMAR    = (uint32_t)dst;
    DMA2D->OOR     = (uint32_t)(stride - w);            /* pikseli do pominięcia na końcu linii */
    DMA2D->NLR     = ((uint32_t)w << 16) | h;
    DMA2D->CR      = DMA2D_MODE_R2M | DMA2D_CR_TCIE | DMA2D_CR_TEIE | DMA2D_CR_CEIE | DMA2D_CR_START;
}

void bsp_gfx_copy_start(uint16_t *dst, uint16_t dst_stride, const uint16_t *src, uint16_t src_stride,
                        uint16_t w, uint16_t h)
{
    DMA2D->IFCR    = DMA2D_FLAGS;
    DMA2D->FGPFCCR = DMA2D_CM_RGB565;
    DMA2D->FGMAR   = (uint32_t)src;
    DMA2D->FGOR    = (uint32_t)(src_stride - w);         /* pikseli do pominięcia na końcu linii źródła */
    DMA2D->OPFCCR  = DMA2D_CM_RGB565;
    DMA2D->OMAR    = (uint32_t)dst;
    DMA2D->OOR     = (uint32_t)(dst_stride - w);
    DMA2D->NLR     = ((uint32_t)w << 16) | h;
    DMA2D->CR      = DMA2D_MODE_M2M | DMA2D_CR_TCIE | DMA2D_CR_TEIE | DMA2D_CR_CEIE | DMA2D_CR_START;
}

bool bsp_gfx_busy(void)
{
    return (DMA2D->CR & DMA2D_CR_START) != 0u;           /* sprzęt kasuje START po zakończeniu */
}

void DMA2D_IRQHandler(void)
{
    uint32_t isr = DMA2D->ISR;
    if (isr & (DMA2D_ISR_TCIF | DMA2D_ISR_TEIF | DMA2D_ISR_CEIF))
    {
        DMA2D->IFCR = DMA2D_FLAGS;
        bsp_gfx_done_callback();
    }
}

/* ---- Ethernet: MAC + DMA + PHY LAN8742A (docs/07) -------------------------- */

/*
 * Kto co robi (RM0385 rozdz. 38):
 *
 *   PHY (LAN8742A, osobny układ obok gniazda RJ45) — warstwa fizyczna: zamienia
 *       bity na sygnały w kablu, negocjuje z drugą stroną prędkość (10/100 Mbit/s)
 *       i dupleks. Z mikrokontrolerem łączą go dwie magistrale:
 *         RMII — dane ramek: 2 bity naraz w każdą stronę, zegar 50 MHz od PHY,
 *         MDIO — wolna (2 MHz) magistrala do rejestrów konfiguracji PHY.
 *   MAC (w mikrokontrolerze) — składa bity w ramki, liczy i sprawdza CRC,
 *       odrzuca ramki zaadresowane do innych urządzeń.
 *   DMA (w mikrokontrolerze, własne, nie DMA1/DMA2) — przenosi ramki między
 *       MAC a RAM-em według listy deskryptorów.
 *
 * Deskryptor = „karteczka” opisująca jeden bufor: adres, rozmiar, stan i bit OWN
 * (kto teraz ma bufor: 1 = DMA, 0 = procesor). Deskryptory tworzą pierścień —
 * każdy wskazuje następny, ostatni wskazuje pierwszy:
 *
 *   odbiór:   procesor oddaje puste bufory (OWN=1) → DMA wpisuje ramkę, OWN=0
 *             → przerwanie → procesor kopiuje ramkę i znów ustawia OWN=1
 *   nadawanie: procesor wpisuje ramkę, OWN=1 → DMA wysyła, OWN=0 → przerwanie
 */

#define ETH_RX_BUFS      6u
#define ETH_TX_BUFS      4u
#define ETH_BUF_SIZE     1536u          /* > 1518 (najdłuższa ramka z CRC), wielokrotność 32 */

/* Deskryptor w formacie „normalnym” (4 słowa, DMABMR.EDE = 0), tryb łańcucha. */
typedef struct {
    volatile uint32_t status;           /* DES0: OWN, stan, długość odebranej ramki */
    volatile uint32_t ctrl;             /* DES1: rozmiar bufora, bity sterujące */
    volatile uint32_t buf;              /* DES2: adres bufora */
    volatile uint32_t next;             /* DES3: adres następnego deskryptora */
} eth_desc_t;

#define DESC_OWN         (1u << 31)     /* bufor należy do DMA */
/* nadawanie (TDES0) */
#define TDES0_IC         (1u << 30)     /* przerwanie po wysłaniu */
#define TDES0_LS         (1u << 29)     /* ostatni bufor ramki */
#define TDES0_FS         (1u << 28)     /* pierwszy bufor ramki */
#define TDES0_TCH        (1u << 20)     /* DES3 = adres następnego deskryptora */
/* odbiór (RDES0, RDES1) */
#define RDES0_FL_Pos     16u            /* długość ramki razem z 4 bajtami CRC */
#define RDES0_FL_Msk     (0x3FFFu << RDES0_FL_Pos)
#define RDES0_ES         (1u << 15)     /* jakiś błąd (CRC, za długa, kolizja…) */
#define RDES0_FS         (1u << 9)      /* pierwszy bufor ramki */
#define RDES0_LS         (1u << 8)      /* ostatni bufor ramki */
#define RDES1_RCH        (1u << 14)

/* W SRAM2 bez cache (mpu_init). 160 B deskryptorów + 15 KB buforów. */
static eth_desc_t eth_rx_desc[ETH_RX_BUFS] __attribute__((section(".nocache"), aligned(32)));
static eth_desc_t eth_tx_desc[ETH_TX_BUFS] __attribute__((section(".nocache"), aligned(32)));
static uint8_t eth_rx_buf[ETH_RX_BUFS][ETH_BUF_SIZE] __attribute__((section(".nocache"), aligned(32)));
static uint8_t eth_tx_buf[ETH_TX_BUFS][ETH_BUF_SIZE] __attribute__((section(".nocache"), aligned(32)));

static uint32_t eth_rx_idx, eth_tx_idx;  /* następny deskryptor do obejrzenia przez procesor */
static uint32_t eth_phy_addr;
static bsp_eth_link_t eth_link;
static bsp_eth_stats_t eth_st;

/* Rejestry PHY wspólne dla wszystkich układów (IEEE 802.3, rozdz. 22). */
#define PHY_BCR          0u             /* sterowanie */
#define PHY_BSR          1u             /* stan */
#define PHY_ID1          2u
#define PHY_ANAR         4u             /* co my oferujemy w autonegocjacji */
#define PHY_ANLPAR       5u             /* co oferuje druga strona kabla */
#define BCR_RESET        (1u << 15)
#define BCR_AN_ENABLE    (1u << 12)
#define BCR_AN_RESTART   (1u << 9)
#define BSR_AN_DONE      (1u << 5)
#define BSR_LINK         (1u << 2)
#define AN_100FD         (1u << 8)
#define AN_100HD         (1u << 7)
#define AN_10FD          (1u << 6)

__attribute__((weak)) void bsp_eth_rx_callback(void)
{
}

__attribute__((weak)) void bsp_eth_tx_callback(void)
{
}

/* Przybliżone opóźnienie przed startem schedulera (pętla ≥ 1 cykl na obrót). */
static void delay_ms(uint32_t ms)
{
    for (volatile uint32_t i = 0; i < ms * 216000u; i++) { }
}

/* Errata ES0290 (2.17.5): dwa szybkie zapisy do tego samego rejestru MAC/DMA
 * mogą się „zgubić”. Obejście jak w bibliotece ST: zapis, odczyt, przerwa, zapis. */
static void eth_reg_write(volatile uint32_t *reg, uint32_t val)
{
    *reg = val;
    (void)*reg;
    for (volatile uint32_t i = 0; i < 1000u; i++) { }
    *reg = val;
}

/* MDIO: adres PHY, numer rejestru, dzielnik zegara MDC (HCLK 216 MHz / 102 ≈ 2,1 MHz,
 * norma pozwala na 2,5 MHz) i bit „busy”, który sprzęt kasuje po transakcji (~30 µs). */
static bool mdio_wait(void)
{
    for (uint32_t i = 0; i < 100000u; i++)
        if (!(ETH->MACMIIAR & ETH_MACMIIAR_MB))
            return true;
    return false;
}

static int mdio_read(uint32_t phy, uint32_t reg)
{
    ETH->MACMIIAR = (phy << 11) | (reg << 6) | ETH_MACMIIAR_CR_Div102 | ETH_MACMIIAR_MB;
    if (!mdio_wait())
        return -1;
    return (int)(ETH->MACMIIDR & 0xFFFFu);
}

static bool mdio_write(uint32_t phy, uint32_t reg, uint16_t val)
{
    ETH->MACMIIDR = val;
    ETH->MACMIIAR = (phy << 11) | (reg << 6) | ETH_MACMIIAR_CR_Div102
                  | ETH_MACMIIAR_MW | ETH_MACMIIAR_MB;
    return mdio_wait();
}

static void eth_gpio_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOCEN | RCC_AHB1ENR_GPIOGEN;
    (void)RCC->AHB1ENR;

    /* RMII: wszystkie piny na AF11, najszybsze zbocza (sygnały 50 MHz). */
    static const struct { GPIO_TypeDef *port; uint8_t pin; } pins[] = {
        { GPIOA, 1 },                   /* REF_CLK: zegar 50 MHz z PHY */
        { GPIOA, 2 },                   /* MDIO */
        { GPIOA, 7 },                   /* CRS_DV: „odbieram ramkę” */
        { GPIOC, 1 },                   /* MDC: zegar MDIO */
        { GPIOC, 4 }, { GPIOC, 5 },     /* RXD0, RXD1 */
        { GPIOG, 11 },                  /* TX_EN */
        { GPIOG, 13 }, { GPIOG, 14 },   /* TXD0, TXD1 */
    };
    for (unsigned i = 0; i < sizeof pins / sizeof pins[0]; i++)
    {
        gpio_set_af(pins[i].port, pins[i].pin, 11);
        pins[i].port->OSPEEDR |= 3u << (pins[i].pin * 2);
    }
}

static void eth_desc_init(void)
{
    for (uint32_t i = 0; i < ETH_RX_BUFS; i++)
    {
        eth_rx_desc[i].ctrl   = RDES1_RCH | ETH_BUF_SIZE;
        eth_rx_desc[i].buf    = (uint32_t)eth_rx_buf[i];
        eth_rx_desc[i].next   = (uint32_t)&eth_rx_desc[(i + 1u) % ETH_RX_BUFS];
        eth_rx_desc[i].status = DESC_OWN;          /* pusty bufor czeka na ramkę */
    }
    for (uint32_t i = 0; i < ETH_TX_BUFS; i++)
    {
        eth_tx_desc[i].ctrl   = 0;
        eth_tx_desc[i].buf    = (uint32_t)eth_tx_buf[i];
        eth_tx_desc[i].next   = (uint32_t)&eth_tx_desc[(i + 1u) % ETH_TX_BUFS];
        eth_tx_desc[i].status = TDES0_TCH;         /* OWN = 0: wolny, należy do procesora */
    }
    eth_rx_idx = eth_tx_idx = 0;
    ETH->DMARDLAR = (uint32_t)&eth_rx_desc[0];
    ETH->DMATDLAR = (uint32_t)&eth_tx_desc[0];
}

void bsp_eth_default_mac(uint8_t mac[6])
{
    /* 96-bitowy numer seryjny układu (UID) → dwa skróty FNV-1a → 5 bajtów.
     * Pierwszy bajt 0x02: adres „lokalnie administrowany” (bit 1) i unicast
     * (bit 0 = 0) — nie udajemy adresu żadnego producenta. */
    const uint8_t *uid = (const uint8_t *)UID_BASE;
    uint32_t h1 = 2166136261u, h2 = 2166136261u ^ 0x5Au;
    for (int i = 0; i < 12; i++)
    {
        h1 = (h1 ^ uid[i]) * 16777619u;
        h2 = (h2 ^ uid[11 - i]) * 16777619u;
    }
    mac[0] = 0x02;
    mac[1] = (uint8_t)(h1 >> 24);
    mac[2] = (uint8_t)(h1 >> 16);
    mac[3] = (uint8_t)(h1 >> 8);
    mac[4] = (uint8_t)h1;
    mac[5] = (uint8_t)(h2 >> 24);
}

bool bsp_eth_init(const uint8_t mac[6], uint32_t nvic_prio)
{
    /* RMII zamiast MII wybiera się w SYSCFG, zanim ruszy zegar MAC. */
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    (void)RCC->APB2ENR;
    SYSCFG->PMC |= SYSCFG_PMC_MII_RMII_SEL;

    eth_gpio_init();
    RCC->AHB1ENR |= RCC_AHB1ENR_ETHMACEN | RCC_AHB1ENR_ETHMACTXEN | RCC_AHB1ENR_ETHMACRXEN;
    (void)RCC->AHB1ENR;
    RCC->AHB1RSTR |= RCC_AHB1RSTR_ETHMACRST;
    RCC->AHB1RSTR &= ~RCC_AHB1RSTR_ETHMACRST;

    /* Reset programowy MAC i DMA. Kończy się dopiero, gdy z PHY przychodzi zegar
     * REF_CLK — jeśli PHY nie działa, tu się dowiemy. */
    ETH->DMABMR |= ETH_DMABMR_SR;
    for (uint32_t t = 0; ETH->DMABMR & ETH_DMABMR_SR; t++)
        if (t > 10000000u)
            return false;

    /* Szukamy PHY: pod którym z 32 adresów MDIO coś odpowiada? (na tej płytce: 0).
     * Pusty adres czyta się jako 0xFFFF — linia MDIO ma rezystor w górę. */
    eth_phy_addr = 32u;
    for (uint32_t a = 0; a < 32u; a++)
    {
        int id = mdio_read(a, PHY_ID1);
        if (id > 0 && id != 0xFFFF)
        {
            eth_phy_addr = a;
            break;
        }
    }
    if (eth_phy_addr == 32u)
        return false;

    /* Reset PHY, potem autonegocjacja: PHY sam ustali z drugą stroną najlepszy
     * wspólny tryb. Trwa 1–3 s — wynik odbiera bsp_eth_link_poll(). */
    mdio_write(eth_phy_addr, PHY_BCR, BCR_RESET);
    for (uint32_t t = 0; t < 500u; t++)
    {
        delay_ms(1);
        int bcr = mdio_read(eth_phy_addr, PHY_BCR);
        if (bcr >= 0 && !(bcr & BCR_RESET))
            break;
    }
    mdio_write(eth_phy_addr, PHY_BCR, BCR_AN_ENABLE | BCR_AN_RESTART);

    /* MAC: nasz adres (filtr odbioru przepuszcza tylko ramki do nas i rozgłoszeniowe). */
    ETH->MACA0HR = ((uint32_t)mac[5] << 8) | mac[4];
    ETH->MACA0LR = ((uint32_t)mac[3] << 24) | ((uint32_t)mac[2] << 16)
                 | ((uint32_t)mac[1] << 8) | mac[0];
    eth_reg_write(&ETH->MACFFR, 0);     /* filtr domyślny: dokładny adres + broadcast */
    eth_reg_write(&ETH->MACCR, 0);      /* nadajnik i odbiornik ruszą, gdy wstanie łącze */

    /* DMA: paczki po 32 słowa, wyrównane; ramka trafia dalej dopiero w całości
     * (store and forward) — wtedy sprzęt zdąży sprawdzić CRC. */
    ETH->DMABMR = ETH_DMABMR_AAB | ETH_DMABMR_FB | ETH_DMABMR_USP
                | ETH_DMABMR_RDP_32Beat | ETH_DMABMR_PBL_32Beat;
    eth_desc_init();
    eth_reg_write(&ETH->DMAOMR, ETH_DMAOMR_RSF | ETH_DMAOMR_TSF | ETH_DMAOMR_OSF);

    /* Przerwania: ramka odebrana, ramka wysłana, brak wolnego bufora odbioru. */
    ETH->DMASR  = 0x0001FFFFu;          /* skasuj stare flagi (zapis jedynek) */
    ETH->DMAIER = ETH_DMAIER_NISE | ETH_DMAIER_RIE | ETH_DMAIER_TIE
                | ETH_DMAIER_AISE | ETH_DMAIER_RBUIE;
    NVIC_SetPriority(ETH_IRQn, nvic_prio);
    NVIC_EnableIRQ(ETH_IRQn);

    eth_reg_write(&ETH->DMAOMR, ETH->DMAOMR | ETH_DMAOMR_FTF);   /* opróżnij FIFO nadawania */
    while (ETH->DMAOMR & ETH_DMAOMR_FTF) { }
    eth_reg_write(&ETH->DMAOMR, ETH->DMAOMR | ETH_DMAOMR_ST | ETH_DMAOMR_SR);   /* start DMA */

    eth_link.up = false;
    return true;
}

void bsp_eth_link_poll(bsp_eth_link_t *link)
{
    /* Bit LINK w BSR „zatrzaskuje” zanik łącza: pierwszy odczyt mówi „było
     * zerwane od ostatniego razu”, drugi — jak jest teraz. */
    mdio_read(eth_phy_addr, PHY_BSR);
    int bsr = mdio_read(eth_phy_addr, PHY_BSR);
    bool up = bsr >= 0 && (bsr & BSR_LINK) && (bsr & BSR_AN_DONE);

    if (up && !eth_link.up)
    {
        /* Wynik autonegocjacji: najlepszy tryb, który oferują obie strony. */
        int common = mdio_read(eth_phy_addr, PHY_ANAR) & mdio_read(eth_phy_addr, PHY_ANLPAR);
        eth_link.mbps        = (common & (AN_100FD | AN_100HD)) ? 100u : 10u;
        eth_link.full_duplex = (common & (AN_100FD | AN_10FD)) != 0
                            && !((common & AN_100HD) && !(common & AN_100FD));

        /* MAC musi pracować w tym samym trybie co PHY (FES = 100 Mbit/s, DM = full duplex). */
        uint32_t cr = ETH_MACCR_TE | ETH_MACCR_RE;
        if (eth_link.mbps == 100u)
            cr |= ETH_MACCR_FES;
        if (eth_link.full_duplex)
            cr |= ETH_MACCR_DM;
        else
            cr |= ETH_MACCR_ROD;        /* półdupleks: nie odbieraj własnych ramek */
        eth_reg_write(&ETH->MACCR, cr);
    }
    eth_link.up = up;
    *link = eth_link;
}

uint8_t *bsp_eth_tx_buffer(void)
{
    if (eth_tx_desc[eth_tx_idx].status & DESC_OWN)
        return NULL;                    /* DMA jeszcze nie wysłało tego, co było tu poprzednio */
    return eth_tx_buf[eth_tx_idx];
}

void bsp_eth_tx_send(uint32_t len)
{
    eth_desc_t *d = &eth_tx_desc[eth_tx_idx];
    d->ctrl = len & 0x1FFFu;
    __DMB();                            /* rozmiar i dane przed bitem OWN */
    d->status = DESC_OWN | TDES0_IC | TDES0_FS | TDES0_LS | TDES0_TCH;
    __DSB();                            /* deskryptor zapisany, zanim obudzimy DMA */
    eth_tx_idx = (eth_tx_idx + 1u) % ETH_TX_BUFS;
    eth_st.tx_frames++;

    ETH->DMASR   = ETH_DMASR_TBUS;      /* DMA mogło się zatrzymać na pustym pierścieniu… */
    ETH->DMATPDR = 0;                   /* …„poll demand”: sprawdź deskryptory jeszcze raz */
}

uint32_t bsp_eth_rx_frame(const uint8_t **data)
{
    for (;;)
    {
        eth_desc_t *d = &eth_rx_desc[eth_rx_idx];
        uint32_t st = d->status;
        if (st & DESC_OWN)
            return 0;                   /* DMA jeszcze nic tu nie wpisało */
        __DMB();                        /* dane bufora czytamy dopiero po bicie OWN */

        /* Ramka z błędem albo rozłożona na kilka buforów (przy 1536 B nie powinno
         * się zdarzyć): wyrzucamy i patrzymy na następną. */
        if ((st & (RDES0_ES | RDES0_FS | RDES0_LS)) != (RDES0_FS | RDES0_LS))
        {
            eth_st.rx_errors++;
            bsp_eth_rx_release();
            continue;
        }
        eth_st.rx_frames++;
        *data = eth_rx_buf[eth_rx_idx];
        return ((st & RDES0_FL_Msk) >> RDES0_FL_Pos) - 4u;   /* bez CRC */
    }
}

void bsp_eth_rx_release(void)
{
    eth_rx_desc[eth_rx_idx].status = DESC_OWN;   /* bufor wraca do DMA */
    __DSB();
    eth_rx_idx = (eth_rx_idx + 1u) % ETH_RX_BUFS;

    /* Jeśli wszystkie bufory były zajęte, DMA stanęło (RBUS) — budzimy je. */
    if (ETH->DMASR & ETH_DMASR_RBUS)
        ETH->DMASR = ETH_DMASR_RBUS;
    ETH->DMARPDR = 0;
}

void ETH_IRQHandler(void)
{
    uint32_t sr = ETH->DMASR;
    ETH->DMASR = sr & 0x0001FFFFu;      /* bity 0–16 to flagi kasowane zapisem jedynki */

    if (sr & (ETH_DMASR_RS | ETH_DMASR_RBUS))
        bsp_eth_rx_callback();          /* RBUS: pierścień pełny — tym bardziej trzeba go opróżnić */
    if (sr & ETH_DMASR_TS)
        bsp_eth_tx_callback();
}

void bsp_eth_stats(bsp_eth_stats_t *st)
{
    /* Licznik ramek zgubionych przez brak bufora; odczyt go zeruje, więc sumujemy. */
    eth_st.rx_missed += ETH->DMAMFBOCR & 0xFFFFu;
    *st = eth_st;
}

/* ---- RNG: sprzętowy generator liczb losowych ------------------------------ */

/* Szum termiczny z oscylatorów analogowych; zegar 48 MHz z PLLQ (clock_init).
 * Nowa liczba co ~40 taktów zegara RNG. */
uint32_t bsp_random(void)
{
    if (!(RNG->CR & RNG_CR_RNGEN))
    {
        RCC->AHB2ENR |= RCC_AHB2ENR_RNGEN;
        (void)RCC->AHB2ENR;
        RNG->CR = RNG_CR_RNGEN;
    }
    for (;;)
    {
        uint32_t sr = RNG->SR;
        if (sr & (RNG_SR_SEIS | RNG_SR_CEIS))
        {
            RNG->SR = 0;                /* błąd źródła/zegara: skasuj i restart */
            RNG->CR = 0;
            RNG->CR = RNG_CR_RNGEN;
            continue;
        }
        if (sr & RNG_SR_DRDY)
            return RNG->DR;
    }
}
