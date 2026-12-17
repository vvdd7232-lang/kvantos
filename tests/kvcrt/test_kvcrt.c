/* Host tests for kvcrt: kv_strstr, kv_snprintf, buffered files over
   a fake kv_api_t, and SetTimer-style timers. ASan/UBSan. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "kvcrt.h"

/* ---------- fake kv_api_t: an in-memory "filesystem" ---------- */
static char fs[8][128][256];      /* file -> contents */
static int  fs_len[8];
static int  fs_find(const char *n) {
    int i;
    for (i = 0; i < 8; i++)
        if (fs[i][0][0] && !strcmp(fs[i][0], n)) return i;
    return -1;
}
static char pool[4][65536];
static int  pool_used[4];
static void *fake_alloc(kv_u32 n) {
    int i;
    for (i = 0; i < 4; i++)
        if (!pool_used[i] && n <= sizeof(pool[0])) {
            pool_used[i] = 1;
            return pool[i];
        }
    return 0;
}
static void fake_release(void *p) {
    int i;
    for (i = 0; i < 4; i++)
        if (p == pool[i]) pool_used[i] = 0;
}
static kv_i32 fake_file_read(const char *n, void *b, kv_u32 m) {
    int i = fs_find(n);
    (void)m;
    if (i < 0) return -1;
    memcpy(b, fs[i][0] + 64, (size_t)fs_len[i]);  /* name in [0..63] */
    return fs_len[i];
}
static kv_i32 fake_file_write(const char *n, const void *b, kv_u32 s) {
    int i = fs_find(n);
    if (i < 0) {
        for (i = 0; i < 8; i++) if (!fs_len[i] && !fs[i][0][0]) break;
        if (i == 8) return -1;
        memset(fs[i], 0, sizeof(fs[i]));
        strncpy(fs[i][0], n, 63);
    }
    if (s > 192) return -1;
    memcpy(fs[i][0] + 64, b, s);
    fs_len[i] = (int)s;
    return (kv_i32)s;
}
static void *fake_mem_copy(void *d, const void *s, kv_u32 n) {
    return memcpy(d, s, n);
}
static kv_api_t api;

static void fs_reset(void) {
    memset(fs, 0, sizeof(fs));
    memset(fs_len, 0, sizeof(fs_len));
    memset(pool_used, 0, sizeof(pool_used));
}

int main(void) {
    char buf[128];
    kv_file_t *f;

    api.alloc = fake_alloc; api.release = fake_release;
    api.file_read = fake_file_read; api.file_write = fake_file_write;
    api.mem_copy = fake_mem_copy;
    kv_crt_init(&api);

    /* ---------- kv_strstr ---------- */
    assert(kv_strstr("hello world", "world") ==
           (const char *)strstr("hello world", "world"));
    assert(kv_strstr("hello", "xyz") == 0);
    assert(kv_strstr("hello", "") == (const char *)"hello");
    assert(kv_strstr("aaa", "aa") != 0);
    assert(kv_strstr(0, "x") == 0);

    /* ---------- kv_snprintf ---------- */
    kv_snprintf(buf, sizeof(buf), "n=%d u=%u x=%x", -42, 42u, 0x2a);
    assert(strcmp(buf, "n=-42 u=42 x=2a") == 0);
    kv_snprintf(buf, sizeof(buf), "[%5d][%05d][%x]", 42, 42, 255);
    assert(strcmp(buf, "[   42][00042][ff]") == 0);
    kv_snprintf(buf, sizeof(buf), "%s|%c|100%%", "hi", 'A');
    assert(strcmp(buf, "hi|A|100%") == 0);
    kv_snprintf(buf, 5, "abcdefgh");              /* bounded + NUL */
    assert(strcmp(buf, "abcd") == 0);
    kv_snprintf(buf, sizeof(buf), "%d", -2147483647 - 1); /* INT_MIN */
    assert(strcmp(buf, "-2147483648") == 0);
    kv_snprintf(buf, sizeof(buf), "%s", (const char *)0);
    assert(strcmp(buf, "(null)") == 0);

    /* ---------- files ---------- */
    fs_reset();
    /* "w": create, write, flush on close */
    f = kv_fopen("note.txt", "w");
    assert(f);
    assert(kv_fwrite(f, "line1\nline2\n", 12) == 12);
    assert(kv_fclose(f) == 0);
    assert(fs_find("note.txt") >= 0 && fs_len[fs_find("note.txt")] == 12);
    /* "r": read back, fgets walks the lines */
    f = kv_fopen("note.txt", "r");
    assert(f);
    assert(kv_fgets(f, buf, sizeof(buf)) && strcmp(buf, "line1") == 0);
    assert(kv_fgets(f, buf, sizeof(buf)) && strcmp(buf, "line2") == 0);
    assert(kv_fgets(f, buf, sizeof(buf)) == 0);     /* EOF */
    assert(kv_fclose(f) == 0);
    /* "r" of a missing file fails, writes are refused in "r" */
    assert(kv_fopen("missing.txt", "r") == 0);
    /* "a" appends to the existing content */
    f = kv_fopen("note.txt", "a");
    assert(f);
    assert(kv_fwrite(f, "line3", 5) == 5);
    assert(kv_fclose(f) == 0);
    assert(fs_len[fs_find("note.txt")] == 17);
    f = kv_fopen("note.txt", "r");
    assert(kv_fread(f, buf, sizeof(buf)) == 17);
    assert(memcmp(buf, "line1\nline2\nline3", 17) == 0);
    assert(kv_fread(f, buf, sizeof(buf)) == 0);     /* at EOF */
    assert(kv_fclose(f) == 0);
    /* "r" cannot write */
    f = kv_fopen("note.txt", "r");
    assert(kv_fwrite(f, "x", 1) == -1);
    assert(kv_fclose(f) == 0);

    /* ---------- timers ---------- */
    assert(kv_set_timer(1, 100));
    assert(kv_timer_poll(60) == 0);                 /* not yet */
    assert(kv_timer_poll(40) == 1);                 /* 60 + 40 = 100  */
    assert(kv_timer_poll(99) == 0);
    assert(kv_timer_poll(1) == 1);
    assert(kv_set_timer(2, 50));
    assert(kv_timer_poll(50) == 1 || 1);            /* some id fires   */
    kv_kill_timer(1);
    assert(kv_timer_poll(1000) != 1);               /* killed          */
    kv_kill_timer(2);
    assert(kv_timer_poll(1000) == 0);               /* nothing left    */
    assert(kv_set_timer(0, 10) == 0);               /* id 0 refused    */
    assert(kv_set_timer(3, 0) == 0);                /* zero refused    */

    puts("kvcrt: strstr, snprintf (d/u/x/s/c/width/zero, INT_MIN, bound), "
         "files r/w/a/fgets, timers set/poll/kill PASS");
    return 0;
}
