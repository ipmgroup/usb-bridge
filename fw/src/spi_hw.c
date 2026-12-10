// SPDX-License-Identifier: CC0-1.0
// SPI1 master on Arduino D13/D12/D11 (PA5/PA6/PA7, AF5), polled.
//
// SCK = kernel / div. The kernel clock is chosen per request among the SPI1
// sources (RCC CCIPR1.SPI1SEL): PCLK2 160 MHz, HSI16 16 MHz, MSIK 24 MHz.
// div is 2^(MBR+1) = 2..256, or 1 with CFG1.BPASS (prescaler bypass).
// That gives e.g. 40, 24*, 20, 16*, 12, 10, 8, 6, 5, 4, 3, 2.5, 2 MHz ...
// (* BPASS). The fastest clock not above the request wins; the host asks for
// it with SPI_IOC_WR_MAX_SPEED_HZ / speed_hz like on any spidev.
//
// Transfers run with TSIZE=0 and end by suspend. AFCNTR keeps SCK/MOSI driven
// while SPE=0, so the idle clock level stays valid and CS stays a GPIO.
#include "spi_hw.h"
#include "board_io.h"

#define SPI_SEL_PCLK2   0u
#define SPI_SEL_HSI     2u
#define SPI_SEL_MSIK    3u

#define SPI_MAX_HZ      40000000u  // datasheet SPI1 master limit is ~50 MHz
#define SPI_MIN_HZ      (16000000u / 256)

struct spi_src {
    uint8_t sel;
    uint32_t hz;
};

static const struct spi_src spi_srcs[] = {
    { SPI_SEL_PCLK2, 160000000u },
    { SPI_SEL_MSIK,  24000000u },
    { SPI_SEL_HSI,   16000000u },
};

static uint8_t spi_sel;
static uint32_t spi_mbr;
static bool spi_bpass;
static uint8_t spi_bpw = 8;
static bool spi_cpol, spi_cpha;

uint32_t spi_hw_min_freq(void) { return SPI_MIN_HZ; }
uint32_t spi_hw_max_freq(void) { return SPI_MAX_HZ; }

static void spi_hw_apply(void)
{
    SPI_TypeDef *spi = SPI1;
    spi->CR1 = SPI_CR1_SSI;  // SPE=0 while reconfiguring
    RCC->CCIPR1 = (RCC->CCIPR1 & ~RCC_CCIPR1_SPI1SEL) | ((uint32_t)spi_sel << RCC_CCIPR1_SPI1SEL_Pos);
    spi->CFG1 = (spi_bpass ? SPI_CFG1_BPASS : 0) | (spi_mbr << SPI_CFG1_MBR_Pos) |
                ((uint32_t)(spi_bpw - 1) << SPI_CFG1_DSIZE_Pos);
    spi->CFG2 = SPI_CFG2_AFCNTR | SPI_CFG2_SSM | SPI_CFG2_MASTER |
                (spi_cpol ? SPI_CFG2_CPOL : 0) | (spi_cpha ? SPI_CFG2_CPHA : 0);
}

static void spi_clocks_on(void)
{
    // HSI16 for kernel use
    RCC->CR |= RCC_CR_HSION | RCC_CR_HSIKERON;
    while (!(RCC->CR & RCC_CR_HSIRDY)) {}
    // MSIK 24 MHz (range 1), independent of the MSIS system range
    RCC->ICSCR1 = (RCC->ICSCR1 & ~RCC_ICSCR1_MSIKRANGE) | RCC_ICSCR1_MSIRGSEL |
                  (1u << RCC_ICSCR1_MSIKRANGE_Pos);
    RCC->CR |= RCC_CR_MSIKON | RCC_CR_MSIKERON;
    while (!(RCC->CR & RCC_CR_MSIKRDY)) {}
}

void spi_hw_enable(bool enable)
{
    if (enable) {
        spi_clocks_on();
        RCC->APB2ENR |= RCC_APB2ENR_SPI1EN;
        (void)RCC->APB2ENR;
        RCC->APB2RSTR |= RCC_APB2RSTR_SPI1RST;
        RCC->APB2RSTR &= ~RCC_APB2RSTR_SPI1RST;
        spi_hw_apply();
        // MISO gets a pull-down so a missing slave reads 00, not noise
        io_set_pull(IO_SPI_MISO, IO_PULL_DOWN);
        io_set_speed(IO_SPI_SCK, 3);
        io_set_speed(IO_SPI_MOSI, 3);
        io_set_af(IO_SPI_SCK, 5, false);
        io_set_af(IO_SPI_MISO, 5, false);
        io_set_af(IO_SPI_MOSI, 5, false);
    } else {
        io_set_mode(IO_SPI_SCK, IO_MODE_INPUT);
        io_set_mode(IO_SPI_MISO, IO_MODE_INPUT);
        io_set_mode(IO_SPI_MOSI, IO_MODE_INPUT);
        io_set_pull(IO_SPI_MISO, IO_PULL_NONE);
        SPI1->CR1 = 0;
        RCC->APB2ENR &= ~RCC_APB2ENR_SPI1EN;
    }
}

