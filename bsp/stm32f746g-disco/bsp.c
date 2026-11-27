/*
 * bsp.c — STM32F746G-DISCO, bez HAL-a, bezpośrednio na rejestrach (nazwy z CMSIS).
 *
 * Zasoby płytki (UM1907):
 *   HSE   25 MHz kwarc X2
 *   LD1   zielona dioda, PI1 (aktywna stanem wysokim)
 *   VCP   USART1: TX = PA9, RX = PB7 (AF7) → ST-Link → /dev/ttyACM0
 *   LCD   RK043FN48H 480×272, równoległe RGB przez LTDC (docs/03a)
 *   B1    niebieski przycisk USER, PI11 (wciśnięty = 1), przerwanie EXTI11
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

void EXTI15_10_IRQHandler(void)
{
    if (EXTI->PR & (1u << 11))
    {
        EXTI->PR = 1u << 11;             /* kasowanie: zapis jedynki */
        bsp_button_callback();
    }
}

bool bsp_button_pressed(void)
{
    return (GPIOI->IDR & (1u << 11)) != 0u;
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

/* ---- Wyświetlacz: LTDC + RK043FN48H ------------------------------------- */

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

/* Format L8: 1 bajt na piksel = numer koloru w tablicy CLUT kontrolera.
 * 480 × 272 = 130 560 B — mieści się w SRAM1 (RGB565 zajęłoby 261 KB). */
#define LTDC_PF_L8  5u

static uint8_t lcd_fb[LCD_WIDTH * LCD_HEIGHT] __attribute__((section(".sram"), aligned(32)));

/* Kolejność jak w enumie BSP_COLOR_* w bsp.h; wartości 0xRRGGBB. */
static const uint32_t lcd_palette[] = {
    0x000000,   /* BLACK  */
    0xB4B4B4,   /* GRAY   */
    0xFFFFFF,   /* WHITE  */
    0x40E040,   /* GREEN  */
    0xF0D030,   /* YELLOW */
    0xF04040,   /* RED    */
    0x40D0F0,   /* CYAN   */
    0x5070F0,   /* BLUE   */
};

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

    memset(lcd_fb, BSP_COLOR_BLACK, sizeof lcd_fb);
    bsp_display_flush(lcd_fb, sizeof lcd_fb);

    /* Warstwa 1 na cały ekran. Okno liczy się od końca back porch (BPCR) + 1. */
    LTDC_Layer1->WHPCR  = ((LCD_HSYNC + LCD_HBP + LCD_WIDTH - 1u) << 16) | (LCD_HSYNC + LCD_HBP);
    LTDC_Layer1->WVPCR  = ((LCD_VSYNC + LCD_VBP + LCD_HEIGHT - 1u) << 16) | (LCD_VSYNC + LCD_VBP);
    LTDC_Layer1->PFCR   = LTDC_PF_L8;
    LTDC_Layer1->CACR   = 255;          /* stała przezroczystość: nieprzezroczysta */
    LTDC_Layer1->DCCR   = 0;
    LTDC_Layer1->BFCR   = (4u << 8) | 5u;               /* mieszanie: tylko stała alfa */
    LTDC_Layer1->CFBAR  = (uint32_t)lcd_fb;
    LTDC_Layer1->CFBLR  = (LCD_WIDTH << 16) | (LCD_WIDTH + 3u);   /* odstęp linii | długość linii + 3 (F7) */
    LTDC_Layer1->CFBLNR = LCD_HEIGHT;
    LTDC_Layer1->CR     = LTDC_LxCR_LEN;
    LTDC->SRCR = LTDC_SRCR_IMR;         /* rejestry warstwy są buforowane: przeładuj od razu */

    /* Paleta (CLUT): indeks w bitach 31..24, kolor RGB w 23..0. */
    for (uint32_t i = 0; i < sizeof lcd_palette / sizeof lcd_palette[0]; i++)
        LTDC_Layer1->CLUTWR = (i << 24) | lcd_palette[i];
    LTDC_Layer1->CR |= LTDC_LxCR_CLUTEN;
    LTDC->SRCR = LTDC_SRCR_IMR;

    GPIOI->BSRR = 1u << 12;             /* LCD_DISP = 1: panel włączony */
    GPIOK->BSRR = 1u << 3;              /* podświetlenie */

    disp->fb     = lcd_fb;
    disp->width  = LCD_WIDTH;
    disp->height = LCD_HEIGHT;
    return true;
}

void bsp_display_flush(const void *addr, size_t len)
{
    /* Bufor ramki leży w SRAM1, za D-cache. Zapis procesora mógł zostać tylko
     * w cache — LTDC czyta prosto z RAM-u i by go nie zobaczył. */
    SCB_CleanDCache_by_Addr((volatile void *)addr, (int32_t)len);
}
