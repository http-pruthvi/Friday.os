/* ============================================================================================
 * u_synth.c - Audio Tone Generator & Oscilloscope Waveform Lab for Friday OS
 * Owned by Pruthvi. Freestanding C, no float, no libc.
 *
 * Features:
 *   1. Oscilloscope Waveform Display:
 *      - Sine, Square, Triangle, and Sawtooth waveforms
 *      - Continuous horizontal phase scrolling animation
 *      - Phosphor green CRT graticule grid
 *   2. Sound Tone Generator:
 *      - Presets: 110 Hz (A2), 220 Hz (A3), 440 Hz (A4), 880 Hz (A5), 1000 Hz, 1760 Hz
 *      - Real-time PC speaker audio audition via beep(freq, ms)
 *      - Frequency sweep mode (laser/siren effect)
 *   3. Acoustics Telemetry:
 *      - Wave period (T in ms), acoustic wavelength in air (cm/mm), musical note detection
 * ============================================================================================ */

#include "kernel.h"

#define WAVE_SINE      0
#define WAVE_SQUARE    1
#define WAVE_TRIANGLE  2
#define WAVE_SAWTOOTH  3

typedef struct {
    int wave_type;
    int freq_hz;
    int amplitude;         /* 10..90 percent */
    int phase;             /* Animated horizontal phase offset */

    bool audio_playing;
    uint64_t last_beep_tick;

    /* Frequency Sweep Mode */
    bool sweep_active;
    int sweep_dir;         /* +1 or -1 */

    char note_name[16];
} synth_state_t;

/* Update musical note identification from frequency */
static void update_note_name(synth_state_t *s) {
    int f = s->freq_hz;
    if (f >= 105 && f <= 115) kstrcpy_n(s->note_name, "A2 (110 Hz)", sizeof s->note_name);
    else if (f >= 125 && f <= 135) kstrcpy_n(s->note_name, "C3 (131 Hz)", sizeof s->note_name);
    else if (f >= 210 && f <= 230) kstrcpy_n(s->note_name, "A3 (220 Hz)", sizeof s->note_name);
    else if (f >= 255 && f <= 270) kstrcpy_n(s->note_name, "C4 (262 Hz)", sizeof s->note_name);
    else if (f >= 325 && f <= 335) kstrcpy_n(s->note_name, "E4 (330 Hz)", sizeof s->note_name);
    else if (f >= 430 && f <= 450) kstrcpy_n(s->note_name, "A4 (440 Hz Concert)", sizeof s->note_name);
    else if (f >= 515 && f <= 535) kstrcpy_n(s->note_name, "C5 (523 Hz)", sizeof s->note_name);
    else if (f >= 870 && f <= 890) kstrcpy_n(s->note_name, "A5 (880 Hz)", sizeof s->note_name);
    else if (f >= 990 && f <= 1010) kstrcpy_n(s->note_name, "Test Tone (1 kHz)", sizeof s->note_name);
    else if (f >= 1740 && f <= 1780) kstrcpy_n(s->note_name, "A6 (1760 Hz)", sizeof s->note_name);
    else ksnprintf(s->note_name, sizeof s->note_name, "%d Hz Tone", f);
}

/* Integer sine approximation scaled 0..1000 */
static int isin_deg(int deg) {
    deg = deg % 360;
    if (deg < 0) deg += 360;

    int sign = 1;
    if (deg >= 180) {
        sign = -1;
        deg -= 180;
    }

    if (deg == 0 || deg == 180) return 0;
    if (deg == 90) return sign * 1000;

    int64_t num = 4LL * deg * (180 - deg);
    int64_t den = 40500LL - (int64_t)deg * (180 - deg);
    if (den == 0) return sign * 1000;

    int64_t val = (num * 1000LL) / den;
    return (int)(sign * val);
}

/*
 * Sample waveform value for a given phase angle (0..359 degrees)
 * Returns normalized amplitude between -1000 and +1000
 */
static int sample_waveform(int wave_type, int deg) {
    deg = deg % 360;
    if (deg < 0) deg += 360;

    switch (wave_type) {
        case WAVE_SINE:
            return isin_deg(deg);

        case WAVE_SQUARE:
            return (deg < 180) ? 1000 : -1000;

        case WAVE_TRIANGLE:
            if (deg < 90) return (deg * 1000) / 90;
            else if (deg < 270) return 1000 - ((deg - 90) * 2000) / 180;
            else return -1000 + ((deg - 270) * 1000) / 90;

        case WAVE_SAWTOOTH:
            return -1000 + (deg * 2000) / 360;

        default:
            return 0;
    }
}

