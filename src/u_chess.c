#include "kernel.h"

/* ============================================================================================
 * Friday OS - Chess with Legal Move Validation, Check Detection, and Depth-2 Minimax AI
 * Written by Pruthvi. Free-standing C, integer-only math, no float/double, bounds checked.
 * ============================================================================================ */

#define SQ_SZ     44
#define BOARD_X   28
#define BOARD_Y   20

#define EMPTY  0
#define PAWN   1
#define KNIGHT 2
#define BISHOP 3
#define ROOK   4
#define QUEEN  5
#define KING   6

/* Positive = White (Player), Negative = Black (AI) */

typedef struct {
    int8_t fr, fc;
    int8_t tr, tc;
    int8_t promo;
} cmove_t;

typedef struct {
    int8_t  board[8][8];
    int     turn;              /* +1 = White (Human), -1 = Black (AI) */
    int     sel_r, sel_c;      /* Selected square (-1 if none) */
    
    int8_t  legal_dst[64][2];  /* Legal destinations for selected piece */
    int     n_legal;

    int8_t  last_fr, last_fc;  /* Highlight last move */
    int8_t  last_tr, last_tc;

    bool    in_check_w;
    bool    in_check_b;
    int     game_over;         /* 0 = playing, 1 = White won, 2 = Black won, 3 = Stalemate */

    bool    ai_thinking;
    uint64_t ai_start_tick;

    int     captured_w[16];    /* White pieces captured by black */
    int     n_cap_w;
    int     captured_b[16];    /* Black pieces captured by white */
    int     n_cap_b;
} chess_t;

/* Standard piece values for evaluation (integers) */
static const int piece_val_tbl[7] = { 0, 100, 320, 330, 500, 900, 20000 };

/* Positional Piece-Square Tables (White perspective, mirrored for Black) */
static const int8_t pawn_pst[8][8] = {
    {  0,  0,  0,  0,  0,  0,  0,  0 },
    { 50, 50, 50, 50, 50, 50, 50, 50 },
    { 10, 10, 20, 30, 30, 20, 10, 10 },
    {  5,  5, 10, 25, 25, 10,  5,  5 },
    {  0,  0,  0, 20, 20,  0,  0,  0 },
    {  5, -5,-10,  0,  0,-10, -5,  5 },
    {  5, 10, 10,-20,-20, 10, 10,  5 },
    {  0,  0,  0,  0,  0,  0,  0,  0 }
};

static const int8_t knight_pst[8][8] = {
    {-50,-40,-30,-30,-30,-30,-40,-50 },
    {-40,-20,  0,  0,  0,  0,-20,-40 },
    {-30,  0, 10, 15, 15, 10,  0,-30 },
    {-30,  5, 15, 20, 20, 15,  5,-30 },
    {-30,  0, 15, 20, 20, 15,  0,-30 },
    {-30,  5, 10, 15, 15, 10,  5,-30 },
    {-40,-20,  0,  5,  5,  0,-20,-40 },
    {-50,-40,-30,-30,-30,-30,-40,-50 }
};

static const int8_t bishop_pst[8][8] = {
    {-20,-10,-10,-10,-10,-10,-10,-20 },
    {-10,  0,  0,  0,  0,  0,  0,-10 },
    {-10,  0,  5, 10, 10,  5,  0,-10 },
    {-10,  5,  5, 10, 10,  5,  5,-10 },
    {-10,  0, 10, 10, 10, 10,  0,-10 },
    {-10, 10, 10, 10, 10, 10, 10,-10 },
    {-10,  5,  0,  0,  0,  0,  5,-10 },
    {-20,-10,-10,-10,-10,-10,-10,-20 }
};

static const int8_t king_pst[8][8] = {
    {-30,-40,-40,-50,-50,-40,-40,-30 },
    {-30,-40,-40,-50,-50,-40,-40,-30 },
    {-30,-40,-40,-50,-50,-40,-40,-30 },
    {-30,-40,-40,-50,-50,-40,-40,-30 },
    {-20,-30,-30,-40,-40,-30,-30,-20 },
    {-10,-20,-20,-20,-20,-20,-20,-10 },
    { 20, 20,  0,  0,  0,  0, 20, 20 },
    { 20, 30, 10,  0,  0, 10, 30, 20 }
};

