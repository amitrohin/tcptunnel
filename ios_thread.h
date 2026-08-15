// vi: ts=4:sts=4:sw=4:et:syn=no:nu:noai:nosi
#ifndef __IOS_THREAD_H__
#define __IOS_THREAD_H__

#include "io.h"

struct ios_thread_args {
    char *thread_name;
    struct ios *ios;
    int exit_fd;
    int exit_code;
};
void *ios_thread(void *arg);

#endif