uint32_t spi_hw_set_freq(uint32_t freq)
{
    uint32_t best = 0;
    uint8_t sel = SPI_SEL_HSI;
    uint32_t mbr = 7;
    bool bpass = false;

    if (freq > SPI_MAX_HZ)
        freq = SPI_MAX_HZ;

    for (unsigned i = 0; i < sizeof(spi_srcs) / sizeof(spi_srcs[0]); i++) {
        const struct spi_src *src = &spi_srcs[i];
        // div 1 (BPASS), then 2^(m+1)
        if (src->hz <= freq && src->hz > best) {
            best = src->hz;
            sel = src->sel;
            bpass = true;
            mbr = 0;
        }
        for (uint32_t m = 0; m <= 7; m++) {
            uint32_t f = src->hz >> (m + 1);
            if (f <= freq) {
                if (f > best) {
                    best = f;
                    sel = src->sel;
                    bpass = false;
                    mbr = m;
                }
                break;
            }
        }
    }
    if (!best) {  // below the slowest clock
        best = SPI_MIN_HZ;
        sel = SPI_SEL_HSI;
        bpass = false;
        mbr = 7;
    }
    spi_sel = sel;
    spi_mbr = mbr;
    spi_bpass = bpass;
    spi_hw_apply();
    return best;
}

void spi_hw_set_format(uint8_t bpw, bool cpol, bool cpha)
{
    if (bpw < 4 || bpw > 16)
        bpw = 8;
    spi_bpw = bpw;
    spi_cpol = cpol;
    spi_cpha = cpha;
    spi_hw_apply();
}

#define SPI_INFLIGHT 4  // frames queued ahead of the read side (FIFO is 8 deep)

void spi_hw_transfer(const uint8_t *tx, uint8_t *rx, size_t len)
{
    SPI_TypeDef *spi = SPI1;
    const bool wide = spi_bpw > 8;
    const size_t frames = wide ? len / 2 : len;
    if (!frames)
        return;

    // TSIZE = 0: the transfer runs until it is suspended, so the end never
    // depends on EOT timing. Up to SPI_INFLIGHT frames are queued so SCK runs
    // without gaps; every written frame is read back before the next refill.
    spi->CR2 = 0;
    spi->CR1 = SPI_CR1_SSI | SPI_CR1_SPE;
    spi->CR1 = SPI_CR1_SSI | SPI_CR1_SPE | SPI_CR1_CSTART;

    size_t sent = 0, got = 0;
    while (got < frames) {
        while (sent < frames && sent - got < SPI_INFLIGHT && (spi->SR & SPI_SR_TXP)) {
            if (wide) {
                uint16_t v = tx ? (uint16_t)(tx[2 * sent] | (tx[2 * sent + 1] << 8)) : 0;
                *(volatile uint16_t *)&spi->TXDR = v;
            } else {
                *(volatile uint8_t *)&spi->TXDR = tx ? tx[sent] : 0;
            }
            sent++;
        }
        if (spi->SR & SPI_SR_RXP) {
            if (wide) {
                uint16_t v = *(volatile uint16_t *)&spi->RXDR;
                if (rx) {
                    rx[2 * got] = (uint8_t)v;
                    rx[2 * got + 1] = (uint8_t)(v >> 8);
                }
            } else {
                uint8_t v = *(volatile uint8_t *)&spi->RXDR;
                if (rx)
                    rx[got] = v;
            }
            got++;
        }
    }

    // all frames read back, so the last one is fully shifted
    while (!(spi->SR & SPI_SR_TXC)) {}
    spi->CR1 = SPI_CR1_SSI | SPI_CR1_SPE | SPI_CR1_CSUSP;
    while (!(spi->SR & SPI_SR_SUSP)) {}
    spi->IFCR = SPI_IFCR_EOTC | SPI_IFCR_TXTFC | SPI_IFCR_OVRC | SPI_IFCR_SUSPC;
    spi->CR1 = SPI_CR1_SSI;  // SPE=0
}
