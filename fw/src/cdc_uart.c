// SPDX-License-Identifier: CC0-1.0
// Two USB CDC-ACM serial ports bridged to hardware UARTs, like the Pico board.
// RX runs from the UART interrupt into a ring buffer, so long SPI transfers in
// the main loop do not overflow the 8-byte hardware FIFO.
#include <string.h>
#include "tusb.h"
#include "board_io.h"
#include "cdc_uart.h"
#include "dln2/dln2.h"

#define RX_RING 1024u  // power of two

struct cdc_uart {
    USART_TypeDef *uart;
    IRQn_Type irq;
    bool lpuart;
    GPIO_TypeDef *port;
    uint8_t tx_pin, rx_pin, af;
    int dln2_tx, dln2_rx;  // DLN2 pin numbers, -1 = not a DLN2 line
    bool open;
    volatile uint32_t head, tail;
    uint8_t ring[RX_RING];
};

static struct cdc_uart ports[CFG_TUD_CDC] = {
    { .uart = LPUART1, .irq = LPUART1_IRQn, .lpuart = true,  .port = GPIOG,
      .tx_pin = 7, .rx_pin = 8, .af = 8, .dln2_tx = 1, .dln2_rx = 0 },
    { .uart = USART2,  .irq = USART2_IRQn,  .lpuart = false, .port = GPIOD,
      .tx_pin = 5, .rx_pin = 6, .af = 7, .dln2_tx = -1, .dln2_rx = -1 },
};

static void port_pin_af(GPIO_TypeDef *port, uint pin, uint af, bool pullup)
{
    volatile uint32_t *afr = &port->AFR[pin >> 3];
    uint sh4 = 4u * (pin & 7u), sh2 = 2u * pin;
    __disable_irq();
    *afr = (*afr & ~(0xfu << sh4)) | (af << sh4);
    port->PUPDR = (port->PUPDR & ~(3u << sh2)) | ((pullup ? 1u : 0u) << sh2);
    port->MODER = (port->MODER & ~(3u << sh2)) | (2u << sh2);
    __enable_irq();
}

static void port_pin_input(GPIO_TypeDef *port, uint pin)
{
    uint sh2 = 2u * pin;
    __disable_irq();
    port->MODER &= ~(3u << sh2);
    port->PUPDR &= ~(3u << sh2);
    __enable_irq();
}

static void uart_irq(struct cdc_uart *p)
{
    USART_TypeDef *u = p->uart;
    while (u->ISR & USART_ISR_RXNE_RXFNE) {
        uint8_t c = (uint8_t)u->RDR;
        uint32_t h = p->head;
        if (h - p->tail < RX_RING) {
            p->ring[h & (RX_RING - 1)] = c;
            p->head = h + 1;
        }
    }
    u->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_PECF;
}

void LPUART1_IRQHandler(void);
void LPUART1_IRQHandler(void) { uart_irq(&ports[0]); }
void USART2_IRQHandler(void);
void USART2_IRQHandler(void) { uart_irq(&ports[1]); }

static void uart_configure(struct cdc_uart *p, cdc_line_coding_t const *lc)
{
    USART_TypeDef *u = p->uart;
    const uint32_t fck = SystemCoreClock;  // PCLK1 = PCLK3 = SYSCLK, reset clock mux
    uint32_t baud = lc->bit_rate ? lc->bit_rate : 115200;

    u->CR1 = 0;

    uint32_t cr1 = USART_CR1_FIFOEN | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE_RXFNEIE;
    uint8_t data_bits = lc->data_bits;
    bool parity = lc->parity == 1 || lc->parity == 2;
    // M1:M0 = 00 -> 8 bits incl. parity, 01 -> 9 bits, 10 -> 7 bits
    uint total = (data_bits == 7 ? 7 : 8) + (parity ? 1 : 0);
    if (total == 9)
        cr1 |= USART_CR1_M0;
    else if (total == 7)
        cr1 |= USART_CR1_M1;
    if (parity)
        cr1 |= USART_CR1_PCE | (lc->parity == 1 ? USART_CR1_PS : 0);

    u->CR2 = lc->stop_bits == 2 ? USART_CR2_STOP_1 : 0;
    u->CR3 = 0;

    if (p->lpuart) {
        // BRR = 256 * f / (presc * baud), valid range 0x300 .. 0xFFFFF
        static const uint16_t presc_div[] = { 1, 2, 4, 6, 8, 10, 12, 16, 32, 64, 128, 256 };
        uint i = 0;
        uint64_t brr;
        do {
            brr = ((uint64_t)fck * 256u / presc_div[i] + baud / 2) / baud;
        } while (brr > 0xFFFFFu && ++i < TU_ARRAY_SIZE(presc_div));
        u->PRESC = i;
        u->BRR = (uint32_t)brr;
    } else {
        u->PRESC = 0;
        u->BRR = (fck + baud / 2) / baud;  // oversampling 16
    }
    u->CR1 = cr1;
    u->CR1 = cr1 | USART_CR1_UE;
}

