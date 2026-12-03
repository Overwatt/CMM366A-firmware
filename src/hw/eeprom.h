/* eeprom.h — the 24C32 (4 KB, 32-byte pages, 2-byte addresses) at 0x50 on PB8 (SCL) /
 * PB9 (SDA). Bit-banged I2C at about 100 kHz, as proven by the bring-up firmware; blocking, so
 * use it at start-up and on a settings save only. */
#ifndef EEPROM_H
#define EEPROM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EEPROM_SIZE 4096u
#define EEPROM_PAGE 32u

void eeprom_init(void);
bool eeprom_read(uint16_t addr, uint8_t *d, size_t n);
/* Splits at page boundaries and waits for each write cycle (ACK polling, at most 10 ms). */
bool eeprom_write(uint16_t addr, const uint8_t *d, size_t n);

#endif
