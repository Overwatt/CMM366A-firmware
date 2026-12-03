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

#define FW_VERSION "0.1.0-dev"

extern uint32_t _sidata, _sdata, _edata, _ebss;

void OTG_FS_IRQHandler(void) { tud_int_handler(0); }

/* ------------------------------------------------------------- commands -- */

static void cmd_status(int argc, char **argv) {
    (void)argc; (void)argv;
    uint32_t s = board_ms() / 1000;
    uint32_t flash = (uint32_t)&_sidata - FLASH_BASE + ((uint32_t)&_edata - (uint32_t)&_sdata);
    uint32_t ram = (uint32_t)&_ebss - SRAM_BASE;
    console_printf("firmware %s, up %lud %02lu:%02lu:%02lu\r\n", FW_VERSION, (unsigned long)(s / 86400),
                   (unsigned long)(s / 3600 % 24), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    console_printf("clock: %s, core %lu MHz\r\n", board_hse_ok() ? "8 MHz crystal" : "internal RC (crystal failed)",
                   (unsigned long)(SystemCoreClock / 1000000));
    console_printf("flash used %lu KB, RAM used %lu KB (static)\r\n", (unsigned long)(flash + 1023) / 1024,
                   (unsigned long)(ram + 1023) / 1024);
    console_printf("serial errors: module %lu, RS485 %lu\r\n", (unsigned long)mod_uart_errors(),
                   (unsigned long)rs485_errors());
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

static const console_cmd_t commands[] = {
    {"status", "              uptime, clock, memory, serial errors", cmd_status},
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

    RCC->AHB2ENR |= RCC_AHB2ENR_OTGFSEN;
    (void)RCC->AHB2ENR;
    NVIC_SetPriority(OTG_FS_IRQn, 2);
    tusb_rhport_init_t dev_init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};
    tusb_init(0, &dev_init);
    console_init(commands, sizeof commands / sizeof commands[0]);

    for (;;) {
        tud_task();
        console_poll();
    }
}
