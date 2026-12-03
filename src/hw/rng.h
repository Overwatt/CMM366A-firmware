/* rng.h — the STM32F2's hardware random number generator, for salts and made-up passwords. */
#ifndef RNG_H
#define RNG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* False if the generator reported a seed or clock error (the bytes are then not to be used). */
bool rng_bytes(uint8_t *d, size_t n);

#endif
