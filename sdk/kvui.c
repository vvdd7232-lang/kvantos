/* kvui - the control layer of include/kvui.h.
   One file, no malloc: a fixed table of controls, hit-testing and
   editing on top of the plain kv_app_t callbacks. The window
   procedure sees every event first; kvui's default behaviour only
   runs when the procedure declines it (KEYDOWN: return != 0 eats). */
#include "kvui.h"

#define KVUI_MAX_CTRLS 32
#define KVUI_TEXT_MAX  128   /* bytes incl. the terminating zero */
#define KVUI_EDIT_PAD  4     /* text inset on both sides of an edit */
#define KVUI_DLG_CAP   20    /* modal dialog caption height        */

enum { KVUI_NONE = 0, KVUI_LABEL, KVUI_BUTTON, KVUI_EDIT, KVUI_CHECKBOX,
       KVUI_LIST };

#define KVUI_ROW_H 16        /* list row height (one font line)     */

typedef struct {
    int     kind;
    int     id;              /* application's id, unique, never 0 */
    kv_i32  x, y, w, h;
    int     enabled;
    int     checked;         /* KVUI_CHECKBOX                      */
    int     caret;           /* KVUI_EDIT: byte offset in text     */
    int     layer;           /* 0 = main window, 1 = modal dialog  */
    /* KVUI_LIST: the application keeps the strings, kvui the view */
    const char *const *items;
    int     count, sel, top;
    char    text[KVUI_TEXT_MAX];
} kvui_ctrl_t;

static struct {
    const kv_api_t   *api;
    kvui_wndproc_t    wndproc;
    kvui_ctrl_t       c[KVUI_MAX_CTRLS];
    int               n;
    int               focus;   /* index of the focused edit, -1 = none */
    kv_app_t          app;
    kv_u32 col_face, col_face_dis, col_border, col_border_dis;
    kv_u32 col_text, col_text_dis, col_edit_bg, col_accent;
    /* modal dialog (one at a time): frozen main layer below this one */
    int     dlg_active;
    kv_i32  dlg_x, dlg_y, dlg_w, dlg_h;   /* frame in client coords */
    char    dlg_title[48];
    int     dlg_saved_focus;
    int     cur_window;     /* kv_msg_t.window of the message in flight */
    /* ready-made file dialog (kvui_file_dialog) */
    int     fd_active;
    char    fd_names[64][40];
    const char *fd_items[64];
    int     fd_count, fd_sel;
    char    fd_result[40];
} g;

/* ---------- small helpers (no libc: everything goes through api) ---------- */

/* file-dialog control ids (the application never uses these) */
#define KVUI_FD_LIST   9000
#define KVUI_FD_OK     9001
#define KVUI_FD_CANCEL 9002

static int  find(int id);
static void copy_text(char *d, const char *s);

static int kvui_send(int msg, int id, int code, int key, int x, int y) {
    kvui_msg_t m;
    /* The file dialog's controls are handled right here, like a Win32
       DialogBox: they never reach the application's window procedure. */
    if (g.fd_active && msg == KVUI_MSG_COMMAND &&
        id >= KVUI_FD_LIST && id <= KVUI_FD_CANCEL) {
        int li = find(KVUI_FD_LIST);
        if (id == KVUI_FD_LIST && li >= 0) {
            g.fd_sel = g.c[li].sel;
            if (code == KVUI_LBN_CLICK && g.fd_sel >= 0) {
                /* clicking the selected row confirms, filemgr style */
                g.api->str_copy(g.fd_result, g.fd_items[g.fd_sel],
                                     sizeof(g.fd_result));
                g.fd_result[sizeof(g.fd_result) - 1] = 0;
                kvui_dialog_end(1);
            }
        } else if (id == KVUI_FD_OK) {
            if (g.fd_sel >= 0 && g.fd_sel < g.fd_count) {
                g.api->str_copy(g.fd_result, g.fd_items[g.fd_sel],
                                     sizeof(g.fd_result));
                g.fd_result[sizeof(g.fd_result) - 1] = 0;
                kvui_dialog_end(1);
            }
        } else if (id == KVUI_FD_CANCEL) {
            kvui_dialog_end(0);
        }
        return 0;
    }
    m.msg = msg; m.id = id; m.code = code; m.key = key;
    m.x = x; m.y = y; m.wparam = 0; m.lparam = 0;
    m.window = g.cur_window;
    return g.wndproc ? g.wndproc(&m) : 0;
}

