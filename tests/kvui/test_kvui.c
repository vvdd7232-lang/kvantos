/* Host tests for the kvui control layer: message order, hit-testing,
   edit behaviour, focus cycling and the KV_KEY_FROM_RAW key contract
   against the real keymap.h. ASan/UBSan, no I/O beyond the PASS line. */
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "kvui.h"
#include "keymap.h"

/* ---------- the append contract: old fields never move ---------- */
_Static_assert(KV_API_VERSION == 5, "kvapp.h must advertise ABI 5");
_Static_assert(offsetof(kv_api_t, api_version) == 0, "stable prefix");
_Static_assert(offsetof(kv_api_t, delta_ms) < offsetof(kv_api_t, inset) &&
               offsetof(kv_api_t, inset) < offsetof(kv_api_t, invalidate) &&
               offsetof(kv_api_t, invalidate) < offsetof(kv_api_t, set_title) &&
               offsetof(kv_api_t, set_title) < offsetof(kv_api_t, set_cursor) &&
               offsetof(kv_api_t, set_cursor) < offsetof(kv_api_t, create_window) &&
               offsetof(kv_api_t, create_window) <
                   offsetof(kv_api_t, destroy_window),
               "ABI 4/5 fields append in declaration order");
_Static_assert(KV_CURSOR_ARROW == 0 && KV_CURSOR_WAIT == 1,
               "cursor shape codes");

/* ---------- fake kv_api_t: count draws, record text ---------- */
static int n_fill, n_rect, n_line;
static char texts[64][64];
static int n_texts;
static kv_i32 fake_width(void)  { return 420; }
static kv_i32 fake_height(void) { return 300; }
static kv_u32 fake_rgb(kv_u8 r, kv_u8 g, kv_u8 b) {
    return ((kv_u32)r << 16) | ((kv_u32)g << 8) | b;
}
static void fake_fill(kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h, kv_u32 c) {
    (void)x; (void)y; (void)w; (void)h; (void)c; n_fill++;
}
static void fake_rect(kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h, kv_u32 c) {
    (void)x; (void)y; (void)w; (void)h; (void)c; n_rect++;
}
static void fake_line(kv_i32 x0, kv_i32 y0, kv_i32 x1, kv_i32 y1, kv_u32 c) {
    (void)x0; (void)y0; (void)x1; (void)y1; (void)c; n_line++;
}
static void fake_text(kv_i32 x, kv_i32 y, const char *s, kv_u32 fg,
                      kv_u32 bg) {
    (void)x; (void)y; (void)fg; (void)bg;
    assert(n_texts < 64);
    strncpy(texts[n_texts], s, sizeof(texts[0]) - 1);
    texts[n_texts][sizeof(texts[0]) - 1] = 0;
    n_texts++;
}
static kv_i32 fake_text_width(const char *s) {
    return (kv_i32)(strlen(s) * KV_CHAR_W);
}
static void fake_status(const char *s) { (void)s; }
static kv_u32 fake_ticks(void)  { return 0; }
static kv_u32 fake_hz(void)     { return 60; }
static kv_u32 fake_seconds(void){ return 0; }
static void fake_clock(kv_i32 *h, kv_i32 *m, kv_i32 *s) {
    *h = 0; *m = 0; *s = 0;
}
static void fake_beep(kv_u32 f, kv_u32 ms) { (void)f; (void)ms; }
static void *fake_alloc(kv_u32 n) { (void)n; return 0; }
static void  fake_release(void *p) { (void)p; }
static kv_i32 fake_file_read(const char *n, void *b, kv_u32 m) {
    (void)n; (void)b; (void)m; return -1;
}
static kv_i32 fake_file_write(const char *n, const void *b, kv_u32 s) {
    (void)n; (void)b; (void)s; return -1;
}
static kv_i32 fake_file_delete(const char *n) { (void)n; return -1; }
static kv_i32 fake_file_list(kv_i32 i, char *n40, kv_u32 *s) {
    static const char *names[] = {"alpha.txt", "beta.bin", "gamma.dat"};
    if (i < 0 || i >= 3) return -1;
    strncpy(n40, names[i], 39);
    n40[39] = 0;
    if (s) *s = (kv_u32)(10 + i);
    return 0;
}
static kv_i32 fake_file_exists(const char *n) { (void)n; return 0; }
static void *fake_mem_set(void *d, int c, kv_u32 n) { return memset(d, c, n); }
static void *fake_mem_copy(void *d, const void *s, kv_u32 n) {
    return memcpy(d, s, n);
}
static kv_u32 fake_str_len(const char *s) { return (kv_u32)strlen(s); }
static kv_i32 fake_str_cmp(const char *a, const char *b) {
    return (kv_i32)strcmp(a, b);
}
static void fake_str_copy(char *d, const char *s, kv_u32 max) {
    strncpy(d, s, max);   /* the kernel's api_strcpy: strncpy, no force-0 */
}
static void fake_format(char *buf, kv_u32 size, const char *fmt, ...) {
    (void)fmt;
    if (size) buf[0] = 0;
}
static kv_u32 fake_random(void) { return 4; }
static void fake_log(const char *s) { (void)s; }
static kv_u32 fake_lang(void) { return 0; }
static kv_u32 fake_delta_ms(void) { return 16; }

