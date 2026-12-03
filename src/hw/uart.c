/* uart.c — see uart.h. */
#include "uart.h"
#include "board.h"
#include "stm32f2xx.h"

typedef struct {
    volatile uint16_t head, tail;     /* head: written by the producer, tail: by the consumer */
    uint16_t size;                    /* a power of two */
    uint8_t *buf;
} ring_t;

static size_t ring_used(const ring_t *r) { return (uint16_t)(r->head - r->tail) & (r->size - 1); }
static size_t ring_free(const ring_t *r) { return r->size - 1 - ring_used(r); }

/* buf isn't volatile, so the compiler could move its accesses across the volatile index ones;
 * a compiler barrier keeps each data access on its side of the index update (one core, in
 * order: no hardware barrier needed). */
#define BARRIER() __asm volatile("" ::: "memory")

static size_t ring_get(ring_t *r, uint8_t *d, size_t max) {
    size_t n = 0;
    while (n < max && r->tail != r->head) {
        BARRIER();                                   /* the data only after head showed it */
        d[n++] = r->buf[r->tail];
        BARRIER();                                   /* ... and read before tail frees it */
        r->tail = (uint16_t)((r->tail + 1) & (r->size - 1));
    }
    return n;
}

static void ring_put_all(ring_t *r, const uint8_t *d, size_t n) {   /* caller checked room */
    for (size_t i = 0; i < n; i++) {
        r->buf[r->head] = d[i];
        BARRIER();                                   /* the data stored before head shows it */
        r->head = (uint16_t)((r->head + 1) & (r->size - 1));
    }
}

static uint32_t brr(uint32_t pclk, uint32_t baud) { return (pclk + baud / 2) / baud; }

static void pin_af(GPIO_TypeDef *g, int pin, uint32_t af, bool pullup) {
    g->AFR[pin >> 3] = (g->AFR[pin >> 3] & ~(0xFu << (4 * (pin & 7)))) | (af << (4 * (pin & 7)));
    g->PUPDR = (g->PUPDR & ~(3u << (2 * pin))) | ((pullup ? 1u : 0u) << (2 * pin));
    g->OSPEEDR = (g->OSPEEDR & ~(3u << (2 * pin))) | (1u << (2 * pin));
    g->MODER = (g->MODER & ~(3u << (2 * pin))) | (2u << (2 * pin));
}

/* ------------------------------------------------------- USART2: module -- */

static uint8_t mrx_buf[2048], mtx_buf[2048];
static ring_t mrx = {0, 0, sizeof mrx_buf, mrx_buf}, mtx = {0, 0, sizeof mtx_buf, mtx_buf};
static volatile uint32_t m_errors;

void USART2_IRQHandler(void) {
    uint32_t sr = USART2->SR;
    if (sr & (USART_SR_RXNE | USART_SR_ORE | USART_SR_FE | USART_SR_NE)) {
        uint8_t c = (uint8_t)USART2->DR;               /* reading DR after SR clears the errors */
        if (sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE)) m_errors++;
        if (sr & USART_SR_RXNE) {
            if (ring_free(&mrx)) ring_put_all(&mrx, &c, 1);
            else m_errors++;
        }
    }
    if ((USART2->CR1 & USART_CR1_TXEIE) && (sr & USART_SR_TXE)) {
        uint8_t c;
        if (ring_get(&mtx, &c, 1)) USART2->DR = c;
        else USART2->CR1 &= ~USART_CR1_TXEIE;
    }
}

void mod_uart_init(uint32_t baud) {
    RCC->APB1ENR |= RCC_APB1ENR_USART2EN;
    (void)RCC->APB1ENR;
    USART2->CR1 = 0;
    USART2->CR2 = 0;
    USART2->CR3 = 0;
    USART2->BRR = brr(BOARD_PCLK1, baud);
    pin_af(GPIOA, 2, 7, false);
    pin_af(GPIOA, 3, 7, true);
    mrx.head = mrx.tail = 0;
    mtx.head = mtx.tail = 0;
    USART2->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;
    NVIC_SetPriority(USART2_IRQn, 1);
    NVIC_EnableIRQ(USART2_IRQn);
}

void mod_uart_baud(uint32_t baud) {
    uint32_t t0 = board_ms();
    while ((ring_used(&mtx) || !(USART2->SR & USART_SR_TC)) && board_ms() - t0 < 100) {}
    USART2->CR1 &= ~USART_CR1_UE;
    USART2->BRR = brr(BOARD_PCLK1, baud);
    USART2->CR1 |= USART_CR1_UE;
}