static int find(int id) {
    int i;
    if (id == 0) return -1;
    for (i = 0; i < g.n; i++)
        if (g.c[i].id == id) return i;
    return -1;
}

static void copy_text(char *d, const char *s) {
    if (!s) { d[0] = 0; return; }
    g.api->str_copy(d, s, KVUI_TEXT_MAX);
    d[KVUI_TEXT_MAX - 1] = 0;   /* str_copy is strncpy: never trust it */
}

/* UTF-8 walking: the caret must not stop inside a character. */
static int u8_len(unsigned char b) {
    if (b < 0x80) return 1;
    if ((b & 0xE0) == 0xC0) return 2;
    if ((b & 0xF0) == 0xE0) return 3;
    if ((b & 0xF8) == 0xF0) return 4;
    return 1;                   /* stray continuation byte: step one */
}
static int u8_prev(const char *s, int i) {
    if (i <= 0) return 0;
    i--;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    return i;
}
static int u8_next(const char *s, int i) {
    int len = (int)g.api->str_len(s);
    if (i >= len) return len;
    return i + u8_len((unsigned char)s[i]);
}
/* byte offset of character index ci (clamped) */
static int byte_of_char(const char *s, int ci) {
    int b = 0, k = 0;
    while (k < ci && s[b]) { b = u8_next(s, b); k++; }
    return b;
}
/* number of characters before byte offset b */
static int char_of_byte(const char *s, int b) {
    int i = 0, k = 0;
    while (i < b && s[i]) { i = u8_next(s, i); k++; }
    return k;
}

/* ---------- editing (only on the focused, enabled edit) ---------- */

static void edit_insert(kvui_ctrl_t *e, char ch) {
    int len = (int)g.api->str_len(e->text), i;
    if (len + 1 >= KVUI_TEXT_MAX) return;
    for (i = len + 1; i > e->caret; i--) e->text[i] = e->text[i - 1];
    e->text[e->caret++] = ch;
    kvui_send(KVUI_MSG_COMMAND, e->id, KVUI_EN_CHANGE, 0, 0, 0);
}

static void edit_backspace(kvui_ctrl_t *e) {
    int len = (int)g.api->str_len(e->text), from, i;
    if (e->caret <= 0) return;
    from = u8_prev(e->text, e->caret);
    for (i = e->caret; i <= len; i++) e->text[i - (e->caret - from)] = e->text[i];
    e->caret = from;
    kvui_send(KVUI_MSG_COMMAND, e->id, KVUI_EN_CHANGE, 0, 0, 0);
}

static void edit_delete(kvui_ctrl_t *e) {
    int len = (int)g.api->str_len(e->text), to, i;
    if (e->caret >= len) return;
    to = u8_next(e->text, e->caret);
    for (i = to; i <= len; i++) e->text[i - (to - e->caret)] = e->text[i];
    kvui_send(KVUI_MSG_COMMAND, e->id, KVUI_EN_CHANGE, 0, 0, 0);
}

/* Tab: first enabled edit after the focused one, wrapping; with no
   focus, the first enabled edit. A modal dialog only cycles inside
   its own layer — the frozen main window never takes focus back. */
static void cycle_focus(void) {
    int i, start = g.focus;
    if (g.n == 0) return;
    for (i = 0; i < g.n; i++) {
        int idx = (start + 1 + i) % g.n;
        if (g.dlg_active && g.c[idx].layer == 0) continue;
        if (g.c[idx].kind == KVUI_EDIT && g.c[idx].enabled) {
            g.focus = idx;
            return;
        }
    }
}

/* ---------- the kv_app_t handlers ---------- */

/* The modal dialog's own frame: face, border, caption — drawn between
   the frozen main layer and the dialog's controls. */