static kv_api_t api;

/* ---------- message log + window procedure ---------- */
#define LOG_MAX 256
static kvui_msg_t log[LOG_MAX];
static int nlog;
static int consume_key;      /* what wndproc returns for KEYDOWN */

static void reset_log(void) { nlog = 0; }
static const kvui_msg_t *last(void) { assert(nlog > 0); return &log[nlog - 1]; }

static int wndproc(const kvui_msg_t *m) {
    assert(nlog < LOG_MAX);
    log[nlog++] = *m;
    if (m->msg == KVUI_MSG_CREATE) {
        kvui_label(1, 0, 0, 100, 16, "title");
        kvui_button(2, 0, 20, 120, 28, "Push");
        kvui_edit(3, 0, 60, 200, 26, "ab");
        kvui_edit(4, 0, 100, 200, 26, "cd");
        kvui_checkbox(5, 0, 140, 200, 22, "ck", 0);
        kvui_button(6, 0, 180, 120, 28, "Dis");
        kvui_enable(6, 0);
        return 0;
    }
    if (m->msg == KVUI_MSG_KEYDOWN) return consume_key;
    return 0;
}

static kv_app_t *app;

/* Feed one kernel message into the queue-model window procedure —
   the same events the shell posts as KV_MSG_*. */
static void send_to(kv_u32 window, kv_u32 type, kv_u32 wparam,
                    kv_i32 x, kv_i32 y) {
    kv_msg_t m;
    m.type = type; m.window = window; m.x = x; m.y = y;
    m.wparam = wparam; m.lparam = 0;
    assert(app && app->on_msg);
    app->on_msg(&m);
}

static void send(kv_u32 type, kv_u32 wparam, kv_i32 x, kv_i32 y) {
    send_to(0, type, wparam, x, y);
}