/* Forward declarations */
static bool is_in_check(const int8_t b[8][8], int side);
static int  gen_all_legal(const int8_t b[8][8], int side, cmove_t *out, int max_m);

static void chess_init_board(chess_t *c) {
    memset(c->board, 0, sizeof(c->board));

    /* Black pieces (Row 0 & 1) */
    c->board[0][0] = -ROOK;
    c->board[0][1] = -KNIGHT;
    c->board[0][2] = -BISHOP;
    c->board[0][3] = -QUEEN;
    c->board[0][4] = -KING;
    c->board[0][5] = -BISHOP;
    c->board[0][6] = -KNIGHT;
    c->board[0][7] = -ROOK;
    for (int col = 0; col < 8; col++) {
        c->board[1][col] = -PAWN;
    }

    /* White pieces (Row 6 & 7) */
    for (int col = 0; col < 8; col++) {
        c->board[6][col] = PAWN;
    }
    c->board[7][0] = ROOK;
    c->board[7][1] = KNIGHT;
    c->board[7][2] = BISHOP;
    c->board[7][3] = QUEEN;
    c->board[7][4] = KING;
    c->board[7][5] = BISHOP;
    c->board[7][6] = KNIGHT;
    c->board[7][7] = ROOK;

    c->turn = 1; /* White starts */
    c->sel_r = -1;
    c->sel_c = -1;
    c->n_legal = 0;
    c->last_fr = c->last_fc = c->last_tr = c->last_tc = -1;
    c->in_check_w = false;
    c->in_check_b = false;
    c->game_over = 0;
    c->ai_thinking = false;
    c->ai_start_tick = 0;
    c->n_cap_w = 0;
    c->n_cap_b = 0;
}

/* Check if a square is attacked by attacker_side (+1 or -1) */
static bool is_sq_attacked(const int8_t b[8][8], int r, int c, int att) {
    if (r < 0 || r >= 8 || c < 0 || c >= 8) return false;

    /* 1. Pawns */
    if (att == 1) { /* White pawns attack diagonally from row + 1 */
        if (r + 1 < 8) {
            if (c - 1 >= 0 && b[r + 1][c - 1] == PAWN) return true;
            if (c + 1 < 8  && b[r + 1][c + 1] == PAWN) return true;
        }
    } else { /* Black pawns attack diagonally from row - 1 */
        if (r - 1 >= 0) {
            if (c - 1 >= 0 && b[r - 1][c - 1] == -PAWN) return true;
            if (c + 1 < 8  && b[r - 1][c + 1] == -PAWN) return true;
        }
    }

    /* 2. Knights */
    static const int8_t k_dr[8] = {-2, -2, -1, -1,  1,  1,  2,  2};
    static const int8_t k_dc[8] = {-1,  1, -2,  2, -2,  2, -1,  1};
    int8_t target_knight = (int8_t)(att * KNIGHT);
    for (int i = 0; i < 8; i++) {
        int nr = r + k_dr[i];
        int nc = c + k_dc[i];
        if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
            if (b[nr][nc] == target_knight) return true;
        }
    }

    /* 3. Kings (adjacent) */
    int8_t target_king = (int8_t)(att * KING);
    for (int dr = -1; dr <= 1; dr++) {
        for (int dc = -1; dc <= 1; dc++) {
            if (dr == 0 && dc == 0) continue;
            int nr = r + dr;
            int nc = c + dc;
            if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
                if (b[nr][nc] == target_king) return true;
            }
        }
    }

    /* 4. Orthogonal sliders (Rook & Queen) */
    static const int8_t o_dr[4] = {-1, 1, 0, 0};
    static const int8_t o_dc[4] = {0, 0, -1, 1};
    int8_t target_rook  = (int8_t)(att * ROOK);
    int8_t target_queen = (int8_t)(att * QUEEN);

    for (int i = 0; i < 4; i++) {
        int nr = r + o_dr[i];
        int nc = c + o_dc[i];
        while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
            int8_t p = b[nr][nc];
            if (p != 0) {
                if (p == target_rook || p == target_queen) return true;
                break; /* Blocked by any piece */
            }
            nr += o_dr[i];
            nc += o_dc[i];
        }
    }

    /* 5. Diagonal sliders (Bishop & Queen) */
    static const int8_t d_dr[4] = {-1, -1, 1, 1};
    static const int8_t d_dc[4] = {-1, 1, -1, 1};
    int8_t target_bishop = (int8_t)(att * BISHOP);

    for (int i = 0; i < 4; i++) {
        int nr = r + d_dr[i];
        int nc = c + d_dc[i];
        while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
            int8_t p = b[nr][nc];
            if (p != 0) {
                if (p == target_bishop || p == target_queen) return true;
                break; /* Blocked by any piece */
            }
            nr += d_dr[i];
            nc += d_dc[i];
        }
    }

    return false;
}

