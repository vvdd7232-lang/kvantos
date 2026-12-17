/* kvcrt - the runtime helpers of include/kvcrt.h: strstr, a bounded
   snprintf, whole-file buffered I/O and SetTimer-style timers, all
   over the kv_api_t table the application already holds. One file,
   no malloc except kv_api_t::alloc, no libc. */
#include "kvcrt.h"
#include <stdarg.h>

static const kv_api_t *rt;      /* bound by kv_crt_init() */

void kv_crt_init(const kv_api_t *api) { rt = api; }

/* ---------- strings ---------- */

const char *kv_strstr(const char *hay, const char *needle) {
    kv_u32 i;
    if (!hay) return 0;
    if (!needle || !needle[0]) return hay;
    for (i = 0; hay[i]; i++) {
        kv_u32 j = 0;
        while (needle[j] && hay[i + j] && hay[i + j] == needle[j]) j++;
        if (!needle[j]) return hay + i;
        if (!hay[i + j]) break;
    }
    return 0;
}

/* One number into the buffer: unsigned value, decimal/hex/binary. */
static void sn_num(char *buf, kv_u32 *o, kv_u32 size, kv_u32 v, int base,
                   int upper, int neg, int zero, kv_u32 width) {
    char tmp[16];
    int n = 0, i;
    do {
        int d = (int)(v % (kv_u32)base);
        tmp[n++] = (char)(d < 10 ? '0' + d
                                 : (upper ? 'A' : 'a') + d - 10);
        v /= (kv_u32)base;
    } while (v && n < (int)sizeof(tmp));
    if (neg) tmp[n++] = '-';
    /* left padding, then the digits; never truncate mid-number */
    if (width > (kv_u32)n) {
        kv_u32 pad = width - (kv_u32)n;
        char pc = zero ? '0' : ' ';
        if (zero && neg) {                       /* "-0042", not "00-42" */
            if (*o + 1 < size) buf[(*o)++] = tmp[--n];
            pad = width - (kv_u32)n - 1;
            while (pad-- && *o + 1 < size) buf[(*o)++] = '0';
        } else {
            while (pad-- && *o + 1 < size) buf[(*o)++] = pc;
        }
    }
    for (i = n - 1; i >= 0 && *o + 1 < size; i--) buf[(*o)++] = tmp[i];
}

void kv_snprintf(char *buf, kv_u32 size, const char *fmt, ...) {
    va_list ap;
    kv_u32 o = 0;
    if (!buf || !size) return;
    buf[0] = 0;
    if (!fmt) return;
    va_start(ap, fmt);
    for (; *fmt && o + 1 < size; fmt++) {
        int zero = 0;
        kv_u32 width = 0;
        if (*fmt != '%') { buf[o++] = *fmt; continue; }
        fmt++;
        if (*fmt == '0') { zero = 1; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (kv_u32)(*fmt - '0');
            fmt++;
        }
        switch (*fmt) {
        case 'd': case 'i': {
            kv_u32 u = va_arg(ap, kv_u32);
            int neg = (int)u < 0;
            if (neg) u = 0 - u;          /* unsigned wrap: no libgcc */
            sn_num(buf, &o, size, u, 10, 0, neg, zero, width);
            break;
        }
        case 'u':
            sn_num(buf, &o, size, va_arg(ap, kv_u32), 10, 0, 0, zero, width);
            break;
        case 'x': case 'X': case 'p': {
            kv_u32 v = va_arg(ap, kv_u32);
            if (*fmt == 'p' && o + 2 < size) { buf[o++] = '0'; buf[o++] = 'x'; }
            sn_num(buf, &o, size, v, 16, *fmt == 'X', 0, zero, width);
            break;
        }
        case 'b':
            sn_num(buf, &o, size, va_arg(ap, kv_u32), 2, 0, 0, zero, width);
            break;
        case 'c':
            buf[o++] = (char)va_arg(ap, int);
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            while (*s && o + 1 < size) buf[o++] = *s++;
            break;
        }
        case '%':
            buf[o++] = '%';
            break;
        default:                       /* unknown: echo it verbatim */
            if (o + 2 < size) { buf[o++] = '%'; buf[o++] = *fmt; }
            break;
        }
    }
    buf[o] = 0;
    va_end(ap);
}

/* ---------- files ---------- */

#define RT_FILES 4

struct kv_file {
    int   used;
    int   mode;            /* 0 = "r", 1 = "w", 2 = "a" */
    kv_u32 size, pos;
    char  name[64];
    char *buf;             /* KV_FILE_MAX bytes from kv_api_t::alloc */
};
static struct kv_file rt_files[RT_FILES];

