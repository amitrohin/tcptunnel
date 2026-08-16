#ifndef __EXIT_EV_H__
#define __EXIT_EV_H__

#include <stdatomic.h>

struct exit_ev {
    int pipe[2];
    _Atomic(int) signalled;
};
#define EXIT_EV_PREINITIALIZER { \
    .pipe = {-1, -1}, .signalled = ATOMIC_VAR_INIT(0) \
}

int exit_ev_init(struct exit_ev *ev);
void exit_ev_fini(struct exit_ev *ev);
void exit_ev_set(struct exit_ev *ev);

#define exit_ev_signalled(ev)   atomic_load(&(ev)->signalled)
#define exit_ev_signaled(ev)    exit_ev_signalled(ev)
#define exit_ev_fd(ev)          ((ev)->pipe[0])

#endif
// vi: ts=4:sts=4:sw=4:et:noai:nosi:nu:syn=off
