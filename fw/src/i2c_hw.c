// SPDX-License-Identifier: CC0-1.0
// I2C1 master on Arduino D15 (SCL, PB8) / D14 (SDA, PB9), AF4, polled.
//
// Kernel clock HSI16 (RCC CCIPR1.I2C1SEL = 10), so the TIMINGR values are the
// RM0456 examples for f(I2CCLK) = 16 MHz and do not depend on SYSCLK.
// Messages longer than 255 bytes use NBYTES reload. A message that is not the
// last one ends without STOP (wait TC), so the next START is a repeated START.
#include "i2c_hw.h"
#include "board_io.h"

#define I2C_TIMING_100K 0x30420F13u  // PRESC 3, SCLDEL 4, SDADEL 2, SCLH 0x0F, SCLL 0x13
#define I2C_TIMING_400K 0x10320309u  // PRESC 1, SCLDEL 3, SDADEL 2, SCLH 0x03, SCLL 0x09

static uint32_t i2c_timing = I2C_TIMING_100K;
static uint32_t i2c_t0, i2c_tmo;

void i2c_hw_deadline(uint32_t us)
{
    i2c_t0 = io_cycles();
    i2c_tmo = us * (SystemCoreClock / 1000000u);
}

static bool i2c_expired(void)
{
    return (io_cycles() - i2c_t0) > i2c_tmo;
}

static void i2c_apply(void)
{
    I2C_TypeDef *i2c = I2C1;
    i2c->CR1 = 0;  // PE=0 resets the state machine
    while (i2c->CR1 & I2C_CR1_PE) {}
    i2c->TIMINGR = i2c_timing;
    i2c->CR1 = I2C_CR1_PE;
}

uint32_t i2c_hw_set_freq(uint32_t hz)
{
    uint32_t f = hz >= 400000u ? 400000u : 100000u;
    i2c_timing = f == 400000u ? I2C_TIMING_400K : I2C_TIMING_100K;
    if (RCC->APB1ENR1 & RCC_APB1ENR1_I2C1EN)
        i2c_apply();
    return f;
}

void i2c_hw_enable(bool enable)
{
    if (enable) {
        RCC->CR |= RCC_CR_HSION | RCC_CR_HSIKERON;
        while (!(RCC->CR & RCC_CR_HSIRDY)) {}
        RCC->CCIPR1 = (RCC->CCIPR1 & ~RCC_CCIPR1_I2C1SEL) | (2u << RCC_CCIPR1_I2C1SEL_Pos);
        RCC->APB1ENR1 |= RCC_APB1ENR1_I2C1EN;
        (void)RCC->APB1ENR1;
        RCC->APB1RSTR1 |= RCC_APB1RSTR1_I2C1RST;
        RCC->APB1RSTR1 &= ~RCC_APB1RSTR1_I2C1RST;
        i2c_apply();
        // internal pull-ups (~40 kOhm) as a fallback; modules normally bring 4.7-10k
        io_set_pull(IO_I2C_SCL, IO_PULL_UP);
        io_set_pull(IO_I2C_SDA, IO_PULL_UP);
        io_set_af(IO_I2C_SCL, 4, true);
        io_set_af(IO_I2C_SDA, 4, true);
    } else {
        io_set_mode(IO_I2C_SCL, IO_MODE_INPUT);
        io_set_mode(IO_I2C_SDA, IO_MODE_INPUT);
        io_set_pull(IO_I2C_SCL, IO_PULL_NONE);
        io_set_pull(IO_I2C_SDA, IO_PULL_NONE);
        I2C1->CR1 = 0;
        RCC->APB1ENR1 &= ~RCC_APB1ENR1_I2C1EN;
    }
}

