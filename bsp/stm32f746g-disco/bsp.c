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

/* Cache L1 rdzenia M7. Bez nich kod z flasha przy 216 MHz jest kilka razy wolniejszy.
 * D-cache będzie wymagać uwagi przy DMA (etap 5). */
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

void bsp_init(void)
{
    clock_init();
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
#define SDRAM_BASE   0xC0000000u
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

/*
 * MPU: obszar 0xC000_0000 to w domyślnej mapie Cortex-M7 „pamięć urządzenia”:
 * bez cache, ale też bez dostępów niewyrównanych — memcpy/memset by się
 * wywróciły (UsageFault). Region MPU zmienia go na zwykłą pamięć (Normal),
 * NIEkeszowalną: procesor, DMA2D i LTDC zawsze widzą to samo, bez
 * SCB_CleanDCache. Zapisy procesora są wolniejsze niż do cache, ale do
 * bufora ramki to bez znaczenia.
 */
static void sdram_mpu_init(void)
{
    ARM_MPU_Disable();
    ARM_MPU_SetRegion(ARM_MPU_RBAR(0u, SDRAM_BASE),
                      ARM_MPU_RASR(1u,                 /* XN: z SDRAM nie wykonujemy kodu */
                                   ARM_MPU_AP_FULL,    /* odczyt i zapis */
                                   1u, 0u, 0u, 0u,     /* TEX=1, S=0, C=0, B=0: Normal, bez cache */
                                   0u,                 /* wszystkie podregiony włączone */
                                   ARM_MPU_REGION_SIZE_8MB));
    ARM_MPU_Enable(MPU_CTRL_PRIVDEFENA_Msk);           /* poza regionami: mapa domyślna */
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

    sdram_mpu_init();

    /* Szybki test: początek, koniec i kilka adresów (wykrywa złe linie adresowe). */
    volatile uint32_t *m = (volatile uint32_t *)SDRAM_BASE;
    for (uint32_t off = 1; off < SDRAM_SIZE / 4u; off <<= 1)
        m[off] = off ^ 0xA5A5A5A5u;
    m[0] = 0x12345678u;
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
    GPIOK->BSRR = 1u << 3;              /* podświetlenie */

    disp->fb     = lcd_fb;
    disp->width  = LCD_WIDTH;
    disp->height = LCD_HEIGHT;
    return true;
}

void bsp_display_flush(const void *addr, size_t len)
{
    /* Bufor ramki w SDRAM jest niekeszowalny (MPU), więc nie ma czego wypychać
     * z cache. Wystarczy bariera: zapisy procesora muszą dojść do pamięci, zanim
     * DMA2D albo LTDC je przeczyta. */
    (void)addr;
    (void)len;
    __DSB();
}

void *bsp_ext_ram(size_t *size)
{
    /* Wolna część SDRAM za buforem ramki (wyrównana do 64 KB). */
    const uint32_t used = (LCD_WIDTH * LCD_HEIGHT * 2u + 0xFFFFu) & ~0xFFFFu;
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

void bsp_gfx_copy_start(uint16_t *dst, const uint16_t *src, uint16_t w, uint16_t h, uint16_t stride)
{
    DMA2D->IFCR    = DMA2D_FLAGS;
    DMA2D->FGPFCCR = DMA2D_CM_RGB565;
    DMA2D->FGMAR   = (uint32_t)src;
    DMA2D->FGOR    = (uint32_t)(stride - w);
    DMA2D->OPFCCR  = DMA2D_CM_RGB565;
    DMA2D->OMAR    = (uint32_t)dst;
    DMA2D->OOR     = (uint32_t)(stride - w);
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