/* Check if side's king is currently in check */
static bool is_in_check(const int8_t b[8][8], int side) {
    int8_t king_id = (int8_t)(side * KING);
    int kr = -1, kc = -1;

    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            if (b[r][c] == king_id) {
                kr = r;
                kc = c;
                break;
            }
        }
        if (kr != -1) break;
    }

    if (kr == -1) return true; /* King taken/missing */
    return is_sq_attacked(b, kr, kc, -side);
}

/* Make move on board copy and check if it leaves side in check */
static bool test_move_legal(const int8_t b[8][8], cmove_t m, int side) {
    int8_t temp[8][8];
    memcpy(temp, b, sizeof(temp));

    int8_t moving = temp[m.fr][m.fc];
    temp[m.fr][m.fc] = EMPTY;
    if (m.promo != 0) {
        temp[m.tr][m.tc] = m.promo;
    } else {
        temp[m.tr][m.tc] = moving;
    }

    return !is_in_check(temp, side);
}

/* Generate pseudo-legal moves for a specific piece at (fr, fc) */
static int gen_piece_moves(const int8_t b[8][8], int fr, int fc, cmove_t *out, int max_m) {
    int count = 0;
    int8_t p = b[fr][fc];
    if (p == 0) return 0;

    int side = (p > 0) ? 1 : -1;
    int type = (p > 0) ? p : -p;

    if (type == PAWN) {
        int dir = (side == 1) ? -1 : 1;
        int start_r = (side == 1) ? 6 : 1;
        int promo_r = (side == 1) ? 0 : 7;

        /* Single forward step */
        int nr = fr + dir;
        if (nr >= 0 && nr < 8 && b[nr][fc] == EMPTY) {
            if (count < max_m) {
                out[count].fr = (int8_t)fr; out[count].fc = (int8_t)fc;
                out[count].tr = (int8_t)nr; out[count].tc = (int8_t)fc;
                out[count].promo = (nr == promo_r) ? (int8_t)(side * QUEEN) : 0;
                count++;
            }
            /* Double forward step */
            if (fr == start_r && b[fr + 2 * dir][fc] == EMPTY) {
                if (count < max_m) {
                    out[count].fr = (int8_t)fr; out[count].fc = (int8_t)fc;
                    out[count].tr = (int8_t)(fr + 2 * dir); out[count].tc = (int8_t)fc;
                    out[count].promo = 0;
                    count++;
                }
            }
        }

        /* Diagonal captures */
        for (int dc = -1; dc <= 1; dc += 2) {
            int nc = fc + dc;
            if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
                int8_t target = b[nr][nc];
                if (target != EMPTY && ((side == 1 && target < 0) || (side == -1 && target > 0))) {
                    if (count < max_m) {
                        out[count].fr = (int8_t)fr; out[count].fc = (int8_t)fc;
                        out[count].tr = (int8_t)nr; out[count].tc = (int8_t)nc;
                        out[count].promo = (nr == promo_r) ? (int8_t)(side * QUEEN) : 0;
                        count++;
                    }
                }
            }
        }
    } else if (type == KNIGHT) {
        static const int8_t dr[8] = {-2, -2, -1, -1,  1,  1,  2,  2};
        static const int8_t dc[8] = {-1,  1, -2,  2, -2,  2, -1,  1};
        for (int i = 0; i < 8; i++) {
            int nr = fr + dr[i];
            int nc = fc + dc[i];
            if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
                int8_t t = b[nr][nc];
                if (t == EMPTY || (side == 1 && t < 0) || (side == -1 && t > 0)) {
                    if (count < max_m) {
                        out[count].fr = (int8_t)fr; out[count].fc = (int8_t)fc;
                        out[count].tr = (int8_t)nr; out[count].tc = (int8_t)nc;
                        out[count].promo = 0;
                        count++;
                    }
                }
            }
        }
    } else if (type == KING) {
        for (int dr = -1; dr <= 1; dr++) {
            for (int dc = -1; dc <= 1; dc++) {
                if (dr == 0 && dc == 0) continue;
                int nr = fr + dr;
                int nc = fc + dc;
                if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
                    int8_t t = b[nr][nc];
                    if (t == EMPTY || (side == 1 && t < 0) || (side == -1 && t > 0)) {
                        if (count < max_m) {
                            out[count].fr = (int8_t)fr; out[count].fc = (int8_t)fc;
                            out[count].tr = (int8_t)nr; out[count].tc = (int8_t)nc;
                            out[count].promo = 0;
                            count++;
                        }
                    }
                }
            }
        }
    } else {
        /* Sliding pieces: Rook, Bishop, Queen */
        int8_t dirs[8][2];
        int num_dirs = 0;

        if (type == ROOK || type == QUEEN) {
            dirs[num_dirs][0] = -1; dirs[num_dirs][1] = 0; num_dirs++;
            dirs[num_dirs][0] = 1;  dirs[num_dirs][1] = 0; num_dirs++;
            dirs[num_dirs][0] = 0;  dirs[num_dirs][1] = -1; num_dirs++;
            dirs[num_dirs][0] = 0;  dirs[num_dirs][1] = 1; num_dirs++;
        }
        if (type == BISHOP || type == QUEEN) {
            dirs[num_dirs][0] = -1; dirs[num_dirs][1] = -1; num_dirs++;
            dirs[num_dirs][0] = -1; dirs[num_dirs][1] = 1; num_dirs++;
            dirs[num_dirs][0] = 1;  dirs[num_dirs][1] = -1; num_dirs++;
            dirs[num_dirs][0] = 1;  dirs[num_dirs][1] = 1; num_dirs++;
        }

        for (int d = 0; d < num_dirs; d++) {
            int nr = fr + dirs[d][0];
            int nc = fc + dirs[d][1];
            while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
                int8_t t = b[nr][nc];
                if (t == EMPTY) {
                    if (count < max_m) {
                        out[count].fr = (int8_t)fr; out[count].fc = (int8_t)fc;
                        out[count].tr = (int8_t)nr; out[count].tc = (int8_t)nc;
                        out[count].promo = 0;
                        count++;
                    }
                } else {
                    if ((side == 1 && t < 0) || (side == -1 && t > 0)) {
                        if (count < max_m) {
                            out[count].fr = (int8_t)fr; out[count].fc = (int8_t)fc;
                            out[count].tr = (int8_t)nr; out[count].tc = (int8_t)nc;
                            out[count].promo = 0;
                            count++;
                        }
                    }
                    break; /* Blocked by friendly or opponent piece */
                }
                nr += dirs[d][0];
                nc += dirs[d][1];
            }
        }
    }

    return count;
}

