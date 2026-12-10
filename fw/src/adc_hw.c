// SPDX-License-Identifier: CC0-1.0
// ADC1 on the Arduino analog pins, single conversions on demand.
//
// Register-level driver (RM0456, ADC12 chapter):
//   kernel clock HSI16 (RCC CCIPR3.ADCDACSEL = 100), no prescaler,
//   DEEPPWD off -> ADVREGEN on -> wait LDORDY -> offset + linearity
//   calibration (ADCALLIN, ADCAL) -> ADEN -> wait ADRDY.
// A conversion selects one channel in SQR1/PCSEL, starts with ADSTART and
// waits for EOC. 14-bit right-aligned results.
//
// CR bits are "rs" (software sets, hardware clears): never read-modify-write
// CR while ADEN is set, or a pending ADSTART/ADDIS can be set again by accident.
#include "adc_hw.h"
#include "board_io.h"

#define ADC_CH_VREFINT_IN  0u   // ADC1 IN0 = VREFINT (with CCR.VREFEN)
#define ADC_CH_TEMP_IN     19u  // ADC1 IN19 = temperature sensor (with CCR.VSENSEEN)

// SMPR codes: 0 = 5 cycles, 1 = 6, 2 = 12, 3 = 20, 4 = 36, 5 = 68, 6 = 391, 7 = 814
#define ADC_SMP_EXT        5u   // 68 cycles @ 16 MHz = 4.3 us
#define ADC_SMP_INT        6u   // 391 cycles = 24 us for VREFINT / sensor

static bool adc_on;

static bool adc_wait(volatile uint32_t *reg, uint32_t mask, bool set, uint32_t us)
{
    uint32_t t0 = io_cycles(), lim = us * (SystemCoreClock / 1000000u);
    while (((*reg & mask) != 0) != set) {
        if (io_cycles() - t0 > lim)
            return false;
    }
    return true;
}

static void adc_off(void)
{
    ADC_TypeDef *adc = ADC1;
    if (adc->CR & ADC_CR_ADSTART) {
        adc->CR = ADC_CR_ADVREGEN | ADC_CR_ADSTP;
        adc_wait(&adc->CR, ADC_CR_ADSTART, false, 1000);
    }
    if (adc->CR & ADC_CR_ADEN) {
        adc->CR = ADC_CR_ADVREGEN | ADC_CR_ADDIS;
        adc_wait(&adc->CR, ADC_CR_ADEN, false, 1000);
    }
    adc->CR = 0;  // regulator off
    adc->CR = ADC_CR_DEEPPWD;
}

bool adc_hw_enable(bool enable)
{
    ADC_TypeDef *adc = ADC1;

    if (!enable) {
        if (adc_on) {
            adc_off();
            ADC12_COMMON->CCR &= ~(ADC_CCR_VREFEN | ADC_CCR_VSENSEEN);
            RCC->AHB2ENR1 &= ~RCC_AHB2ENR1_ADC12EN;
            adc_on = false;
        }
        return true;
    }
    if (adc_on)
        return true;

    RCC->CR |= RCC_CR_HSION | RCC_CR_HSIKERON;
    while (!(RCC->CR & RCC_CR_HSIRDY)) {}
    RCC->CCIPR3 = (RCC->CCIPR3 & ~RCC_CCIPR3_ADCDACSEL) | (4u << RCC_CCIPR3_ADCDACSEL_Pos);
    RCC->AHB2ENR1 |= RCC_AHB2ENR1_ADC12EN;
    (void)RCC->AHB2ENR1;
    RCC->AHB2RSTR1 |= RCC_AHB2RSTR1_ADC12RST;
    RCC->AHB2RSTR1 &= ~RCC_AHB2RSTR1_ADC12RST;

    // VDDA isolation off (analog domain powered), done by the BSP too
    PWR->SVMCR |= PWR_SVMCR_ASV;

    ADC12_COMMON->CCR = 0;  // no prescaler, independent mode

    // power up: leave deep power-down, start the regulator
    adc->CR = 0;
    adc->CR = ADC_CR_ADVREGEN;
    if (!adc_wait(&adc->ISR, ADC_ISR_LDORDY, true, 1000))
        return false;

    // offset + linearity calibration, ADC disabled
    adc->CR = ADC_CR_ADVREGEN | ADC_CR_ADCALLIN;
    adc->CR = ADC_CR_ADVREGEN | ADC_CR_ADCALLIN | ADC_CR_ADCAL;
    if (!adc_wait(&adc->CR, ADC_CR_ADCAL, false, 100000))
        return false;

    // 14-bit, software trigger, single conversion, overrun overwrites
    adc->CFGR1 = ADC_CFGR1_OVRMOD;
    adc->CFGR2 = 0;
    adc->SQR1 = 0;  // L = 0: one conversion

    adc->ISR = ADC_ISR_ADRDY;
    adc->CR = ADC_CR_ADVREGEN | ADC_CR_ADEN;
    if (!adc_wait(&adc->ISR, ADC_ISR_ADRDY, true, 1000))
        return false;

    ADC12_COMMON->CCR = ADC_CCR_VREFEN | ADC_CCR_VSENSEEN;
    io_delay_us(20);  // VREFINT / sensor start-up

    adc_on = true;
    return true;
}

static void adc_set_smp(uint32_t in, uint32_t smp)
{
    ADC_TypeDef *adc = ADC1;
    if (in < 10) {
        uint32_t sh = 3u * in;
        adc->SMPR1 = (adc->SMPR1 & ~(7u << sh)) | (smp << sh);
    } else {
        uint32_t sh = 3u * (in - 10u);
        adc->SMPR2 = (adc->SMPR2 & ~(7u << sh)) | (smp << sh);
    }
}

uint16_t adc_hw_read(uint8_t ch)
{
    if (!adc_on)
        return 0;

    ADC_TypeDef *adc = ADC1;
    uint32_t in, smp;
    if (ch == ADC_HW_CH_VREFINT) {
        in = ADC_CH_VREFINT_IN;
        smp = ADC_SMP_INT;
    } else if (ch == ADC_HW_CH_TEMP) {
        in = ADC_CH_TEMP_IN;
        smp = ADC_SMP_INT;
    } else {
        in = ch;
        smp = ADC_SMP_EXT;
    }

    adc->PCSEL = 1u << in;          // input preselection (required on ADC1/2)
    adc_set_smp(in, smp);
    adc->SQR1 = in << ADC_SQR1_SQ1_Pos;
    adc->ISR = ADC_ISR_EOC | ADC_ISR_EOS | ADC_ISR_OVR;
    adc->CR = ADC_CR_ADVREGEN | ADC_CR_ADEN | ADC_CR_ADSTART;
    if (!adc_wait(&adc->ISR, ADC_ISR_EOC, true, 1000))
        return 0;
    return (uint16_t)adc->DR;
}

uint32_t adc_hw_vdda_mv(void)
{
    uint32_t raw = adc_hw_read(ADC_HW_CH_VREFINT);
    if (!raw)
        return 3300;
    // VREFINT_CAL: 14-bit value taken at VDDA = 3.0 V (RM0456 / datasheet)
    return (uint32_t)(*(const uint16_t *)0x0BFA07A5UL) * 3000u / raw;
}
