#include "kernel.h"

/* ============================================================================================
 * Friday OS - Flashcards & Quiz App
 * Loads cards from /U/CARDS.TXT (question|answer per line).
 * Free-standing C, bounds checked, zero floats, liquid glass card animation & UI.
 * ============================================================================================ */

#define MAX_CARDS   32
#define MAX_QLEN    128
#define MAX_ALEN    128

typedef struct {
    char q[MAX_QLEN];
    char a[MAX_ALEN];
    bool mastered;
    bool needs_review;
} flashcard_t;

typedef struct {
    flashcard_t cards[MAX_CARDS];
    int         n_cards;
    int         cur_idx;
    bool        flipped;

    int         score_mastered;
    int         score_review;

    uint32_t    u_cluster;
} cards_app_t;

static uint32_t locate_u_dir(void) {
    if (!fs_ready()) return 0;
    fs_dirent_t ent;
    if (fs_find(fs_root(), "U", &ent) && ent.is_dir) {
        return ent.cluster;
    }
    return 0;
}

static void cards_load_from_disk(cards_app_t *c) {
    c->n_cards = 0;
    c->cur_idx = 0;
    c->flipped = false;
    c->score_mastered = 0;
    c->score_review = 0;

    c->u_cluster = locate_u_dir();
    if (!c->u_cluster) return;

    fs_dirent_t ent;
    if (!fs_find(c->u_cluster, "CARDS.TXT", &ent) || ent.is_dir || ent.size == 0) {
        return;
    }

    char raw[4096];
    uint32_t to_read = (ent.size < sizeof(raw) - 1) ? ent.size : (sizeof(raw) - 1);
    int read_bytes = fs_read_file(ent.cluster, ent.size, raw, to_read);
    if (read_bytes <= 0) return;
    raw[read_bytes] = '\0';

    int pos = 0;
    while (pos < read_bytes && c->n_cards < MAX_CARDS) {
        /* Skip newlines */
        while (pos < read_bytes && (raw[pos] == '\r' || raw[pos] == '\n')) pos++;
        if (pos >= read_bytes) break;

        int line_start = pos;
        while (pos < read_bytes && raw[pos] != '\r' && raw[pos] != '\n') pos++;
        int line_len = pos - line_start;
        if (line_len <= 0) continue;

        char line[256];
        int cp = (line_len < (int)sizeof(line) - 1) ? line_len : ((int)sizeof(line) - 1);
        memcpy(line, raw + line_start, cp);
        line[cp] = '\0';

        /* Split by '|' */
        char *sep = NULL;
        for (int i = 0; i < cp; i++) {
            if (line[i] == '|') {
                sep = line + i;
                break;
            }
        }

        if (sep) {
            *sep = '\0';
            char *q_part = line;
            char *a_part = sep + 1;

            flashcard_t *fc = &c->cards[c->n_cards];
            kstrcpy_n(fc->q, q_part, sizeof(fc->q));
            kstrcpy_n(fc->a, a_part, sizeof(fc->a));
            fc->mastered = false;
            fc->needs_review = false;
            c->n_cards++;
        }
    }
}

static void cards_seed_default(cards_app_t *c) {
    if (c->n_cards > 0) return;

    c->n_cards = 3;
    kstrcpy_n(c->cards[0].q, "What is the x86_64 standard page size?", sizeof(c->cards[0].q));
    kstrcpy_n(c->cards[0].a, "4096 bytes (4 KB)", sizeof(c->cards[0].a));

    kstrcpy_n(c->cards[1].q, "Which CPU register stores page table root?", sizeof(c->cards[1].q));
    kstrcpy_n(c->cards[1].a, "CR3 control register", sizeof(c->cards[1].a));

    kstrcpy_n(c->cards[2].q, "What is Friday OS timer frequency?", sizeof(c->cards[2].q));
    kstrcpy_n(c->cards[2].a, "100 Hz (10 ms per tick)", sizeof(c->cards[2].a));
}

/* ============================================================================================
 * DRAWING
 * ============================================================================================ */

