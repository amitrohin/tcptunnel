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
#include "ios_thread.h"

static char const *progname, *hostname;
static char hostname_buf[64];

static int s2int(char const *str, int *num);
static int setnonblock(int fd, int nonblock);

static char const optstring[] = "dhsw:";
static int server;

static struct fmemctl tmpfmemctl;
static FILE *tmpfp;
static char tmpbuf[8192];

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

static volatile _Atomic(int) do_exit = ATOMIC_VAR_INIT(0);
static void sigexit_handler(int signo) {
    atomic_store(&do_exit, 1);
}

static pthread_t tid_tun, tid_tcp;
static int tid_tun_valid, tid_tcp_valid;

int main(int argc, char *argv[]) {
    log_fp = stderr;
    set_logmask(LOG_UPTO(LOG_ERR));
    elog("elog-test");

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
                dlog("dlog-test");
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

    tmpfp = fmemopen_ex(tmpbuf, sizeof tmpbuf, "w+", &tmpfmemctl);
    if (!tmpfp)
        egoto2(E0, errno, "fmemopen()");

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

    dlog("tun_fd=%d, net_fd=%d\n", tun_fd, net_fd);


    _Alignas(64) struct iod iod_tun = {
        .type = IOD_TUN,
        .fd = tun_fd,
        .flags = IOD_R|IOD_W,
    };
    _Alignas(64) struct iod iod_tcp = {
        .type = IOD_TCP,
        .fd = net_fd,
        .flags = IOD_R|IOD_W,
    };
    _Alignas(64) struct ios ios_tun = {
        .iod = {&iod_tun, &iod_tcp},
        .iob = {
            .iofrq = TAILQ_HEAD_INITIALIZER(ios_tun.iob.iofrq),
            .iofrq_len = 0,
            .flags = 0,
            .mem = {0},
        },
    };
    _Alignas(64) struct ios ios_tcp = {
        .iod = {&iod_tcp, &iod_tun},
        .iob = {
            .iofrq = TAILQ_HEAD_INITIALIZER(ios_tcp.iob.iofrq),
            .iofrq_len = 0,
            .flags = 0,
            .mem = {0},
        },
    };

    struct ios_thread_args iothr_args_tun = {
        .ios = &ios_tun, .do_exit = &do_exit,
    };
    if (pthread_create(&tid_tun, NULL, ios_thread, &iothr_args_tun))
        egoto2(E0, errno, "pthread_create()");
    tid_tun_valid = 1;

    struct ios_thread_args iothr_args_tcp = {
        .ios = &ios_tcp, .do_exit = &do_exit,
    };
    if (pthread_create(&tid_tcp, NULL, ios_thread, &iothr_args_tcp))
        egoto2(E0, errno, "pthread_create()");
    tid_tcp_valid = 1;


    do {
        int *tun_result, *tcp_result;

        if (pthread_join(tid_tun, (void **)&tun_result))
            egoto2(E0, errno, "pthread_join()");
        tid_tun_valid = 0;
        if (pthread_join(tid_tcp, (void **)&tcp_result))
            egoto2(E0, errno, "pthread_join()");
        tid_tcp_valid = 0;

        if (tun_result == PTHREAD_CANCELED)
            dlog("[thread tun2tcp] cancelled\n");
        else
            dlog("[thread tun2tcp] exit_code = %d\n", *tun_result);
        if (tcp_result == PTHREAD_CANCELED)
            dlog("[thread tcp2tun] cancelled\n");
        else
            dlog("[thread tcp2tun] exit_code = %d\n", *tcp_result);
    } while (0);

    close(tun_fd);
    close(net_fd);
    dlog("EXIT_SUCCESS");
    return 0;

E0: 
    if (net_fd != -1)
        close(net_fd);
    if (tun_fd != -1)
        close(tun_fd);
    if (tid_tun_valid)
        pthread_join(tid_tun, NULL);
    if (tid_tcp_valid)
        pthread_join(tid_tcp, NULL);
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
