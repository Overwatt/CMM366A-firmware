/* Host test for the AT byte-stream parser (src/app/at.c). */
#include "at.h"
#include "ip4.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOGMAX 400000
typedef struct { char log[LOGMAX]; size_t n; int count[AT_OVERFLOW + 1]; size_t datalen; uint8_t bytes[4096]; } rec_t;

static void on_ev(void *ctx, const at_event_t *e)
{
    rec_t *r = ctx;
    r->count[e->kind]++;
    r->n += (size_t)snprintf(r->log + r->n, LOGMAX - r->n, "K%d id%u p%u ip%08x len%u:",
                             e->kind, e->id, e->rport, (unsigned)e->ip, e->len);
    if (e->kind == AT_LINE) { assert(e->data[e->len] == 0); }
    if (e->kind == AT_LINE || e->kind == AT_DATA)
        for (unsigned i = 0; i < e->len; i++)
            r->n += (size_t)snprintf(r->log + r->n, LOGMAX - r->n, "%02x", e->data[i]);
    if (e->kind == AT_DATA) { assert(r->datalen + e->len <= sizeof r->bytes); memcpy(r->bytes + r->datalen, e->data, e->len); r->datalen += e->len; }
    r->log[r->n++] = '\n'; r->log[r->n] = 0;
}
static uint32_t ip(const char *s) { uint32_t v; assert(ip4_parse(s, &v)); return v; }

static rec_t *run(const void *d, size_t n, size_t step)
{
    static rec_t r; at_rx_t rx;
    memset(&r, 0, sizeof r); at_rx_init(&rx);
    for (size_t i = 0; i < n; i += step) at_rx_feed(&rx, (const uint8_t *)d + i, n - i < step ? n - i : step, on_ev, &r);
    return &r;
}
static void expect(const char *got, const char *want)
{
    if (strcmp(got, want)) { printf("got:\n%s\nwant:\n%s\n", got, want); exit(1); }
}

static const char SOCK[] = "\r\n+CIPEVENT:SOCKET,0,59485,12,\r\n\x00\x00\x00\x06\x01\x03\r\n\x00\x02\r\n";
static const char SOCKEV[] = "K4 id0 p59485 ip00000000 len12:0d0a000000060103" "0d0a0002\n";

static void same_split(const char *s, size_t n)
{
    static char want[LOGMAX];
    strcpy(want, run(s, n, n)->log);
    expect(run(s, n, 1)->log, want);                        /* one byte at a time */
    for (size_t k = 1; k < n; k++) {                        /* every two-chunk split */
        at_rx_t rx; static rec_t r; memset(&r, 0, sizeof r); at_rx_init(&rx);
        at_rx_feed(&rx, (const uint8_t *)s, k, on_ev, &r);
        at_rx_feed(&rx, (const uint8_t *)s + k, n - k, on_ev, &r);
        expect(r.log, want);
    }
}

static size_t count_str(const uint8_t *h, size_t n, const char *needle)
{
    size_t c = 0, m = strlen(needle);
    for (size_t i = 0; i + m <= n; i++) if (!memcmp(h + i, needle, m)) c++;
    return c;
}