static void cards_draw(window_t *w, int cx, int cy) {
    cards_app_t *c = w->priv;
    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    /* Background */
    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* Header */
    int top_y = cy + 12;
    gfx_text(&font_ub, cx + 20, top_y + 2, "Flashcards & Quiz", COL_INK);

    /* Counter / Score Badge */
    char score_str[48];
    ksnprintf(score_str, sizeof score_str, "Mastered: %d  |  Review: %d", c->score_mastered, c->score_review);
    gfx_text(&font_sm, cx + win_w - 170, top_y + 4, score_str, COL_INK2);

    /* Divider */
    gfx_line(cx + 16, cy + 42, cx + win_w - 16, cy + 42, COL_LINE, 1);

    if (c->n_cards == 0) {
        gfx_text_c(&font_med, cx + win_w / 2, cy + win_h / 2, "No cards in /U/CARDS.TXT", COL_INK2);
        return;
    }

    flashcard_t *fc = &c->cards[c->cur_idx];

    /* 1. Main Flashcard Card */
    int card_x = cx + 24;
    int card_y = cy + 54;
    int card_w = win_w - 48;
    int card_h = 180;

    gfx_shadow(card_x, card_y, card_w, card_h, 12, 5, 35);

    uint32_t card_bg = c->flipped ? 0x00F0FBF4 : 0x00FFFFFF;
    uint32_t border_col = c->flipped ? 0x00A3E635 : COL_LINE;

    gfx_rrect(card_x, card_y, card_w, card_h, 10, card_bg, 255);
    gfx_rrect_border(card_x, card_y, card_w, card_h, 10, border_col, 255);

    /* Tag Pill (Top Left of Card) */
    int tag_w = c->flipped ? 76 : 84;
    int tag_x = card_x + 14;
    int tag_y = card_y + 12;
    uint32_t tag_bg = c->flipped ? 0x00DCFCE7 : COL_PILL;
    uint32_t tag_fg = c->flipped ? COL_GREEN : COL_BLUE;
    const char *tag_txt = c->flipped ? "ANSWER" : "QUESTION";

    gfx_rrect(tag_x, tag_y, tag_w, 20, 5, tag_bg, 255);
    gfx_text_c(&font_sm, tag_x + tag_w / 2, tag_y + 3, tag_txt, tag_fg);

    /* Card Index Badge (Top Right of Card) */
    char idx_str[16];
    ksnprintf(idx_str, sizeof idx_str, "%d / %d", c->cur_idx + 1, c->n_cards);
    gfx_text(&font_sm, card_x + card_w - 52, tag_y + 3, idx_str, COL_INK2);

    /* Question / Answer Text */
    const char *main_txt = c->flipped ? fc->a : fc->q;
    gfx_text_c(&font_med, card_x + card_w / 2, card_y + 70, main_txt, COL_INK);

    /* Hint at bottom of card */
    const char *hint = c->flipped ? "Click below to rate yourself" : "Click card or press Space to Flip";
    gfx_text_c(&font_sm, card_x + card_w / 2, card_y + card_h - 24, hint, COL_INK2);

    /* 2. Rating & Action Buttons (Below Card) */
    int act_y = card_y + card_h + 16;
    int act_h = 36;

    if (c->flipped) {
        /* [Review Again] and [Mastered / Got It] */
        int btn_w = (card_w - 12) / 2;

        /* Review Again (Left) */
        int rev_x = card_x;
        gfx_rrect(rev_x, act_y, btn_w, act_h, 8, 0x00FFEBEA, 255);
        gfx_rrect_border(rev_x, act_y, btn_w, act_h, 8, 0x00FCA5A5, 255);
        gfx_text_c(&font_ub, rev_x + btn_w / 2, act_y + 9, "Review Again", COL_RED);

        /* Got It (Right) */
        int got_x = rev_x + btn_w + 12;
        gfx_rrect(got_x, act_y, btn_w, act_h, 8, 0x00DCFCE7, 255);
        gfx_rrect_border(got_x, act_y, btn_w, act_h, 8, 0x0086EFAC, 255);
        gfx_text_c(&font_ub, got_x + btn_w / 2, act_y + 9, "Got It! (Next)", COL_GREEN);
    } else {
        /* [Flip Card] Big Button */
        gfx_rrect(card_x, act_y, card_w, act_h, 8, COL_BLUE, 255);
        gfx_text_c(&font_ub, card_x + card_w / 2, act_y + 9, "Flip Card (Space)", 0x00FFFFFF);
    }

    /* 3. Navigation Controls at Bottom */
    int nav_y = act_y + act_h + 14;
    int nav_btn_w = 76;
    int nav_btn_h = 28;

    /* [Prev] */
    int prev_x = card_x;
    gfx_rrect(prev_x, nav_y, nav_btn_w, nav_btn_h, 6, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, prev_x + nav_btn_w / 2, nav_y + 5, "< Prev", COL_INK);

    /* [Restart Quiz] */
    int rst_w = 90;
    int rst_x = cx + win_w / 2 - rst_w / 2;
    gfx_rrect(rst_x, nav_y, rst_w, nav_btn_h, 6, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, rst_x + rst_w / 2, nav_y + 5, "Restart", COL_INK);

    /* [Next] */
    int next_x = card_x + card_w - nav_btn_w;
    gfx_rrect(next_x, nav_y, nav_btn_w, nav_btn_h, 6, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, next_x + nav_btn_w / 2, nav_y + 5, "Next >", COL_INK);
}

