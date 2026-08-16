#define _GNU_SOURCE
#include <stdlib.h>
#include <stdio.h>
#include <assert.h>
#include <limits.h>
#include <inttypes.h>
#include <unistd.h>
#include <sys/uio.h>
#include <fcntl.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <ctype.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <locale.h>
#include <syslog.h>
#include <sys/types.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <signal.h>
#include <stdatomic.h>
#include <pthread.h>

#include "foo.h"
#include "tuntap.h"
#include "io.h"
#include "exit_ev.h"
#include "ios_thread.h"

static char const *progname, *hostname;
static char hostname_buf[64];

static int s2int(char const *str, int *num);
static int setnonblock(int fd, int nonblock);

static char const optstring[] = "dhsw:";
static int server;

static int tun_fd = -1;
static int tun_ifno = -1;
static char tun_ifname[IFNAMSIZ];

static int net_fd = -1;
static char addr[INET_ADDRSTRLEN];
static int port = 37465;
static struct sockaddr_in sa;
static socklen_t salen;

static __attribute__((noreturn)) void usage(int exitcode) {
    printf("Usage: %s [-h] [-d] [-s] [-w tun] addr:port\n", progname);
    exit(exitcode);
}

static struct exit_ev exit_ev = EXIT_EV_PREINITIALIZER;
static void sigexit_handler(int signo) {
    exit_ev_set(&exit_ev);
}

int main(int argc, char *argv[]) {
    thread_name = "main";
    log_fp = stderr;
    set_logmask(LOG_UPTO(LOG_ERR));

    progname = strrchr(argv[0], '/');
    if (!progname)
        progname = argv[0];
    else
        progname++;
    if (gethostname(hostname_buf, sizeof hostname_buf - 1))
        egoto2(E0, errno, "gethostname()");
    do {
        char *p = strchr(hostname_buf, '.');
        if (p)
            *p = '\0';
    } while (0);
    hostname = hostname_buf;
    if (!setlocale(LC_ALL, ""))
        egoto(E0, "setlocale() failed.");
    opterr = 0;
    for (int c; (c = getopt(argc, argv, optstring)) != -1; ) {
        switch (c) {
            case 'd':
                set_logmask(LOG_UPTO(LOG_DEBUG));
                break;
            case 'h':
                usage(0);
            case 's':
                server = 1;
                break;
            case 'w':
                if (s2int(optarg, &tun_ifno))
                    goto E0;
                break;
            case ':':
                egoto(E0, "Option '-%c' requires an argument.", optopt);
            case '?':
            default:
                egoto(E0, "Unknown parameter '-%c'.", optopt);
        }
    }
    argc -= optind;
    argv += optind;
    if (argc != 1)
        usage(1);

    tun_fd = tuntap_open(tun_ifno, TUNTAP_MODE_ETHERNET, tun_ifname,
        sizeof tun_ifname);
    sa.sin_family = AF_INET;
    do {
        char *p = strrchr(argv[0], ':');
        if (p) {
            *p++ = '\0';
            if (s2int(p, &port))
                goto E0;
        }
        if (inet_pton(AF_INET, argv[0], &sa.sin_addr) != 1)
            egoto2(E0, errno, "inet_pton(AF_INET, \"%s\")", argv[0]);
        if (!inet_ntop(AF_INET, &sa.sin_addr, addr, sizeof addr))
            egoto2(E0, errno, "inet_ntop(AF_INET, ...)");
    } while (0);
    sa.sin_port = htons(port);
    net_fd = socket(PF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (net_fd < 0)
        egoto2(E0, errno, "socket()");
    salen = sizeof sa;
    if (server) {
        int optval = 1;
        if (setsockopt(net_fd, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof optval))
            egoto2(E0, errno, "setsockopt(): SO_REUSEADDR");
        if (bind(net_fd, (struct sockaddr *)&sa, salen))
            egoto2(E0, errno, "bind({%s:%d})", addr, port);
        if (listen(net_fd, 5))
            egoto2(E0, errno, "listen()");
        do {
            int fd = accept(net_fd, (struct sockaddr *)&sa, &salen);
            if (fd < 0)
                egoto2(E0, errno, "accept()");
            close(net_fd);
            net_fd = fd;
        } while (0);
    } else
        if (connect(net_fd, (struct sockaddr *)&sa, salen))
            egoto2(E0, errno, "connect({%s:%d})", addr, port);
    do {
        int optval = 1;
        if (setsockopt(net_fd, IPPROTO_TCP, TCP_NODELAY, &optval, sizeof optval))
            egoto2(E0, errno, "setsockopt(): TCP_NODELAY");
    } while (0);
    if (setnonblock(net_fd, 1))
        goto E0;
    if (setnonblock(tun_fd, 1))
        goto E0;
    dlog("tun_fd=%d, net_fd=%d\n", tun_fd, net_fd);

    exit_ev_init(&exit_ev);

    /* [!] EPIPE ещё и прилетает как SIGPIPE, который по умолчанию завершает
     * процесс. Не надо нам сигналов. */
    signal(SIGPIPE, SIG_IGN);

    struct sigaction sa;
    sa.sa_handler = sigexit_handler;
    sa.sa_flags = 0;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGHUP, &sa, NULL))
        egoto2(E0, errno, "sigaction(SIGHUP)");
    if (sigaction(SIGINT, &sa, NULL))
        egoto2(E0, errno, "sigaction(SIGINT)");
    if (sigaction(SIGTERM, &sa, NULL))
        egoto2(E0, errno, "sigaction(SIGTERM)");

    sigset_t ss_old, ss_block;
    sigemptyset(&ss_block);
    sigaddset(&ss_block, SIGHUP);
    sigaddset(&ss_block, SIGINT);
    sigaddset(&ss_block, SIGTERM);

