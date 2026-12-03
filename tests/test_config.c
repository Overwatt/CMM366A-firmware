/* tests/test_config.c — settings, validation, slot encoding. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "config.h"

static cfg_t sample(void)
{
    cfg_t c; cfg_defaults(&c);
    strcpy(c.wifi_ssid, "plant-net");
    strcpy(c.wifi_pass, "hunter2hunter2");
    for (int i = 0; i < 16; i++) c.web_salt[i] = (uint8_t)(i + 1);
    for (int i = 0; i < 32; i++) c.web_hash[i] = (uint8_t)(0xA0 + i);
    char e[64];
    assert(cfg_set(&c, "writers", "192.0.2.10, 198.51.100.0/24", e, sizeof e));
    c.rs485_baud = 19200; c.rs485_format = CFG_8E1; c.rs485_timeout_ms = 321; c.rs485_turn_ms = 7;
    c.mbtcp_port = 1502; c.http_port = 8080; c.module_baud = 460800;
    return c;
}

static int same(const cfg_t *a, const cfg_t *b)
{
    return !memcmp(a->wifi_ssid, b->wifi_ssid, sizeof a->wifi_ssid) && !memcmp(a->wifi_pass, b->wifi_pass, sizeof a->wifi_pass) &&
        !memcmp(a->web_salt, b->web_salt, 16) && !memcmp(a->web_hash, b->web_hash, 32) &&
        a->writers.n == b->writers.n && !memcmp(a->writers.e, b->writers.e, sizeof a->writers.e) &&
        a->rs485_baud == b->rs485_baud && a->rs485_format == b->rs485_format &&
        a->rs485_timeout_ms == b->rs485_timeout_ms && a->rs485_turn_ms == b->rs485_turn_ms &&
        a->mbtcp_port == b->mbtcp_port && a->http_port == b->http_port && a->module_baud == b->module_baud;
}

static void test_defaults(void)
{
    cfg_t c; cfg_defaults(&c);
    assert(cfg_valid(&c));
    assert(c.wifi_ssid[0] == 0 && c.wifi_pass[0] == 0);
    uint8_t z[32] = {0};
    assert(!memcmp(c.web_hash, z, 32));
    assert(c.writers.n == 0);
    assert(c.rs485_baud == 9600 && c.rs485_format == CFG_8N1 && c.rs485_timeout_ms == 1000 && c.rs485_turn_ms == 0);
    assert(c.mbtcp_port == 502 && c.http_port == 80 && c.module_baud == 115200);
}

static void test_crc(void)
{
    assert(cfg_crc32("123456789", 9) == 0xCBF43926u);
    assert(cfg_crc32("", 0) == 0);
}

static void test_roundtrip(void)
{
    cfg_t c = sample(), d; uint32_t seq = 0;
    assert(cfg_valid(&c));
    uint8_t s[CFG_SLOT_SIZE];
    cfg_encode(&c, 0x01020304u, s);
    assert(s[0] == 0x31 && s[3] == 0x43);       /* little-endian magic */
    assert(cfg_decode(s, &d, &seq));
    assert(seq == 0x01020304u && same(&c, &d));
    assert(s[CFG_SLOT_SIZE - 1] == 0xFF);
}

static void test_flip(void)
{
    cfg_t c = sample(), d; uint32_t seq;
    uint8_t s[CFG_SLOT_SIZE], t[CFG_SLOT_SIZE];
    cfg_encode(&c, 5, s);
    for (int i = 0; i < CFG_SLOT_SIZE; i++)
        for (int bit = 0; bit < 8; bit += 7) {
            memcpy(t, s, sizeof t); t[i] ^= (uint8_t)(1u << bit);
            if (cfg_decode(t, &d, &seq)) assert(same(&c, &d) && seq == 5);
        }
}

