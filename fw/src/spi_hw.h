// SPDX-License-Identifier: CC0-1.0
// SPI1 master on Arduino D13/D12/D11 (PA5/PA6/PA7, AF5), polled.
#ifndef SPI_HW_H_
#define SPI_HW_H_

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

void spi_hw_enable(bool enable);
uint32_t spi_hw_min_freq(void);
uint32_t spi_hw_max_freq(void);
// Picks the fastest clock that does not exceed freq, returns it.
uint32_t spi_hw_set_freq(uint32_t freq);
void spi_hw_set_format(uint8_t bpw, bool cpol, bool cpha);
// Full duplex; tx == NULL sends zeros, rx == NULL drops the read bytes.
// len counts bytes; frames wider than 8 bits use 2 bytes each (LE).
void spi_hw_transfer(const uint8_t *tx, uint8_t *rx, size_t len);

#endif
