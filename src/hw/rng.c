/* rng.c — see rng.h. The RNG runs from the 48 MHz PLL Q output. */
#include "rng.h"
#include "board.h"
#include "stm32f2xx.h"

bool rng_bytes(uint8_t *d, size_t n) {
    RCC->AHB2ENR |= RCC_AHB2ENR_RNGEN;
    (void)RCC->AHB2ENR;
    RNG->CR |= RNG_CR_RNGEN;
    uint32_t last = 0;
    bool have_last = false;
    for (size_t i = 0; i < n; i += 4) {
        uint32_t t0 = board_ms(), v;
        do {
            if (RNG->SR & (RNG_SR_SECS | RNG_SR_CECS)) return false;
            if (board_ms() - t0 > 10) return false;
        } while (!(RNG->SR & RNG_SR_DRDY));
        v = RNG->DR;
        if (have_last && v == last) return false;    /* the reference manual's repeat check */
        last = v;
        have_last = true;
        for (size_t k = 0; k < 4 && i + k < n; k++) d[i + k] = (uint8_t)(v >> (8 * k));
    }
    return true;
}
