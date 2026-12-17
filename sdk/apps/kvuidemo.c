/* kvuidemo.c - a complete little window built on the kvui layer:
   a counter button, an edit field with a greeting, a checkbox that
   changes the greeting, and the code of the last key pressed.
   KAPP_NAME "KVUI Demo" */
#include "kvui.h"
#include "kvcrt.h"        /* kv_strstr/kv_snprintf/kv_fopen: SDK CRT */

enum {
    ID_L_TITLE = 1,
    ID_BTN_INC,
    ID_L_COUNT,
    ID_L_NAME,
    ID_ED_NAME,
    ID_BTN_SAY,
    ID_CK_UPPER,
    ID_L_KEY,
    ID_L_HINT,
    ID_BTN_ABOUT,
    ID_BTN_OPEN,
    ID_D_TEXT1 = 51,            /* modal dialog controls */
    ID_D_TEXT2,
    ID_D_OK
};

static const kv_api_t *sys;
static int clicks;
static kv_u32 busy_until;   /* WAIT cursor deadline, 0 = idle */
static kv_u32 sec_win;      /* secondary window handle (ABI 5), 0 = none */

static void paint_background(void) {
    kv_i32 w = sys->width();
    sys->fill(0, 0, w, 30, sys->rgb(236, 241, 246));
    sys->line(0, 30, w - 1, 30, sys->rgb(210, 221, 232));
    sys->text(10, 7, KV_T(sys, "kvui demo - controls over kv_api_t",
                             "демо kvui - контролы поверх kv_api_t"),
              sys->rgb(34, 48, 65), 0xFFFFFFFFu);
}

static void say(void) {
    const char *name = kvui_get_text(ID_ED_NAME);
    char upper[96];
    char out[96];
    if (!name) name = "";
    if (kvui_get_check(ID_CK_UPPER)) {
        int i;
        sys->mem_copy(upper, name, sizeof(upper));
        upper[sizeof(upper) - 1] = 0;
        for (i = 0; upper[i]; i++)
            if (upper[i] >= 'a' && upper[i] <= 'z') upper[i] = (char)(upper[i] - 32);
        name = upper;
    }
    sys->format(out, sizeof(out), KV_T(sys, "Hello, %s!", "Привет, %s!"), name);
    kvui_api()->status(out);
}