/* Generate ALL legal moves for a given side */
static int gen_all_legal(const int8_t b[8][8], int side, cmove_t *out, int max_m) {
    int total = 0;
    cmove_t pseudo[64];

    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            int8_t p = b[r][c];
            if (p != 0 && ((side == 1 && p > 0) || (side == -1 && p < 0))) {
                int n = gen_piece_moves(b, r, c, pseudo, 64);
                for (int i = 0; i < n; i++) {
                    if (test_move_legal(b, pseudo[i], side)) {
                        if (total < max_m) {
                            out[total++] = pseudo[i];
                        }
                    }
                }
            }
        }
    }

    return total;
}

/* Pure Integer Evaluation Function (White positive, Black negative) */
static int eval_board(const int8_t b[8][8]) {
    int score = 0;

    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            int8_t p = b[r][c];
            if (p == EMPTY) continue;

            int side = (p > 0) ? 1 : -1;
            int type = (p > 0) ? p : -p;
            int v = piece_val_tbl[type];
            int pst = 0;

            int pr = (side == 1) ? r : (7 - r);
            int pc = c;

            if (type == PAWN) pst = pawn_pst[pr][pc];
            else if (type == KNIGHT) pst = knight_pst[pr][pc];
            else if (type == BISHOP) pst = bishop_pst[pr][pc];
            else if (type == KING)   pst = king_pst[pr][pc];

            score += side * (v + pst);
        }
    }

    return score;
}

