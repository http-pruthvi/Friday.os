/* ============================================================================================
 * u_piano.c - Piano Synthesizer & Sound Lab for Friday OS
 * Owned by Pruthvi. Freestanding C, no float, no libc.
 *
 * Features:
 *   1. 2-Octave Piano Keyboard:
 *      - 14 Ivory White keys (C4 to B5)
 *      - 10 Ebony Black keys (C#4, D#4, F#4, G#4, A#4, C#5, D#5, F#5, G#5, A#5)
 *      - Visual key depression with amber lighting
 *   2. Sound Output via Kernel PC Speaker beep(freq_hz, duration_ms):
 *      - Standard A440 equal temperament frequencies
 *   3. Interactive Controls:
 *      - Mouse clicks on keys
 *      - QWERTY computer keyboard mapping
 *   4. Song Jukebox & Recorder:
 *      - Built-in classical song demos (Ode to Joy, Twinkle Twinkle, Fur Elise)
 *      - Sequence recorder and playback engine
 * ============================================================================================ */

#include "kernel.h"

#define TOTAL_KEYS      24
#define WHITE_KEYS      14
#define BLACK_KEYS      10
#define MAX_SONG_NOTES  64

typedef struct {
    const char *name;
    int freq_hz;
    bool is_black;
    char key_char;       /* QWERTY shortcut */
    int white_idx;       /* Order among white keys if white, or preceding white index if black */
} note_def_t;

/* 2-Octave Equal Temperament frequencies (C4 to B5) */
static const note_def_t NOTES[TOTAL_KEYS] = {
    /* Octave 4 */
    { "C4",  262, false, 'a', 0 },
    { "C#4", 277, true,  'w', 0 },
    { "D4",  294, false, 's', 1 },
    { "D#4", 311, true,  'e', 1 },
    { "E4",  330, false, 'd', 2 },
    { "F4",  349, false, 'f', 3 },
    { "F#4", 370, true,  't', 3 },
    { "G4",  392, false, 'g', 4 },
    { "G#4", 415, true,  'y', 4 },
    { "A4",  440, false, 'h', 5 },
    { "A#4", 466, true,  'u', 5 },
    { "B4",  494, false, 'j', 6 },

    /* Octave 5 */
    { "C5",  523, false, 'k', 7 },
    { "C#5", 554, true,  'o', 7 },
    { "D5",  587, false, 'l', 8 },
    { "D#5", 622, true,  'p', 8 },
    { "E5",  659, false, ';', 9 },
    { "F5",  698, false, '\'', 10 },
    { "F#5", 740, true,  ']', 10 },
    { "G5",  784, false, 'z', 11 },
    { "G#5", 831, true,  'x', 11 },
    { "A5",  880, false, 'c', 12 },
    { "A#5", 932, true,  'v', 12 },
    { "B5",  988, false, 'b', 13 },
};

typedef struct {
    int active_key;            /* Currently pressed key index (-1 for none) */
    uint64_t press_tick;

    /* Recorder state */
    bool recording;
    int recorded_notes[MAX_SONG_NOTES];
    int recorded_count;

    /* Jukebox player */
    bool playing_demo;
    int demo_notes[MAX_SONG_NOTES];
    int demo_durations[MAX_SONG_NOTES];
    int demo_length;
    int demo_step;
    uint64_t next_note_tick;

    /* Note display */
    char last_note_name[16];
    int last_freq;
} piano_state_t;

/* Play note sound and activate visual feedback */
static void play_note(piano_state_t *s, int key_idx) {
    if (key_idx < 0 || key_idx >= TOTAL_KEYS) return;

    s->active_key = key_idx;
    s->press_tick = ticks;

    kstrcpy_n(s->last_note_name, NOTES[key_idx].name, sizeof s->last_note_name);
    s->last_freq = NOTES[key_idx].freq_hz;

    /* Play PC speaker sound */
    beep(NOTES[key_idx].freq_hz, 80);

    /* Record note if in recording mode */
    if (s->recording && s->recorded_count < MAX_SONG_NOTES) {
        s->recorded_notes[s->recorded_count++] = key_idx;
    }
}