static void test_pick(void)
{
    cfg_t a = sample(), b, r; uint32_t seq;
    b = a; b.mbtcp_port = 1503;
    uint8_t sa[CFG_SLOT_SIZE], sb[CFG_SLOT_SIZE];
    cfg_encode(&a, 10, sa); cfg_encode(&b, 11, sb);
    assert(cfg_pick(sa, sb, &r, &seq) == 1 && seq == 11 && r.mbtcp_port == 1503);
    assert(cfg_pick(sb, sa, &r, &seq) == 0 && seq == 11);
    cfg_encode(&a, 0xFFFFFFFFu, sa); cfg_encode(&b, 0, sb);
    assert(cfg_pick(sa, sb, &r, &seq) == 1 && seq == 0);
    cfg_encode(&a, 10, sa); cfg_encode(&b, 11, sb);
    sb[20] ^= 0x55;
    assert(cfg_pick(sa, sb, &r, &seq) == 0 && seq == 10 && same(&r, &a));
    sa[30] ^= 0x55;
    cfg_t d; cfg_defaults(&d);
    assert(cfg_pick(sa, sb, &r, &seq) == -1 && seq == 0 && same(&r, &d));
    memset(sa, 0xFF, sizeof sa); memset(sb, 0xFF, sizeof sb);
    assert(cfg_pick(sa, sb, &r, &seq) == -1 && same(&r, &d));
}

/* Where a save goes when no slot is known to be in use: the slot other than the newest valid
 * one, with its seq + 1, so the save can't be shadowed by an older slot at the next start. */
static void test_save_slot(void)
{
    cfg_t a = sample(), r; uint32_t next, seq;
    uint8_t sa[CFG_SLOT_SIZE], sb[CFG_SLOT_SIZE];
    cfg_encode(&a, 10, sa); cfg_encode(&a, 11, sb);
    assert(cfg_save_slot(sa, sb, &next) == 0 && next == 12);     /* B is newest: A gets 12 */
    cfg_encode(&a, next, sa);
    assert(cfg_pick(sa, sb, &r, &seq) == 0 && seq == 12);        /* ... and wins at the next start */
    assert(cfg_save_slot(sa, sb, &next) == 1 && next == 13);
    memset(sa, 0xFF, sizeof sa);                                 /* A erased, B valid */
    assert(cfg_save_slot(sa, sb, &next) == 0 && next == 12);
    memset(sb, 0xFF, sizeof sb);                                 /* neither valid: A, seq 1 */
    assert(cfg_save_slot(sa, sb, &next) == 0 && next == 1);
    cfg_encode(&a, 7, sa);                                       /* only A */
    assert(cfg_save_slot(sa, sb, &next) == 1 && next == 8);
    sa[40] ^= 1;                                                 /* A corrupt, B erased */
    assert(cfg_save_slot(sa, sb, &next) == 0 && next == 1);
    cfg_encode(&a, 0xFFFFFFFFu, sa); cfg_encode(&a, 0, sb);      /* across the wrap, B (0) is newer */
    assert(cfg_save_slot(sa, sb, &next) == 0 && next == 1);
}