static int wndproc(const kvui_msg_t *m) {
    char buf[64];
    switch (m->msg) {
    case KVUI_MSG_CREATE:
        kvui_label(ID_L_TITLE, 10, 38, 400, 18,
                   KV_T(sys, "A window with a button, an edit and a checkbox",
                            "Окно с кнопкой, полем ввода и флажком"));
        kvui_button(ID_BTN_INC, 10, 62, 130, 28,
                    KV_T(sys, "Click me", "Нажми меня"));
        kvui_label(ID_L_COUNT, 152, 68, 250, 20, "Clicks: 0");
        kvui_label(ID_L_NAME, 10, 104, 100, 18,
                   KV_T(sys, "Name:", "Имя:"));
        kvui_edit(ID_ED_NAME, 10, 126, 260, 26, "world");
        kvui_button(ID_BTN_SAY, 282, 126, 120, 26,
                    KV_T(sys, "Say", "Сказать"));
        kvui_checkbox(ID_CK_UPPER, 10, 164, 260, 22,
                      KV_T(sys, "UPPERCASE", "ПРОПИСНЫЕ"), 0);
        kvui_label(ID_L_KEY, 10, 200, 400, 18, "Key: -");
        kvui_label(ID_L_HINT, 10, 224, 400, 18,
                   KV_T(sys, "Tab switches fields, Enter says hello",
                            "Tab переключает поля, Enter здоровается"));
        kvui_button(ID_BTN_ABOUT, 268, 164, 72, 22,
                    KV_T(sys, "About", "О программе"));
        kvui_button(ID_BTN_OPEN, 346, 164, 70, 22, "Open...");
        return 0;

    case KVUI_MSG_PAINT:
        if (m->window) {
            /* ABI 5: a secondary window — paint it ourselves; kvui
               keeps its control layer in the main window only. */
            kv_i32 w = sys->width(), h = sys->height();
            sys->fill(0, 0, w, h, sys->rgb(250, 246, 238));
            sys->text(12, 12, "KVUI secondary window",
                      sys->rgb(34, 48, 65), 0xFFFFFFFFu);
            sys->text(12, 34, "N = new, M = close",
                      sys->rgb(86, 104, 123), 0xFFFFFFFFu);
            return 0;
        }
        paint_background();
        return 0;

    case KVUI_MSG_COMMAND:
        if (m->id == ID_BTN_INC && m->code == KVUI_BN_CLICKED) {
            clicks++;
            sys->format(buf, sizeof(buf), "Clicks: %d", clicks);
            kvui_set_text(ID_L_COUNT, buf);
            kvui_api()->status(buf);
            /* ABI 4: the caption follows the counter and the client area
               is invalidated explicitly. Both pointers are null on
               ABI-2/3 kernels, hence the guards. */
            if (sys->set_title) {
                sys->format(buf, sizeof(buf), "KVUI Demo - %d", clicks);
                sys->set_title(buf);
            }
            if (sys->invalidate)
                sys->invalidate(0, 0, sys->width(), sys->height());
            return 0;
        }
        if (m->id == ID_BTN_ABOUT && m->code == KVUI_BN_CLICKED) {
            /* Win32 DialogBox analog: everything below belongs to the
               modal layer until kvui_dialog_end() */
            if (kvui_dialog_begin(KV_T(sys, "About", "О программе"),
                                  260, 140)) {
                kvui_label(ID_D_TEXT1, 12, 12, 230, 18,
                           "KvantOS kvui - modal dialog");
                kvui_label(ID_D_TEXT2, 12, 34, 230, 18,
                           KV_T(sys, "The main window is frozen.",
                                "Главное окно заморожено."));
                kvui_button(ID_D_OK, 80, 100, 100, 26, "OK");
            }
            return 0;
        }
        if (m->id == ID_BTN_OPEN && m->code == KVUI_BN_CLICKED) {
            /* the ready-made file dialog: list of kvfs files + Open/Cancel,
               its own commands never reach this procedure */
            kvui_file_dialog(KV_T(sys, "Open file", "Открыть файл"));
            return 0;
        }
        if (m->id == ID_D_OK && m->code == KVUI_BN_CLICKED) {
            kvui_dialog_end(0);
            return 0;
        }
        if ((m->id == ID_BTN_SAY && m->code == KVUI_BN_CLICKED) ||
            (m->id == ID_ED_NAME && m->code == KVUI_EN_ENTER)) {
            say();
            /* ABI 4: hourglass while "busy", arrow again on the timers
               after half a second. */
            if (sys->set_cursor) {
                sys->set_cursor(KV_CURSOR_WAIT);
                busy_until = sys->ticks() + sys->hz() / 2;
            }
            return 0;
        }
        return 0;

    case KVUI_MSG_TIMER:
        if (busy_until && sys->ticks() >= busy_until) {
            busy_until = 0;
            if (sys->set_cursor) sys->set_cursor(KV_CURSOR_ARROW);
        }
        return 0;

    case KVUI_MSG_DIALOG:
        if (m->code == 1 && kvui_file_dialog_result()) {
            /* chosen: open it with kv_fopen and show the first line */
            const char *name = kvui_file_dialog_result();
            kv_file_t *f = kv_fopen(name, "r");
            char line[64];
            int got = f && kv_fgets(f, line, sizeof(line)) != 0;
            if (f) kv_fclose(f);
            if (got) {
                kv_snprintf(buf, sizeof(buf), "%s: %s", name, line);
                kvui_set_text(ID_L_HINT, buf);
            } else {
                kv_snprintf(buf, sizeof(buf), "%s: (empty or unreadable)",
                            name);
                kvui_set_text(ID_L_HINT, buf);
            }
            kvui_api()->status(buf);
            return 0;
        }
        sys->format(buf, sizeof(buf), KV_T(sys, "Dialog closed: %d",
                                            "Диалог закрыт: %d"), m->code);
        kvui_api()->status(buf);
        return 0;

    case KVUI_MSG_KEYDOWN:
        /* ABI 5: N opens a secondary window, M closes it (keys arrive
           for the window that has focus — only the main one creates) */
        if (m->window == 0 && (m->key == 'N' || m->key == 'n')) {
            if (sys->create_window && !sec_win)
                sec_win = sys->create_window(280, 180, "kvui second");
            return 1;
        }
        if ((m->key == 'M' || m->key == 'm') && sec_win) {
            if (sys->destroy_window) sys->destroy_window(sec_win);
            sec_win = 0;
            return 1;
        }
        if (m->window) return 0;      /* secondary window: no main edits */
        sys->format(buf, sizeof(buf), "Key: 0x%x", m->key);
        kvui_set_text(ID_L_KEY, buf);
        return 0;   /* not consumed: kvui still edits the focused field */

    case KVUI_MSG_DESTROY:
        if (m->window && (kv_u32)m->window == sec_win) sec_win = 0;
        kvui_api()->status("Window closed");
        return 0;

    default:
        return 0;
    }
}

kv_app_t *kapp_main(const kv_api_t *api) {
    sys = api;
    kv_crt_init(api);     /* the CRT needs the kernel's file calls */
    return kvui_init(api, wndproc, "KVUI Demo", 420, 300);
}