/* ---------------- Jukebox Songs ---------------- */

static void load_song_ode_to_joy(piano_state_t *s) {
    /* E4 E4 F4 G4 G4 F4 E4 D4 C4 C4 D4 E4 E4 D4 D4 */
    const int ode[] = { 4, 4, 5, 7, 7, 5, 4, 2, 0, 0, 2, 4, 4, 2, 2 };
    s->demo_length = (int)(sizeof(ode) / sizeof(ode[0]));
    for (int i = 0; i < s->demo_length; i++) {
        s->demo_notes[i] = ode[i];
        s->demo_durations[i] = 30; /* 300 ms per beat */
    }
    s->demo_step = 0;
    s->playing_demo = true;
    s->next_note_tick = ticks;
}

static void load_song_twinkle(piano_state_t *s) {
    /* C4 C4 G4 G4 A4 A4 G4 F4 F4 E4 E4 D4 D4 C4 */
    const int twk[] = { 0, 0, 7, 7, 9, 9, 7, 5, 5, 4, 4, 2, 2, 0 };
    s->demo_length = (int)(sizeof(twk) / sizeof(twk[0]));
    for (int i = 0; i < s->demo_length; i++) {
        s->demo_notes[i] = twk[i];
        s->demo_durations[i] = (i == 6 || i == 13) ? 50 : 25;
    }
    s->demo_step = 0;
    s->playing_demo = true;
    s->next_note_tick = ticks;
}

static void load_song_fur_elise(piano_state_t *s) {
    /* E5 D#5 E5 D#5 E5 B4 D5 C5 A4 */
    const int fe[] = { 16, 15, 16, 15, 16, 11, 14, 12, 9 };
    s->demo_length = (int)(sizeof(fe) / sizeof(fe[0]));
    for (int i = 0; i < s->demo_length; i++) {
        s->demo_notes[i] = fe[i];
        s->demo_durations[i] = 22;
    }
    s->demo_step = 0;
    s->playing_demo = true;
    s->next_note_tick = ticks;
}

/* ---------------- Rendering ---------------- */

