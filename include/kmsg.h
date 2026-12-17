/* ============================================================
 *  KvantOS - kernel message queue (kmsg)
 *
 *  The shell posts application events here (kv_msg_t from kvapp.h)
 *  and kapp.c drains the queue in dispatch order. A single queue
 *  per application keeps the Win32 contract: handlers run one at a
 *  time, a handler may post follow-ups, and a modal loop can drain
 *  the queue itself without re-entering the shell.
 *
 *  The module is deliberately standalone: kvapp.h types only, no
 *  kernel dependencies, so host tests can exercise the ring.
 * ============================================================ */
#ifndef _KVANT_KMSG_H
#define _KVANT_KMSG_H

#include "kvapp.h"

#define KMSG_Q_CAP 32   /* power of two; input bursts stay ordered */

/* Append one message. Returns 0 when the queue is full (the caller
   decides: drop, retry, or dispatch directly). */
int  kmsg_post(const kv_msg_t *m);

/* Pop the oldest message into *out. Returns 0 when empty. */
int  kmsg_pop(kv_msg_t *out);

/* How many messages are waiting (0 = empty). */
int  kmsg_count(void);

/* Drop everything — used when an application unloads. */
void kmsg_reset(void);

#endif /* _KVANT_KMSG_H */
