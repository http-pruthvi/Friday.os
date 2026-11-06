/* ============================================================================================
 * u_contacts.c - Contact Book & Digital Rolodex for Friday OS
 * Owned by Pruthvi. Freestanding C, no float, no libc.
 *
 * Features:
 *   1. Contact Directory:
 *      - Name, Phone, Email, Category Tag (College, Work, Family, VIP)
 *      - Visual avatar pills with initials & vibrant colors
 *   2. Instant Live Search:
 *      - Filter contacts in real-time as you type
 *   3. Contact Management:
 *      - Add New Contact modal / form, Delete contact
 *   4. Disk Persistence:
 *      - Saves & loads formatted records from /U/CONTACTS.TXT
 * ============================================================================================ */

#include "kernel.h"

#define MAX_CONTACTS    64

typedef struct {
    char name[32];
    char phone[20];
    char email[36];
    char tag[16];
    uint32_t avatar_col;
} contact_t;

typedef struct {
    contact_t contacts[MAX_CONTACTS];
    int count;

    int filtered_indices[MAX_CONTACTS];
    int filtered_count;

    int selected_idx;
    int scroll_idx;

    /* Search filter */
    char search_query[32];
    int search_len;
    bool search_focused;

    /* Add Contact Form */
    bool show_add_modal;
    int add_field;         /* 0: Name, 1: Phone, 2: Email, 3: Tag */
    char add_name[32];
    char add_phone[20];
    char add_email[36];
    char add_tag[16];

    /* Caret blink */
    uint64_t last_blink;
    bool caret_on;

    bool dirty;
    char status_msg[48];
} contacts_state_t;

/* String search helper (case-insensitive substring) */
static bool str_contains_nocase(const char *haystack, const char *needle) {
    if (!needle || !needle[0]) return true;
    if (!haystack || !haystack[0]) return false;

    for (int i = 0; haystack[i]; i++) {
        int j = 0;
        while (needle[j]) {
            char h = haystack[i + j];
            char n = needle[j];
            if (h >= 'A' && h <= 'Z') h += 32;
            if (n >= 'A' && n <= 'Z') n += 32;
            if (h != n) break;
            j++;
        }
        if (needle[j] == '\0') return true;
    }
    return false;
}

static uint32_t get_avatar_color(const char *name) {
    uint32_t cols[6] = {
        0x003B82F6, 0x0010B981, 0x008B5CF6, 0x00F59E0B, 0x00EC4899, 0x0006B6D4
    };
    uint32_t h = 0;
    while (*name) {
        h = (h * 31) + (uint8_t)(*name);
        name++;
    }
    return cols[h % 6];
}

/* Update filtered list based on search query */
static void update_filter(contacts_state_t *s) {
    s->filtered_count = 0;
    for (int i = 0; i < s->count; i++) {
        contact_t *c = &s->contacts[i];
        if (str_contains_nocase(c->name, s->search_query) ||
            str_contains_nocase(c->phone, s->search_query) ||
            str_contains_nocase(c->tag, s->search_query)) {
            s->filtered_indices[s->filtered_count++] = i;
        }
    }
    if (s->selected_idx >= s->filtered_count) {
        s->selected_idx = (s->filtered_count > 0) ? 0 : -1;
    }
}

/* ---------------- Persistence ---------------- */

static void save_contacts_file(contacts_state_t *s) {
    if (!fs_ready()) return;
    fs_dirent_t u_ent;
    if (!fs_find(fs_root(), "U", &u_ent) || !u_ent.is_dir) return;

    char buf[4096];
    int len = 0;

    for (int i = 0; i < s->count; i++) {
        contact_t *c = &s->contacts[i];
        char line[128];
        int l_len = ksnprintf(line, sizeof line, "%s|%s|%s|%s\n", c->name, c->phone, c->email, c->tag);
        if (len + l_len < (int)sizeof(buf)) {
            memcpy(&buf[len], line, l_len);
            len += l_len;
        }
    }

    fs_write_file(u_ent.cluster, "CONTACTS.TXT", buf, (uint32_t)len);
    kstrcpy_n(s->status_msg, "Saved to /U/CONTACTS.TXT", sizeof s->status_msg);
    s->dirty = false;
    beep(880, 40);
}