int main(void)
{
    /* 1 */ expect(run("AT\r\r\nOK\r\n", 9, 9)->log, "K3 id0 p0 ip00000000 len2:4154\nK0 id0 p0 ip00000000 len0:\n");
    /* 2 */
    { rec_t *r = run("AT+CIPSEND=1,59493,4\r>", 22, 22); assert(r->count[AT_LINE] == 1 && r->count[AT_PROMPT] == 1);
      assert(strstr(r->log, "K2 ") > strstr(r->log, "K3 ")); }
    /* 3 */ expect(run(SOCK, sizeof SOCK - 1, sizeof SOCK)->log, SOCKEV);
    /* 4,5 */ same_split(SOCK, sizeof SOCK - 1);
    same_split("AT+CIPSEND=1,59493,4\r>\r\nOK\r\n+WEVENT:STATION_UP\r\n", 45);
    /* 6 */ { rec_t *r = run("\r\n+CIPEVENT:CLIENT,CONNECTED,192.0.2.19,59485\r\n", 46, 46);
              char w[80]; snprintf(w, sizeof w, "K5 id0 p59485 ip%08x len0:\n", (unsigned)ip("192.0.2.19")); expect(r->log, w); }
    /* 7 */ { rec_t *r = run("+CIPEVENT:CLIENT,CLOSED,192.0.2.19,7\r\n", 38, 38);
              char w[80]; snprintf(w, sizeof w, "K6 id0 p7 ip%08x len0:\n", (unsigned)ip("192.0.2.19")); expect(r->log, w); }
    /* bad address or port: an ordinary line */
    { rec_t *r = run("+CIPEVENT:CLIENT,CONNECTED,192.0.2.999,7\r\n+CIPEVENT:CLIENT,CLOSED,192.0.2.1,65536\r\n", 83, 83);
      assert(r->count[AT_LINE] == 2 && !r->count[AT_CONNECTED] && !r->count[AT_CLOSED]); }
    /* 8 */ { rec_t *r = run("+WEVENT:STATION_UP\r\n+WEVENT:STATION_DOWN\r\nERROR\r\n", 50, 50);
              assert(r->count[AT_STATION_UP] == 1 && r->count[AT_STATION_DOWN] == 1 && r->count[AT_ERROR] == 1); }
    /* '>' mid-line is text */
    { rec_t *r = run("a>b\r\n", 5, 5); expect(r->log, "K3 id0 p0 ip00000000 len3:613e62\n"); }
    /* 9 */ { char big[400]; memset(big, 'x', 300); strcpy(big + 300, "\r\nOK\r\n");
              rec_t *r = run(big, 306, 306); expect(r->log, "K9 id0 p0 ip00000000 len0:\nK0 id0 p0 ip00000000 len0:\n");
              r = run(big, 306, 1); assert(r->count[AT_OVERFLOW] == 1 && r->count[AT_OK] == 1); }
    /* 10 */ { static char s[2100 + 64]; size_t n = (size_t)snprintf(s, sizeof s, "+CIPEVENT:SOCKET,0,1234,2000,");
               for (int i = 0; i < 2000; i++) s[n++] = (char)(i * 7 + (i >> 8));
               memcpy(s + n, "\r\nOK\r\n", 6); n += 6;
               static at_rx_t rx; static rec_t r; memset(&r, 0, sizeof r); at_rx_init(&rx);
               at_rx_feed(&rx, (const uint8_t *)s, n, on_ev, &r);
               assert(r.count[AT_DATA] == 2 && r.datalen == 2000 && r.count[AT_OK] == 1);
               const char *p1 = strstr(r.log, "K4 id0 p1234 ip00000000 len1100:");
               const char *p2 = strstr(r.log, "K4 id0 p1234 ip00000000 len900:");
               assert(p1 && p2 && p1 < p2);               /* both pieces: same id and rport, 1100 then 900 */
               assert(!memcmp(r.bytes, s + 29, 2000));
               rec_t *r2 = run(s, n, 1); assert(!strcmp(r2->log, r.log)); }
    /* 11 */ { FILE *f = fopen("tests/data/at_session.txt", "r"); assert(f);
               static uint8_t sess[20000]; size_t n = 0; unsigned v; char hx[3] = {0};
               int c; while ((c = fgetc(f)) != EOF) { if (c == '\n') continue; hx[0] = (char)c; hx[1] = (char)fgetc(f); sscanf(hx, "%x", &v); assert(n < sizeof sess); sess[n++] = (uint8_t)v; }
               fclose(f);
               assert(n > 1000);
               rec_t *r = run(sess, n, n);
               /* the one overlong line is a 982-byte echo of an unsent payload (module quirk): dropped, parser stays in sync */
               assert(r->count[AT_OVERFLOW] == 1);
               assert(count_str(sess, n, "+CIPEVENT:SOCKET") == (size_t)r->count[AT_DATA]);
               assert(count_str(sess, n, "CLIENT,CONNECTED") == (size_t)r->count[AT_CONNECTED]);
               assert(count_str(sess, n, "CLIENT,CLOSED") == (size_t)r->count[AT_CLOSED]);
               assert(r->count[AT_DATA] > 0 && r->count[AT_CONNECTED] > 0);
               static char want[LOGMAX]; strcpy(want, r->log); expect(run(sess, n, 1)->log, want); }
    /* 12 */ { rec_t *r = run("+CIPEVENT:SOCKET,0,x,5,\r\n", 25, 25); assert(r->count[AT_LINE] == 1 && !r->count[AT_DATA]);
               r = run("+CIPEVENT:SOCKET,0,1,0,\r\nOK\r\n", 29, 29); assert(r->count[AT_LINE] == 1 && !r->count[AT_DATA] && r->count[AT_OK] == 1);
               r = run("+CIPEVENT:SOCKET,0,70000,5,\r\n", 29, 29); assert(!r->count[AT_DATA] && r->count[AT_LINE] == 1); }
    /* a NUL inside a line: never an event line, text kept whole */
    { rec_t *r = run("OK\0junk\r\n", 9, 9); expect(r->log, "K3 id0 p0 ip00000000 len7:4f4b006a756e6b\n");
      const char c[] = "+CIPEVENT:CLIENT,CONNECTED,192.0.2.1,7\0x\r\n"; r = run(c, sizeof c - 1, 1);
      assert(r->count[AT_LINE] == 1 && !r->count[AT_CONNECTED]); }
    /* data containing event-looking text stays data */
    { const char pay[] = "\r\nOK\r\n>+CIPEVENT:CLIENT,CLOSED,192.0.2.1,1\r\n";
      char s[120]; size_t n = (size_t)snprintf(s, sizeof s, "+CIPEVENT:SOCKET,0,1,%u,", (unsigned)(sizeof pay - 1));
      memcpy(s + n, pay, sizeof pay - 1); n += sizeof pay - 1; memcpy(s + n, "\r\n", 2); n += 2;
      for (size_t step = 1; step <= 2; step++) {
          rec_t *r = run(s, n, step);
          assert(r->count[AT_DATA] == 1 && r->datalen == sizeof pay - 1 && !memcmp(r->bytes, pay, sizeof pay - 1));
          assert(!r->count[AT_OK] && !r->count[AT_PROMPT] && !r->count[AT_CLOSED] && !r->count[AT_LINE]);
      } }
    /* client form when the id's bit is set */
    { at_rx_t rx; rec_t r; memset(&r, 0, sizeof r); at_rx_init(&rx); rx.client_ids = 1 << 2;
      const char s[] = "+CIPEVENT:SOCKET,2,3,abc\r\n"; at_rx_feed(&rx, (const uint8_t *)s, sizeof s - 1, on_ev, &r);
      expect(r.log, "K4 id2 p0 ip00000000 len3:616263\n"); }
    puts("at: ok");
    return 0;
}
