/* main.c — CMM366A open firmware: start-up and the main loop. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stm32f2xx.h"
#include "tusb.h"
#include "board.h"
#include "uart.h"
#include "eeprom.h"
#include "console.h"
#include "config.h"
#include "settings.h"
#include "net.h"
#include "gateway.h"
#include "ip4.h"
#include "version.h"
#include "web.h"
#include "auth.h"
#include "rng.h"

extern uint32_t _sidata, _sdata, _edata, _ebss;

void OTG_FS_IRQHandler(void) { tud_int_handler(0); }

static cfg_t cfg;                     /* the settings in effect */
static bool dirty;                    /* changed since the last save */
static settings_origin_t origin;

static net_t net;

/* The settings in effect, applied live: the gateway (write list, RS485 line) and the module
 * (WiFi, ports, speed; net restarts the module only if one of those changed). */
static void apply(void) {
    gateway_settings(&cfg);
    net_configure(&net, cfg.wifi_ssid, cfg.wifi_pass, cfg.mbtcp_port, cfg.http_port, cfg.module_baud);
}

/* The last bytes to and from the module, for `modlog` (debugging). A marker byte starts each run
 * in one direction. Lines holding "WJAP=" (the WiFi password) are hidden when printed. */
#define TRACE 4096
static uint8_t trace[TRACE];
static uint32_t trace_n;
static uint8_t trace_dir;
static void trace_add(uint8_t dir, const uint8_t *d, size_t n) {
    if (dir != trace_dir) { trace[trace_n++ % TRACE] = dir; trace_dir = dir; }
    for (size_t i = 0; i < n; i++) trace[trace_n++ % TRACE] = d[i];
}
static void cmd_modlog(int argc, char **argv) {
    (void)argc; (void)argv;
    uint32_t start = trace_n > TRACE ? trace_n - TRACE : 0;
    char line[160];
    size_t k = 0;
    bool hide = false;
    for (uint32_t i = start; i < trace_n; i++) {
        uint8_t c = trace[i % TRACE];
        char t[8];
        if (c == 1 || c == 2) { snprintf(t, sizeof t, "\r\n%s ", c == 1 ? "TX" : "RX"); hide = false; }
        else if (c == '\r') { snprintf(t, sizeof t, "\\r"); hide = false; }
        else if (c == '\n') { snprintf(t, sizeof t, "\\n"); hide = false; }
        else if (hide) t[0] = 0;
        else if (c >= 0x20 && c < 0x7F) { t[0] = (char)c; t[1] = 0; }
        else snprintf(t, sizeof t, "\\x%02x", c);
        size_t tl = strlen(t);
        if (k + tl >= sizeof line - 10) { console_write(line, k); k = 0; }
        memcpy(line + k, t, tl);
        k += tl;
        if (k >= 5 && !memcmp(line + k - 5, "WJAP=", 5)) {
            memcpy(line + k, "<hidden>", 8);
            k += 8;
            hide = true;
        }
    }
    console_write(line, k);
    console_printf("\r\n");
}

static size_t io_write(void *ctx, const uint8_t *d, size_t n) {
    (void)ctx;
    size_t k = mod_uart_write(d, n);
    if (k) trace_add(1, d, k);
    return k;
}
static size_t io_room(void *ctx) { (void)ctx; return mod_uart_room(); }
static void io_power(void *ctx, bool on) { (void)ctx; board_module_power(on); }
static void io_baud(void *ctx, uint32_t baud) { (void)ctx; mod_uart_baud(baud); }
static void io_data(void *ctx, int kind, uint16_t rport, uint32_t ip, const uint8_t *d, size_t n) {
    (void)ctx;
    if (kind == NET_KIND_MODBUS) gateway_data(rport, ip, d, n, board_ms());
    else if (kind == NET_KIND_HTTP) web_data(rport, d, n, board_ms());
    else net_close(&net, rport);
}
static void io_closed(void *ctx, int kind, uint16_t rport) {
    (void)ctx;
    if (kind == NET_KIND_MODBUS) gateway_closed(rport);
    else if (kind == NET_KIND_HTTP) web_closed(rport);
}

/* The page saved new settings into cfg: they are saved and in effect. */
static void web_changed(void) {
    dirty = false;
    apply();
}

/* The LEDs: WiFi blinks while joining and is lit once up; LINK while a Modbus TCP client is
 * connected; ALARM after 3 timeouts in a row. */
static void leds(uint32_t now) {
    net_status_t ns;
    net_status(&net, &ns);
    board_led(LED_WIFI, ns.state == NET_UP || (ns.state == NET_JOINING && !ns.no_ssid && (now / 250) % 2));
    mb_stats_t g;
    uint8_t ncl;
    gateway_stats(&g, &ncl);
    board_led(LED_LINK, ncl > 0);
    board_led(LED_ALARM, gateway_alarm());
}

