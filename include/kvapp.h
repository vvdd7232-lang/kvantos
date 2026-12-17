/* ============================================================
 *  KvantOS - application interface (KvApp ABI), version 5
 *
 *  This file is the only contract between the kernel and a program.
 *  Both the kernel and every application include it, so it holds
 *  nothing but definitions: no code, no dependency on libc.
 *
 *  An application is a flat .kapp binary that the kernel loads at a
 *  fixed address before calling one single function, kapp_main().
 *  That function returns a description of the application together
 *  with a set of event handlers - the shell does the rest.
 *
 *  The program runs in the kernel ring (ring 0) and reaches the
 *  system through the kv_api_t function table, a pointer to which it
 *  receives at start-up. Kernel functions are never called by name:
 *  this way an application does not depend on the addresses inside
 *  one particular kernel build.
 * ============================================================ */
#ifndef _KVANT_KVAPP_H
#define _KVANT_KVAPP_H

/* Private types: this header must compile without stdint.h too */
typedef unsigned char      kv_u8;
typedef unsigned short     kv_u16;
typedef unsigned int       kv_u32;
typedef signed   int       kv_i32;

/* Interface version. The kernel refuses to start an application
   built for an incompatible version and says so explicitly. */
#define KV_API_LEGACY_VERSION 2 /* retained so existing ABI-2 .kapp files still run */
#define KV_API_VERSION        5 /* ABI 5 appends create_window/destroy_window */

/* Cursor shapes for kv_api_t::set_cursor (ABI 4). Unknown shapes fall back
   to the arrow. */
#define KV_CURSOR_ARROW 0
#define KV_CURSOR_WAIT  1

/* The .kapp file format */
#define KAPP_MAGIC0 'K'
#define KAPP_MAGIC1 'A'
#define KAPP_MAGIC2 'P'
#define KAPP_MAGIC3 'P'
#define KAPP_FORMAT_VERSION 1

/* The address at which the kernel unpacks an application.
   The 14-16 MiB region is reserved in the memory manager. */
#define KAPP_LOAD_BASE   0x00E00000u
#define KAPP_MAX_SIZE    0x00200000u      /* 2 MiB for code, data and bss */

/* Header flags */
#define KAPP_FLAG_WINDOW  0x0001u         /* windowed application */
#define KAPP_FLAG_ARCH64  0x0100u         /* built for the 64-bit kernel
                                             (KvantOS 3.0+); such files
                                             refuse to run on the 32-bit
                                             kernel and vice versa */

/* The .kapp header is exactly 64 bytes, the memory image follows */
typedef struct {
    char   magic[4];        /* 'K','A','P','P'                        */
    kv_u16 version;         /* file format version                    */
    kv_u16 header_size;     /* size of this header (64)               */
    kv_u32 api_version;     /* ABI version it was built against       */
    kv_u32 flags;           /* KAPP_FLAG_*                            */
    kv_u32 load_base;       /* load address, must be KAPP_LOAD_BASE   */
    kv_u32 entry;           /* absolute address of kapp_main          */
    kv_u32 code_size;       /* how many bytes to read from the file   */
    kv_u32 bss_size;        /* how many bytes to zero afterwards      */
    char   name[32];        /* name shown on the desktop              */
} kapp_header_t;

/* ---------- keyboard events ----------
   Ordinary characters arrive as ASCII/CP866 codes. Special keys use
   values above 255; the kernel keymap numbers them 0x81..0x9F and
   kapp_key() translates them with KV_KEY_FROM_RAW before delivery,
   so an application only ever sees the constants below. */
#define KV_KEY_UP     0x100
#define KV_KEY_DOWN   0x101
#define KV_KEY_LEFT   0x102
#define KV_KEY_RIGHT  0x103
#define KV_KEY_HOME   0x104
#define KV_KEY_END    0x105
#define KV_KEY_PGUP   0x106
#define KV_KEY_PGDN   0x107
#define KV_KEY_DEL    0x108
#define KV_KEY_INS    0x109
#define KV_KEY_F1     0x10F
#define KV_KEY_F2     0x110
#define KV_KEY_F3     0x111
#define KV_KEY_F4     0x112
#define KV_KEY_F5     0x113
#define KV_KEY_F6     0x114
#define KV_KEY_F7     0x115
#define KV_KEY_F8     0x116
#define KV_KEY_F9     0x117
#define KV_KEY_F10    0x118
#define KV_KEY_ENTER  '\n'
#define KV_KEY_ESC    27
#define KV_KEY_BKSP   8
#define KV_KEY_TAB    9