kv_file_t *kv_fopen(const char *name, const char *mode) {
    int i, m;
    kv_i32 got;
    struct kv_file *f;
    if (!rt || !rt->file_read || !name || !name[0] || !mode) return 0;
    m = (mode[0] == 'w') ? 1 : (mode[0] == 'a' ? 2 : 0);
    for (i = 0; i < RT_FILES; i++) if (!rt_files[i].used) break;
    if (i == RT_FILES) return 0;
    f = &rt_files[i];
    f->buf = (char *)rt->alloc ? (char *)rt->alloc(KV_FILE_MAX) : 0;
    if (!f->buf) return 0;
    f->size = f->pos = 0;
    got = rt->file_read(name, f->buf, KV_FILE_MAX);
    if (m == 0) {                       /* "r": the file must exist */
        if (got < 0) { rt->release(f->buf); f->buf = 0; return 0; }
        f->size = (kv_u32)got;
    } else {
        /* "w" truncates, "a" keeps whatever was there (0 if none) */
        f->size = (m == 2 && got > 0) ? (kv_u32)got : 0;
    }
    f->mode = m;
    f->pos = (m == 0) ? 0 : f->size;   /* "r" starts at the top,
                                          "a" at the end, "w" at 0   */
    f->used = 1;
    f->name[0] = 0;
    for (i = 0; name[i] && i < (int)sizeof(f->name) - 1; i++)
        f->name[i] = name[i];
    f->name[i] = 0;
    return f;
}

int kv_fclose(kv_file_t *f) {
    int rc = 0;
    if (!f || !f->used) return -1;
    if (f->mode != 0 && rt->file_write) {         /* flush "w" and "a" */
        if (rt->file_write(f->name, f->buf, f->size) < 0) rc = -1;
    }
    if (rt->release) rt->release(f->buf);
    f->buf = 0;
    f->used = 0;
    return rc;
}

kv_i32 kv_fread(kv_file_t *f, void *buf, kv_u32 n) {
    kv_u32 left;
    if (!f || !f->used || !buf) return -1;
    left = f->size - f->pos;
    if (n > left) n = left;
    if (rt->mem_copy) rt->mem_copy(buf, f->buf + f->pos, n);
    f->pos += n;
    return (kv_i32)n;
}

kv_i32 kv_fwrite(kv_file_t *f, const void *buf, kv_u32 n) {
    if (!f || !f->used || !buf || f->mode == 0) return -1;
    if (f->pos + n > KV_FILE_MAX) return -1;
    if (rt->mem_copy) rt->mem_copy(f->buf + f->pos, buf, n);
    f->pos += n;
    if (f->pos > f->size) f->size = f->pos;
    return (kv_i32)n;
}

const char *kv_fgets(kv_file_t *f, char *buf, kv_u32 size) {
    kv_u32 o = 0;
    if (!f || !f->used || !buf || !size) return 0;
    if (f->pos >= f->size) return 0;
    while (f->pos < f->size && o + 1 < size) {
        char c = f->buf[f->pos++];
        if (c == '\n') break;
        buf[o++] = c;
    }
    buf[o] = 0;
    return buf;
}

/* ---------- timers ---------- */

#define RT_TIMERS 8

static struct {
    int    id;             /* 0 = free slot */
    kv_u32 interval, acc;
} rt_timers[RT_TIMERS];

int kv_set_timer(int id, kv_u32 interval_ms) {
    int i, free_slot = -1;
    if (!id || !interval_ms) return 0;
    for (i = 0; i < RT_TIMERS; i++) {
        if (rt_timers[i].id == id) {
            rt_timers[i].interval = interval_ms;
            rt_timers[i].acc = 0;
            return 1;
        }
        if (!rt_timers[i].id && free_slot < 0) free_slot = i;
    }
    if (free_slot < 0) return 0;
    rt_timers[free_slot].id = id;
    rt_timers[free_slot].interval = interval_ms;
    rt_timers[free_slot].acc = 0;
    return 1;
}

void kv_kill_timer(int id) {
    int i;
    for (i = 0; i < RT_TIMERS; i++)
        if (rt_timers[i].id == id) { rt_timers[i].id = 0; return; }
}

int kv_timer_poll(kv_u32 delta_ms) {
    int i;
    for (i = 0; i < RT_TIMERS; i++) {
        if (!rt_timers[i].id) continue;
        rt_timers[i].acc += delta_ms;
        if (rt_timers[i].acc >= rt_timers[i].interval) {
            rt_timers[i].acc -= rt_timers[i].interval;
            return rt_timers[i].id;
        }
    }
    return 0;
}