static void draw_dialog_frame(void) {
    kv_i32 x = g.dlg_x, y = g.dlg_y, w = g.dlg_w, h = g.dlg_h;
    g.api->fill(x, y, w, h, g.col_face_dis);
    g.api->rect(x, y, w, h, g.col_border);
    g.api->fill(x + 1, y + 1, w - 2, KVUI_DLG_CAP, g.col_face);
    g.api->line(x + 1, y + 1 + KVUI_DLG_CAP, x + w - 2,
                y + 1 + KVUI_DLG_CAP, g.col_border);
    g.api->text(x + 6, y + 1 + (KVUI_DLG_CAP - KV_CHAR_H) / 2,
                g.dlg_title, g.col_text, 0xFFFFFFFFu);
}

static void draw_one(const kvui_ctrl_t *c, int focused) {
    {
        kv_u32 fg = c->enabled ? g.col_text : g.col_text_dis;
        if (c->kind == KVUI_LABEL) {
            g.api->text(c->x, c->y + (c->h - KV_CHAR_H) / 2, c->text,
                        fg, 0xFFFFFFFFu);
        } else if (c->kind == KVUI_BUTTON) {
            int tx, ty, tw;
            g.api->fill(c->x, c->y, c->w, c->h,
                        c->enabled ? g.col_face : g.col_face_dis);
            g.api->rect(c->x, c->y, c->w, c->h,
                        c->enabled ? g.col_border : g.col_border_dis);
            tw = g.api->text_width(c->text);
            tx = c->x + (c->w - tw) / 2;
            if (tx < c->x + 2) tx = c->x + 2;
            ty = c->y + (c->h - KV_CHAR_H) / 2;
            g.api->text(tx, ty, c->text, fg, 0xFFFFFFFFu);
        } else if (c->kind == KVUI_CHECKBOX) {
            int bs = 14, bx = c->x, by = c->y + (c->h - bs) / 2;
            g.api->fill(bx, by, bs, bs, g.col_edit_bg);
            g.api->rect(bx, by, bs, bs,
                        c->enabled ? g.col_border : g.col_border_dis);
            if (c->checked) {
                g.api->line(bx + 3, by + 7, bx + 6, by + 10, fg);
                g.api->line(bx + 6, by + 10, bx + 11, by + 4, fg);
            }
            g.api->text(bx + bs + 6, c->y + (c->h - KV_CHAR_H) / 2,
                        c->text, fg, 0xFFFFFFFFu);
        } else if (c->kind == KVUI_EDIT) {
            int vis = (c->w - 2 * KVUI_EDIT_PAD) / KV_CHAR_W;
            int caret_ch = char_of_byte(c->text, c->caret);
            int start = 0, b, cx, n;
            char buf[KVUI_TEXT_MAX];
            if (vis < 1) vis = 1;
            if (caret_ch >= vis) start = caret_ch - vis + 1;
            g.api->fill(c->x, c->y, c->w, c->h, g.col_edit_bg);
            g.api->rect(c->x, c->y, c->w, c->h,
                        focused ? g.col_accent
                                : (c->enabled ? g.col_border
                                              : g.col_border_dis));
            /* visible slice: characters [start, start+vis) */
            b = byte_of_char(c->text, start);
            copy_text(buf, c->text + b);
            n = char_of_byte(buf, (int)g.api->str_len(buf));
            if (n > vis) buf[byte_of_char(buf, vis)] = 0;
            g.api->text(c->x + KVUI_EDIT_PAD,
                        c->y + (c->h - KV_CHAR_H) / 2, buf, fg, 0xFFFFFFFFu);
            if (focused && c->enabled) {
                cx = c->x + KVUI_EDIT_PAD + (caret_ch - start) * KV_CHAR_W;
                g.api->fill(cx, c->y + 2, 1, c->h - 4, g.col_accent);
            }
        } else if (c->kind == KVUI_LIST) {
            int vis = (c->h - 4) / KVUI_ROW_H;
            int i;
            if (vis < 1) vis = 1;
            g.api->fill(c->x, c->y, c->w, c->h, g.col_edit_bg);
            for (i = 0; i < vis; i++) {
                int idx = c->top + i;
                kv_i32 ry = c->y + 2 + i * KVUI_ROW_H;
                if (idx >= c->count) break;
                if (idx == c->sel)
                    g.api->fill(c->x + 1, ry, c->w - 2, KVUI_ROW_H,
                                g.col_accent);
                g.api->text(c->x + 5, ry, c->items[idx], fg, 0xFFFFFFFFu);
            }
            /* proportional scrollbar when the rows do not fit */
            if (c->count > vis) {
                kv_i32 sx = c->x + c->w - 7;
                int sh = (int)((long)c->h * vis / c->count);
                kv_i32 sy = c->y +
                    (int)((long)(c->h - sh) * c->top / (c->count - vis));
                if (sh < 8) sh = 8;
                g.api->fill(sx, c->y + 1, 6, c->h - 2, g.col_face);
                g.api->fill(sx + 1, sy, 4, sh, g.col_border);
            }
            g.api->rect(c->x, c->y, c->w, c->h,
                        focused ? g.col_accent : g.col_border);
        }
    }
}

