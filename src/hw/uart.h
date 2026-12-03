/* uart.h — the two serial links: USART2 to the WiFi module (PA2 TX, PA3 RX) and USART6 to the
 * RS485 transceiver (PC6 TX, PC7 RX, PB12 low = transmit). Receive and transmit are interrupt
 * driven through rings; nothing here blocks. */
#ifndef UART_H
#define UART_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The WiFi module. */
void   mod_uart_init(uint32_t baud);
void   mod_uart_baud(uint32_t baud);                   /* waits for queued bytes to go first */
size_t mod_uart_read(uint8_t *d, size_t max);
size_t mod_uart_write(const uint8_t *d, size_t n);     /* all of it, or 0 if there's no room */
size_t mod_uart_room(void);
uint32_t mod_uart_errors(void);                        /* overrun, framing, noise; lost bytes */

/* RS485. format: 0 = 8N1, 1 = 8E1, 2 = 8O1, 3 = 8N2 (the same numbers as config.h's CFG_8N1..). */
void     rs485_init(uint32_t baud, int format);
size_t   rs485_read(uint8_t *d, size_t max);
size_t   rs485_write(const uint8_t *d, size_t n);      /* all or 0; drives PB12 low, and back
                                                          high from the interrupt at the end of
                                                          the last stop bit */
bool     rs485_tx_idle(void);                          /* nothing queued, the line released */
uint32_t rs485_quiet_us(void);                         /* since the last byte heard (or sent) */
uint32_t rs485_errors(void);

#endif
