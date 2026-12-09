/* Offline test of the LAYER FX page: each layer's chorus / delay / reverb send and TONE (needs the instruments).
 *
 *   cc -O2 -I../mpc-vst-plugins/wrapper -Isrc tools/layerfx_test.c -lm -lpthread -o /tmp/layerfx_test && /tmp/layerfx_test engine
 *
 * Two layers, one per side of the stereo field (A hard left, B hard right), so what each layer sends can be heard
 * apart. Checks: at the defaults the layer buses are bypassed and nothing changes; with every send at 100 % the bus
 * path gives the same sound as the plain one; a send at 0 keeps that layer out of its effect (and only that layer);
 * TONE darkens its layer; values show as they should; the sends are saved with the project; CPU. */
#include "../src/engine.c"
#include <time.h>

static const mpc_engine_t *E;
static int fails;
#define CHECK(c, ...) do { int ok_ = (c); printf("%s ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) fails++; } while (0)
#define SECS 5.0
#define NF 220500                    /* SECS at 44.1 kHz */

static void set(void *s, const char *k, const char *v) { E->set_param(s, k, v); }
static void setf(void *s, const char *k, double v) { char b[32]; snprintf(b, sizeof b, "%.9g", v); set(s, k, b); }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

/* a fresh instance, two layers (piano left, strings right) with chorus, delay and reverb up */
static void *setup(const char *dir) {
    void *s = E->create(dir);
    set(s, "preset", "0");
    set(s, "layer_a", "1"); set(s, "inst_a", "0"); setf(s, "pan_a", -1.0);
    set(s, "layer_b", "1"); set(s, "inst_b", "11"); setf(s, "pan_b", 1.0);   /* string ensemble */
    setf(s, "spread", 0.0); setf(s, "chorus", 0.6); setf(s, "delay", 0.6); setf(s, "reverb", 0.6);
    setf(s, "delay_width", 0.0); setf(s, "rev_width", 0.0);      /* repeats and reverb in the middle: both sides */
    setf(s, "release", 0.05);                                    /* notes stop at once: what is left is the effects */
    return s;
}

static double worst;
/* a chord held 1 s, then 4 s of tails. Returns the output (static buffer). */
static int16_t *play(void *s) {
    static int16_t out[2 * NF];
    for (int w = 0; w < 300 && need_loading(s); w++) usleep(10000);
    const uint8_t on[3][3] = { { 0x90, 60, 100 }, { 0x90, 64, 100 }, { 0x90, 67, 100 } };
    for (int k = 0; k < 3; k++) E->midi(s, on[k], 3);
    worst = 0;
    for (int f = 0; f < NF; f += 128) {
        if (f / 128 == 44100 / 128) for (int k = 0; k < 3; k++) { uint8_t off[3] = { 0x80, on[k][1], 0 }; E->midi(s, off, 3); }
        double t0 = now();
        E->render(s, out + 2 * f, NF - f < 128 ? NF - f : 128);
        double t = now() - t0; if (f > 4410 && t > worst) worst = t;     /* (not the first blocks: loading) */
    }
    return out;
}