/* Minimax Depth 2 for Black (AI). Finds best move minimizing White's score */
static bool get_ai_move(const int8_t b[8][8], cmove_t *best_move) {
    cmove_t bmoves[128];
    int nb = gen_all_legal(b, -1, bmoves, 128);
    if (nb <= 0) return false;

    int best_score = 1000000; /* Black wants minimum eval */
    int best_idx = 0;

    for (int i = 0; i < nb; i++) {
        /* Apply Black move */
        int8_t temp[8][8];
        memcpy(temp, b, sizeof(temp));
        temp[bmoves[i].fr][bmoves[i].fc] = EMPTY;
        temp[bmoves[i].tr][bmoves[i].tc] = (bmoves[i].promo != 0) ? bmoves[i].promo : b[bmoves[i].fr][bmoves[i].fc];

        /* Depth 1: Find White's best reply (maximizing White's score) */
        cmove_t wmoves[128];
        int nw = gen_all_legal(temp, 1, wmoves, 128);

        int max_white = -1000000;
        if (nw == 0) {
            if (is_in_check(temp, 1)) {
                max_white = -90000; /* Checkmate by Black! */
            } else {
                max_white = 0; /* Stalemate */
            }
        } else {
            for (int j = 0; j < nw; j++) {
                int8_t temp2[8][8];
                memcpy(temp2, temp, sizeof(temp2));
                temp2[wmoves[j].fr][wmoves[j].fc] = EMPTY;
                temp2[wmoves[j].tr][wmoves[j].tc] = (wmoves[j].promo != 0) ? wmoves[j].promo : temp[wmoves[j].fr][wmoves[j].fc];

                int score = eval_board(temp2);
                if (score > max_white) {
                    max_white = score;
                }
            }
        }

        /* Black picks the move that results in the lowest max_white score */
        if (max_white < best_score) {
            best_score = max_white;
            best_idx = i;
        }
    }

    *best_move = bmoves[best_idx];
    return true;
}

/* Execute a move on the game state */
static void execute_move(chess_t *c, cmove_t m) {
    int8_t target = c->board[m.tr][m.tc];
    if (target != EMPTY) {
        if (target > 0 && c->n_cap_w < 16) {
            c->captured_w[c->n_cap_w++] = target;
        } else if (target < 0 && c->n_cap_b < 16) {
            c->captured_b[c->n_cap_b++] = -target;
        }
        beep(650, 30); /* Capture sound */
    } else {
        beep(460, 20); /* Normal move sound */
    }

    int8_t moving = c->board[m.fr][m.fc];
    c->board[m.fr][m.fc] = EMPTY;
    c->board[m.tr][m.tc] = (m.promo != 0) ? m.promo : moving;

    c->last_fr = m.fr; c->last_fc = m.fc;
    c->last_tr = m.tr; c->last_tc = m.tc;
    c->sel_r = -1;
    c->sel_c = -1;
    c->n_legal = 0;

    /* Switch turn */
    c->turn = -c->turn;

    /* Check status */
    c->in_check_w = is_in_check(c->board, 1);
    c->in_check_b = is_in_check(c->board, -1);

    if (c->in_check_w || c->in_check_b) {
        beep(880, 50);
    }

    /* Check game over */
    cmove_t next_moves[128];
    int n_next = gen_all_legal(c->board, c->turn, next_moves, 128);
    if (n_next == 0) {
        if (c->turn == 1) {
            c->game_over = c->in_check_w ? 2 : 3; /* Black won or Stalemate */
        } else {
            c->game_over = c->in_check_b ? 1 : 3; /* White won or Stalemate */
        }
        beep(220, 100);
    } else if (c->turn == -1 && c->game_over == 0) {
        c->ai_thinking = true;
        c->ai_start_tick = ticks;
    }
}

