// SPDX-License-Identifier: CC0-1.0
// ADC1 on the Arduino analog pins, single conversions on demand.
#ifndef ADC_HW_H_
#define ADC_HW_H_

#include <stdbool.h>
#include <stdint.h>

#define ADC_HW_CH_VREFINT  0xfe  // internal channels (adc_hw_read)
#define ADC_HW_CH_TEMP     0xfd

bool adc_hw_enable(bool enable);
// One 14-bit conversion of ADC1 channel ch (IN number or ADC_HW_CH_*).
uint16_t adc_hw_read(uint8_t ch);
// VDDA in mV, measured against VREFINT and its factory calibration.
uint32_t adc_hw_vdda_mv(void);

#endif