static void load_contacts_file(contacts_state_t *s) {
    s->count = 0;
    if (!fs_ready()) return;
    fs_dirent_t u_ent, f_ent;
    if (!fs_find(fs_root(), "U", &u_ent) || !u_ent.is_dir) return;

    if (!fs_find(u_ent.cluster, "CONTACTS.TXT", &f_ent) || f_ent.is_dir || f_ent.size == 0) {
        /* Default starter contacts */
        contact_t *c1 = &s->contacts[s->count++];
        kstrcpy_n(c1->name, "Pruthvi (Lead Dev)", sizeof c1->name);
        kstrcpy_n(c1->phone, "+91 98765 43210", sizeof c1->phone);
        kstrcpy_n(c1->email, "pruthvi@friday.os", sizeof c1->email);
        kstrcpy_n(c1->tag, "Core Team", sizeof c1->tag);
        c1->avatar_col = get_avatar_color(c1->name);

        contact_t *c2 = &s->contacts[s->count++];
        kstrcpy_n(c2->name, "Claude (AI Architect)", sizeof c2->name);
        kstrcpy_n(c2->phone, "+1 415 555 0199", sizeof c2->phone);
        kstrcpy_n(c2->email, "claude@anthropic.com", sizeof c2->email);
        kstrcpy_n(c2->tag, "Core Team", sizeof c2->tag);
        c2->avatar_col = get_avatar_color(c2->name);

        contact_t *c3 = &s->contacts[s->count++];
        kstrcpy_n(c3->name, "Linus Torvalds", sizeof c3->name);
        kstrcpy_n(c3->phone, "+1 503 555 0123", sizeof c3->phone);
        kstrcpy_n(c3->email, "torvalds@kernel.org", sizeof c3->email);
        kstrcpy_n(c3->tag, "VIP", sizeof c3->tag);
        c3->avatar_col = get_avatar_color(c3->name);

        contact_t *c4 = &s->contacts[s->count++];
        kstrcpy_n(c4->name, "College Lab", sizeof c4->name);
        kstrcpy_n(c4->phone, "+91 80 2345 6789", sizeof c4->phone);
        kstrcpy_n(c4->email, "ece_lab@univ.edu", sizeof c4->email);
        kstrcpy_n(c4->tag, "College", sizeof c4->tag);
        c4->avatar_col = get_avatar_color(c4->name);

        update_filter(s);
        save_contacts_file(s);
        return;
    }

    char buf[4096];
    int to_read = (int)f_ent.size;
    if (to_read > (int)sizeof(buf) - 1) to_read = (int)sizeof(buf) - 1;

    int n = fs_read_file(f_ent.cluster, f_ent.size, buf, to_read);
    buf[n] = '\0';

    int line_start = 0;
    for (int i = 0; i <= n && s->count < MAX_CONTACTS; i++) {
        if (buf[i] == '\n' || buf[i] == '\0') {
            int len = i - line_start;
            if (len > 3) {
                char line[128];
                if (len > 120) len = 120;
                memcpy(line, &buf[line_start], len);
                line[len] = '\0';

                /* Parse Name|Phone|Email|Tag */
                char *parts[4] = { NULL, NULL, NULL, NULL };
                int p_idx = 0;
                parts[p_idx++] = line;
                for (int j = 0; j < len; j++) {
                    if (line[j] == '|' && p_idx < 4) {
                        line[j] = '\0';
                        parts[p_idx++] = &line[j + 1];
                    }
                }

                if (parts[0] && parts[0][0]) {
                    contact_t *c = &s->contacts[s->count++];
                    kstrcpy_n(c->name, parts[0], sizeof c->name);
                    kstrcpy_n(c->phone, parts[1] ? parts[1] : "", sizeof c->phone);
                    kstrcpy_n(c->email, parts[2] ? parts[2] : "", sizeof c->email);
                    kstrcpy_n(c->tag, parts[3] ? parts[3] : "General", sizeof c->tag);
                    c->avatar_col = get_avatar_color(c->name);
                }
            }
            line_start = i + 1;
        }
    }

    update_filter(s);
}

/* ---------------- Rendering ---------------- */