/* ============================================================================================
 * DRAWING ROUTINES
 * ============================================================================================ */

static void draw_piece_token(int cx, int cy, int8_t p) {
    if (p == EMPTY) return;

    bool is_white = (p > 0);
    int type = is_white ? p : -p;

    /* Drop shadow */
    gfx_circle(cx + 1, cy + 2, 17, 0x000000, 45);

    /* Token disc */
    if (is_white) {
        gfx_circle(cx, cy, 16, 0x00FFFFFF, 255);
        gfx_circle(cx, cy, 14, 0x00F8F9FA, 255);
    } else {
        gfx_circle(cx, cy, 16, 0x002B303A, 255);
        gfx_circle(cx, cy, 14, 0x001F2328, 255);
    }

    /* Single letter glyph: P, N, B, R, Q, K */
    static const char *names[7] = { "", "P", "N", "B", "R", "Q", "K" };
    const char *glyph = names[type];

    uint32_t fg = is_white ? 0x001D1D1F : 0x00F0F6FC;
    gfx_text_c(&font_ub, cx, cy - 7, glyph, fg);
}

static void chess_draw(window_t *w, int cx, int cy) {
    chess_t *c = w->priv;

    /* Background */
    gfx_fill_rect(cx, cy, w->w, w->h - TITLE_H, COL_WIN);

    /* 1. Board Frame */
    int bx = cx + BOARD_X;
    int by = cy + BOARD_Y;
    int bw = 8 * SQ_SZ;
    int bh = 8 * SQ_SZ;

    gfx_shadow(bx - 2, by - 2, bw + 4, bh + 4, 8, 4, 40);
    gfx_rrect_border(bx - 3, by - 3, bw + 6, bh + 6, 6, COL_LINE, 255);

    /* 2. Board Squares */
    for (int r = 0; r < 8; r++) {
        for (int col = 0; col < 8; col++) {
            int sx = bx + col * SQ_SZ;
            int sy = by + r * SQ_SZ;

            bool is_dark = ((r + col) & 1) != 0;
            uint32_t sq_col = is_dark ? 0x00769656 : 0x00EEEED2;

            /* Last move highlight */
            if ((r == c->last_fr && col == c->last_fc) || (r == c->last_tr && col == c->last_tc)) {
                sq_col = is_dark ? 0x00BAC63B : 0x00F7F769;
            }

            /* Selected square highlight */
            if (r == c->sel_r && col == c->sel_c) {
                sq_col = 0x00F7F769;
            }

            gfx_fill_rect(sx, sy, SQ_SZ, SQ_SZ, sq_col);

            /* Check indicator on king */
            int8_t p = c->board[r][col];
            if ((p == KING && c->in_check_w) || (p == -KING && c->in_check_b)) {
                gfx_fill_rect_a(sx, sy, SQ_SZ, SQ_SZ, 0x00E74C3C, 130);
            }

            /* Draw piece */
            draw_piece_token(sx + SQ_SZ / 2, sy + SQ_SZ / 2, p);

            /* Legal move hints */
            for (int l = 0; l < c->n_legal; l++) {
                if (c->legal_dst[l][0] == r && c->legal_dst[l][1] == col) {
                    if (p == EMPTY) {
                        gfx_circle(sx + SQ_SZ / 2, sy + SQ_SZ / 2, 5, 0x002B4C18, 120);
                    } else {
                        /* Capture ring */
                        gfx_circle(sx + SQ_SZ / 2, sy + SQ_SZ / 2, SQ_SZ / 2 - 2, 0x00D93838, 140);
                    }
                    break;
                }
            }
        }
    }

    /* 3. Rank & File Labels */
    for (int i = 0; i < 8; i++) {
        char r_ch[2] = { (char)('8' - i), '\0' };
        gfx_text(&font_sm, cx + 12, by + i * SQ_SZ + 16, r_ch, COL_INK2);

        char c_ch[2] = { (char)('a' + i), '\0' };
        gfx_text(&font_sm, bx + i * SQ_SZ + 18, by + bh + 4, c_ch, COL_INK2);
    }

    /* 4. Right Side Panel */
    int px = bx + bw + 20;
    int py = by;
    int pw = 136;
    int ph = bh;

    gfx_rrect(px, py, pw, ph, 8, COL_SIDEBAR, 255);
    gfx_rrect_border(px, py, pw, ph, 8, COL_LINE, 255);

    /* Title */
    gfx_text(&font_ub, px + 14, py + 14, "CHESS", COL_INK);

    /* Status Card */
    int sy_card = py + 42;
    if (c->game_over != 0) {
        if (c->game_over == 1) {
            gfx_rrect(px + 8, sy_card, pw - 16, 56, 6, 0x00E8F8F5, 255);
            gfx_text(&font_ub, px + 14, sy_card + 10, "YOU WIN!", COL_GREEN);
            gfx_text(&font_sm, px + 14, sy_card + 32, "Checkmate", COL_INK2);
        } else if (c->game_over == 2) {
            gfx_rrect(px + 8, sy_card, pw - 16, 56, 6, 0x00FDEED9, 255);
            gfx_text(&font_ub, px + 14, sy_card + 10, "AI WINS!", COL_RED);
            gfx_text(&font_sm, px + 14, sy_card + 32, "Checkmate", COL_INK2);
        } else {
            gfx_rrect(px + 8, sy_card, pw - 16, 56, 6, 0x00FFF4E5, 255);
            gfx_text(&font_ub, px + 14, sy_card + 10, "DRAW", COL_ORANGE);
            gfx_text(&font_sm, px + 14, sy_card + 32, "Stalemate", COL_INK2);
        }
    } else {
        if (c->turn == 1) {
            gfx_rrect(px + 8, sy_card, pw - 16, 56, 6, COL_PILL, 255);
            gfx_text(&font_ub, px + 14, sy_card + 10, "Your Turn", COL_BLUE);
            gfx_text(&font_sm, px + 14, sy_card + 32, "White to move", COL_INK2);
        } else {
            gfx_rrect(px + 8, sy_card, pw - 16, 56, 6, 0x00E2E5EC, 255);
            gfx_text(&font_ub, px + 14, sy_card + 10, "Thinking...", COL_INK);
            gfx_text(&font_sm, px + 14, sy_card + 32, "Black (Depth 2)", COL_INK2);
        }
    }

    /* Warning Badge if Check */
    if ((c->in_check_w || c->in_check_b) && c->game_over == 0) {
        gfx_rrect(px + 8, sy_card + 64, pw - 16, 26, 6, 0x00FFEBEA, 255);
        gfx_text_c(&font_ub, px + pw / 2, sy_card + 69, "! CHECK !", COL_RED);
    }

    /* Material count */
    int mat_w = 0, mat_b = 0;
    for (int r = 0; r < 8; r++) {
        for (int col = 0; col < 8; col++) {
            int8_t p = c->board[r][col];
            if (p > 0) mat_w += piece_val_tbl[p];
            else if (p < 0) mat_b += piece_val_tbl[-p];
        }
    }

    char score_buf[32];
    int diff = (mat_w - mat_b) / 100;
    if (diff > 0) ksnprintf(score_buf, sizeof score_buf, "Adv: +%d", diff);
    else if (diff < 0) ksnprintf(score_buf, sizeof score_buf, "Adv: %d", diff);
    else ksnprintf(score_buf, sizeof score_buf, "Adv: Even");

    gfx_text(&font_sm, px + 14, py + 145, "Material:", COL_INK2);
    gfx_text(&font_ub, px + 14, py + 162, score_buf, COL_INK);

    /* New Game Button */
    int btn_y = py + ph - 42;
    gfx_rrect(px + 8, btn_y, pw - 16, 32, 6, COL_BLUE, 255);
    gfx_text_c(&font_ub, px + pw / 2, btn_y + 8, "New Game", 0x00FFFFFF);
}