int main(void) {
    int i;

    api.api_version = KV_API_VERSION;
    api.width = fake_width; api.height = fake_height;
    api.rgb = fake_rgb;
    api.fill = fake_fill; api.rect = fake_rect; api.line = fake_line;
    api.text = fake_text; api.text_width = fake_text_width;
    api.status = fake_status;
    api.alloc = fake_alloc; api.release = fake_release;
    api.ticks = fake_ticks; api.hz = fake_hz; api.seconds = fake_seconds;
    api.clock = fake_clock; api.beep = fake_beep;
    api.file_read = fake_file_read; api.file_write = fake_file_write;
    api.file_delete = fake_file_delete; api.file_list = fake_file_list;
    api.file_exists = fake_file_exists;
    api.mem_set = fake_mem_set; api.mem_copy = fake_mem_copy;
    api.str_len = fake_str_len; api.str_cmp = fake_str_cmp;
    api.str_copy = fake_str_copy; api.format = fake_format;
    api.random = fake_random; api.log = fake_log;
    api.lang = fake_lang; api.delta_ms = fake_delta_ms;

    /* --- CREATE is synchronous inside kvui_init --- */
    app = kvui_init(&api, wndproc, "t", 0, 0);
    assert(app && nlog == 1 && log[0].msg == KVUI_MSG_CREATE);
    /* queue model: on_msg is the single entry point, on_* stay null */
    assert(app->on_msg && !app->on_open && !app->on_draw && !app->on_key &&
           !app->on_click && !app->on_tick && !app->on_close);
    assert(app->width == 420 && app->height == 300);   /* 0 falls back */
    assert(strcmp(kvui_get_text(3), "ab") == 0);
    assert(kvui_get_text(99) == NULL);                 /* unknown id */
    assert(kvui_focus() == 3);                         /* first edit */
    assert(kvui_api() == &api);

    /* --- click a button: press only, BN_CLICKED --- */
    reset_log();
    send(KV_MSG_MOUSEDOWN, 1, 60, 30);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_COMMAND);
    assert(log[0].id == 2 && log[0].code == KVUI_BN_CLICKED);
    send(KV_MSG_MOUSEDOWN, 0, 60, 30);                 /* release: ignored */
    assert(nlog == 1);

    /* --- typing edits the focused field, EN_CHANGE each key --- */
    reset_log();
    send(KV_MSG_KEYDOWN, 'x', 0, 0);
    assert(strcmp(kvui_get_text(3), "abx") == 0);
    assert(nlog == 2 && log[0].msg == KVUI_MSG_KEYDOWN && log[0].key == 'x');
    assert(log[1].msg == KVUI_MSG_COMMAND && log[1].id == 3);
    assert(log[1].code == KVUI_EN_CHANGE);

    /* --- End / Backspace over a UTF-8 tail --- */
    kvui_set_text(3, "a\xD0\xB1\xD0\xB2");             /* "aбв", 5 bytes */
    send(KV_MSG_KEYDOWN, KV_KEY_END, 0, 0);
    send(KV_MSG_KEYDOWN, KV_KEY_BKSP, 0, 0);
    assert(strcmp(kvui_get_text(3), "a\xD0\xB1") == 0); /* whole "в" gone */
    send(KV_MSG_KEYDOWN, KV_KEY_BKSP, 0, 0);
    assert(strcmp(kvui_get_text(3), "a") == 0);

    /* --- Tab cycles focus between the two edits, wrapping --- */
    send(KV_MSG_KEYDOWN, KV_KEY_TAB, 0, 0);
    assert(kvui_focus() == 4);
    send(KV_MSG_KEYDOWN, KV_KEY_TAB, 0, 0);
    assert(kvui_focus() == 3);

    /* --- checkbox: toggle + BN_CLICKED --- */
    reset_log();
    send(KV_MSG_MOUSEDOWN, 1, 10, 145);
    assert(kvui_get_check(5) == 1);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_COMMAND);
    assert(log[0].id == 5 && log[0].code == KVUI_BN_CLICKED);
    kvui_set_check(5, 0);
    assert(kvui_get_check(5) == 0);

    /* --- labels are transparent; empty space reports LBUTTONDOWN --- */
    reset_log();
    send(KV_MSG_MOUSEDOWN, 1, 50, 5);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_LBUTTONDOWN);
    assert(log[0].x == 50 && log[0].y == 5);
    reset_log();
    send(KV_MSG_MOUSEDOWN, 1, 500, 500);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_LBUTTONDOWN);

    /* --- a disabled control swallows the press silently --- */
    reset_log();
    send(KV_MSG_MOUSEDOWN, 1, 60, 190);
    assert(nlog == 0);

    /* --- KEYDOWN: wndproc can eat the key, otherwise default runs --- */
    reset_log();
    consume_key = 1;
    send(KV_MSG_KEYDOWN, 'z', 0, 0);
    assert(strcmp(kvui_get_text(3), "a") == 0);        /* untouched */
    assert(nlog == 1 && log[0].msg == KVUI_MSG_KEYDOWN);
    consume_key = 0;
    send(KV_MSG_KEYDOWN, 'z', 0, 0);
    assert(strcmp(kvui_get_text(3), "az") == 0);
    assert(log[nlog - 1].msg == KVUI_MSG_COMMAND);
    assert(log[nlog - 1].code == KVUI_EN_CHANGE);

    /* --- Enter in an edit reports EN_ENTER --- */
    reset_log();
    send(KV_MSG_KEYDOWN, KV_KEY_ENTER, 0, 0);
    assert(last()->msg == KVUI_MSG_COMMAND && last()->id == 3);
    assert(last()->code == KVUI_EN_ENTER);

    /* --- set_focus / focus / enable --- */
    kvui_set_focus(4);
    assert(kvui_focus() == 4);
    kvui_set_focus(99);                                 /* unknown: no-op */
    assert(kvui_focus() == 4);
    kvui_set_focus(0);
    assert(kvui_focus() == 0);
    kvui_set_focus(3);
    assert(kvui_focus() == 3);

    /* --- PAINT: wndproc paints first, then controls draw text --- */
    reset_log();
    n_texts = n_fill = n_rect = n_line = 0;
    send(KV_MSG_PAINT, 0, 0, 0);
    assert(log[0].msg == KVUI_MSG_PAINT);
    assert(n_texts >= 5 && n_fill >= 5 && n_rect >= 5);
    assert(strcmp(texts[0], "title") == 0);             /* label first */

    /* --- TIMER carries delta_ms; CLOSE is delivered --- */
    reset_log();
    send(KV_MSG_TICK, 16, 0, 0);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_TIMER && log[0].wparam == 16);
    reset_log();
    send(KV_MSG_CLOSE, 0, 0, 0);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_CLOSE);

    /* --- the key contract: raw keymap codes are ABI codes --- */
    assert(KV_KEY_FROM_RAW(KEY_UP)    == KV_KEY_UP);
    assert(KV_KEY_FROM_RAW(KEY_DOWN)  == KV_KEY_DOWN);
    assert(KV_KEY_FROM_RAW(KEY_LEFT)  == KV_KEY_LEFT);
    assert(KV_KEY_FROM_RAW(KEY_RIGHT) == KV_KEY_RIGHT);
    assert(KV_KEY_FROM_RAW(KEY_HOME)  == KV_KEY_HOME);
    assert(KV_KEY_FROM_RAW(KEY_END)   == KV_KEY_END);
    assert(KV_KEY_FROM_RAW(KEY_PGUP)  == KV_KEY_PGUP);
    assert(KV_KEY_FROM_RAW(KEY_PGDN)  == KV_KEY_PGDN);
    assert(KV_KEY_FROM_RAW(KEY_DEL)   == KV_KEY_DEL);
    assert(KV_KEY_FROM_RAW(KEY_INS)   == KV_KEY_INS);
    assert(KV_KEY_FROM_RAW(KEY_F1)    == KV_KEY_F1);
    assert(KV_KEY_FROM_RAW(KEY_F10)   == KV_KEY_F10);
    assert(KV_KEY_FROM_RAW('a') == 'a');               /* ASCII untouched */
    assert(KV_KEY_FROM_RAW(27) == 27);                 /* Esc untouched   */
    assert(KV_KEY_FROM_RAW(0x81) == 0x100);
    assert(KV_KEY_FROM_RAW(KV_KEY_UP) == KV_KEY_UP);   /* idempotent      */
    assert(KV_KEY_FROM_RAW(10) == 10);

    /* --- a translated arrow reaches the wndproc as an ABI key --- */
    reset_log();
    send(KV_MSG_KEYDOWN, KV_KEY_FROM_RAW(KEY_UP), 0, 0);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_KEYDOWN);
    assert(log[0].key == KV_KEY_UP);

    /* --- set_text / get_text roundtrip on every kind --- */
    kvui_set_text(1, "hello");
    assert(strcmp(kvui_get_text(1), "hello") == 0);
    kvui_set_text(99, "x");                             /* unknown: no-op */
    assert(kvui_get_text(99) == NULL);

    /* --- modal dialog: begin centers a 260x140 frame at (80,80) --- */
    reset_log();
    assert(kvui_dialog_begin("About", 260, 140) == 1);
    assert(kvui_dialog_active());
    kvui_label(50, 10, 10, 230, 18, "modal layer");
    kvui_button(51, 80, 100, 100, 26, "OK");
    /* dialog coordinates are relative: the button lands at
       (80+1+80, 80+1+20+100) = (161, 201) in client space */
    send(KV_MSG_PAINT, 0, 0, 0);
    assert(log[0].msg == KVUI_MSG_PAINT);
    /* a press on the frozen main window (button "Push" at 60,30) is
       swallowed: no command reaches the window procedure */
    reset_log();
    send(KV_MSG_MOUSEDOWN, 1, 60, 30);
    assert(nlog == 0);
    /* typing never reaches a stale main-layer focus: focus was reset
       by begin, so the main edit keeps its text */
    send(KV_MSG_KEYDOWN, 'q', 0, 0);
    assert(strcmp(kvui_get_text(3), "az") == 0);        /* edit frozen */
    /* a press inside the dialog hits its button */
    reset_log();
    send(KV_MSG_MOUSEDOWN, 1, 200, 210);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_COMMAND);
    assert(log[0].id == 51 && log[0].code == KVUI_BN_CLICKED);
    /* a second dialog cannot start while one is open */
    assert(kvui_dialog_begin("nested", 100, 80) == 0);
    /* end reports the result, drops the dialog layer, restores input */
    reset_log();
    kvui_dialog_end(1);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_DIALOG && log[0].code == 1);
    assert(!kvui_dialog_active());
    assert(kvui_get_text(50) == NULL && kvui_get_text(51) == NULL);
    reset_log();
    send(KV_MSG_MOUSEDOWN, 1, 60, 30);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_COMMAND);
    assert(log[0].id == 2);                             /* main is alive */

    /* --- file dialog (modal, its commands stay inside kvui):
       300x240 centers at (60,30); the list frame lands at
       (60+1+10, 30+1+20+10) = (71,61), rows are 16 px tall --- */
    reset_log();
    assert(kvui_file_dialog("Open") == 1);
    assert(kvui_dialog_active());
    assert(kvui_file_dialog("again") == 0);       /* one modal at a time */
    /* the dialog's own clicks never reach the window procedure */
    reset_log();
    send(KV_MSG_MOUSEDOWN, 1, 100, 66);           /* row 0: select      */
    assert(nlog == 0);
    send(KV_MSG_MOUSEDOWN, 1, 100, 66);           /* row 0 again: open  */
    assert(nlog == 1 && log[0].msg == KVUI_MSG_DIALOG && log[0].code == 1);
    assert(kvui_file_dialog_result() &&
           strcmp(kvui_file_dialog_result(), "alpha.txt") == 0);
    assert(!kvui_dialog_active());
    /* Cancel reports 0 and leaves no name behind */
    reset_log();
    assert(kvui_file_dialog("Open") == 1);
    send(KV_MSG_MOUSEDOWN, 1, 280, 255);          /* the Cancel button   */
    assert(nlog == 1 && log[0].msg == KVUI_MSG_DIALOG && log[0].code == 0);
    assert(kvui_file_dialog_result() == NULL);
    /* row 2 + Open */
    reset_log();
    assert(kvui_file_dialog("Open") == 1);
    send(KV_MSG_MOUSEDOWN, 1, 100, 101);          /* row 2: select      */
    send(KV_MSG_MOUSEDOWN, 1, 190, 255);          /* the Open button     */
    assert(nlog == 1 && log[0].msg == KVUI_MSG_DIALOG && log[0].code == 1);
    assert(kvui_file_dialog_result() &&
           strcmp(kvui_file_dialog_result(), "gamma.dat") == 0);

    /* --- secondary window (ABI 5): PAINT reaches the procedure with
       window set, but the control layer stays in the main window --- */
    reset_log();
    n_texts = n_fill = n_rect = n_line = 0;
    send_to(1, KV_MSG_PAINT, 0, 0, 0);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_PAINT && log[0].window == 1);
    assert(n_texts == 0 && n_fill == 0);      /* no controls painted */
    /* clicks and keys in the secondary window never touch the main
       controls: focus stays where it was, no command is produced */
    reset_log();
    send_to(1, KV_MSG_MOUSEDOWN, 1, 60, 30);  /* would hit "Push" at 0 */
    assert(nlog == 0);
    send_to(1, KV_MSG_KEYDOWN, 'z', 0, 0);
    assert(strcmp(kvui_get_text(3), "az") == 0);       /* not typed */
    /* the main window still reports normally */
    reset_log();
    send(KV_MSG_MOUSEDOWN, 1, 60, 30);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_COMMAND && log[0].id == 2);
    /* closing the secondary window is announced as DESTROY */
    reset_log();
    send_to(1, KV_MSG_DESTROY, 0, 0, 0);
    assert(nlog == 1 && log[0].msg == KVUI_MSG_DESTROY &&
           log[0].window == 1);

    (void)i;
    puts("kvui: CREATE/PAINT/KEYDOWN/COMMAND/LBUTTONDOWN/TIMER/CLOSE, "
         "hit-test, edit + UTF-8, focus cycle, enable, keymap translation PASS");
    return 0;
}