/* ------------------------------------------------------------- commands -- */

static void cmd_status(int argc, char **argv) {
    (void)argc; (void)argv;
    uint32_t s = board_ms() / 1000;
    uint32_t flash = (uint32_t)&_sidata - FLASH_BASE + ((uint32_t)&_edata - (uint32_t)&_sdata);
    uint32_t ram = (uint32_t)&_ebss - SRAM_BASE;
    console_printf("firmware %s, up %lud %02lu:%02lu:%02lu, last restart: %s\r\n", FW_VERSION,
                   (unsigned long)(s / 86400), (unsigned long)(s / 3600 % 24), (unsigned long)(s / 60 % 60),
                   (unsigned long)(s % 60), board_reset_cause());
    console_printf("clock: %s, core %lu MHz\r\n", board_hse_ok() ? "8 MHz crystal" : "internal RC (crystal failed)",
                   (unsigned long)(SystemCoreClock / 1000000));
    console_printf("flash used %lu KB, RAM used %lu KB (static)\r\n", (unsigned long)(flash + 1023) / 1024,
                   (unsigned long)(ram + 1023) / 1024);
    console_printf("serial errors: module %lu, RS485 %lu\r\n", (unsigned long)mod_uart_errors(),
                   (unsigned long)rs485_errors());
    static const char *const from[] = {"loaded", "defaults (none saved)", "defaults (stock's settings erased)",
                                       "defaults (EEPROM read failed)"};
    static const char *const states[] = {"off", "powering on", "probing", "setting up", "joining",
                                         "opening servers", "up", "restarting"};
    net_status_t ns;
    net_status(&net, &ns);
    char ip[16] = "none";
    if (ns.ip) ip4_fmt(ns.ip, ip);
    console_printf("wifi: %s, address %s, signal %d dBm, %u clients; module restarts %lu, command errors %lu, "
                   "send errors %lu, dropped %lu\r\n",
                   ns.state == NET_JOINING && ns.no_ssid ? "no network set (use wifi)" : states[ns.state & 7], ip,
                   ns.rssi, ns.clients, (unsigned long)ns.restarts, (unsigned long)ns.cmd_errors,
                   (unsigned long)ns.send_errors, (unsigned long)ns.dropped);
    mb_stats_t g;
    uint8_t ncl;
    gateway_stats(&g, &ncl);
    console_printf("gateway: %u clients; requests %lu, replies %lu, exceptions %lu, timeouts %lu, refused %lu, busy %lu%s\r\n",
                   ncl, (unsigned long)g.requests, (unsigned long)g.replies, (unsigned long)g.exceptions,
                   (unsigned long)g.timeouts, (unsigned long)g.refused, (unsigned long)g.busy,
                   gateway_alarm() ? "; ALARM: the last 3 requests timed out" : "");
    if (settings_seq())
        console_printf("settings: save %lu in use%s\r\n", (unsigned long)settings_seq(), dirty ? ", unsaved changes" : "");
    else
        console_printf("settings: %s%s\r\n", from[origin], dirty ? ", unsaved changes" : "");
}

static void show_line(void *ctx, const char *text) { (void)ctx; console_printf("  %s\r\n", text); }
static void cmd_show(int argc, char **argv) {
    (void)argc; (void)argv;
    cfg_show(&cfg, show_line, NULL);
    if (dirty) console_printf("(unsaved: type save to keep them)\r\n");
}

static void cmd_set(int argc, char **argv) {
    if (argc < 2) { console_printf("usage: set <name> <value>   (names: see show)\r\n"); return; }
    if (!strcmp(argv[1], "wifi_pass") || !strcmp(argv[1], "wifi_ssid")) {
        console_printf("use the wifi command (it doesn't echo the password)\r\n");
        return;
    }
    char value[200] = "";                 /* the rest of the line: writers may hold spaces */
    for (int i = 2; i < argc; i++) {
        if (i > 2) strncat(value, " ", sizeof value - strlen(value) - 1);
        strncat(value, argv[i], sizeof value - strlen(value) - 1);
    }
    char err[120];
    if (!cfg_set(&cfg, argv[1], value, err, sizeof err)) { console_printf("%s\r\n", err); return; }
    dirty = true;
    apply();
    console_printf("ok (in effect now; type save to keep it after a restart)\r\n");
}

