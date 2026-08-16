// vi: ts=4:sts=4:sw=4:et:syn=no:nu:noai:nosi
#ifndef __IOS_THREAD_H__
#define __IOS_THREAD_H__

#include "io.h"
#include "exit_ev.h"

struct ios_thread_arg {
    char *thread_name;
    struct ios *ios;
    struct exit_ev *exit_ev;
    int exit_code;
};
void *ios_thread(void *arg);

#endif
