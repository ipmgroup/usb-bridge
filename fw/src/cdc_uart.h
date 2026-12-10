// SPDX-License-Identifier: CC0-1.0
// Two USB CDC-ACM serial ports bridged to hardware UARTs, like the Pico board.
//   ttyACM first  (CDC 0) -> LPUART1  TX D1 / PG7, RX D0 / PG8   (AF8)
//   ttyACM second (CDC 1) -> USART2   TX D53 / PD5, RX D52 / PD6 (AF7, CN9 pins 6/4)
// A port claims its pins on open (DTR set); CDC 0 then blocks GPIO lines 0/1.
#ifndef CDC_UART_H_
#define CDC_UART_H_

void cdc_uart_init(void);
void cdc_uart_task(void);

#endif
