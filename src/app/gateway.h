/* gateway.h — Modbus TCP clients from net, through Stopbit's modbus (one request on the line at
 * a time), to RS485 and back. A client may write only if its address is in the write list; an
 * empty list lets nobody write. The gateway sends no requests of its own. */
#ifndef GATEWAY_H
#define GATEWAY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "modbus.h"
#include "net.h"

void gateway_init(net_t *net, const cfg_t *cfg);           /* also sets up the RS485 line */
void gateway_data(uint16_t rport, uint32_t ip, const uint8_t *d, size_t n, uint32_t now_ms);
void gateway_closed(uint16_t rport);
void gateway_poll(uint32_t now_ms);                        /* RS485 bytes in, modbus_poll */
/* The write list or the line settings changed: re-decide may_write per client, and re-open the
 * line if its speed or format changed. */
void gateway_settings(const cfg_t *cfg);
void gateway_stats(mb_stats_t *s, uint8_t *clients);
/* Client i (0 .. MB_CLIENTS-1): false if the slot is free. */
bool gateway_client(int i, uint32_t *ip, bool *may_write);
bool gateway_alarm(void);                                  /* the last 3 requests timed out */

#endif