static void draw(window_t *w, int cx, int cy) {
    piano_state_t *s = (piano_state_t *)w->priv;
    if (!s) return;

    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    /* Sleek brushed aluminum synthesizer panel */
    gfx_fill_rect(cx, cy, win_w, win_h, 0x000F172A);

    /* --- Top Display HUD --- */
    int hud_x = cx + 20;
    int hud_y = cy + 12;
    int hud_w = win_w - 40;
    int hud_h = 70;

    gfx_rrect(hud_x, hud_y, hud_w, hud_h, 8, 0x001E293B, 255);
    gfx_rrect_border(hud_x, hud_y, hud_w, hud_h, 8, 0x00334155, 200);

    /* Note readout */
    gfx_text(&font_sm, hud_x + 18, hud_y + 12, "ACTIVE NOTE", 0x0094A3B8);
    gfx_text(&font_huge, hud_x + 18, hud_y + 28, s->last_note_name[0] ? s->last_note_name : "--", 0x0038BDF8);

    /* Frequency Readout */
    gfx_text(&font_sm, hud_x + 130, hud_y + 12, "FREQUENCY", 0x0094A3B8);
    char f_str[32];
    if (s->last_freq > 0) ksnprintf(f_str, sizeof f_str, "%d Hz", s->last_freq);
    else kstrcpy_n(f_str, "-- Hz", sizeof f_str);
    gfx_text(&font_big, hud_x + 130, hud_y + 32, f_str, 0x0010B981);

    /* Song Demos: [Ode to Joy] [Twinkle] [Fur Elise] */
    int sx = hud_x + 280;
    gfx_text(&font_sm, sx, hud_y + 12, "DEMO SONGS", 0x0094A3B8);

    gfx_rrect(sx, hud_y + 30, 85, 24, 4, 0x00334155, 255);
    gfx_text_c(&font_sm, sx + 42, hud_y + 35, "Ode to Joy", 0x00FFFFFF);

    gfx_rrect(sx + 95, hud_y + 30, 85, 24, 4, 0x00334155, 255);
    gfx_text_c(&font_sm, sx + 95 + 42, hud_y + 35, "Twinkle", 0x00FFFFFF);

    gfx_rrect(sx + 190, hud_y + 30, 85, 24, 4, 0x00334155, 255);
    gfx_text_c(&font_sm, sx + 190 + 42, hud_y + 35, "Fur Elise", 0x00FFFFFF);

    /* Recording Button */
    int rx = hud_x + hud_w - 90;
    uint32_t rec_bg = s->recording ? 0x00DC2626 : 0x00334155;
    gfx_rrect(rx, hud_y + 22, 75, 28, 4, rec_bg, 255);
    gfx_circle(rx + 16, hud_y + 36, 5, 0x00EF4444, 255);
    gfx_text(&font_ui, rx + 28, hud_y + 28, s->recording ? "Stop" : "Rec", 0x00FFFFFF);

    /* --- Piano Keyboard Arena --- */
    int k_x = cx + 20;
    int k_y = cy + 96;
    int total_kb_w = win_w - 40;
    int white_w = total_kb_w / WHITE_KEYS;
    int white_h = 160;
    int black_w = (white_w * 65) / 100;
    int black_h = (white_h * 62) / 100;

    /* 1. Draw 14 Ivory White Keys */
    for (int i = 0; i < TOTAL_KEYS; i++) {
        if (NOTES[i].is_black) continue;

        int w_idx = NOTES[i].white_idx;
        int wx = k_x + w_idx * white_w;
        bool is_active = (s->active_key == i);

        uint32_t bg = is_active ? 0x00FEF08A : 0x00F8FAFC; /* Amber / Ivory White */
        gfx_rrect(wx, k_y, white_w - 2, white_h, 4, bg, 255);
        gfx_rrect_border(wx, k_y, white_w - 2, white_h, 4, 0x00CBD5E1, 255);

        /* Key label & QWERTY letter at bottom */
        char k_lbl[8];
        ksnprintf(k_lbl, sizeof k_lbl, "%c", NOTES[i].key_char);
        gfx_text_c(&font_sm, wx + white_w / 2 - 1, k_y + white_h - 22, k_lbl, 0x0094A3B8);
        gfx_text_c(&font_ub, wx + white_w / 2 - 1, k_y + white_h - 38, NOTES[i].name, 0x00334155);
    }

    /* 2. Draw 10 Ebony Black Keys */
    for (int i = 0; i < TOTAL_KEYS; i++) {
        if (!NOTES[i].is_black) continue;

        int prev_w = NOTES[i].white_idx;
        int bx = k_x + prev_w * white_w + white_w - (black_w / 2) - 1;
        bool is_active = (s->active_key == i);

        uint32_t bg = is_active ? 0x00F59E0B : 0x000F172A; /* Amber / Ebony Dark */
        gfx_shadow(bx, k_y, black_w, black_h, 4, 3, 30);
        gfx_rrect(bx, k_y, black_w, black_h, 3, bg, 255);
        gfx_rrect_border(bx, k_y, black_w, black_h, 3, 0x00475569, 200);

        char k_lbl[8];
        ksnprintf(k_lbl, sizeof k_lbl, "%c", NOTES[i].key_char);
        gfx_text_c(&font_sm, bx + black_w / 2, k_y + black_h - 18, k_lbl, 0x0094A3B8);
    }

    /* Footer Info */
    int foot_y = cy + win_h - 18;
    gfx_text(&font_sm, cx + 22, foot_y, "Keyboard: A..J / K..B for White keys | W,E,T,Y,U,O,P,] for Black keys", 0x0094A3B8);
}

/* ---------------- Event Handling ---------------- */