static void ui_draw(void) {
    int i;
    kvui_send(KVUI_MSG_PAINT, 0, 0, 0, 0, 0);
    /* Secondary windows (ABI 5): the window procedure paints them
       itself — the control layer belongs to the main window only. */
    if (g.cur_window) return;
    for (i = 0; i < g.n; i++)
        if (g.c[i].layer == 0)
            draw_one(&g.c[i], i == g.focus);
    if (g.dlg_active) {
        draw_dialog_frame();
        for (i = 0; i < g.n; i++)
            if (g.c[i].layer == 1)
                draw_one(&g.c[i], i == g.focus);
    }
}

static void ui_key(kv_i32 key) {
    kvui_ctrl_t *e;
    if (kvui_send(KVUI_MSG_KEYDOWN, 0, 0, (int)key, 0, 0)) return;
    /* a secondary window has no control layer: never type into the
       main window's focused edit from another window's keys */
    if (g.cur_window) return;
    if (key == KV_KEY_TAB) { cycle_focus(); return; }
    if (g.focus < 0) return;
    e = &g.c[g.focus];
    /* modal: a main-layer edit may hold a stale focus — never type
       into the frozen window */
    if (g.dlg_active && e->layer == 0) return;
    if (e->kind != KVUI_EDIT || !e->enabled) return;
    if (key >= 32 && key < 127) { edit_insert(e, (char)key); return; }
    switch (key) {
    case KV_KEY_BKSP:  edit_backspace(e); break;
    case KV_KEY_DEL:   edit_delete(e);    break;
    case KV_KEY_LEFT:  e->caret = u8_prev(e->text, e->caret); break;
    case KV_KEY_RIGHT: e->caret = u8_next(e->text, e->caret); break;
    case KV_KEY_HOME:  e->caret = 0; break;
    case KV_KEY_END:   e->caret = (int)g.api->str_len(e->text); break;
    case KV_KEY_ENTER: kvui_send(KVUI_MSG_COMMAND, e->id, KVUI_EN_ENTER,
                                 0, 0, 0);
                       break;
    default: break;
    }
}