/* Raw keymap code -> ABI key: 0x81..0x9F maps to 0x100..0x11E (+0x7F),
   everything else passes through unchanged (idempotent for ABI keys).
   kapp_key() applies it; host tests pin it against include/keymap.h. */
#define KV_KEY_FROM_RAW(k) ((k) >= 0x81 && (k) <= 0x9F ? (k) + 0x7F : (k))

/* Cell size of the built-in font - needed for layout */
#define KV_CHAR_W 8
#define KV_CHAR_H 16

/* ============================================================
 *  System function table
 *
 *  The application receives a pointer to it in kapp_main() and must
 *  keep it. All drawing coordinates are measured from the top left
 *  corner of the window client area; these wrappers clip drawing.
 *  ABI2/3 runs in ring0: wrappers are NOT a security boundary.
 * ============================================================ */
typedef struct kv_api {
    kv_u32 api_version;          /* packed ABI version: 2 or KV_API_VERSION */

    /* ---- canvas size ---- */
    kv_i32 (*width)(void);       /* client area width, pixels  */
    kv_i32 (*height)(void);      /* client area height         */

    /* ---- drawing ---- */
    kv_u32 (*rgb)(kv_u8 r, kv_u8 g, kv_u8 b);
    void   (*clear)(kv_u32 color);
    void   (*pixel)(kv_i32 x, kv_i32 y, kv_u32 color);
    void   (*fill)(kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h, kv_u32 color);
    void   (*rect)(kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h, kv_u32 color);
    void   (*line)(kv_i32 x0, kv_i32 y0, kv_i32 x1, kv_i32 y1, kv_u32 color);
    /* Text is UTF-8: Cyrillic is fine. bg = 0xFFFFFFFF means a transparent background */
    void   (*text)(kv_i32 x, kv_i32 y, const char *s, kv_u32 fg, kv_u32 bg);
    kv_i32 (*text_width)(const char *s);   /* string width in pixels */

    /* ---- window status line ---- */
    void   (*status)(const char *s);

    /* ---- memory ---- */
    void  *(*alloc)(kv_u32 size);
    void   (*release)(void *p);

    /* ---- time and sound ---- */
    kv_u32 (*ticks)(void);       /* system timer ticks since boot       */
    kv_u32 (*hz)(void);          /* timer frequency, ticks per second   */
    kv_u32 (*seconds)(void);     /* seconds since boot                  */
    void   (*clock)(kv_i32 *h, kv_i32 *m, kv_i32 *s);   /* real-time clock */
    void   (*beep)(kv_u32 freq, kv_u32 ms);

    /* ---- files on the disk (KvFS) ----
       Return a byte count or a negative error code. */
    kv_i32 (*file_read)(const char *name, void *buf, kv_u32 max);
    kv_i32 (*file_write)(const char *name, const void *buf, kv_u32 size);
    kv_i32 (*file_delete)(const char *name);
    kv_i32 (*file_list)(kv_i32 index, char *name40, kv_u32 *size);
    kv_i32 (*file_exists)(const char *name);

    /* ---- strings and memory: an application has no libc ---- */
    void  *(*mem_set)(void *d, int c, kv_u32 n);
    void  *(*mem_copy)(void *d, const void *s, kv_u32 n);
    kv_u32 (*str_len)(const char *s);
    kv_i32 (*str_cmp)(const char *a, const char *b);
    void   (*str_copy)(char *d, const char *s, kv_u32 max);
    /* Formatting into a buffer: supports %d %u %x %s %c %% */
    void   (*format)(char *buf, kv_u32 size, const char *fmt, ...);

    /* ---- miscellaneous ---- */
    kv_u32 (*random)(void);      /* pseudo-random number */
    void   (*log)(const char *s);/* a line into the system log (terminal) */

    /* Interface language: 0 - English, 1 - Russian. An application can
       label its buttons in the same language as the system.
       Added in ABI 2. */
    kv_u32 (*lang)(void);

    /* Elapsed milliseconds since the preceding on_tick callback. The value
       is capped at 250 ms after long pauses. Added in ABI 3; null in ABI 2. */
    kv_u32 (*delta_ms)(void);

    /* ---- Added in ABI 4; null in ABI 2/3 binaries ---- */

    /* Borders around the client area inside the window frame (the
       AdjustWindowRectEx pattern): window size = client size + left + right
       by client size + top + bottom. */
    void (*inset)(kv_i32 *left, kv_i32 *top, kv_i32 *right, kv_i32 *bottom);
    /* Ask for a repaint of a client-area region; coordinates are clipped
       to the client rect. The window repaints every frame anyway while it
       is visible — this marks what changed. */
    void (*invalidate)(kv_i32 x, kv_i32 y, kv_i32 w, kv_i32 h);
    /* Change the window title at run time (also updates the status line). */
    void (*set_title)(const char *title);
    /* Mouse cursor shape: KV_CURSOR_ARROW or KV_CURSOR_WAIT. */
    void (*set_cursor)(kv_u32 shape);

    /* Window management (ABI 5): several windows per application.
       Handles are small integers; 0 stays reserved for the main window
       that comes from kv_app_t, so events for the main window carry
       kv_msg_t.window == 0 and secondary windows carry their handle.
       Null for ABI-2..4 tables — check api_version before calling. */
    kv_u32 (*create_window)(kv_i32 w, kv_i32 h, const char *title);
    void   (*destroy_window)(kv_u32 window);
} kv_api_t;