/* ============================================================================================
 * INPUT HANDLING
 * ============================================================================================ */

static void chess_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    chess_t *c = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    int bx = BOARD_X;
    int by = BOARD_Y;
    int bw = 8 * SQ_SZ;
    int bh = 8 * SQ_SZ;

    int px = bx + bw + 20;
    int py = by;
    int pw = 136;
    int ph = bh;
    int btn_y = py + ph - 42;

    /* Check "New Game" button click */
    if (lx >= px + 8 && lx <= px + pw - 8 && ly >= btn_y && ly <= btn_y + 32) {
        chess_init_board(c);
        beep(700, 30);
        return;
    }

    /* Only player (White) can interact with board */
    if (c->turn != 1 || c->game_over != 0) return;

    /* Check board clicks */
    if (lx >= bx && lx < bx + bw && ly >= by && ly < by + bh) {
        int col = (lx - bx) / SQ_SZ;
        int row = (ly - by) / SQ_SZ;
        if (row < 0 || row >= 8 || col < 0 || col >= 8) return;

        int8_t clicked_p = c->board[row][col];

        /* Check if clicked on a legal destination */
        bool is_legal_dst = false;
        for (int l = 0; l < c->n_legal; l++) {
            if (c->legal_dst[l][0] == row && c->legal_dst[l][1] == col) {
                is_legal_dst = true;
                break;
            }
        }

        if (is_legal_dst && c->sel_r != -1) {
            cmove_t m;
            m.fr = (int8_t)c->sel_r; m.fc = (int8_t)c->sel_c;
            m.tr = (int8_t)row;       m.tc = (int8_t)col;
            m.promo = (row == 0 && c->board[c->sel_r][c->sel_c] == PAWN) ? QUEEN : 0;
            execute_move(c, m);
            return;
        }

        /* Selecting friendly piece */
        if (clicked_p > 0) {
            c->sel_r = row;
            c->sel_c = col;
            c->n_legal = 0;

            cmove_t pseudo[64];
            int n_pseudo = gen_piece_moves(c->board, row, col, pseudo, 64);
            for (int i = 0; i < n_pseudo; i++) {
                if (test_move_legal(c->board, pseudo[i], 1)) {
                    if (c->n_legal < 64) {
                        c->legal_dst[c->n_legal][0] = pseudo[i].tr;
                        c->legal_dst[c->n_legal][1] = pseudo[i].tc;
                        c->n_legal++;
                    }
                }
            }
        } else {
            /* Deselect */
            c->sel_r = -1;
            c->sel_c = -1;
            c->n_legal = 0;
        }
    }
}