/* ---------------- Rendering ---------------- */

static void draw(window_t *w, int cx, int cy) {
    synth_state_t *s = (synth_state_t *)w->priv;
    if (!s) return;

    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* --- Toolbar Header --- */
    int top_y = cy + 10;
    gfx_text(&font_ub, cx + 18, top_y + 4, "Tone & Oscilloscope Lab", COL_INK);

    /* Waveform Selectors: [Sine] [Square] [Triangle] [Sawtooth] */
    const char *wnames[4] = { "Sine", "Square", "Triangle", "Sawtooth" };
    int wx = cx + 200;
    for (int i = 0; i < 4; i++) {
        bool sel = (s->wave_type == i);
        uint32_t bg = sel ? COL_BLUE : 0x00E2E5EC;
        uint32_t fg = sel ? 0x00FFFFFF : COL_INK;
        gfx_rrect(wx + i * 68, top_y, 62, 24, 4, bg, 255);
        gfx_text_c(&font_ui, wx + i * 68 + 31, top_y + 4, wnames[i], fg);
    }

    /* Sound Audition Button */
    int bx = cx + win_w - 110;
    uint32_t play_bg = s->audio_playing ? 0x0010B981 : 0x003B82F6;
    gfx_rrect(bx, top_y, 90, 24, 4, play_bg, 255);
    gfx_text_c(&font_ui, bx + 45, top_y + 4, s->audio_playing ? "Playing..." : "Play Tone", 0x00FFFFFF);

    /* --- Oscilloscope CRT Screen --- */
    int osc_x = cx + 18;
    int osc_y = cy + 44;
    int osc_w = win_w - 36;
    int osc_h = 220;

    /* Phosphor dark green bezel */
    gfx_rrect(osc_x, osc_y, osc_w, osc_h, 8, 0x00021A0F, 255);
    gfx_rrect_border(osc_x, osc_y, osc_w, osc_h, 8, 0x00064E3B, 200);

    /* Reticle grid */
    for (int gy = osc_y + osc_h / 6; gy < osc_y + osc_h; gy += osc_h / 6) {
        gfx_line(osc_x + 2, gy, osc_x + osc_w - 2, gy, 0x00063520, 1);
    }
    for (int gx = osc_x + osc_w / 8; gx < osc_x + osc_w; gx += osc_w / 8) {
        gfx_line(gx, osc_y + 2, gx, osc_y + osc_h - 2, 0x00063520, 1);
    }

    /* Center axis lines */
    int mid_y = osc_y + osc_h / 2;
    gfx_line(osc_x + 2, mid_y, osc_x + osc_w - 2, mid_y, 0x000B5330, 1);

    /* Draw Phosphor Glowing Waveform */
    int prev_x = -1;
    int prev_y = -1;
    int amp_px = ((osc_h / 2 - 16) * s->amplitude) / 100;

    /* Cycle wavelength based on frequency: wave_len ~ (osc_w * 40) / freq */
    int wave_len = (osc_w * 40) / (s->freq_hz > 0 ? s->freq_hz : 440);
    if (wave_len < 16) wave_len = 16;
    if (wave_len > osc_w) wave_len = osc_w;

    for (int x = 0; x < osc_w; x += 2) {
        int phase_deg = ((x + s->phase) * 360) / wave_len;
        int norm_val = sample_waveform(s->wave_type, phase_deg);
        int y = mid_y - (norm_val * amp_px) / 1000;

        int screen_x = osc_x + x;
        if (prev_x >= 0) {
            gfx_line(prev_x, prev_y, screen_x, y, 0x0034D399, 2); /* Glowing Emerald */
        }
        prev_x = screen_x;
        prev_y = y;
    }

    /* Oscilloscope HUD Badges */
    gfx_text(&font_sm, osc_x + 12, osc_y + 10, "OSCILLOSCOPE CH1: 50mV/DIV", 0x0010B981);
    char f_hud[32];
    ksnprintf(f_hud, sizeof f_hud, "FREQ: %d Hz", s->freq_hz);
    gfx_text(&font_sm, osc_x + osc_w - 110, osc_y + 10, f_hud, 0x0010B981);

    /* --- Telemetry Cards & Controls --- */
    int c_y = osc_y + osc_h + 14;
    int card_w = (win_w - 36 - 16) / 3;
    int card_h = 95;

    /* Card 1: Pitch & Note Identification */
    int c1_x = cx + 18;
    gfx_rrect(c1_x, c_y, card_w, card_h, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(c1_x, c_y, card_w, card_h, 8, COL_LINE, 200);

    gfx_text(&font_sm, c1_x + 14, c_y + 10, "MUSICAL PITCH", 0x0064748B);
    gfx_text(&font_med, c1_x + 14, c_y + 26, s->note_name, 0x001E3A8A);

    /* Quick Frequency Presets */
    const int presets[4] = { 220, 440, 880, 1000 };
    const char *p_lbls[4] = { "220", "440", "880", "1k" };
    for (int i = 0; i < 4; i++) {
        bool sel = (s->freq_hz == presets[i]);
        uint32_t bg = sel ? COL_BLUE : 0x00F1F5F9;
        uint32_t fg = sel ? 0x00FFFFFF : COL_INK;
        gfx_rrect(c1_x + 14 + i * 44, c_y + 60, 38, 22, 3, bg, 255);
        gfx_text_c(&font_sm, c1_x + 14 + i * 44 + 19, c_y + 63, p_lbls[i], fg);
    }

    /* Card 2: Acoustics Physics */
    int c2_x = c1_x + card_w + 8;
    gfx_rrect(c2_x, c_y, card_w, card_h, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(c2_x, c_y, card_w, card_h, 8, COL_LINE, 200);

    gfx_text(&font_sm, c2_x + 14, c_y + 10, "WAVELENGTH & PERIOD", 0x0064748B);

    /* Period: T = 1000 / freq (in ms) or micros */
    int period_us = (1000000) / (s->freq_hz > 0 ? s->freq_hz : 440);
    char p_buf[32];
    ksnprintf(p_buf, sizeof p_buf, "Period: %d us (%d ms)", period_us, period_us / 1000);
    gfx_text(&font_ui, c2_x + 14, c_y + 30, p_buf, COL_INK);

    /* Wavelength: lambda = 343 m/s / freq => in cm: 34300 / freq */
    int lambda_cm = (34300) / (s->freq_hz > 0 ? s->freq_hz : 440);
    char l_buf[32];
    ksnprintf(l_buf, sizeof l_buf, "Wavelength in air: %d cm", lambda_cm);
    gfx_text(&font_ui, c2_x + 14, c_y + 54, l_buf, COL_INK);

    /* Card 3: Tuning Controls */
    int c3_x = c2_x + card_w + 8;
    gfx_rrect(c3_x, c_y, card_w, card_h, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(c3_x, c_y, card_w, card_h, 8, COL_LINE, 200);

    gfx_text(&font_sm, c3_x + 14, c_y + 10, "TUNING & EFFECTS", 0x0064748B);

    /* Frequency [+] and [-] buttons */
    gfx_rrect(c3_x + 14, c_y + 32, 42, 26, 4, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, c3_x + 14 + 21, c_y + 36, "-50", COL_INK);

    gfx_rrect(c3_x + 64, c_y + 32, 42, 26, 4, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, c3_x + 64 + 21, c_y + 36, "+50", COL_INK);

    /* Siren / Laser Sweep Toggle */
    uint32_t swp_bg = s->sweep_active ? 0x00EF4444 : 0x00F1F5F9;
    uint32_t swp_fg = s->sweep_active ? 0x00FFFFFF : COL_INK;
    gfx_rrect(c3_x + 114, c_y + 32, 75, 26, 4, swp_bg, 255);
    gfx_text_c(&font_ui, c3_x + 114 + 37, c_y + 36, "Laser", swp_fg);

    /* Footer Info */
    int foot_y = cy + win_h - 18;
    gfx_text(&font_sm, cx + 18, foot_y, "Keyboard: 1..4 wave type | Spacebar to play | Up/Down for frequency", 0x0064748B);
}

/* ---------------- Event Handling ---------------- */

static void synth_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)buttons;
    synth_state_t *s = (synth_state_t *)w->priv;
    if (!s || ev != 1) return;

    int win_w = w->w;
    int top_y = 10;

    /* 1. Waveform Selection */
    int wx = 200;
    for (int i = 0; i < 4; i++) {
        if (lx >= wx + i * 68 && lx <= wx + i * 68 + 62 && ly >= top_y && ly <= top_y + 24) {
            s->wave_type = i;
            return;
        }
    }

    /* 2. Play Tone Button */
    int bx = win_w - 110;
    if (lx >= bx && lx <= bx + 90 && ly >= top_y && ly <= top_y + 24) {
        s->audio_playing = !s->audio_playing;
        if (s->audio_playing) beep(s->freq_hz, 120);
        return;
    }

    /* 3. Preset Clicks */
    int c1_x = 18;
    int c_y = 44 + 220 + 14;
    const int presets[4] = { 220, 440, 880, 1000 };
    if (ly >= c_y + 60 && ly <= c_y + 82) {
        for (int i = 0; i < 4; i++) {
            if (lx >= c1_x + 14 + i * 44 && lx <= c1_x + 14 + i * 44 + 38) {
                s->freq_hz = presets[i];
                update_note_name(s);
                beep(s->freq_hz, 80);
                return;
            }
        }
    }

    /* 4. Tuning Controls: [-50], [+50], [Laser Sweep] */
    int card_w = (win_w - 36 - 16) / 3;
    int c3_x = c1_x + 2 * (card_w + 8);

    if (ly >= c_y + 32 && ly <= c_y + 58) {
        if (lx >= c3_x + 14 && lx <= c3_x + 56) {
            s->freq_hz -= 50;
            if (s->freq_hz < 60) s->freq_hz = 60;
            update_note_name(s);
            beep(s->freq_hz, 60);
            return;
        }
        if (lx >= c3_x + 64 && lx <= c3_x + 106) {
            s->freq_hz += 50;
            if (s->freq_hz > 3000) s->freq_hz = 3000;
            update_note_name(s);
            beep(s->freq_hz, 60);
            return;
        }
        if (lx >= c3_x + 114 && lx <= c3_x + 189) {
            s->sweep_active = !s->sweep_active;
            s->sweep_dir = 1;
            return;
        }
    }
}

static void synth_key(window_t *w, int ch) {
    synth_state_t *s = (synth_state_t *)w->priv;
    if (!s) return;

    if (ch >= '1' && ch <= '4') {
        s->wave_type = ch - '1';
    } else if (ch == ' ' ) {
        s->audio_playing = !s->audio_playing;
        if (s->audio_playing) beep(s->freq_hz, 100);
    } else if (ch == KEY_UP) {
        s->freq_hz += 25;
        if (s->freq_hz > 3000) s->freq_hz = 3000;
        update_note_name(s);
        beep(s->freq_hz, 40);
    } else if (ch == KEY_DOWN) {
        s->freq_hz -= 25;
        if (s->freq_hz < 60) s->freq_hz = 60;
        update_note_name(s);
        beep(s->freq_hz, 40);
    }
}

static bool poll(window_t *w) {
    synth_state_t *s = (synth_state_t *)w->priv;
    if (!s) return false;

    /* Continuous oscilloscope phase scroll */
    s->phase = (s->phase + 4) % 1000;

    /* Sound playback loop */
    if (s->audio_playing && ticks - s->last_beep_tick >= 10) {
        beep(s->freq_hz, 70);
        s->last_beep_tick = ticks;
    }

    /* Laser sweep effect */
    if (s->sweep_active && ticks % 2 == 0) {
        s->freq_hz += s->sweep_dir * 40;
        if (s->freq_hz > 1800) s->sweep_dir = -1;
        else if (s->freq_hz < 200) s->sweep_dir = 1;
        update_note_name(s);
        beep(s->freq_hz, 25);
    }

    return true;
}

static void destroy(window_t *w) {
    if (w->priv) {
        kfree(w->priv);
        w->priv = NULL;
    }
}

window_t *app_synth(int x, int y) {
    window_t *w = kzalloc(sizeof(window_t));
    if (!w) return NULL;

    synth_state_t *s = kzalloc(sizeof(synth_state_t));
    if (!s) {
        kfree(w);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 720;
    w->h = 420;
    kstrcpy_n(w->title, "Sound Lab & Synthesizer", sizeof w->title);

    w->draw = draw;
    w->mouse = synth_mouse;
    w->key = synth_key;
    w->poll = poll;
    w->destroy = destroy;
    w->animate = true;
    w->priv = s;

    s->wave_type = WAVE_SINE;
    s->freq_hz = 440; /* A4 Concert Pitch */
    s->amplitude = 75;
    s->sweep_dir = 1;
    update_note_name(s);

    return w;
}