static char wifi_ssid[CFG_SSID_MAX + 1];
static void wifi_pass_done(const char *line) {
    if (!line) { memset(wifi_ssid, 0, sizeof wifi_ssid); console_printf("cancelled\r\n"); return; }
    cfg_t t = cfg;
    char err[120];
    bool ok = cfg_set(&t, "wifi_ssid", wifi_ssid, err, sizeof err) && cfg_set(&t, "wifi_pass", line, err, sizeof err);
    memset(wifi_ssid, 0, sizeof wifi_ssid);
    if (!ok) { memset(&t, 0, sizeof t); console_printf("%s\r\n", err); return; }
    cfg = t;
    memset(&t, 0, sizeof t);
    dirty = true;
    apply();
    console_printf("ok (type save to keep it after a restart)\r\n");
}
static void wifi_ssid_done(const char *line) {
    if (!line) { console_printf("cancelled\r\n"); return; }
    if (strlen(line) > CFG_SSID_MAX) { console_printf("a network name is at most %d characters\r\n", CFG_SSID_MAX); return; }
    strcpy(wifi_ssid, line);
    console_ask("Password (empty for an open network): ", true, wifi_pass_done);
}
static void cmd_wifi(int argc, char **argv) {
    (void)argc; (void)argv;
    console_ask("Network name: ", false, wifi_ssid_done);
}

/* webpass: asked twice, never echoed; webpass new: 16 random characters, shown once. */
static char pw_first[AUTH_MAX_LEN + 1];
static void webpass_set(const char *pw) {
    uint8_t salt[16];
    if (!rng_bytes(salt, sizeof salt)) { console_printf("the random number generator failed; nothing changed\r\n"); return; }
    if (!auth_make(pw, salt, cfg.web_salt, cfg.web_hash)) { console_printf("a password has %d to %d characters\r\n", AUTH_MIN_LEN, AUTH_MAX_LEN); return; }
    dirty = true;
    console_printf("web password set (type save to keep it after a restart)\r\n");
}
static void webpass_second(const char *line) {
    if (!line) console_printf("cancelled\r\n");
    else if (strcmp(line, pw_first)) console_printf("the two differ; nothing changed\r\n");
    else webpass_set(line);
    memset(pw_first, 0, sizeof pw_first);
}
static void webpass_first(const char *line) {
    if (!line) { console_printf("cancelled\r\n"); return; }
    size_t n = strlen(line);
    if (n < AUTH_MIN_LEN || n > AUTH_MAX_LEN) { console_printf("a password has %d to %d characters\r\n", AUTH_MIN_LEN, AUTH_MAX_LEN); return; }
    memcpy(pw_first, line, n + 1);
    console_ask("Again: ", true, webpass_second);
}
static void cmd_webpass(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "new")) {
        static const char set[] = "abcdefghjkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";   /* no 0/O, 1/l/I */
        uint8_t r[16];
        char pw[17];
        if (!rng_bytes(r, sizeof r)) { console_printf("the random number generator failed; nothing changed\r\n"); return; }
        for (int i = 0; i < 16; i++) pw[i] = set[r[i] % (sizeof set - 1)];
        pw[16] = 0;
        webpass_set(pw);
        if (auth_is_set(cfg.web_hash)) console_printf("the new web password (shown only now): %s\r\n", pw);
        memset(pw, 0, sizeof pw);
        memset(r, 0, sizeof r);
        return;
    }
    if (argc >= 2 && !strcmp(argv[1], "off")) {
        memset(cfg.web_salt, 0, sizeof cfg.web_salt);
        memset(cfg.web_hash, 0, sizeof cfg.web_hash);
        dirty = true;
        console_printf("web password cleared: the page can't change anything until one is set (type save to keep this)\r\n");
        return;
    }
    if (argc >= 2) { console_printf("usage: webpass        (asks twice)\r\n       webpass new    (makes a random one and shows it once)\r\n       webpass off    (clears it; the page then changes nothing)\r\n"); return; }
    console_ask("New web password (8 to 64 characters): ", true, webpass_first);
}

static void cmd_save(int argc, char **argv) {
    (void)argc; (void)argv;
    if (!settings_save(&cfg)) { console_printf("save failed (the EEPROM write or its check); the previous settings are intact\r\n"); return; }
    dirty = false;
    console_printf("saved (save %lu)\r\n", (unsigned long)settings_seq());
}

static void factory_done(const char *line) {
    if (!line || strcmp(line, "yes")) { console_printf("not erased\r\n"); return; }
    if (!settings_erase()) { console_printf("erase failed\r\n"); return; }
    console_printf("settings erased; restarting with defaults\r\n");
    uint32_t t0 = board_ms();
    while (board_ms() - t0 < 100) tud_task();
    board_reset();
}
static void cmd_factory(int argc, char **argv) {
    (void)argc; (void)argv;
    console_ask("Erase all settings (WiFi, web password, write list)? Type yes: ", false, factory_done);
}

