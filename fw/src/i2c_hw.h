// SPDX-License-Identifier: CC0-1.0
// I2C1 master on Arduino D15 (SCL, PB8) / D14 (SDA, PB9), AF4, polled.
#ifndef I2C_HW_H_
#define I2C_HW_H_

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum {
    I2C_HW_OK = 0,
    I2C_HW_ADDR_NACK = -1,   // no ACK for the address byte
    I2C_HW_DATA_NACK = -2,   // NACK on a data byte, or arbitration/bus error
    I2C_HW_TIMEOUT = -3,
};

void i2c_hw_enable(bool enable);
uint32_t i2c_hw_set_freq(uint32_t hz);  // 100000 or 400000, returns the one in use

// Start a deadline for a group of messages (Linux waits 200 ms per command).
void i2c_hw_deadline(uint32_t us);

// One message: (repeated) START, address, len bytes. stop = end with STOP,
// otherwise the next call issues a repeated START. len may be 0 (quick).
int i2c_hw_xfer(uint8_t addr, bool rd, uint8_t *buf, size_t len, bool stop);

#endif
