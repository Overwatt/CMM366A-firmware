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

#define FW_VERSION "0.1.0-dev"

extern uint32_t _sidata, _sdata, _edata, _ebss;

void OTG_FS_IRQHandler(void) { tud_int_handler(0); }

static cfg_t cfg;                     /* the settings in effect */
static bool dirty;                    /* changed since the last save */
static settings_origin_t origin;

static void apply(void) {
    /* Later tasks hook the live parts in here (gateway, RS485 line, WiFi). */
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
};

/* ----------------------------------------------------------------- main -- */

int main(void) {
    board_early();
    board_init();
    mod_uart_init(115200);
    rs485_init(9600, 0);
    eeprom_init();
    origin = settings_load(&cfg);

    RCC->AHB2ENR |= RCC_AHB2ENR_OTGFSEN;
    (void)RCC->AHB2ENR;
    NVIC_SetPriority(OTG_FS_IRQn, 2);
    tusb_rhport_init_t dev_init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};
    tusb_init(0, &dev_init);
    console_init(commands, sizeof commands / sizeof commands[0]);
    board_watchdog_start();          /* ~2 s; everything above may take longer (a stock erase) */

    for (;;) {
        board_watchdog_feed();
        tud_task();
        console_poll();
    }
}