static void cmd_eeprom(int argc, char **argv) {
    if (argc < 4 || strcmp(argv[1], "dump")) { console_printf("usage: eeprom dump <addr> <bytes>\r\n"); return; }
    uint32_t a = strtoul(argv[2], NULL, 0), n = strtoul(argv[3], NULL, 0);
    if (a >= EEPROM_SIZE || n == 0 || a + n > EEPROM_SIZE) { console_printf("out of range\r\n"); return; }
    uint8_t buf[32];
    for (uint32_t off = 0; off < n; off += 32) {
        uint32_t k = n - off < 32 ? n - off : 32;
        if (!eeprom_read((uint16_t)(a + off), buf, k)) { console_printf("read failed at 0x%03lx\r\n", (unsigned long)(a + off)); return; }
        char text[8 + 64 + 3];
        int t = snprintf(text, sizeof text, "%03lx: ", (unsigned long)(a + off));
        for (uint32_t i = 0; i < k; i++) t += snprintf(text + t, sizeof text - (size_t)t, "%02x", buf[i]);
        console_printf("%s\r\n", text);
    }
}

static void cmd_dfu(int argc, char **argv) {
    (void)argc; (void)argv;
    console_printf("restarting into the USB bootloader\r\n");
    uint32_t t0 = board_ms();
    while (board_ms() - t0 < 100) tud_task();
    board_dfu();
}

static void cmd_reset(int argc, char **argv) {
    (void)argc; (void)argv;
    console_printf("restarting\r\n");
    uint32_t t0 = board_ms();
    while (board_ms() - t0 < 100) tud_task();
    board_reset();
}

#ifdef TEST_HANG
static void cmd_hang(int argc, char **argv) {     /* test builds only: the watchdog must reset us */
    (void)argc; (void)argv;
    console_printf("hanging; the watchdog should restart the board in about 2 s\r\n");
    for (;;) {}
}
#endif

static void cmd_module(int argc, char **argv) {   /* a fault test: the module loses power */
    if (argc < 2 || strcmp(argv[1], "off")) { console_printf("usage: module off   (net should restart it)\r\n"); return; }
    board_module_power(false);
    console_printf("module power off; net should notice and restart it\r\n");
}

static const console_cmd_t commands[] = {
#ifdef TEST_HANG
    {"hang",   "              TEST BUILD: stop feeding the watchdog", cmd_hang},
#endif
    {"status", "              uptime, clock, memory, serial errors, settings", cmd_status},
    {"show",   "              the settings (never the passwords)", cmd_show},
    {"set",    "<name> <value> change a setting (see show for names)", cmd_set},
    {"wifi",   "              set the WiFi network and password (asks; no echo)", cmd_wifi},
    {"save",   "              keep the settings after a restart", cmd_save},
    {"factory","              erase all settings (asks)", cmd_factory},
    {"eeprom", "dump <a> <n>  show EEPROM bytes", cmd_eeprom},
    {"dfu",    "              restart into the USB bootloader (for flashing)", cmd_dfu},
    {"reset",  "              restart", cmd_reset},
    {"module", "off           cut the module's power (a fault test)", cmd_module},
    {"webpass", "[new|off]    set the web password (or make a random one, or clear it)", cmd_webpass},
    {"modlog", "              the last bytes to and from the module (passwords hidden)", cmd_modlog},
};

/* ----------------------------------------------------------------- main -- */

int main(void) {
    board_early();
    board_init();
    eeprom_init();
    origin = settings_load(&cfg);
    mod_uart_init(cfg.module_baud);
    gateway_init(&net, &cfg);              /* also opens the RS485 line */
    static const net_io_t io = {io_write, io_room, io_power, io_baud, io_data, io_closed, NULL};
    net_init(&net, &io);
    net_configure(&net, cfg.wifi_ssid, cfg.wifi_pass, cfg.mbtcp_port, cfg.http_port, cfg.module_baud);
    net_start(&net, board_ms());
    web_init(&net, &cfg, web_changed);

    RCC->AHB2ENR |= RCC_AHB2ENR_OTGFSEN;
    (void)RCC->AHB2ENR;
    NVIC_SetPriority(OTG_FS_IRQn, 2);
    tusb_rhport_init_t dev_init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};
    tusb_init(0, &dev_init);
    console_init(commands, sizeof commands / sizeof commands[0]);
    board_watchdog_start();          /* ~2 s; everything above may take longer (a stock erase) */

    for (;;) {
        board_watchdog_feed();
        uint8_t buf[256];
        size_t k;
        while ((k = mod_uart_read(buf, sizeof buf)) > 0) {
            trace_add(2, buf, k);
            net_rx(&net, buf, k, board_ms());
        }
        net_poll(&net, board_ms());
        gateway_poll(board_ms());
        web_poll(board_ms());
        leds(board_ms());
        tud_task();
        console_poll();
    }
}
