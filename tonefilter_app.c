/*
 * Cercanias Tone Filter - overlay app (Apache-2.0).
 * Mutes the speaker while the only received audio is a tone between 2270 and
 * 2320 Hz. Speech or other audio on top of the tone leaves the speaker open.
 * Sweeps 447-449 MHz in 12.5 kHz steps and locks on the strongest signal (FM).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../app_api.h"
#include "detect.h"

#define CYC_9K6      5000u           /* 48 MHz / 9.6 kHz                    */
#define WIN           384u           /* 40 ms                               */
#define HOLD_MS        80u           /* stay muted across short dropouts    */
#define DRAW_MS       250u
#define CFG_MAGIC    0x80u
#define REG_0C       0x0C            /* bit 1: squelch open                 */
#define REG_31       0x31            /* bit 0: AM demodulator               */
#define REG_30       0x30            /* RX enable: off/on restarts the PLL  */
#define REG_33       0x33            /* GPIO: LNA path                      */
#define REG_38       0x38            /* frequency, low and high half        */
#define REG_39       0x39
#define REG_43       0x43            /* filter bandwidth                    */

#define F_START  44700000u           /* 447.000 MHz, 10 Hz units            */
#define F_STEP       1250u           /* 12.5 kHz                            */
#define CHANS         161            /* up to and including 449.000 MHz     */
#define SETTLE_MS      12u           /* per channel in the sweep            */
#define LOCK_DB        10            /* above the band average to lock       */
#define KEEP_DB         6            /* above it to stay locked              */
#define LOST_MS      2000u           /* gone this long: sweep again          */

enum { C_MAGIC, C_LEVEL, CFG_LEN };

/* share of the audio energy that must be at one bin to call it "only a tone" */
static const uint8_t  THR[3] = { 75, 65, 55 };
static const char *const LEVEL_NAME[3] = { "STRICT", "NORMAL", "LOOSE" };

static struct {
    const app_api_t *A;
    uint8_t  cfg[CFG_LEN];
    uint8_t  prevKey, pct;
    bool     running, present, bypass, open, lcd, redraw;
    int32_t  dc;                     /* Q6 */
    uint32_t lastSeen, lastDraw, heardAt;
    bool     locked;
    int16_t  ch;                     /* tuned channel                       */
    int32_t  sum;                    /* sum of the sweep's RSSI readings    */
    int16_t  n;                      /* and how many                        */
    uint16_t ctrl;
    uint8_t  skip[(CHANS + 7) / 8];
} g;

/* GCC may emit these even when freestanding */
void *memset(void *d, int c, size_t n)
{
    uint8_t *p = d;
    while (n--) *p++ = (uint8_t)c;
    return d;
}
uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d) { return g.A->uidivmod(n, d); }
uint64_t __aeabi_uidiv(uint32_t n, uint32_t d) __attribute__((alias("__aeabi_uidivmod")));

static char *put(char *o, const char *s)
{
    while (*s) *o++ = *s++;
    return o;
}

/* One window of audio. The screen goes out a few bytes per sample: a whole
 * blit would be heard as a flutter. */
static void listen(void)
{
    const app_api_t *A = g.A;
    goertzel_t t[BINS];
    for (uint32_t k = 0; k < BINS; k++)
        t[k] = (goertzel_t){ 0, 0, TONE_COEF[k], 0 };
    uint32_t next = A->cycles_48mhz();

    for (uint32_t i = 0; i < WIN; i++) {
        while (app_cycles_before(A->cycles_48mhz(), next)) {}
        next += CYC_9K6;
        int32_t x = A->af_capture_sample();
        g.dc += x - (g.dc >> 6);
        int32_t v = x - (g.dc >> 6);
        if (v > 2047) v = 2047;
        if (v < -2048) v = -2048;
        for (uint32_t k = 0; k < BINS; k++)
            goertzel_push(&t[k], v);
        if (g.lcd) g.lcd = A->lcd_feed(3);
    }

    uint32_t best = 0;
    for (uint32_t k = 0; k < BINS; k++) {
        uint32_t num, den;
        goertzel_result(&t[k], WIN, &num, &den);
        uint32_t pct = den ? num / den : 0u;
        if (pct > best) best = pct;
    }
    g.pct = (uint8_t)(best > 100u ? 100u : best);

    /* hysteresis: 10 points lower to stay muted */
    if (g.pct >= THR[g.cfg[C_LEVEL]] - (g.present ? 10u : 0u)) {
        g.present = true;
        g.lastSeen = A->ticks_ms();
    } else if (A->ticks_ms() - g.lastSeen >= HOLD_MS) {
        g.present = false;
    }
}

static void speaker(void)
{
    bool sql = (g.A->bk_read(REG_0C) & 2u) != 0;
    bool open = sql && (g.bypass || !g.present);
    if (open != g.open) {
        g.open = open;
        g.redraw = true;
        g.A->audio_path(open);
    }
}

