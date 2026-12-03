/* gateway.h — Modbus TCP clients from net, through Stopbit's modbus (one request on the line at
 * a time), to the controller's line (RS485 or RS232) and back. A client may write only if its address is in the write list; an
 * empty list lets nobody write. Its own requests are poll's two reads, passed in by main through
 * gateway_local (tests/host.sh checks nothing else calls it or modbus_local). */
#ifndef GATEWAY_H
#define GATEWAY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "modbus.h"
#include "net.h"

void gateway_init(net_t *net, const cfg_t *cfg);           /* also opens the controller's line */
void gateway_data(uint16_t rport, uint32_t ip, const uint8_t *d, size_t n, uint32_t now_ms);
void gateway_closed(uint16_t rport);
void gateway_poll(uint32_t now_ms);                        /* the line's bytes in, modbus_poll */
/* The write list or the line settings changed: re-decide may_write per client, and re-open the
 * line if its port, speed or format changed. */
void gateway_settings(const cfg_t *cfg);
void gateway_stats(mb_stats_t *s, uint8_t *clients);
/* Client i (0 .. MB_CLIENTS-1): false if the slot is free. */
bool gateway_client(int i, uint32_t *ip, bool *may_write);
bool gateway_alarm(void);                                  /* the last 3 requests timed out */
/* A request of the CMM's own (poll's reads): queued behind the clients' with the line timeout;
 * false if the queue is full or unit isn't 1-247. Its reply (status 0, the PDU) or failure
 * (status -1) goes to the handler with tag, from inside gateway_poll. */
bool gateway_local(uint8_t unit, const uint8_t *pdu, uint16_t len, uint32_t tag);
void gateway_local_handler(void (*fn)(uint32_t tag, int status, const uint8_t *pdu, size_t n));

#endif