/* Picks a string according to the current system language. Requires the
   application to hold a kv_api_t pointer (see the samples in sdk/apps). */
#define KV_T(api, en, ru)  ((api)->lang() ? (ru) : (en))

/* ============================================================
 *  Application description
 *
 *  kapp_main() fills this structure in and returns a pointer to it.
 *  The structure must live for as long as the program runs - the
 *  simplest way is to declare it static.
 *
 *  Any handler may be left null when it is not needed.
 * ============================================================ */
/* ============================================================
 *  Messages (the queue model behind kv_app_t::on_msg)
 *
 *  The kernel posts each shell event as one kv_msg_t and dispatches
 *  it through a queue, so handlers may post follow-up messages and a
 *  modal dialog can intercept input without re-entering the shell.
 * ============================================================ */
enum {
    KV_MSG_OPEN = 1,     /* the window was opened (was on_open)        */
    KV_MSG_PAINT,        /* draw a frame           (was on_draw)       */
    KV_MSG_TICK,         /* wparam = delta_ms      (was on_tick)       */
    KV_MSG_KEYDOWN,      /* wparam = KV_KEY_*      (was on_key)        */
    KV_MSG_MOUSEDOWN,    /* x, y, wparam = button  (was on_click)      */
    KV_MSG_CLOSE,        /* the main window is closing (was on_close)  */
    KV_MSG_DESTROY       /* a secondary window was closed by the user  */
};

typedef struct kv_msg {
    kv_u32 type;         /* KV_MSG_*                                   */
    kv_u32 window;       /* target window; 0 = the main window         */
    kv_i32 x, y;         /* mouse position for KV_MSG_MOUSEDOWN        */
    kv_u32 wparam;       /* type-specific: key / button / delta_ms     */
    kv_u32 lparam;       /* reserved                                   */
} kv_msg_t;

typedef struct kv_app {
    const char *title;           /* window title                       */
    kv_i32      width, height;   /* desired client area size           */

    void (*on_open)(void);                       /* the window was opened  */
    void (*on_draw)(void);                       /* draw a frame           */
    void (*on_key)(kv_i32 key);                  /* a key was pressed      */
    void (*on_click)(kv_i32 x, kv_i32 y, kv_i32 button);  /* mouse click */
    void (*on_tick)(void);                       /* before draw; use delta_ms() for time-based updates */
    void (*on_close)(void);                      /* the window is closing  */

    /* Message dispatch (KV_MSG_* above). When this pointer is set, the
       kernel delivers every event here instead of the classic on_*
       callbacks above — the queue-based model of Win32, where one
       window procedure sees all messages. Appended after ABI 2/3
       fields, so existing applications keep working unchanged. */
    int  (*on_msg)(const kv_msg_t *m);           /* return 0; reserved    */
} kv_app_t;

/* The entry point every application must define */
typedef kv_app_t *(*kapp_entry_t)(const kv_api_t *api);

#endif /* _KVANT_KVAPP_H */
