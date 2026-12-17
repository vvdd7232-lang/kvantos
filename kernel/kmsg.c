/* KvantOS - kernel message queue: a fixed ring of kv_msg_t.

   Keep this file free of kernel headers: tests/kmsg builds it on the
   host with plain gcc, next to its own tests. */
#include "kmsg.h"

static kv_msg_t q[KMSG_Q_CAP];
static unsigned head, tail;   /* head = next pop, tail = next push */
static unsigned n;            /* occupancy: a plain ring cannot tell
                                "empty" from "full" via head == tail */

int kmsg_post(const kv_msg_t *m) {
    if (!m) return 0;
    if (n >= KMSG_Q_CAP) return 0;             /* full: caller decides */
    q[tail] = *m;
    tail = (tail + 1) & (KMSG_Q_CAP - 1);
    n++;
    return 1;
}

int kmsg_pop(kv_msg_t *out) {
    if (!out || n == 0) return 0;
    *out = q[head];
    head = (head + 1) & (KMSG_Q_CAP - 1);
    n--;
    return 1;
}

int kmsg_count(void) {
    return (int)n;
}

void kmsg_reset(void) {
    head = tail = n = 0;
}
