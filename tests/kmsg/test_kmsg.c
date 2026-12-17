/* Host tests for the kernel message queue: FIFO order, wrap-around,
   overflow policy, reset. ASan/UBSan, no I/O beyond the PASS line. */
#include <assert.h>
#include <stdio.h>
#include "kmsg.h"

static kv_msg_t msg(kv_u32 type, kv_u32 wparam) {
    kv_msg_t m;
    m.type = type; m.window = 0; m.x = 0; m.y = 0;
    m.wparam = wparam; m.lparam = 0;
    return m;
}

static int post(kv_u32 type, kv_u32 wparam) {
    kv_msg_t m = msg(type, wparam);
    return kmsg_post(&m);
}

int main(void) {
    kv_msg_t m;
    int i;

    /* empty to start */
    assert(kmsg_count() == 0);
    assert(!kmsg_pop(&m));

    /* FIFO order: the shell sees events exactly as posted */
    assert(post(KV_MSG_PAINT, 0));
    assert(post(KV_MSG_KEYDOWN, 'a'));
    assert(post(KV_MSG_TICK, 16));
    assert(kmsg_count() == 3);
    assert(kmsg_pop(&m) && m.type == KV_MSG_PAINT);
    assert(kmsg_pop(&m) && m.type == KV_MSG_KEYDOWN && m.wparam == 'a');
    assert(kmsg_pop(&m) && m.type == KV_MSG_TICK && m.wparam == 16);
    assert(kmsg_count() == 0);

    /* wrap-around: repeated fill/drain cycles move the ring indices */
    for (i = 0; i < 3; i++) {
        int j;
        for (j = 0; j < KMSG_Q_CAP; j++)
            assert(post(KV_MSG_TICK, (kv_u32)j));
        assert(kmsg_count() == KMSG_Q_CAP);
        for (j = 0; j < KMSG_Q_CAP; j++) {
            assert(kmsg_pop(&m));
            assert(m.type == KV_MSG_TICK && m.wparam == (kv_u32)j);
        }
        assert(kmsg_count() == 0);
    }

    /* overflow: the ring refuses instead of clobbering queued input */
    for (i = 0; i < KMSG_Q_CAP; i++)
        assert(post(KV_MSG_PAINT, 0));
    assert(!post(KV_MSG_CLOSE, 0));        /* full */
    assert(kmsg_count() == KMSG_Q_CAP);
    assert(kmsg_pop(&m) && m.type == KV_MSG_PAINT);   /* oldest survives */

    /* reset drops everything (application unload) */
    assert(post(KV_MSG_CLOSE, 0));
    kmsg_reset();
    assert(kmsg_count() == 0 && !kmsg_pop(&m));

    /* null arguments are refused, not dereferenced */
    assert(!kmsg_post(0));
    assert(!kmsg_pop(0));

    puts("kmsg: FIFO order, wrap-around, overflow policy, reset PASS");
    return 0;
}