static void draw(window_t *w, int cx, int cy) {
    contacts_state_t *s = (contacts_state_t *)w->priv;
    if (!s) return;

    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* --- Left Sidebar (Contacts List, 250 px wide) --- */
    int sb_w = 250;
    int sb_h = win_h - 20;

    gfx_rrect(cx + 12, cy + 10, sb_w, sb_h, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + 12, cy + 10, sb_w, sb_h, 8, COL_LINE, 200);

    /* Search Box & Add Button Header */
    int search_y = cy + 18;
    int search_w = sb_w - 56;
    gfx_rrect(cx + 20, search_y, search_w, 24, 4, 0x00F1F5F9, 255);
    gfx_rrect_border(cx + 20, search_y, search_w, 24, 4, s->search_focused ? COL_BLUE : COL_LINE, 200);

    if (s->search_query[0]) {
        gfx_text(&font_ui, cx + 26, search_y + 4, s->search_query, COL_INK);
    } else {
        gfx_text(&font_ui, cx + 26, search_y + 4, "Search...", 0x0094A3B8);
    }

    /* Caret */
    if (s->search_focused && s->caret_on) {
        int kx = cx + 26 + s->search_len * 7;
        gfx_line(kx, search_y + 4, kx, search_y + 20, COL_BLUE, 2);
    }

    /* Add (+) Button */
    int add_btn_x = cx + 20 + search_w + 6;
    gfx_rrect(add_btn_x, search_y, 24, 24, 4, COL_BLUE, 255);
    gfx_text_c(&font_ui, add_btn_x + 12, search_y + 3, "+", 0x00FFFFFF);

    /* Contacts List */
    int item_y = search_y + 32;
    int item_h = 42;
    int visible_items = (sb_h - 45) / item_h;

    for (int i = 0; i < visible_items && i < s->filtered_count; i++) {
        int act_idx = s->scroll_idx + i;
        if (act_idx >= s->filtered_count) break;

        int real_idx = s->filtered_indices[act_idx];
        contact_t *c = &s->contacts[real_idx];
        bool is_sel = (act_idx == s->selected_idx);

        int iy = item_y + i * item_h;

        if (is_sel) {
            gfx_rrect(cx + 16, iy, sb_w - 8, item_h - 2, 6, 0x00EFF6FF, 255);
            gfx_rrect_border(cx + 16, iy, sb_w - 8, item_h - 2, 6, 0x00BFDBFE, 255);
        }

        /* Avatar Circle with Initial */
        int av_x = cx + 24;
        int av_y = iy + (item_h - 2) / 2;
        gfx_circle(av_x + 14, av_y, 14, c->avatar_col, 255);

        char init_char[2] = { c->name[0], '\0' };
        gfx_text_c(&font_ub, av_x + 14, av_y - 7, init_char, 0x00FFFFFF);

        /* Name */
        gfx_text(&font_ui, cx + 60, iy + 4, c->name, is_sel ? 0x001E3A8A : COL_INK);

        /* Tag Pill */
        int tag_w = (int)kstrlen(c->tag) * 6 + 10;
        gfx_rrect(cx + 60, iy + 22, tag_w, 14, 3, 0x00F1F5F9, 255);
        gfx_text(&font_sm, cx + 65, iy + 22, c->tag, 0x0064748B);
    }

    /* --- Right Pane (Selected Contact Details Card) --- */
    int det_x = cx + sb_w + 22;
    int det_y = cy + 10;
    int det_w = win_w - (det_x - cx) - 12;
    int det_h = win_h - 20;

    gfx_rrect(det_x, det_y, det_w, det_h, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(det_x, det_y, det_w, det_h, 8, COL_LINE, 200);

    if (s->selected_idx >= 0 && s->selected_idx < s->filtered_count) {
        int sel_real = s->filtered_indices[s->selected_idx];
        contact_t *c = &s->contacts[sel_real];

        /* Big Header Avatar Banner */
        int big_av_x = det_x + 30;
        int big_av_y = det_y + 40;
        gfx_circle(big_av_x + 28, big_av_y + 28, 28, c->avatar_col, 255);

        char init_char[2] = { c->name[0], '\0' };
        gfx_text_c(&font_huge, big_av_x + 28, big_av_y + 12, init_char, 0x00FFFFFF);

        /* Name & Tag */
        gfx_text(&font_big, det_x + 100, det_y + 36, c->name, COL_INK);

        int tag_w = (int)kstrlen(c->tag) * 7 + 14;
        gfx_rrect(det_x + 100, det_y + 68, tag_w, 18, 4, 0x00E0E7FF, 255);
        gfx_text(&font_sm, det_x + 107, det_y + 70, c->tag, 0x003730A3);

        /* Action Buttons: [Call] [Email] [Delete] */
        int act_y = det_y + 105;
        gfx_rrect(det_x + 30, act_y, 75, 26, 4, 0x0010B981, 255);
        gfx_text_c(&font_ui, det_x + 30 + 37, act_y + 5, "Call", 0x00FFFFFF);

        gfx_rrect(det_x + 115, act_y, 80, 26, 4, COL_BLUE, 255);
        gfx_text_c(&font_ui, det_x + 115 + 40, act_y + 5, "Email", 0x00FFFFFF);

        gfx_rrect(det_x + 205, act_y, 75, 26, 4, 0x00FEE2E2, 255);
        gfx_text_c(&font_ui, det_x + 205 + 37, act_y + 5, "Delete", 0x00DC2626);

        gfx_line(det_x + 20, act_y + 40, det_x + det_w - 20, act_y + 40, 0x00E2E8F0, 1);

        /* Information Fields */
        int info_y = act_y + 55;

        /* Phone Card */
        gfx_rrect(det_x + 30, info_y, det_w - 60, 52, 6, 0x00F8FAFC, 255);
        gfx_rrect_border(det_x + 30, info_y, det_w - 60, 52, 6, 0x00E2E8F0, 200);
        gfx_text(&font_sm, det_x + 45, info_y + 8, "PHONE NUMBER", 0x0064748B);
        gfx_text(&font_med, det_x + 45, info_y + 26, c->phone, COL_INK);

        info_y += 66;

        /* Email Card */
        gfx_rrect(det_x + 30, info_y, det_w - 60, 52, 6, 0x00F8FAFC, 255);
        gfx_rrect_border(det_x + 30, info_y, det_w - 60, 52, 6, 0x00E2E8F0, 200);
        gfx_text(&font_sm, det_x + 45, info_y + 8, "EMAIL ADDRESS", 0x0064748B);
        gfx_text(&font_med, det_x + 45, info_y + 26, c->email, COL_INK);

        info_y += 66;

        /* Storage Tag Card */
        gfx_rrect(det_x + 30, info_y, det_w - 60, 52, 6, 0x00F8FAFC, 255);
        gfx_rrect_border(det_x + 30, info_y, det_w - 60, 52, 6, 0x00E2E8F0, 200);
        gfx_text(&font_sm, det_x + 45, info_y + 8, "STORAGE STATUS", 0x0064748B);
        gfx_text(&font_ui, det_x + 45, info_y + 26, "Synced in FAT32 (/U/CONTACTS.TXT)", 0x0010B981);
    } else {
        gfx_text_c(&font_ui, det_x + det_w / 2, det_y + det_h / 2, "Select a contact to view details", 0x0094A3B8);
    }

    /* Modal Form for Add Contact */
    if (s->show_add_modal) {
        int mw = 360;
        int mh = 260;
        int mx = cx + (win_w - mw) / 2;
        int my = cy + (win_h - mh) / 2;

        gfx_shadow(mx, my, mw, mh, 12, 6, 40);
        gfx_rrect(mx, my, mw, mh, 8, 0x00FFFFFF, 255);
        gfx_rrect_border(mx, my, mw, mh, 8, COL_LINE, 255);

        gfx_text(&font_ub, mx + 20, my + 16, "Add New Contact", COL_INK);

        const char *labels[4] = { "Name:", "Phone:", "Email:", "Tag:" };
        const char *vals[4] = { s->add_name, s->add_phone, s->add_email, s->add_tag };

        int fy = my + 50;
        for (int i = 0; i < 4; i++) {
            gfx_text(&font_sm, mx + 20, fy + 4, labels[i], 0x0064748B);
            bool f_sel = (s->add_field == i);
            gfx_rrect(mx + 75, fy, mw - 95, 24, 4, 0x00F8FAFC, 255);
            gfx_rrect_border(mx + 75, fy, mw - 95, 24, 4, f_sel ? COL_BLUE : COL_LINE, 255);

            gfx_text(&font_ui, mx + 82, fy + 4, vals[i], COL_INK);

            if (f_sel && s->caret_on) {
                int cx_pos = mx + 82 + (int)kstrlen(vals[i]) * 7;
                gfx_line(cx_pos, fy + 4, cx_pos, fy + 20, COL_BLUE, 2);
            }
            fy += 34;
        }

        /* Buttons: [Cancel] [Save Contact] */
        int b_row_y = my + mh - 38;
        gfx_rrect(mx + 170, b_row_y, 75, 24, 4, 0x00E2E5EC, 255);
        gfx_text_c(&font_ui, mx + 170 + 37, b_row_y + 4, "Cancel", COL_INK);

        gfx_rrect(mx + 255, b_row_y, 85, 24, 4, COL_BLUE, 255);
        gfx_text_c(&font_ui, mx + 255 + 42, b_row_y + 4, "Save", 0x00FFFFFF);
    }
}

/* ---------------- Event Handling ---------------- */

static void contacts_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)buttons;
    contacts_state_t *s = (contacts_state_t *)w->priv;
    if (!s || ev != 1) return;

    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    /* Handle Modal Clicks */
    if (s->show_add_modal) {
        int mw = 360;
        int mh = 260;
        int mx = (win_w - mw) / 2;
        int my = (win_h - mh) / 2;

        /* Field clicks */
        int fy = my + 50;
        for (int i = 0; i < 4; i++) {
            if (lx >= mx + 75 && lx <= mx + mw - 20 && ly >= fy && ly <= fy + 24) {
                s->add_field = i;
                return;
            }
            fy += 34;
        }

        /* Cancel */
        int b_row_y = my + mh - 38;
        if (lx >= mx + 170 && lx <= mx + 245 && ly >= b_row_y && ly <= b_row_y + 24) {
            s->show_add_modal = false;
            return;
        }

        /* Save */
        if (lx >= mx + 255 && lx <= mx + 340 && ly >= b_row_y && ly <= b_row_y + 24) {
            if (s->add_name[0] && s->count < MAX_CONTACTS) {
                contact_t *c = &s->contacts[s->count++];
                kstrcpy_n(c->name, s->add_name, sizeof c->name);
                kstrcpy_n(c->phone, s->add_phone, sizeof c->phone);
                kstrcpy_n(c->email, s->add_email, sizeof c->email);
                kstrcpy_n(c->tag, s->add_tag[0] ? s->add_tag : "Personal", sizeof c->tag);
                c->avatar_col = get_avatar_color(c->name);

                update_filter(s);
                save_contacts_file(s);
                s->show_add_modal = false;
            }
            return;
        }
        return;
    }

    /* 1. Search Box Click */
    int search_y = 18;
    int sb_w = 250;
    int search_w = sb_w - 56;
    if (lx >= 20 && lx <= 20 + search_w && ly >= search_y && ly <= search_y + 24) {
        s->search_focused = true;
        return;
    } else {
        s->search_focused = false;
    }

    /* 2. Add (+) Button Click */
    int add_btn_x = 20 + search_w + 6;
    if (lx >= add_btn_x && lx <= add_btn_x + 24 && ly >= search_y && ly <= search_y + 24) {
        s->show_add_modal = true;
        s->add_field = 0;
        s->add_name[0] = '\0';
        s->add_phone[0] = '\0';
        s->add_email[0] = '\0';
        kstrcpy_n(s->add_tag, "Personal", sizeof s->add_tag);
        return;
    }

    /* 3. Contact List Click */
    int item_y = search_y + 32;
    int item_h = 42;
    if (lx >= 12 && lx <= 12 + sb_w && ly >= item_y && ly <= item_y + 12 * item_h) {
        int idx = (ly - item_y) / item_h;
        if (s->scroll_idx + idx < s->filtered_count) {
            s->selected_idx = s->scroll_idx + idx;
        }
        return;
    }

    /* 4. Action Buttons (Call / Email / Delete) */
    int det_x = sb_w + 22;
    int act_y = 10 + 105;
    if (s->selected_idx >= 0 && s->selected_idx < s->filtered_count) {
        /* Call simulation */
        if (lx >= det_x + 30 && lx <= det_x + 105 && ly >= act_y && ly <= act_y + 26) {
            beep(750, 80);
            return;
        }
        /* Email simulation */
        if (lx >= det_x + 115 && lx <= det_x + 195 && ly >= act_y && ly <= act_y + 26) {
            beep(1000, 50);
            return;
        }
        /* Delete */
        if (lx >= det_x + 205 && lx <= det_x + 280 && ly >= act_y && ly <= act_y + 26) {
            int real_idx = s->filtered_indices[s->selected_idx];
            for (int i = real_idx; i < s->count - 1; i++) {
                s->contacts[i] = s->contacts[i + 1];
            }
            s->count--;
            update_filter(s);
            save_contacts_file(s);
            return;
        }
    }
}

