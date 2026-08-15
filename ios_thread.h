// vi: ts=4:sts=4:sw=4:et:syn=no:nu:noai:nosi
#ifndef __IOS_THREAD_H__
#define __IOS_THREAD_H__

#include "io.h"

struct ios_thread_args {
    struct ios *ios;
    volatile _Atomic(int) *do_exit;
    int exit_code;
};
void *ios_thread(void *arg);

#endif
