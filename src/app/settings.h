/* settings.h — the settings in the EEPROM: two slots (config.h's encoding), the newer valid one
 * wins; a save writes the other slot and reads it back. Blocking (EEPROM writes take ~5 ms a
 * page): call at start-up and on a save only. */
#ifndef SETTINGS_H
#define SETTINGS_H
#include <stdbool.h>
#include "config.h"

typedef enum {
    SETTINGS_LOADED,      /* a valid slot */
    SETTINGS_DEFAULTS,    /* no valid slot: defaults */
    SETTINGS_ERASED,      /* stock's layout was found and erased: defaults */
    SETTINGS_READ_FAILED  /* the EEPROM didn't answer: defaults (nothing erased) */
} settings_origin_t;

settings_origin_t settings_load(cfg_t *c);
/* False if the write or the read-back failed (the previous slot is still intact). */
bool settings_save(const cfg_t *c);
/* Both slots to 0xFF: the next start uses defaults. */
bool settings_erase(void);
uint32_t settings_seq(void);   /* the sequence number of the slot in use (0: none) */

#endif