static void uart_close(uint itf)
{
    struct cdc_uart *p = &ports[itf];
    if (!p->open)
        return;
    NVIC_DisableIRQ(p->irq);
    p->uart->CR1 = 0;
    port_pin_input(p->port, p->tx_pin);
    port_pin_input(p->port, p->rx_pin);
    if (p->dln2_tx >= 0) {
        dln2_pin_free(p->dln2_tx, DLN2_MODULE_UART);
        dln2_pin_free(p->dln2_rx, DLN2_MODULE_UART);
    }
    p->open = false;
}

static void uart_open(uint itf)
{
    struct cdc_uart *p = &ports[itf];
    if (p->open)
        return;

    // There's no way to tell the host that the pins are in use
    if (p->dln2_tx >= 0) {
        if (dln2_pin_request(p->dln2_tx, DLN2_MODULE_UART))
            return;
        if (dln2_pin_request(p->dln2_rx, DLN2_MODULE_UART)) {
            dln2_pin_free(p->dln2_tx, DLN2_MODULE_UART);
            return;
        }
    }

    if (p->lpuart)
        RCC->APB3ENR |= RCC_APB3ENR_LPUART1EN;
    else
        RCC->APB1ENR1 |= RCC_APB1ENR1_USART2EN;
    (void)RCC->APB1ENR1;

    port_pin_af(p->port, p->tx_pin, p->af, false);
    port_pin_af(p->port, p->rx_pin, p->af, true);

    cdc_line_coding_t lc;
    tud_cdc_n_get_line_coding(itf, &lc);
    p->head = p->tail = 0;
    uart_configure(p, &lc);
    NVIC_SetPriority(p->irq, 1);
    NVIC_EnableIRQ(p->irq);
    p->open = true;
}

void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *lc)
{
    if (itf < CFG_TUD_CDC && ports[itf].open)
        uart_configure(&ports[itf], lc);
}

// Called with dtr=true when the host opens the port, dtr=false on close.
void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
    (void)rts;
    if (itf >= CFG_TUD_CDC)
        return;
    if (dtr)
        uart_open(itf);
    else
        uart_close(itf);
}

void tud_cdc_send_break_cb(uint8_t itf, uint16_t duration_ms)
{
    // Linux sends 0xffff to start a break and 0 to stop it; the STM32 can only
    // send a single break frame.
    if (itf < CFG_TUD_CDC && ports[itf].open && duration_ms)
        ports[itf].uart->RQR = USART_RQR_SBKRQ;
}

void cdc_uart_init(void)
{
    for (uint i = 0; i < CFG_TUD_CDC; i++)
        ports[i].open = false;
}

void cdc_uart_task(void)
{
    for (uint itf = 0; itf < CFG_TUD_CDC; itf++) {
        struct cdc_uart *p = &ports[itf];
        if (!p->open)
            continue;

        // UART -> USB
        uint32_t n = p->head - p->tail;
        if (n) {
            uint32_t avail = tud_cdc_n_write_available(itf);
            if (n > avail)
                n = avail;
            while (n) {
                uint32_t t = p->tail & (RX_RING - 1);
                uint32_t chunk = RX_RING - t;
                if (chunk > n)
                    chunk = n;
                tud_cdc_n_write(itf, &p->ring[t], chunk);
                p->tail += chunk;
                n -= chunk;
            }
            tud_cdc_n_write_flush(itf);
        }

        // USB -> UART
        uint8_t c;
        while ((p->uart->ISR & USART_ISR_TXE_TXFNF) && tud_cdc_n_read(itf, &c, 1))
            p->uart->TDR = c;
    }
}