static void piano_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)buttons;
    piano_state_t *s = (piano_state_t *)w->priv;
    if (!s || ev != 1) return;

    int win_w = w->w;

    /* Jukebox demo clicks */
    int hud_x = 20;
    int hud_y = 12;
    int hud_w = win_w - 40;
    int sx = hud_x + 280;

    if (ly >= hud_y + 30 && ly <= hud_y + 54) {
        if (lx >= sx && lx <= sx + 85) {
            load_song_ode_to_joy(s);
            return;
        }
        if (lx >= sx + 95 && lx <= sx + 180) {
            load_song_twinkle(s);
            return;
        }
        if (lx >= sx + 190 && lx <= sx + 275) {
            load_song_fur_elise(s);
            return;
        }
    }

    /* Record Button */
    int rx = hud_x + hud_w - 90;
    if (lx >= rx && lx <= rx + 75 && ly >= hud_y + 22 && ly <= hud_y + 50) {
        s->recording = !s->recording;
        if (s->recording) s->recorded_count = 0;
        return;
    }

    /* Piano Key Detection */
    int k_x = 20;
    int k_y = 96;
    int total_kb_w = win_w - 40;
    int white_w = total_kb_w / WHITE_KEYS;
    int white_h = 160;
    int black_w = (white_w * 65) / 100;
    int black_h = (white_h * 62) / 100;

    /* Check Black Keys first (they overlap white keys) */
    if (ly >= k_y && ly <= k_y + black_h) {
        for (int i = 0; i < TOTAL_KEYS; i++) {
            if (!NOTES[i].is_black) continue;
            int prev_w = NOTES[i].white_idx;
            int bx = k_x + prev_w * white_w + white_w - (black_w / 2) - 1;
            if (lx >= bx && lx <= bx + black_w) {
                play_note(s, i);
                return;
            }
        }
    }

    /* Check White Keys */
    if (ly >= k_y && ly <= k_y + white_h) {
        if (lx >= k_x && lx < k_x + WHITE_KEYS * white_w) {
            int w_idx = (lx - k_x) / white_w;
            for (int i = 0; i < TOTAL_KEYS; i++) {
                if (!NOTES[i].is_black && NOTES[i].white_idx == w_idx) {
                    play_note(s, i);
                    return;
                }
            }
        }
    }
}

static void piano_key(window_t *w, int ch) {
    piano_state_t *s = (piano_state_t *)w->priv;
    if (!s) return;

    /* Convert upper to lower */
    if (ch >= 'A' && ch <= 'Z') ch += 32;

    for (int i = 0; i < TOTAL_KEYS; i++) {
        if (NOTES[i].key_char == (char)ch) {
            play_note(s, i);
            return;
        }
    }
}

static bool poll(window_t *w) {
    piano_state_t *s = (piano_state_t *)w->priv;
    if (!s) return false;

    bool redraw = false;

    /* Reset key depression after 12 ticks (120 ms) */
    if (s->active_key != -1 && ticks - s->press_tick >= 12) {
        s->active_key = -1;
        redraw = true;
    }

    /* Advance demo song player */
    if (s->playing_demo && ticks >= s->next_note_tick) {
        if (s->demo_step < s->demo_length) {
            int key_idx = s->demo_notes[s->demo_step];
            int dur = s->demo_durations[s->demo_step];
            play_note(s, key_idx);

            s->next_note_tick = ticks + dur;
            s->demo_step++;
            redraw = true;
        } else {
            s->playing_demo = false;
        }
    }

    return redraw;
}

static void destroy(window_t *w) {
    if (w->priv) {
        kfree(w->priv);
        w->priv = NULL;
    }
}

window_t *app_piano(int x, int y) {
    window_t *w = kzalloc(sizeof(window_t));
    if (!w) return NULL;

    piano_state_t *s = kzalloc(sizeof(piano_state_t));
    if (!s) {
        kfree(w);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 720;
    w->h = 320;
    kstrcpy_n(w->title, "Piano Synthesizer", sizeof w->title);

    w->draw = draw;
    w->mouse = piano_mouse;
    w->key = piano_key;
    w->poll = poll;
    w->destroy = destroy;
    w->animate = true;
    w->priv = s;

    s->active_key = -1;
    kstrcpy_n(s->last_note_name, "C4", sizeof s->last_note_name);
    s->last_freq = 262;

    return w;
}
