/* settings.c — see settings.h. Slot A at 0x000, slot B at 0x400 (CFG_SLOT_SIZE each). */
#include "settings.h"
#include <string.h>
#include "eeprom.h"

static uint8_t slot_a[CFG_SLOT_SIZE], slot_b[CFG_SLOT_SIZE];   /* static: 2 KB is too much stack */
static int in_use = -1;                                        /* 0 = A, 1 = B, -1 = none */
static uint32_t seq;

uint32_t settings_seq(void) { return in_use < 0 ? 0 : seq; }

/* Stock firmware's layout: a header 55 AA FF 55 AA at 0x001 (absolute; see NOTES.md). */
static bool stock_layout(void) {
    static const uint8_t hdr[5] = {0x55, 0xAA, 0xFF, 0x55, 0xAA};
    return memcmp(slot_a + 1, hdr, sizeof hdr) == 0;
}

static bool erase_range(uint16_t from, uint16_t to) {
    uint8_t ff[EEPROM_PAGE];
    memset(ff, 0xFF, sizeof ff);
    for (uint32_t a = from; a < to; a += EEPROM_PAGE)
        if (!eeprom_write((uint16_t)a, ff, EEPROM_PAGE)) return false;
    return true;
}

settings_origin_t settings_load(cfg_t *c) {
    if (!eeprom_read(0, slot_a, CFG_SLOT_SIZE) || !eeprom_read(CFG_SLOT_SIZE, slot_b, CFG_SLOT_SIZE)) {
        cfg_defaults(c);
        in_use = -1;
        return SETTINGS_READ_FAILED;
    }
    in_use = cfg_pick(slot_a, slot_b, c, &seq);
    bool stock = in_use < 0 && stock_layout();
    memset(slot_a, 0, sizeof slot_a);                    /* they held the WiFi password */
    memset(slot_b, 0, sizeof slot_b);
    if (in_use >= 0) return SETTINGS_LOADED;
    if (stock && erase_range(0, EEPROM_SIZE)) return SETTINGS_ERASED;
    return SETTINGS_DEFAULTS;
}

bool settings_save(const cfg_t *c) {
    int target = in_use == 0 ? 1 : 0;
    uint32_t next = in_use < 0 ? 1 : seq + 1;
    uint16_t addr = (uint16_t)(target * CFG_SLOT_SIZE);
    cfg_encode(c, next, slot_a);                         /* slot_a doubles as the write buffer */
    if (!eeprom_write(addr, slot_a, CFG_SLOT_SIZE)) return false;
    if (!eeprom_read(addr, slot_b, CFG_SLOT_SIZE)) return false;
    bool ok = memcmp(slot_a, slot_b, CFG_SLOT_SIZE) == 0;
    memset(slot_a, 0, sizeof slot_a);                    /* it held the WiFi password */
    memset(slot_b, 0, sizeof slot_b);
    if (!ok) return false;
    in_use = target;
    seq = next;
    return true;
}

bool settings_erase(void) {
    in_use = -1;
    seq = 0;
    return erase_range(0, 2 * CFG_SLOT_SIZE);
}
