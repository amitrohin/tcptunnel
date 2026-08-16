// vi: ts=4:sts=4:sw=4:et:noai:nosi:nu:syn=off

#define _GNU_SOURCE 1
#include <unistd.h>
#include <fcntl.h>
#include <assert.h>

#include "foo.h"
#include "exit_ev.h"

int exit_ev_init(struct exit_ev *ev) {
    ev->signalled = ATOMIC_VAR_INIT(0);
    if (pipe2(ev->pipe, O_NONBLOCK))
        eret2(-1, errno, "pipe2()");
    return 0;
}

void exit_ev_fini(struct exit_ev *ev) {
    for (int i = 0; i < 2; i++) {
        if (ev->pipe[i] == -1)
            continue;
        close(ev->pipe[0]);
        ev->pipe[0] = -1;
    }
}

void exit_ev_set(struct exit_ev *ev) {
    if (!atomic_fetch_or(&ev->signalled, 1)) {
        int n = write(ev->pipe[1], "x", 1);
        if (n < 0) {
            elog2(errno, "write()");
            abort();
        }
        assert(n == 1);
    }
}
