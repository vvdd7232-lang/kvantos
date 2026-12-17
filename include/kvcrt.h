/* ============================================================
 *  KvantOS - kvcrt: the C-runtime flavoured layer over kv_api_t
 *  (analog of the Kernel32-style helpers: strings, buffered
 *  files, timers — see docs/WIN32-STYLE-API.ru.md).
 *
 *  Nothing here talks to the kernel directly: every function is a
 *  convenience over the kv_api_t table an application already
 *  holds. No malloc beyond kv_api_t::alloc, no libc.
 * ============================================================ */
#ifndef _KVANT_KVCRT_H
#define _KVANT_KVCRT_H

#include "kvapp.h"

/* One-time binding: kv_crt_init(api) in kapp_main() before any other
   kv_* call that needs the table (file and timer functions). String
   helpers below are self-contained. */
void kv_crt_init(const kv_api_t *api);

/* ---------- strings ---------- */

/* First occurrence of needle in haystack, or NULL (kv_api_t has no
   strstr of its own). Empty needle returns haystack. */
const char *kv_strstr(const char *hay, const char *needle);

/* snprintf-style formatting into a bounded buffer. The same
   specifiers as kv_api_t::format (%d %i %u %x %X %b %p %c %s %%,
   width/zero-pad). Floating point is deliberately absent: .kapp
   images avoid libgcc double helpers and the kernel never enables
   SSE. Always NUL-terminates when size > 0. */
void kv_snprintf(char *buf, kv_u32 size, const char *fmt, ...);

/* ---------- files (whole-file buffering) ---------- */

/* kv_api_t::file_read/file_write move whole files, so kv_fopen loads
   the file into a bounded buffer and kv_fclose writes it back.
   Modes: "r" read (NULL if missing), "w" write (creates/truncates),
   "a" append. Files larger than KV_FILE_MAX are refused. */
#define KV_FILE_MAX 65536u

typedef struct kv_file kv_file_t;

kv_file_t *kv_fopen(const char *name, const char *mode);
int        kv_fclose(kv_file_t *f);          /* flushes "w"/"a"; 0 = ok  */
kv_i32     kv_fread(kv_file_t *f, void *buf, kv_u32 n);   /* bytes read */
kv_i32     kv_fwrite(kv_file_t *f, const void *buf, kv_u32 n);
/* Next NUL-terminated line without the newline, or NULL at EOF. */
const char *kv_fgets(kv_file_t *f, char *buf, kv_u32 size);

/* ---------- timers (SetTimer analog) ---------- */

/* Register a periodic timer with a small integer id (1..; 0 refused).
   Poll from the tick handler (KV_MSG_TICK / on_tick) with the elapsed
   milliseconds; kv_timer_poll returns the id that fired this call (0 =
   none) — one id per call, so a fast poll loop drains them all. */
int  kv_set_timer(int id, kv_u32 interval_ms);
void kv_kill_timer(int id);
int  kv_timer_poll(kv_u32 delta_ms);

#endif /* _KVANT_KVCRT_H */