static void ui_click(kv_i32 x, kv_i32 y, int button) {
    int i;
    if (button != 1) return;               /* only the left button exists */
    /* clicks in a secondary window never hit the main window's
       controls — their coordinates belong to another client area */
    if (g.cur_window) return;
    for (i = g.n - 1; i >= 0; i--) {       /* topmost control first       */
        kvui_ctrl_t *c = &g.c[i];
        if (g.dlg_active && c->layer == 0) continue; /* frozen main layer */
        if (x < c->x || y < c->y || x >= c->x + c->w || y >= c->y + c->h)
            continue;
        if (c->kind == KVUI_LABEL) continue;   /* labels are transparent */
        if (!c->enabled) return;               /* disabled: inert swallow */
        if (c->kind == KVUI_BUTTON) {
            kvui_send(KVUI_MSG_COMMAND, c->id, KVUI_BN_CLICKED, 0,
                      (int)x, (int)y);
            return;
        }
        if (c->kind == KVUI_CHECKBOX) {
            c->checked = !c->checked;
            kvui_send(KVUI_MSG_COMMAND, c->id, KVUI_BN_CLICKED, 0,
                      (int)x, (int)y);
            return;
        }
        if (c->kind == KVUI_EDIT) {
            int ch = (int)(x - c->x - KVUI_EDIT_PAD) / KV_CHAR_W;
            if (ch < 0) ch = 0;
            g.focus = i;
            c->caret = byte_of_char(c->text, ch);
            return;
        }
        if (c->kind == KVUI_LIST) {
            int vis = (c->h - 4) / KVUI_ROW_H;
            if (vis < 1) vis = 1;
            if (c->count > vis && x >= c->x + c->w - 8) {
                /* scrollbar: proportional jump */
                int t = (int)((long)(y - c->y) * c->count / c->h);
                if (t > c->count - vis) t = c->count - vis;
                if (t < 0) t = 0;
                c->top = t;
                return;
            }
            {
                int idx = c->top + (int)(y - c->y - 2) / KVUI_ROW_H;
                if (idx < 0) idx = 0;
                if (idx >= c->count) return;
                if (idx == c->sel) {
                    kvui_send(KVUI_MSG_COMMAND, c->id, KVUI_LBN_CLICK, 0,
                              (int)x, (int)y);
                } else {
                    c->sel = idx;
                    kvui_send(KVUI_MSG_COMMAND, c->id, KVUI_LBN_SELCHANGE, 0,
                              (int)x, (int)y);
                }
                return;
            }
        }
    }
    /* modal: a press outside the dialog is swallowed — the frozen
       main window must not see it either */
    if (g.dlg_active) return;
    kvui_send(KVUI_MSG_LBUTTONDOWN, 0, 0, 0, (int)x, (int)y);
}

static void ui_tick(void) {
    kvui_msg_t m;
    m.msg = KVUI_MSG_TIMER; m.id = 0; m.code = 0; m.key = 0;
    m.x = 0; m.y = 0;
    m.wparam = (int)(g.api->delta_ms ? g.api->delta_ms() : 0);
    m.lparam = 0;
    m.window = 0;                   /* the main window owns the timer */
    if (g.wndproc) g.wndproc(&m);
}

static void ui_close(void) {
    kvui_send(KVUI_MSG_CLOSE, 0, 0, 0, 0, 0);
}

/* The kv_app_t window procedure: the kernel's queue model (KV_MSG_*)
   feeds the existing kvui handlers one event at a time, exactly like
   the classic on_* callbacks did — this is the single entry point a
   modal dialog layer will intercept. */
static int ui_msg(const kv_msg_t *m) {
    if (!m) return 0;
    g.cur_window = (int)m->window;  /* stamped into every kvui_msg_t */
    switch (m->type) {
    case KV_MSG_PAINT:     ui_draw(); return 0;
    case KV_MSG_TICK:      ui_tick(); return 0;
    case KV_MSG_KEYDOWN:   ui_key((kv_i32)m->wparam); return 0;
    case KV_MSG_MOUSEDOWN: ui_click(m->x, m->y, (kv_i32)m->wparam); return 0;
    case KV_MSG_CLOSE:     ui_close(); return 0;
    case KV_MSG_DESTROY:   kvui_send(KVUI_MSG_DESTROY, 0, 0, 0, 0, 0);
                           return 0;
    case KV_MSG_OPEN:      return 0;  /* CREATE was sent in kvui_init */
    default:               return 0;
    }
}

/* ---------- controls ---------- */

static kvui_ctrl_t *add(int kind, int id, kv_i32 x, kv_i32 y,
                        kv_i32 w, kv_i32 h, const char *text) {
    kvui_ctrl_t *c;
    if (id == 0) {
        g.api->log("kvui: control id 0 is reserved");
        return 0;
    }
    if (g.n >= KVUI_MAX_CTRLS) {
        g.api->log("kvui: control table full (32)");
        return 0;
    }
    if (find(id) >= 0) {
        g.api->log("kvui: duplicate control id");
        return 0;
    }
    c = &g.c[g.n++];
    c->kind = kind; c->id = id;
    c->enabled = 1; c->checked = 0; c->caret = 0;
    c->items = 0; c->count = 0; c->sel = -1; c->top = 0;  /* list view */
    /* controls created while a modal dialog is open belong to it and
       are positioned relative to its client area (Win32 dialog
       coordinates: inside the frame, below the caption) */
    c->layer = g.dlg_active ? 1 : 0;
    if (g.dlg_active) {
        x += g.dlg_x + 1;
        y += g.dlg_y + 1 + KVUI_DLG_CAP;
    }
    c->x = x; c->y = y; c->w = w; c->h = h;
    copy_text(c->text, text);
    return c;
}