static void test_set(void)
{
    cfg_t c; cfg_defaults(&c);
    char e[80], buf[100];
    assert(cfg_set(&c, "writers", "192.0.2.10, 192.0.2.0/24", e, sizeof e));
    assert(c.writers.n == 2 && c.writers.e[0].write == 1 && c.writers.e[1].write == 1);
    char t[ACL_TEXT]; cfg_writers_text(&c, t);
    assert(!strcmp(t, "192.0.2.10, 192.0.2.0/24"));
    cfg_t before = c;
    assert(!cfg_set(&c, "writers", "192.0.2.300", e, sizeof e) && e[0] && same(&c, &before));
    assert(!cfg_set(&c, "writers", "192.0.2.1 read", e, sizeof e) && same(&c, &before));
    assert(!cfg_set(&c, "writers", "192.0.2.1,", e, sizeof e) && same(&c, &before));
    assert(!cfg_set(&c, "writers", "192.0.2.1, 192.0.2.2, 192.0.2.3, 192.0.2.4, 192.0.2.5, 192.0.2.6, 192.0.2.7, 192.0.2.8, 192.0.2.9", e, sizeof e) && same(&c, &before));
    assert(cfg_set(&c, "writers", "none", e, sizeof e) && c.writers.n == 0);
    assert(cfg_set(&c, "writers", "192.0.2.1", e, sizeof e) && c.writers.n == 1);
    assert(cfg_set(&c, "writers", "", e, sizeof e) && c.writers.n == 0);
    cfg_writers_text(&c, t); assert(t[0] == 0);

    before = c;
    assert(!cfg_set(&c, "rs485_baud", "9601", e, sizeof e) && same(&c, &before));
    assert(!cfg_set(&c, "rs485_baud", "96x", e, sizeof e) && !cfg_set(&c, "rs485_baud", "", e, sizeof e));
    assert(cfg_set(&c, "rs485_baud", "115200", e, sizeof e) && c.rs485_baud == 115200);
    assert(cfg_set(&c, "rs485_format", "8E1", e, sizeof e) && c.rs485_format == CFG_8E1);
    assert(cfg_set(&c, "rs485_format", "8N2", e, sizeof e) && c.rs485_format == CFG_8N2);
    assert(!cfg_set(&c, "rs485_format", "7E1", e, sizeof e) && c.rs485_format == CFG_8N2);
    assert(!cfg_set(&c, "rs485_timeout_ms", "49", e, sizeof e) && !cfg_set(&c, "rs485_timeout_ms", "5001", e, sizeof e));
    assert(cfg_set(&c, "rs485_timeout_ms", "50", e, sizeof e) && c.rs485_timeout_ms == 50);
    assert(!cfg_set(&c, "rs485_turn_ms", "1001", e, sizeof e) && cfg_set(&c, "rs485_turn_ms", "0", e, sizeof e));
    assert(!cfg_set(&c, "http_port", "502", e, sizeof e));
    assert(!cfg_set(&c, "mbtcp_port", "80", e, sizeof e));
    assert(!cfg_set(&c, "mbtcp_port", "0", e, sizeof e) && !cfg_set(&c, "mbtcp_port", "65536", e, sizeof e));
    assert(!cfg_set(&c, "mbtcp_port", "99999999999999999999", e, sizeof e));
    assert(cfg_set(&c, "http_port", "65535", e, sizeof e) && c.http_port == 65535);
    assert(!cfg_set(&c, "module_baud", "9600", e, sizeof e) && cfg_set(&c, "module_baud", "460800", e, sizeof e));
    assert(!cfg_set(&c, "nonsense", "1", e, sizeof e) && e[0]);
    assert(cfg_valid(&c));

    memset(buf, 'a', 33); buf[33] = 0;
    cfg_t k = c;
    assert(!cfg_set(&c, "wifi_ssid", buf, e, sizeof e) && same(&c, &k));
    buf[32] = 0;
    assert(cfg_set(&c, "wifi_ssid", buf, e, sizeof e) && strlen(c.wifi_ssid) == 32);
    assert(!cfg_set(&c, "wifi_ssid", "a,b", e, sizeof e) && !cfg_set(&c, "wifi_ssid", "a\tb", e, sizeof e));
    assert(cfg_set(&c, "wifi_ssid", "", e, sizeof e) && c.wifi_ssid[0] == 0);
    memset(buf, 'p', 64); buf[64] = 0;
    assert(cfg_set(&c, "wifi_pass", buf, e, sizeof e) && strlen(c.wifi_pass) == 64);
    memset(buf, 'p', 65); buf[65] = 0;
    assert(!cfg_set(&c, "wifi_pass", buf, e, sizeof e) && strlen(c.wifi_pass) == 64);
    assert(!cfg_set(&c, "wifi_pass", "short", e, sizeof e) && !cfg_set(&c, "wifi_pass", "pass,word1", e, sizeof e));
    assert(cfg_set(&c, "wifi_pass", "", e, sizeof e) && c.wifi_pass[0] == 0);
    /* tiny err buffer must not overflow */
    char tiny[4]; assert(!cfg_set(&c, "nonsense", "1", tiny, sizeof tiny) && strlen(tiny) == 3);
    assert(!cfg_set(&c, "nonsense", "1", NULL, 0));
}

