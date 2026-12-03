/* at.h — the MXCHIP AT byte stream from the module, split into events. Pure C.
 * Lines end in \r or \n (empty lines ignored). A '>' at the start of a line is the send prompt
 * (no line end follows it). "+CIPEVENT:SOCKET,..." carries raw bytes, counted by length. */
#ifndef AT_H
#define AT_H
#include <stddef.h>
#include <stdint.h>
#define AT_LINE_MAX 256
#define AT_DATA_MAX 1100
typedef enum {
    AT_OK, AT_ERROR, AT_PROMPT, AT_LINE,           /* LINE: any other line, text in data/len */
    AT_DATA,                                       /* rport, data, len */
    AT_CONNECTED, AT_CLOSED,                       /* ip, rport */
    AT_STATION_UP, AT_STATION_DOWN,
    AT_OVERFLOW                                    /* a line too long: dropped up to its end (overflows counts lines) */
} at_kind_t;
typedef struct {
    at_kind_t kind;
    uint8_t   id;        /* DATA: the socket id the module gave (0 for server clients) */
    uint16_t  rport;
    uint32_t  ip;        /* network order */
    const uint8_t *data; /* LINE: text without the line end, NUL-terminated; DATA: bytes */
    uint16_t  len;
} at_event_t;
typedef void (*at_cb_t)(void *ctx, const at_event_t *ev);
typedef struct {
    uint8_t  buf[AT_DATA_MAX + 1];
    uint16_t n;
    uint16_t want;          /* DATA bytes still to read */
    uint16_t rport;
    uint8_t  id;
    uint8_t  mode;          /* internal */
    uint8_t  client_ids;    /* bit i: socket id i is a tcp_client (SOCKET,<id>,<len>, form).
                               Project 1 uses none: every SOCKET event is the server form
                               SOCKET,<id>,<rport>,<len>, */
    uint32_t overflows;
} at_rx_t;
void at_rx_init(at_rx_t *r);
void at_rx_feed(at_rx_t *r, const uint8_t *d, size_t n, at_cb_t cb, void *ctx);
#endif