// After an error: make sure the bus is released and the peripheral idle.
static int i2c_abort(int err)
{
    I2C_TypeDef *i2c = I2C1;
    if (!(i2c->ISR & I2C_ISR_STOPF) && (i2c->ISR & I2C_ISR_BUSY))
        i2c->CR2 |= I2C_CR2_STOP;
    uint32_t t = io_cycles();
    while (!(i2c->ISR & I2C_ISR_STOPF) && (i2c->ISR & I2C_ISR_BUSY) &&
           (io_cycles() - t) < 2000u * (SystemCoreClock / 1000000u)) {}
    i2c->ICR = I2C_ICR_NACKCF | I2C_ICR_STOPCF | I2C_ICR_ARLOCF | I2C_ICR_BERRCF;
    // stuck bus or stale TXDR: a PE toggle clears the state machine
    if (err != I2C_HW_ADDR_NACK || (i2c->ISR & I2C_ISR_BUSY))
        i2c_apply();
    else
        i2c->ISR = I2C_ISR_TXE;  // flush TXDR
    return err;
}

int i2c_hw_xfer(uint8_t addr, bool rd, uint8_t *buf, size_t len, bool stop)
{
    I2C_TypeDef *i2c = I2C1;
    size_t done = 0;
    size_t chunk = len > 255 ? 255 : len;
    bool reload = len > 255;

    i2c->ICR = I2C_ICR_NACKCF | I2C_ICR_STOPCF;
    uint32_t cr2 = ((uint32_t)addr << 1) << I2C_CR2_SADD_Pos |
                   (rd ? I2C_CR2_RD_WRN : 0) |
                   (chunk << I2C_CR2_NBYTES_Pos) |
                   (reload ? I2C_CR2_RELOAD : (stop ? I2C_CR2_AUTOEND : 0));
    i2c->CR2 = cr2 | I2C_CR2_START;

    size_t in_chunk = 0;
    while (done < len) {
        uint32_t isr = i2c->ISR;
        if (isr & I2C_ISR_NACKF)
            return i2c_abort(done == 0 && !rd ? I2C_HW_ADDR_NACK :
                             (rd ? I2C_HW_ADDR_NACK : I2C_HW_DATA_NACK));
        if (isr & (I2C_ISR_ARLO | I2C_ISR_BERR))
            return i2c_abort(I2C_HW_DATA_NACK);
        if (i2c_expired())
            return i2c_abort(I2C_HW_TIMEOUT);

        if (!rd && (isr & I2C_ISR_TXIS)) {
            i2c->TXDR = buf[done++];
            in_chunk++;
        } else if (rd && (isr & I2C_ISR_RXNE)) {
            buf[done++] = (uint8_t)i2c->RXDR;
            in_chunk++;
        }

        if (in_chunk == chunk && done < len) {
            // next NBYTES block once the reload point is reached
            while (!(i2c->ISR & I2C_ISR_TCR)) {
                if (i2c->ISR & I2C_ISR_NACKF)
                    return i2c_abort(I2C_HW_DATA_NACK);
                if (i2c_expired())
                    return i2c_abort(I2C_HW_TIMEOUT);
            }
            size_t left = len - done;
            chunk = left > 255 ? 255 : left;
            reload = left > 255;
            in_chunk = 0;
            uint32_t c = i2c->CR2 & ~(I2C_CR2_NBYTES | I2C_CR2_RELOAD | I2C_CR2_AUTOEND);
            c |= (chunk << I2C_CR2_NBYTES_Pos) | (reload ? I2C_CR2_RELOAD : (stop ? I2C_CR2_AUTOEND : 0));
            i2c->CR2 = c;
        }
    }

    // finish: STOPF with AUTOEND, TC without (repeated START follows)
    uint32_t want = stop ? I2C_ISR_STOPF : I2C_ISR_TC;
    while (!(i2c->ISR & want)) {
        uint32_t isr = i2c->ISR;
        if (isr & I2C_ISR_NACKF)
            return i2c_abort(len == 0 || rd ? I2C_HW_ADDR_NACK : I2C_HW_DATA_NACK);
        if (isr & (I2C_ISR_ARLO | I2C_ISR_BERR))
            return i2c_abort(I2C_HW_DATA_NACK);
        if (i2c_expired())
            return i2c_abort(I2C_HW_TIMEOUT);
    }
    if (stop)
        i2c->ICR = I2C_ICR_STOPCF;
    return I2C_HW_OK;
}