static void test_no_stale_tail(void)
{
    cfg_t c; cfg_defaults(&c);
    char e[80]; uint8_t slot[CFG_SLOT_SIZE];
    const char *vals[] = { "", "ninechars" };
    for (int k = 0; k < 2; k++) {
        assert(cfg_set(&c, "wifi_pass", "twentycharpassword1", e, sizeof e));
        assert(cfg_set(&c, "wifi_ssid", "long-ssid-name-here", e, sizeof e));
        assert(cfg_set(&c, "wifi_pass", vals[k], e, sizeof e));
        assert(cfg_set(&c, "wifi_ssid", "s", e, sizeof e));
        for (size_t i = strlen(c.wifi_pass); i < sizeof c.wifi_pass; i++) assert(c.wifi_pass[i] == 0);
        for (size_t i = strlen(c.wifi_ssid); i < sizeof c.wifi_ssid; i++) assert(c.wifi_ssid[i] == 0);
        cfg_encode(&c, 1, slot);
        for (size_t i = 12 + 33 + strlen(c.wifi_pass); i < 12 + 33 + 65; i++) assert(slot[i] == 0);
        for (size_t i = 12 + strlen(c.wifi_ssid); i < 12 + 33; i++) assert(slot[i] == 0);
    }
    /* garbage after the NUL in RAM never reaches the slot */
    memset(c.wifi_pass, 'Z', sizeof c.wifi_pass); c.wifi_pass[0] = 0;
    cfg_encode(&c, 1, slot);
    for (size_t i = 12 + 33; i < 12 + 33 + 65; i++) assert(slot[i] == 0);
}

static void test_valid(void)
{
    cfg_t c; cfg_defaults(&c);
    memset(c.wifi_ssid, 'x', sizeof c.wifi_ssid); assert(!cfg_valid(&c)); c.wifi_ssid[0] = 0;
    memset(c.wifi_pass, 'x', sizeof c.wifi_pass); assert(!cfg_valid(&c)); c.wifi_pass[0] = 0;
    c.http_port = c.mbtcp_port; assert(!cfg_valid(&c));
}

struct cap { char all[4096]; };
static void grab(void *ctx, const char *text) { struct cap *k = ctx; strcat(k->all, text); strcat(k->all, "\n"); }

static void test_show(void)
{
    cfg_t c = sample(); struct cap k; k.all[0] = 0;
    cfg_show(&c, grab, &k);
    assert(strstr(k.all, "writers 192.0.2.10, 198.51.100.0/24\n"));
    assert(strstr(k.all, "rs485_baud 19200\n") && strstr(k.all, "rs485_format 8E1\n"));
    assert(strstr(k.all, "wifi_ssid plant-net\n"));
    assert(strstr(k.all, "wifi_pass set\n") && strstr(k.all, "web_password set\n"));
    assert(!strstr(k.all, "hunter2"));
    uint8_t h[32]; memcpy(h, c.web_hash, 32);
    for (int i = 0; i + 4 <= 32; i++) assert(!memmem(k.all, strlen(k.all), h + i, 4));
    cfg_defaults(&c); k.all[0] = 0; cfg_show(&c, grab, &k);
    assert(strstr(k.all, "wifi_pass not set\n") && strstr(k.all, "web_password not set\n"));
    assert(strstr(k.all, "writers \n") || strstr(k.all, "writers none\n"));
}

int main(void)
{
    test_defaults(); test_crc(); test_roundtrip(); test_flip(); test_pick(); test_save_slot();
    test_set(); test_no_stale_tail(); test_valid(); test_show();
    puts("OK");
    return 0;
}