#define IOS_THREAD_DATA_INITIALIZER( \
        var, name, exit_event, src_type, src_fd, dst_type, dst_fd \
    ) { \
        .iod = { \
            {.type = src_type, .fd = src_fd, .flags = IOD_R}, \
            {.type = dst_type, .fd = dst_fd, .flags = IOD_W}, \
        }, \
        .ios = { \
            .iod = { \
                &var.iod[0], \
                &var.iod[1], \
            }, \
            .iob = { \
                .iofrq = TAILQ_HEAD_INITIALIZER(var.ios.iob.iofrq), \
                .iofrq_len = 0, \
                .flags = 0, \
                .mem = {0}, \
            }, \
        }, \
        .arg = { \
            .thread_name = name, \
            .ios = &var.ios, \
            .exit_ev = exit_event, \
        }, \
    }

    _Alignas(64) struct {
        struct iod iod[2];
        struct ios ios;
        struct ios_thread_arg arg;
    }
    tun2tcp = IOS_THREAD_DATA_INITIALIZER(
        tun2tcp, "tun2tcp", &exit_ev, IOD_TUN, tun_fd, IOD_TCP, net_fd
    ), 
    tcp2tun = IOS_THREAD_DATA_INITIALIZER(
        tcp2tun, "tcp2tun", &exit_ev, IOD_TCP, net_fd, IOD_TUN, tun_fd
    );

    do {
        __label__ E1;
        struct {
            pthread_t tid;
            void *(*func)(void *arg);
            void *arg;
#define TF_TID_VALID    1
#define TF_RESULT_VALID 2
            int flags;
            int exit_code;
        } threads[] = {
            {.func = ios_thread, .arg = &tun2tcp.arg, .flags = 0, .exit_code = -1},
            {.func = ios_thread, .arg = &tcp2tun.arg, .flags = 0, .exit_code = -1},
        };

        pthread_sigmask(SIG_BLOCK, &ss_block, &ss_old);

        for (int i = 0; i < sizeof threads/sizeof threads[0]; i++) {
            int erno = pthread_create(&threads[i].tid, NULL, threads[i].func, threads[i].arg);
            if (erno)
                egoto2(E1, erno, "pthread_create()");
            threads[i].flags |= TF_TID_VALID;
        }

        pthread_sigmask(SIG_SETMASK, &ss_old, NULL);

        for (int i = 0; i < sizeof threads/sizeof threads[0]; i++) {
            void *result = NULL;
            int erno = pthread_join(threads[i].tid, &result);
            if (erno)
                egoto2(E1, erno, "pthread_join()");
            threads[i].flags &= ~TF_TID_VALID;
            if (result == PTHREAD_CANCELED)
                dlog("thread %d canceled", i);
            else {
                threads[i].exit_code = *(int *)result;
                threads[i].flags |= TF_RESULT_VALID;
                dlog("thread %d exit_code = %d\n", i, threads[i].exit_code);
            }
        }
        break;

    E1: pthread_sigmask(SIG_SETMASK, &ss_old, NULL);
        exit_ev_set(&exit_ev);
        for (int i = 0; i < sizeof threads/sizeof threads[0]; i++) {
            if (!(threads[i].flags & TF_TID_VALID))
                continue;
            int erno = pthread_join(threads[i].tid, NULL);
            if (erno)
                log(LOG_WARNING, "pthread_join(): %s", strerror(erno));
        }
        goto E0;
    } while (0);

    exit_ev_fini(&exit_ev);
    close(tun_fd);
    close(net_fd);
    dlog("EXIT_SUCCESS");
    return 0;

E0: exit_ev_fini(&exit_ev);
    if (net_fd != -1)
        close(net_fd);
    if (tun_fd != -1)
        close(tun_fd);
    dlog("EXIT_FAILURE");
    return 1;
}

static int s2int(char const *str, int *num) {
    char *endp;
    long ld;

    errno = 0; 
    ld = strtol(str, &endp, 10); 
    if (*endp)
        eret(1, "Unable get number from '%s'. Illegal char: '%c'.",
            str, *endp);
    if (errno)
        eret2(1, errno, "strtol(): %s", str);
    if (ld < INT_MIN || ld > INT_MAX)
        eret(1, "Number does not fit in int [%d, %d]: %ld",
            INT_MIN, INT_MAX, ld);
    if (num)
        *num = ld;
    return 0;
}

static int setnonblock(int fd, int nonblock) {
    int flags = fcntl(fd, F_GETFL);
    if (flags == -1)
        eret2(-1, errno, "fcntl(%d, F_GETFL)", fd);
    if (nonblock)
        flags |= O_NONBLOCK;
    else
        flags &= ~O_NONBLOCK;
    if (fcntl(fd, F_SETFL, flags))
        eret2(-1, errno, "fcntl(%d, F_SETFL, +O_NONBLOCK)", fd);
    return 0;
}

// vi: ts=4:sts=4:sw=4:et:syn=no:nu:noai:nosi
