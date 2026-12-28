/* Single-bin Goertzel tone detector, integer only. Host-testable. */
#include <stdint.h>

#define BINS 5u                      /* 2270, 2283, 2295, 2308, 2320 Hz */

/* 2*cos(2*pi*f/9600) in Q14 */
static const int16_t TONE_COEF[BINS] = { 2785, 2507, 2250, 1972, 1715 };

typedef struct {
    int32_t  s1, s2, coef;
    uint32_t energy;
} goertzel_t;

/* v: DC-free sample, within -2048..2047 */
static inline void goertzel_push(goertzel_t *t, int32_t v)
{
    v >>= 2;                                   /* headroom: coef * s1 fits 32 bits */
    int32_t s = v + ((t->coef * t->s1) >> 14) - t->s2;
    t->s2 = t->s1;
    t->s1 = s;
    t->energy += (uint32_t)(v * v);
}

/* Numerator and denominator of the purity: the share of the block's energy
 * found at the tone (100 % = pure tone). n is a multiple of 32.
 * *den == 0: too quiet to decide. */
static inline void goertzel_result(const goertzel_t *t, uint32_t n,
                                   uint32_t *num, uint32_t *den)
{
    int32_t a = t->s1 >> 4, b = t->s2 >> 4;
    int32_t p = a * a + b * b - ((((a * b) >> 10) * t->coef) >> 4);
    *num = p > 0 ? (uint32_t)p : 0u;
    *den = t->energy < n * 4u ? 0u : ((t->energy >> 4) * (n >> 5)) / 100u;
}