void kvui_label(int id, kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h,
                const char *text) {
    add(KVUI_LABEL, id, x, y, w, h, text);
}

void kvui_button(int id, kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h,
                 const char *text) {
    add(KVUI_BUTTON, id, x, y, w, h, text);
}

void kvui_checkbox(int id, kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h,
                   const char *text, int checked) {
    kvui_ctrl_t *c = add(KVUI_CHECKBOX, id, x, y, w, h, text);
    if (c) c->checked = checked ? 1 : 0;
}

void kvui_edit(int id, kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h,
               const char *text) {
    kvui_ctrl_t *c = add(KVUI_EDIT, id, x, y, w, h, text);
    if (!c) return;
    c->caret = (int)g.api->str_len(c->text);   /* caret starts at the end */
    if (g.focus < 0) g.focus = g.n - 1;        /* first edit takes focus  */
}

void kvui_list(int id, kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h,
               const char *const *items, int count) {
    kvui_ctrl_t *c = add(KVUI_LIST, id, x, y, w, h, "");
    if (!c) return;
    if (count < 0) count = 0;
    if (count > 64) count = 64;
    c->items = items;
    c->count = count;
    if (c->sel >= count) c->sel = -1;
    if (c->top > (count > 0 ? count - 1 : 0)) c->top = count > 0 ? count - 1 : 0;
}

/* ---------- modal dialog (DialogBox analog) ---------- */

int kvui_dialog_begin(const char *title, kv_i32 w, kv_i32 h) {
    kv_i32 cw, ch;
    if (g.dlg_active) return 0;            /* one modal dialog at a time */
    if (w < 80) w = 80;
    if (h < 60) h = 60;
    cw = g.api->width();
    ch = g.api->height();
    g.dlg_x = (cw - w) / 2;
    g.dlg_y = (ch - h) / 2;
    if (g.dlg_x < 0) g.dlg_x = 0;
    if (g.dlg_y < 0) g.dlg_y = 0;
    g.dlg_w = w;
    g.dlg_h = h;
    /* copy_text() uses KVUI_TEXT_MAX — the title buffer is smaller */
    g.dlg_title[0] = 0;
    if (title) {
        g.api->str_copy(g.dlg_title, title, sizeof(g.dlg_title));
        g.dlg_title[sizeof(g.dlg_title) - 1] = 0;
    }
    g.dlg_saved_focus = g.focus;
    g.dlg_active = 1;
    g.focus = -1;                    /* the dialog picks its own focus */
    return 1;
}

void kvui_dialog_end(int result) {
    int i, keep = 0;
    if (!g.dlg_active) return;
    /* drop the dialog's controls, preserving the main layer order
       (main controls always precede dialog ones, but stay general) */
    for (i = 0; i < g.n; i++) {
        if (g.c[i].layer == 0) {
            if (keep != i) g.c[keep] = g.c[i];
            keep++;
        }
    }
    g.n = keep;
    g.dlg_active = 0;
    g.fd_active = 0;                        /* the file dialog is gone   */
    if (!result) g.fd_result[0] = 0;        /* a cancel leaves no name   */
    g.focus = (g.dlg_saved_focus >= 0 && g.dlg_saved_focus < g.n)
                  ? g.dlg_saved_focus : -1;
    kvui_send(KVUI_MSG_DIALOG, 0, result, 0, 0, 0);
}

/* ---------- ready-made file dialog over file_list ---------- */