static void chess_key(window_t *w, int ch) {
    chess_t *c = w->priv;
    if (ch == 'r' || ch == 'R' || ch == 10 || ch == '\n') {
        chess_init_board(c);
        beep(700, 30);
    }
}

static bool chess_poll(window_t *w) {
    chess_t *c = w->priv;

    /* Handle AI delay for smooth human-like response */
    if (c->turn == -1 && c->game_over == 0 && c->ai_thinking) {
        if (ticks - c->ai_start_tick >= 10) { /* 100ms pause */
            cmove_t ai_m;
            if (get_ai_move(c->board, &ai_m)) {
                execute_move(c, ai_m);
            } else {
                /* No legal moves */
                c->game_over = c->in_check_b ? 1 : 3;
            }
            c->ai_thinking = false;
            return true;
        }
    }

    return false;
}

/* ============================================================================================
 * CONSTRUCTOR
 * ============================================================================================ */

window_t *app_chess(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    chess_t  *c = kzalloc(sizeof *c);
    if (!w || !c) {
        kfree(w);
        kfree(c);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = BOARD_X + 8 * SQ_SZ + 20 + 136 + 18; /* ~554 px */
    w->h = BOARD_Y + 8 * SQ_SZ + 30 + TITLE_H;   /* ~430 px */
    kstrcpy_n(w->title, "Chess", sizeof w->title);

    w->draw = chess_draw;
    w->mouse = chess_mouse;
    w->key = chess_key;
    w->poll = chess_poll;
    w->animate = true;
    w->priv = c;

    chess_init_board(c);

    return w;
}