/* energy per channel over [a, b) seconds */
static void energy(const int16_t *o, double a, double b, double e[2]) {
    e[0] = e[1] = 0;
    for (int f = (int)(a * 44100); f < (int)(b * 44100) && f < NF; f++)
        for (int c = 0; c < 2; c++) { double x = o[2 * f + c] / 32768.0; e[c] += x * x; }
}
/* energy of the first difference (bright content) per channel over [a, b) */
static void bright(const int16_t *o, double a, double b, double e[2]) {
    e[0] = e[1] = 0;
    for (int f = (int)(a * 44100) + 1; f < (int)(b * 44100) && f < NF; f++)
        for (int c = 0; c < 2; c++) { double x = (o[2 * f + c] - o[2 * f - 2 + c]) / 32768.0; e[c] += x * x; }
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    E = mpc_engine();
    static int16_t ref[2 * NF], t1[2 * NF];

    /* 1. defaults: the layer buses stay out of it */
    void *s = setup(argv[1]);
    memcpy(ref, play(s), sizeof ref);
    double base_worst = worst;
    char b[64];
    E->get_param(s, "fx_tone_a_display", b, sizeof b);
    CHECK(!strcmp(b, "OPEN"), "TONE at the top reads OPEN (%s)", b);
    E->get_param(s, "fx_rev_b_display", b, sizeof b);
    CHECK(!strcmp(b, "100%%") || !strcmp(b, "100%"), "a send at the top reads 100%% (%s)", b);
    E->destroy(s);

    /* 2. sends all at 100 % but through the buses (forced): the same sound */
    s = setup(argv[1]);
    ((inst_t *)s)->lsend[0][0] = 0.9999999f;                     /* not 1: takes the bus path, ramps to 1 at once */
    memcpy(t1, play(s), sizeof t1);
    double diff = 0, tot = 0;
    for (int i = 0; i < 2 * NF; i++) { double d = (t1[i] - ref[i]) / 32768.0; diff += d * d; tot += (ref[i] / 32768.0) * (ref[i] / 32768.0); }
    CHECK(tot > 0 && diff / tot < 1e-8, "the bus path at 100 %% sounds the same as the plain one (error %.2g of the signal)", tot > 0 ? diff / tot : -1);
    E->destroy(s);

    /* 3. reverb: with delay off, the tail after the notes stop is the reverb. B (the sustained strings) out of it: much
     * less tail; both out: none; A alone out: a little less (its piano has faded by then) */
    double tail[5];
    for (int k = 0; k < 5; k++) {                     /* (4: REVERB off on MAIN: what is left is the notes' own release) */
        s = setup(argv[1]); setf(s, "delay", 0);
        if (k & 1) setf(s, "fx_rev_a", 0);
        if (k & 2) setf(s, "fx_rev_b", 0);
        if (k == 4) setf(s, "reverb", 0);
        int16_t *o = play(s); double t[2]; energy(o, 1.15, 3.0, t); tail[k] = t[0] + t[1];
        if (k == 3) memcpy(t1, o, sizeof t1);
        if (k == 4) {
            double d = 0, a = 0;
            for (int i = 0; i < 2 * NF; i++) { d += (double)(o[i] - t1[i]) * (o[i] - t1[i]); a += (double)o[i] * o[i]; }
            CHECK(d < 1e-6 * a, "REVERB 0 on both layers sounds like REVERB off, dry level included (error %.2g)", d / a);
        }
        E->destroy(s);
    }
    CHECK(fabs(tail[3] - tail[4]) < 0.02 * tail[4] + 1e-9, "REVERB 0 on both layers: the same tail as REVERB off (%.3g / %.3g; with %.3g)",
          tail[3], tail[4], tail[0]);
    CHECK(tail[2] < 0.5 * tail[0] && tail[2] > tail[3], "REVERB 0 on layer B: much less tail (%.3g), A's still there", tail[2]);
    CHECK(tail[1] < tail[0] && tail[1] > tail[2], "REVERB 0 on layer A: a little less (%.3g)", tail[1]);
    int16_t *o;

    /* 4. delay: layer B's echoes gone when its send is 0, A's still there */
    s = setup(argv[1]); setf(s, "reverb", 0); setf(s, "chorus", 0); setf(s, "fx_dly_b", 0); setf(s, "delay_width", 1.0);
    o = play(s); double nob[2]; energy(o, 1.6, 4.0, nob); E->destroy(s);
    s = setup(argv[1]); setf(s, "reverb", 0); setf(s, "chorus", 0); setf(s, "delay_width", 1.0);
    o = play(s); double allb[2]; energy(o, 1.6, 4.0, allb); E->destroy(s);
    s = setup(argv[1]); setf(s, "reverb", 0); setf(s, "chorus", 0); setf(s, "fx_dly_a", 0); setf(s, "fx_dly_b", 0); setf(s, "delay_width", 1.0);
    o = play(s); double none[2]; energy(o, 1.6, 4.0, none); E->destroy(s);
    CHECK(none[0] + none[1] < 0.5 * (allb[0] + allb[1]), "DELAY 0 on both layers: no echoes (tail %.3g, with %.3g)",
          none[0] + none[1], allb[0] + allb[1]);
    CHECK(nob[0] + nob[1] > none[0] + none[1] && nob[0] + nob[1] < allb[0] + allb[1],
          "DELAY 0 on layer B alone: A's echoes stay (tail %.3g between %.3g and %.3g)", nob[0] + nob[1], none[0] + none[1], allb[0] + allb[1]);

    /* 5. chorus: only the layer that sends to it is changed */
    s = setup(argv[1]); setf(s, "reverb", 0); setf(s, "delay", 0); setf(s, "chorus", 0);
    o = play(s); static int16_t dry[2 * NF]; memcpy(dry, o, sizeof dry); E->destroy(s);
    s = setup(argv[1]); setf(s, "reverb", 0); setf(s, "delay", 0); setf(s, "chorus", 0.8); setf(s, "fx_cho_a", 0);
    o = play(s);
    double dl = 0, dr = 0;
    for (int f = 0; f < NF; f++) { double x = (o[2 * f] - dry[2 * f]) / 32768.0, y = (o[2 * f + 1] - dry[2 * f + 1]) / 32768.0; dl += x * x; dr += y * y; }
    E->destroy(s);
    CHECK(dl < 1e-6 * (dr + 1e-12) && dr > 0, "CHORUS 0 on layer A: the left side is untouched (%.3g), the right is chorused (%.3g)", dl, dr);

    /* 6. TONE: darker on its own layer only */
    s = setup(argv[1]); setf(s, "reverb", 0); setf(s, "delay", 0); setf(s, "chorus", 0); setf(s, "fx_tone_b", 0.2);
    o = play(s); double bt[2], bd[2]; bright(o, 0.05, 1.0, bt); bright(dry, 0.05, 1.0, bd);
    E->get_param(s, "fx_tone_b_display", b, sizeof b);
    double tone_worst = worst;
    E->destroy(s);
    CHECK(bt[1] < 0.5 * bd[1] && fabs(bt[0] - bd[0]) < 1e-6 * (bd[0] + 1e-12), "TONE 20 %% on layer B: darker on the right (%.3g, open %.3g), left unchanged",
          bt[1], bd[1]);
    CHECK(strstr(b, "Hz") != NULL, "a lower TONE reads in Hz (%s)", b);

    /* 7. saved with the project, put back by a preset */
    s = setup(argv[1]); setf(s, "fx_rev_c", 0.25); setf(s, "fx_tone_d", 0.5);
    static char st[16384];
    E->get_param(s, "state", st, sizeof st);
    void *s2 = E->create(argv[1]); set(s2, "state", st);
    CHECK(fabsf(((inst_t *)s2)->p[P_FX_REV_C] - 0.25f) < 1e-6f && fabsf(((inst_t *)s2)->p[P_FX_TONE_D] - 0.5f) < 1e-6f,
          "the sends and TONE are saved with the project");
    CHECK(edited(s2), "and mark the preset as edited");
    set(s2, "preset", "3");
    CHECK(((inst_t *)s2)->p[P_FX_REV_C] == 1.0f && ((inst_t *)s2)->p[P_FX_TONE_D] == 1.0f, "picking a preset puts them back to the top");
    E->destroy(s2); E->destroy(s);

    /* 8. back to the defaults: back on the plain path */
    s = setup(argv[1]); setf(s, "fx_tone_a", 0.3); setf(s, "fx_dly_b", 0.2); play(s);
    setf(s, "fx_tone_a", 1.0); setf(s, "fx_dly_b", 1.0);
    int16_t blk[256]; E->render(s, blk, 128); E->render(s, blk, 128);
    inst_t *in = (inst_t *)s;
    int plain = in->lsend[1][1] == 1.0f && in->ltone_z[0][0] == 0 && in->ltone_z[0][1] == 0;
    CHECK(plain, "with every knob back at the top, the buses are bypassed again");
    E->destroy(s);

    printf("worst block: %.3f ms at the defaults, %.3f ms with LAYER FX in use (budget 2.9 ms)\n", base_worst * 1e3, tone_worst * 1e3);
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