int kvui_file_dialog(const char *title) {
    if (g.fd_active || !kvui_dialog_begin(title ? title : "Open file",
                                          300, 240))
        return 0;
    g.fd_count = 0;
    g.fd_sel = -1;
    g.fd_result[0] = 0;
    if (g.api->file_list)
        while (g.fd_count < 64 &&
               g.api->file_list(g.fd_count, g.fd_names[g.fd_count], 0) == 0) {
            g.fd_items[g.fd_count] = g.fd_names[g.fd_count];
            g.fd_count++;
        }
    kvui_list(KVUI_FD_LIST, 10, 10, 280, 170, g.fd_items, g.fd_count);
    kvui_button(KVUI_FD_OK, 78, 192, 92, 26, "Open");
    kvui_button(KVUI_FD_CANCEL, 180, 192, 92, 26, "Cancel");
    g.fd_active = 1;
    return 1;
}

const char *kvui_file_dialog_result(void) {
    return g.fd_result[0] ? g.fd_result : 0;
}

int kvui_dialog_active(void) {
    return g.dlg_active;
}

/* ---------- state ---------- */

const char *kvui_get_text(int id) {
    int i = find(id);
    return i >= 0 ? g.c[i].text : 0;
}

void kvui_set_text(int id, const char *text) {
    int i = find(id);
    if (i < 0) return;
    copy_text(g.c[i].text, text);
    if (g.c[i].kind == KVUI_EDIT) {
        int len = (int)g.api->str_len(g.c[i].text);
        if (g.c[i].caret > len) g.c[i].caret = len;
    }
}

int kvui_get_check(int id) {
    int i = find(id);
    if (i < 0 || g.c[i].kind != KVUI_CHECKBOX) return 0;
    return g.c[i].checked;
}

void kvui_set_check(int id, int checked) {
    int i = find(id);
    if (i < 0 || g.c[i].kind != KVUI_CHECKBOX) return;
    g.c[i].checked = checked ? 1 : 0;
}

void kvui_set_focus(int id) {
    int i;
    if (id == 0) { g.focus = -1; return; }
    i = find(id);
    if (i >= 0 && g.c[i].kind == KVUI_EDIT && g.c[i].enabled) g.focus = i;
}

int kvui_focus(void) {
    return g.focus >= 0 ? g.c[g.focus].id : 0;
}

void kvui_enable(int id, int enabled) {
    int i = find(id);
    if (i < 0) return;
    g.c[i].enabled = enabled ? 1 : 0;
    if (!enabled && g.focus == i) g.focus = -1;
}

const kv_api_t *kvui_api(void) {
    return g.api;
}

/* ---------- init ---------- */

kv_app_t *kvui_init(const kv_api_t *api, kvui_wndproc_t wndproc,
                    const char *title, kv_i32 width, kv_i32 height) {
    int i;
    g.api = api;
    g.wndproc = wndproc;
    g.n = 0;
    g.focus = -1;
    g.dlg_active = 0;
    g.cur_window = 0;
    for (i = 0; i < KVUI_MAX_CTRLS; i++) g.c[i].kind = KVUI_NONE;
    g.col_face       = api->rgb(234, 240, 246);   /* field alt    */
    g.col_face_dis   = api->rgb(244, 247, 250);   /* window bg    */
    g.col_border     = api->rgb(165, 182, 199);   /* field border */
    g.col_border_dis = api->rgb(210, 221, 232);   /* line         */
    g.col_text       = api->rgb( 34,  48,  65);
    g.col_text_dis   = api->rgb( 86, 104, 123);
    g.col_edit_bg    = api->rgb(255, 255, 255);
    g.col_accent     = api->rgb( 42,  99, 163);   /* default theme accent */
    g.app.title  = title;
    g.app.width  = width  > 0 ? width  : 420;
    g.app.height = height > 0 ? height : 300;
    /* Queue model: the kernel dispatches KV_MSG_* to on_msg; the
       classic on_* callbacks stay null so exactly one path runs. */
    g.app.on_open  = 0;
    g.app.on_draw  = 0;
    g.app.on_key   = 0;
    g.app.on_click = 0;
    g.app.on_tick  = 0;
    g.app.on_close = 0;
    g.app.on_msg   = ui_msg;
    kvui_send(KVUI_MSG_CREATE, 0, 0, 0, 0, 0);
    return &g.app;
}
