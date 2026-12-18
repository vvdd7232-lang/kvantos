/* ============================================================
 *  kvui - a small control layer over the KvApp ABI (kvapp.h).
 *
 *  Win32-flavoured, but honest about what KvantOS actually has:
 *  one window per application, click events without hover or a
 *  right button, keys delivered as a single int. The layer owns
 *  a table of controls; the application supplies a window
 *  procedure that receives KVUI_MSG_* messages - the same shape
 *  as a Win32 WndProc, minus the parts the kernel cannot send.
 *
 *  Typical use:
 *
 *      static int wndproc(const kvui_msg_t *m) {
 *          switch (m->msg) {
 *          case KVUI_MSG_CREATE:
 *              kvui_button(1, 10, 10, 120, 28, "OK");
 *              return 0;
 *          case KVUI_MSG_COMMAND:
 *              if (m->id == 1 && m->code == KVUI_BN_CLICKED) ...
 *              return 0;
 *          }
 *          return 0;   // 0 = not consumed (only KEYDOWN cares)
 *      }
 *      kv_app_t *kapp_main(const kv_api_t *api) {
 *          return kvui_init(api, wndproc, "My app", 420, 300);
 *      }
 *
 *  Controls are drawn by kvui itself after KVUI_MSG_PAINT, so the
 *  window procedure paints the background first and never has to
 *  draw the controls. Text is UTF-8; the built-in font is 8x16.
 *
 *  Like the rest of the KvApp ABI this header is definitions only:
 *  no code, no libc. The implementation lives in sdk/kvui.c.
 * ============================================================ */
#ifndef _KVANT_KVUI_H
#define _KVANT_KVUI_H

#include "kvapp.h"

/* ---------- messages ---------- */
enum {
    KVUI_MSG_CREATE = 1,    /* sent once by kvui_init; create controls here */
    KVUI_MSG_PAINT = 2,     /* paint the background; controls follow        */
    KVUI_MSG_KEYDOWN = 3,   /* key: KV_KEY_* or ASCII; return !=0 = eaten   */
    KVUI_MSG_COMMAND = 4,   /* control notification: id + code              */
    KVUI_MSG_LBUTTONDOWN = 5, /* x, y of a press that hit no control        */
    KVUI_MSG_CLOSE = 6,     /* the window is closing                        */
    KVUI_MSG_TIMER = 7,     /* wparam = delta_ms since the previous tick    */
    KVUI_MSG_DIALOG = 8,    /* code = result given to kvui_dialog_end()     */
    KVUI_MSG_DESTROY = 9    /* a secondary window was closed (window)       */
};

/* KVUI_MSG_COMMAND codes */
enum {
    KVUI_BN_CLICKED = 0,    /* a button or a checkbox was pressed           */
    KVUI_EN_CHANGE = 1,     /* the text of a focused edit changed           */
    KVUI_EN_ENTER = 2,      /* Enter was pressed in an edit                 */
    KVUI_LBN_SELCHANGE = 3, /* a list selection moved                       */
    KVUI_LBN_CLICK = 4      /* the already-selected list row was clicked    */
};

/* A message as delivered to the window procedure. Fields that do not
   apply to a given message are zero. */
typedef struct kvui_msg {
    int msg;                /* KVUI_MSG_*                                  */
    int id;                 /* control id (0 for window-level messages)    */
    int code;               /* KVUI_BN_CLICKED / KVUI_EN_*                 */
    int key;                /* KVUI_MSG_KEYDOWN                            */
    int x, y;               /* KVUI_MSG_LBUTTONDOWN: client coordinates    */
    int wparam, lparam;
    /* Which window this message belongs to: 0 = the main window (the
       only one kvui draws its controls into), 1.. = secondary windows
       created with kv_api_t::create_window — kvui sends their PAINT
       through to you without touching the control layer. */
    int window;
} kvui_msg_t;

/* Return !=0 to consume a KVUI_MSG_KEYDOWN (kvui's own editing then
   skips it). The return value of other messages is ignored. */
typedef int (*kvui_wndproc_t)(const kvui_msg_t *m);

/* ---------- window ---------- */

/* Reset the control table, remember api + wndproc, send KVUI_MSG_CREATE
   synchronously (so the controls exist before the window opens) and
   return the kv_app_t the kernel expects from kapp_main().
   width/height are the desired client size; 0 falls back to 420x300. */
kv_app_t *kvui_init(const kv_api_t *api, kvui_wndproc_t wndproc,
                    const char *title, kv_i32 width, kv_i32 height);

/* ---------- controls ----------
   Create them in response to KVUI_MSG_CREATE (allowed at any time:
   new controls appear on the next paint). Ids are the application's
   own and must be unique; id 0 is reserved to mean "no control". */

void kvui_label(int id, kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h,
                const char *text);
void kvui_button(int id, kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h,
                 const char *text);
/* checked is the initial state; the user toggles it with the mouse
   and every toggle reports KVUI_BN_CLICKED. */
void kvui_checkbox(int id, kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h,
                   const char *text, int checked);
/* A single-line edit. The caret starts at the end of the text; keys
   are Latin-only (the kernel does not deliver Unicode to .kapp yet). */
void kvui_edit(int id, kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h,
               const char *text);

/* A scrollable single-column list (file-manager style). items is the
   application's array of NUL-terminated strings — kvui keeps the
   pointer, so keep the array alive while the control exists. Clicking
   a row selects it (KVUI_LBN_SELCHANGE); clicking the selected row
   again reports KVUI_LBN_CLICK (the "open" gesture). The narrow strip
   on the right scrolls proportionally. */
void kvui_list(int id, kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h,
               const char *const *items, int count);

/* ---------- modal dialog (analog of DialogBox) ----------
   One modal dialog at a time. After begin() every control the
   application creates belongs to the dialog (coordinates are relative
   to its client area), input reaches only that layer — clicks outside
   and keys for the frozen main window are swallowed — and the main
   window stops reacting until kvui_dialog_end(result). The result
   arrives as KVUI_MSG_DIALOG (code = result). Returns 1, or 0 when a
   dialog is already open. */

int  kvui_dialog_begin(const char *title, kv_i32 w, kv_i32 h);
void kvui_dialog_end(int result);
int  kvui_dialog_active(void);

/* A ready-made modal file dialog over kv_api_t::file_list (flat
   kvfs namespace, like filemgr): list + Open + Cancel. Returns 1 when
   shown (0 if a dialog is already open). The outcome arrives as
   KVUI_MSG_DIALOG — code 1 = chosen; then read the name with
   kvui_file_dialog_result() (NULL otherwise). Clicking the selected
   row also confirms, filemgr style. */
int         kvui_file_dialog(const char *title);
const char *kvui_file_dialog_result(void);

/* ---------- state ----------
   Accessors return/accept 0 or NULL for unknown ids (never crash). */

const char *kvui_get_text(int id);      /* shared buffer, copy if needed */
void        kvui_set_text(int id, const char *text);  /* no EN_CHANGE    */
int         kvui_get_check(int id);     /* checkbox state, else 0        */
void        kvui_set_check(int id, int checked);
void        kvui_set_focus(int id);     /* an edit id, or 0 to blur      */
int         kvui_focus(void);           /* focused edit id, or 0         */
void        kvui_enable(int id, int enabled);  /* disabled = inert      */

/* The kv_api_t kvui_init() was given - for status(), format(), ... */
const kv_api_t *kvui_api(void);

#endif /* _KVANT_KVUI_H */
