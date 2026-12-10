// SPDX-License-Identifier: CC0-1.0
// DAC1 channel 1 on PA4 (Arduino D20/D24, CN7 pin 9 and 17), 12 bit.
#ifndef DAC_HW_H_
#define DAC_HW_H_

#include <stdbool.h>
#include <stdint.h>

// buffer = output buffer on: drives >= 5 kOhm, range 0.2 V .. VDDA - 0.2 V.
// Off: rail to rail, but ~13 kOhm output impedance.
bool dac_hw_enable(bool buffer);
void dac_hw_disable(void);
bool dac_hw_is_enabled(void);
bool dac_hw_buffer(void);
void dac_hw_set(uint16_t code);     // 0..4095
uint16_t dac_hw_get(void);          // value on the output (DOR1)
uint8_t dac_hw_trim(void);          // offset trimming found by the calibration

#endif
