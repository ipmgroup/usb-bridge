// SPDX-License-Identifier: CC0-1.0
// DAC1 channel 1 on PA4, register level (RM0456 DAC chapter).
//
// Normal mode, software updates: writing DHR12R1 reaches the output one bus
// clock later (no trigger). HCLK is 160 MHz, so MCR.HFSEL = 01 (above 80 MHz).
// With the output buffer on, the offset is calibrated once per enable with the
// same binary search the HAL uses (OTRIM1 against CAL_FLAG1).
#include "dac_hw.h"
#include "board_io.h"

#define DAC_PORT   GPIOA
#define DAC_PIN    4u

static bool dac_on, dac_buf;
static uint8_t dac_trim;

static void dac_pin_analog(bool analog)
{
    uint32_t sh = 2u * DAC_PIN;
    __disable_irq();
    DAC_PORT->PUPDR &= ~(3u << sh);
    DAC_PORT->MODER = (DAC_PORT->MODER & ~(3u << sh)) | ((analog ? 3u : 0u) << sh);
    __enable_irq();
}

static void dac_calibrate(void)
{
    DAC_TypeDef *dac = DAC1;
    uint32_t trim = 0x10u, delta = 0x08u;

    dac->CR |= DAC_CR_CEN1;
    while (delta) {
        dac->CCR = (dac->CCR & ~DAC_CCR_OTRIM1_Msk) | (trim << DAC_CCR_OTRIM1_Pos);
        io_delay_us(50);
        if (dac->SR & DAC_SR_CAL_FLAG1)
            trim -= delta;
        else
            trim += delta;
        delta >>= 1;
    }
    dac->CCR = (dac->CCR & ~DAC_CCR_OTRIM1_Msk) | (trim << DAC_CCR_OTRIM1_Pos);
    io_delay_us(50);
    if (!(dac->SR & DAC_SR_CAL_FLAG1) && trim < 0x1fu) {
        trim++;
        dac->CCR = (dac->CCR & ~DAC_CCR_OTRIM1_Msk) | (trim << DAC_CCR_OTRIM1_Pos);
    }
    dac->CR &= ~DAC_CR_CEN1;
    dac_trim = (uint8_t)trim;
}

bool dac_hw_enable(bool buffer)
{
    DAC_TypeDef *dac = DAC1;

    if (dac_on)
        dac_hw_disable();

    // kernel clock source shared with the ADC: HSI16
    RCC->CR |= RCC_CR_HSION | RCC_CR_HSIKERON;
    while (!(RCC->CR & RCC_CR_HSIRDY)) {}
    RCC->CCIPR3 = (RCC->CCIPR3 & ~RCC_CCIPR3_ADCDACSEL) | (4u << RCC_CCIPR3_ADCDACSEL_Pos);
    RCC->AHB3ENR |= RCC_AHB3ENR_DAC1EN;
    (void)RCC->AHB3ENR;
    RCC->AHB3RSTR |= RCC_AHB3RSTR_DAC1RST;
    RCC->AHB3RSTR &= ~RCC_AHB3RSTR_DAC1RST;
    PWR->SVMCR |= PWR_SVMCR_ASV;

    dac_pin_analog(true);

    // MODE1: 000 = buffer on, pin; 010 = buffer off, pin. MCR only while EN1 = 0.
    dac->MCR = (1u << DAC_MCR_HFSEL_Pos) | (buffer ? 0u : (2u << DAC_MCR_MODE1_Pos));
    dac_trim = 0;
    if (buffer)
        dac_calibrate();

    dac->DHR12R1 = 0;
    dac->CR |= DAC_CR_EN1;
    uint32_t t0 = io_cycles();
    while (!(dac->SR & DAC_SR_DAC1RDY)) {
        if (io_cycles() - t0 > 1000u * (SystemCoreClock / 1000000u))
            return false;
    }
    dac_on = true;
    dac_buf = buffer;
    return true;
}

void dac_hw_disable(void)
{
    if (!dac_on)
        return;
    DAC1->CR &= ~DAC_CR_EN1;
    RCC->AHB3ENR &= ~RCC_AHB3ENR_DAC1EN;
    dac_pin_analog(true);   // leave the pin high-impedance (analog), not driven
    dac_on = false;
}

bool dac_hw_is_enabled(void) { return dac_on; }
bool dac_hw_buffer(void) { return dac_buf; }
uint8_t dac_hw_trim(void) { return dac_trim; }

void dac_hw_set(uint16_t code)
{
    if (!dac_on)
        return;
    DAC1->DHR12R1 = code & 0x0fffu;
}

uint16_t dac_hw_get(void)
{
    return dac_on ? (uint16_t)(DAC1->DOR1 & 0x0fffu) : 0;
}