static void contacts_wheel(window_t *w, int dz) {
    contacts_state_t *s = (contacts_state_t *)w->priv;
    if (!s) return;

    if (dz < 0) {
        if (s->scroll_idx + 3 < s->filtered_count) s->scroll_idx += 2;
    } else {
        if (s->scroll_idx > 0) s->scroll_idx -= 2;
        if (s->scroll_idx < 0) s->scroll_idx = 0;
    }
}

static void contacts_key(window_t *w, int ch) {
    contacts_state_t *s = (contacts_state_t *)w->priv;
    if (!s) return;

    if (s->show_add_modal) {
        char *cur_buf = (s->add_field == 0) ? s->add_name :
                        ((s->add_field == 1) ? s->add_phone :
                        ((s->add_field == 2) ? s->add_email : s->add_tag));
        int max_len = (s->add_field == 0) ? 31 : ((s->add_field == 1) ? 19 : ((s->add_field == 2) ? 35 : 15));

        if (ch == 9) {
            /* Tab to next field */
            s->add_field = (s->add_field + 1) % 4;
        } else if (ch == 10 || ch == 13) {
            /* Enter to submit if on last field */
            if (s->add_field == 3 || s->add_name[0]) {
                if (s->add_name[0] && s->count < MAX_CONTACTS) {
                    contact_t *c = &s->contacts[s->count++];
                    kstrcpy_n(c->name, s->add_name, sizeof c->name);
                    kstrcpy_n(c->phone, s->add_phone, sizeof c->phone);
                    kstrcpy_n(c->email, s->add_email, sizeof c->email);
                    kstrcpy_n(c->tag, s->add_tag[0] ? s->add_tag : "Personal", sizeof c->tag);
                    c->avatar_col = get_avatar_color(c->name);

                    update_filter(s);
                    save_contacts_file(s);
                    s->show_add_modal = false;
                }
            } else {
                s->add_field++;
            }
        } else if (ch == 27) {
            s->show_add_modal = false;
        } else if (ch == 8) {
            int len = (int)kstrlen(cur_buf);
            if (len > 0) cur_buf[len - 1] = '\0';
        } else if (ch >= 32 && ch <= 126) {
            int len = (int)kstrlen(cur_buf);
            if (len < max_len) {
                cur_buf[len] = (char)ch;
                cur_buf[len + 1] = '\0';
            }
        }
        return;
    }

    if (s->search_focused) {
        if (ch == 8) {
            if (s->search_len > 0) {
                s->search_query[--s->search_len] = '\0';
                update_filter(s);
            }
        } else if (ch == 27) {
            s->search_focused = false;
        } else if (ch >= 32 && ch <= 126) {
            if (s->search_len < 30) {
                s->search_query[s->search_len++] = (char)ch;
                s->search_query[s->search_len] = '\0';
                update_filter(s);
            }
        }
        return;
    }

    /* List Navigation */
    if (ch == KEY_UP) {
        if (s->selected_idx > 0) s->selected_idx--;
    } else if (ch == KEY_DOWN) {
        if (s->selected_idx < s->filtered_count - 1) s->selected_idx++;
    } else if (ch == '/' ) {
        s->search_focused = true;
    }
}

static bool poll(window_t *w) {
    contacts_state_t *s = (contacts_state_t *)w->priv;
    if (!s) return false;

    if (ticks - s->last_blink >= 50) {
        s->caret_on = !s->caret_on;
        s->last_blink = ticks;
        return true;
    }
    return false;
}

static void destroy(window_t *w) {
    if (w->priv) {
        kfree(w->priv);
        w->priv = NULL;
    }
}

window_t *app_contacts(int x, int y) {
    window_t *w = kzalloc(sizeof(window_t));
    if (!w) return NULL;

    contacts_state_t *s = kzalloc(sizeof(contacts_state_t));
    if (!s) {
        kfree(w);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 700;
    w->h = 460;
    kstrcpy_n(w->title, "Contacts", sizeof w->title);

    w->draw = draw;
    w->mouse = contacts_mouse;
    w->wheel = contacts_wheel;
    w->key = contacts_key;
    w->poll = poll;
    w->destroy = destroy;
    w->animate = true;
    w->priv = s;

    s->selected_idx = 0;
    s->caret_on = true;

    load_contacts_file(s);

    return w;
}