static void draw(void)
{
    const app_api_t *A = g.A;
    char s[32];
    char *o;

    A->display_clear();
    A->status_clear();
    A->print_tiny("TONE FILTER", 2, 0, true, true);
    A->draw_battery();

    if (g.locked)
        A->draw_frequency(F_START + F_STEP * (uint32_t)g.ch, 16, 0);
    else
        A->print_bold("SCANNING 447-449", 0, 127, 0);
    A->print_normal(!g.locked ? "searching..." : g.present ? "* TONE ONLY *" : "listening", 0, 127, 2);
    A->print_normal(g.bypass ? "BYPASS" : g.open ? "speaker ON" : "speaker muted", 0, 127, 3);

    /* purity bar with the threshold tick */
    A->draw_rect(A->fb, 13, 34, 115, 39, true);
    for (int16_t y = 35; y < 39; y++)
        A->draw_line(A->fb, 14, y, (int16_t)(14 + g.pct), y, true);
    int16_t tx = (int16_t)(14 + THR[g.cfg[C_LEVEL]]);
    A->draw_line(A->fb, tx, 32, tx, 41, true);

    o = put(s, "F LEVEL "); o = put(o, LEVEL_NAME[g.cfg[C_LEVEL]]); *o = '\0';
    A->print_tiny(s, 2, 45, false, true);
    A->print_tiny("*SCAN MENU SKIP S1 BYPASS", 2, 51, false, true);

    g.lcd = A->lcd_feed(0);          /* sent by listen() */
}

static void keys(void);

static void tune(int32_t ch)
{
    const app_api_t *A = g.A;
    uint32_t f = F_START + F_STEP * (uint32_t)ch;
    A->bk_write(REG_38, (uint16_t)f);
    A->bk_write(REG_39, (uint16_t)(f >> 16));
    A->bk_write(REG_30, 0);
    A->bk_write(REG_30, g.ctrl);
}

/* One muted sweep, then lock on the strongest channel if it stands out. */
static void scan(void)
{
    const app_api_t *A = g.A;
    int32_t best = -1000, bestCh = 0, sum = 0, n = 0;

    g.open = false;
    g.present = false;
    A->audio_path(false);
    draw();
    A->blit_status();
    A->blit_full();
    g.lcd = false;

    for (int32_t c = 0; c < CHANS; c++) {
        keys();
        if (!g.running) return;
        if (g.skip[c >> 3] & (1u << (c & 7))) continue;
        tune(c);
        A->delay_ms(SETTLE_MS);
        int32_t v = A->rssi_dbm();
        sum += v;
        n++;
        if (v > best) { best = v; bestCh = c; }
        A->battery_sample();
        A->backlight_update();
    }

    g.ch = (int16_t)bestCh;
    tune(bestCh);
    A->delay_ms(40);
    g.sum = sum;
    g.n = (int16_t)n;
    /* read again, so that a single noise spike does not lock */
    if (n && (A->rssi_dbm() - LOCK_DB) * n >= sum) {   /* vs. the average */
        g.locked = true;
        g.redraw = true;
        g.heardAt = A->ticks_ms();
        A->backlight_on();
    }
}

static void keys(void)
{
    const app_api_t *A = g.A;
    uint8_t key = A->get_key();
    if (key == g.prevKey) return;
    g.prevKey = key;
    if (key >= APP_KEY_INVALID) return;

    A->backlight_on();
    if (key == APP_KEY_EXIT)       { g.running = false; return; }
    else if (key == APP_KEY_F)     g.cfg[C_LEVEL] = (uint8_t)(g.cfg[C_LEVEL] < 2u ? g.cfg[C_LEVEL] + 1u : 0u);
    else if (key == APP_KEY_SIDE1) g.bypass = !g.bypass;
    else if (key == APP_KEY_STAR)  { g.locked = false; return; }
    else if (key == APP_KEY_MENU && g.locked) {     /* skip, with neighbours */
        for (int32_t c = g.ch - 1; c <= g.ch + 1; c++)
            if (c >= 0 && c < CHANS) g.skip[c >> 3] |= (uint8_t)(1u << (c & 7));
        g.locked = false;
        return;
    }
    else return;

    g.present = false;
    g.redraw = true;
    A->cfg_save(g.cfg, CFG_LEN);
}

__attribute__((section(".text.entry"), used))
void app_main(const app_api_t *api)
{
    g.A = api;
    g.prevKey = APP_KEY_INVALID;
    g.dc = 2048 << 6;

    api->cfg_load(g.cfg, CFG_LEN);
    if (g.cfg[C_MAGIC] != CFG_MAGIC || g.cfg[C_LEVEL] > 2u) {
        g.cfg[C_MAGIC] = CFG_MAGIC;
        g.cfg[C_LEVEL] = 1;
    }

    /* FM, narrow filter, UHF input; the loader restores the VFO on exit */
    api->bk_write(REG_31, api->bk_read(REG_31) & (uint16_t)~1u);
    api->bk_write(REG_43, 0x3648);
    api->bk_write(REG_33, (uint16_t)((api->bk_read(REG_33) & ~0x04u) | 0x08u));
    g.ctrl = api->bk_read(REG_30);

    api->af_capture_open();
    api->set_af(APP_AF_FM);
    api->audio_path(false);
    g.lastSeen = api->ticks_ms() - HOLD_MS;
    api->backlight_on();
    api->delay_ms(50);

    g.running = true;
    g.redraw = true;
    while (g.running) {
        if (!g.locked) {
            scan();
            continue;
        }
        listen();
        keys();
        speaker();
        if ((api->rssi_dbm() - KEEP_DB) * g.n >= g.sum)
            g.heardAt = api->ticks_ms();
        else if (api->ticks_ms() - g.heardAt >= LOST_MS)
            g.locked = false;
        api->battery_sample();
        api->backlight_update();
        uint32_t now = api->ticks_ms();
        if (!g.lcd && (g.redraw || now - g.lastDraw >= DRAW_MS)) {
            g.redraw = false;
            g.lastDraw = now;
            draw();
        }
    }

    api->af_capture_close();
    api->set_af(APP_AF_MUTE);
    api->audio_path(false);
}