/* ============================================================================================
 * INPUT & EVENTS
 * ============================================================================================ */

static void cards_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    cards_app_t *c = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    int win_w = w->w;
    int card_x = 24;
    int card_y = 54;
    int card_w = win_w - 48;
    int card_h = 180;
    int act_y = card_y + card_h + 16;
    int act_h = 36;
    int nav_y = act_y + act_h + 14;
    int nav_btn_w = 76;
    int nav_btn_h = 28;

    /* Click inside main card to flip */
    if (lx >= card_x && lx <= card_x + card_w && ly >= card_y && ly <= card_y + card_h) {
        c->flipped = !c->flipped;
        beep(560, 20);
        return;
    }

    /* Action bar clicks */
    if (ly >= act_y && ly <= act_y + act_h) {
        if (!c->flipped) {
            /* Flip button */
            if (lx >= card_x && lx <= card_x + card_w) {
                c->flipped = true;
                beep(560, 20);
                return;
            }
        } else {
            int btn_w = (card_w - 12) / 2;
            int rev_x = card_x;
            int got_x = rev_x + btn_w + 12;

            /* Review Again */
            if (lx >= rev_x && lx <= rev_x + btn_w) {
                c->cards[c->cur_idx].needs_review = true;
                c->score_review++;
                beep(420, 25);
                c->cur_idx = (c->cur_idx + 1) % c->n_cards;
                c->flipped = false;
                return;
            }

            /* Got It */
            if (lx >= got_x && lx <= got_x + btn_w) {
                c->cards[c->cur_idx].mastered = true;
                c->score_mastered++;
                beep(760, 25);
                c->cur_idx = (c->cur_idx + 1) % c->n_cards;
                c->flipped = false;
                return;
            }
        }
    }

    /* Navigation row clicks */
    if (ly >= nav_y && ly <= nav_y + nav_btn_h) {
        /* Prev */
        int prev_x = card_x;
        if (lx >= prev_x && lx <= prev_x + nav_btn_w) {
            c->cur_idx = (c->cur_idx + c->n_cards - 1) % c->n_cards;
            c->flipped = false;
            beep(500, 15);
            return;
        }

        /* Restart */
        int rst_w = 90;
        int rst_x = win_w / 2 - rst_w / 2;
        if (lx >= rst_x && lx <= rst_x + rst_w) {
            c->cur_idx = 0;
            c->flipped = false;
            c->score_mastered = 0;
            c->score_review = 0;
            beep(680, 25);
            return;
        }

        /* Next */
        int next_x = card_x + card_w - nav_btn_w;
        if (lx >= next_x && lx <= next_x + nav_btn_w) {
            c->cur_idx = (c->cur_idx + 1) % c->n_cards;
            c->flipped = false;
            beep(500, 15);
            return;
        }
    }
}

static void cards_key(window_t *w, int ch) {
    cards_app_t *c = w->priv;

    if (ch == ' ' || ch == 10 || ch == '\n') { /* Space or Enter to flip */
        c->flipped = !c->flipped;
        beep(560, 20);
        return;
    }

    if (ch == KEY_LEFT) {
        c->cur_idx = (c->cur_idx + c->n_cards - 1) % c->n_cards;
        c->flipped = false;
        beep(500, 15);
        return;
    }

    if (ch == KEY_RIGHT) {
        c->cur_idx = (c->cur_idx + 1) % c->n_cards;
        c->flipped = false;
        beep(500, 15);
        return;
    }

    if (ch == '1' || ch == 'y' || ch == 'Y') {
        c->cards[c->cur_idx].mastered = true;
        c->score_mastered++;
        c->cur_idx = (c->cur_idx + 1) % c->n_cards;
        c->flipped = false;
        beep(760, 25);
        return;
    }

    if (ch == '2' || ch == 'n' || ch == 'N') {
        c->cards[c->cur_idx].needs_review = true;
        c->score_review++;
        c->cur_idx = (c->cur_idx + 1) % c->n_cards;
        c->flipped = false;
        beep(420, 25);
        return;
    }
}

/* ============================================================================================
 * CONSTRUCTOR
 * ============================================================================================ */

window_t *app_cards(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    cards_app_t *c = kzalloc(sizeof *c);
    if (!w || !c) {
        kfree(w);
        kfree(c);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 460;
    w->h = 340 + TITLE_H;
    kstrcpy_n(w->title, "Flashcards & Quiz", sizeof w->title);

    w->draw = cards_draw;
    w->mouse = cards_mouse;
    w->key = cards_key;
    w->animate = true;
    w->priv = c;

    cards_load_from_disk(c);
    cards_seed_default(c);

    return w;
}