size_t mod_uart_read(uint8_t *d, size_t max) { return ring_get(&mrx, d, max); }
size_t mod_uart_room(void) { return ring_free(&mtx); }
uint32_t mod_uart_errors(void) { return m_errors; }

size_t mod_uart_write(const uint8_t *d, size_t n) {
    if (n == 0 || ring_free(&mtx) < n) return 0;
    ring_put_all(&mtx, d, n);
    USART2->CR1 |= USART_CR1_TXEIE;
    return n;
}

/* -------------------------------------------------------- USART6: RS485 -- */

static uint8_t rrx_buf[1024], rtx_buf[512];
static ring_t rrx = {0, 0, sizeof rrx_buf, rrx_buf}, rtx = {0, 0, sizeof rtx_buf, rtx_buf};
static volatile uint32_t r_errors, r_last_us;
static volatile bool r_sending;                        /* PB12 low until TC after the last byte */

void USART6_IRQHandler(void) {
    uint32_t sr = USART6->SR;
    if (sr & (USART_SR_RXNE | USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) {
        uint8_t c = (uint8_t)USART6->DR;               /* with parity, bit 8 is the parity bit */
        r_last_us = board_us();
        if (sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) r_errors++;
        else if (sr & USART_SR_RXNE) {
            if (ring_free(&rrx)) ring_put_all(&rrx, &c, 1);
            else r_errors++;
        }
    }
    if ((USART6->CR1 & USART_CR1_TXEIE) && (sr & USART_SR_TXE)) {
        uint8_t c;
        if (ring_get(&rtx, &c, 1)) {
            USART6->DR = c;
        } else {
            USART6->CR1 &= ~USART_CR1_TXEIE;
            USART6->CR1 |= USART_CR1_TCIE;             /* release the line after the stop bit */
        }
    }
    if ((USART6->CR1 & USART_CR1_TCIE) && (sr & USART_SR_TC)) {
        USART6->CR1 &= ~USART_CR1_TCIE;
        board_rs485_transmit(false);
        r_sending = false;
        r_last_us = board_us();
    }
}

void rs485_init(uint32_t baud, int format) {
    RCC->APB2ENR |= RCC_APB2ENR_USART6EN;
    (void)RCC->APB2ENR;
    NVIC_DisableIRQ(USART6_IRQn);
    USART6->CR1 = 0;
    board_rs485_transmit(false);
    r_sending = false;
    USART6->CR2 = format == 3 ? USART_CR2_STOP_1 : 0;                  /* 8N2: two stop bits */
    USART6->CR3 = 0;
    USART6->BRR = brr(BOARD_PCLK2, baud);
    pin_af(GPIOC, 6, 8, false);
    pin_af(GPIOC, 7, 8, true);
    rrx.head = rrx.tail = 0;
    rtx.head = rtx.tail = 0;
    uint32_t cr1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;
    if (format == 1 || format == 2) cr1 |= USART_CR1_M | USART_CR1_PCE;   /* 8 data + parity */
    if (format == 2) cr1 |= USART_CR1_PS;                                  /* odd */
    USART6->CR1 = cr1;
    r_last_us = board_us();
    NVIC_SetPriority(USART6_IRQn, 1);
    NVIC_EnableIRQ(USART6_IRQn);
}

size_t rs485_read(uint8_t *d, size_t max) { return ring_get(&rrx, d, max); }
uint32_t rs485_errors(void) { return r_errors; }
bool rs485_tx_idle(void) { return !r_sending && ring_used(&rtx) == 0; }
uint32_t rs485_quiet_us(void) {
    if (r_sending) return 0;
    uint32_t last = r_last_us;     /* read before the clock: a byte arriving between the two reads
                                      must not make the difference wrap to ~4e9 (a false silence) */
    return board_us() - last;
}

size_t rs485_write(const uint8_t *d, size_t n) {
    if (n == 0 || ring_free(&rtx) < n) return 0;
    NVIC_DisableIRQ(USART6_IRQn);
    ring_put_all(&rtx, d, n);
    if (!r_sending) {
        r_sending = true;
        board_rs485_transmit(true);
    }
    USART6->CR1 &= ~USART_CR1_TCIE;
    USART6->CR1 |= USART_CR1_TXEIE;
    NVIC_EnableIRQ(USART6_IRQn);
    return n;
}
