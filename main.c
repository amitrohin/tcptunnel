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

#include "foo.h"
#include "tuntap.h"
#include "io.h"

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

static sig_atomic_t do_exit = 0;
static void sigexit_handler(int signo) {
    do_exit = 1;
}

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


    struct iod iod_tun = {
        .type = IOD_TUN,
        .fd = tun_fd,
        .flags = IOD_R|IOD_W,
    };
    struct iod iod_tcp = {
        .type = IOD_TCP,
        .fd = net_fd,
        .flags = IOD_R|IOD_W,
    };
    struct ios ios_tun = {
        .iod = {&iod_tun, &iod_tcp},
        .iob = {
            .iofrq = TAILQ_HEAD_INITIALIZER(ios_tun.iob.iofrq),
            .iofrq_len = 0,
            .flags = 0,
            .mem = {0},
        },
    };
    struct ios ios_tcp = {
        .iod = {&iod_tcp, &iod_tun},
        .iob = {
            .iofrq = TAILQ_HEAD_INITIALIZER(ios_tcp.iob.iofrq),
            .iofrq_len = 0,
            .flags = 0,
            .mem = {0},
        },
    };
    struct ios *const ios[2] = {&ios_tun, &ios_tcp};
    fd_set rfds, wfds;
    struct timeval tv, *tvp;

    int max, nfd;
    for (;;) {
        dlog("===>>> Новая итерация.");
        max = -1;
        FD_ZERO(&rfds);
        FD_ZERO(&wfds);
        for (int i = 0; i < (int)(sizeof ios/sizeof ios[0]); i++) {
            dprintf("ios[%d] -> ", i);
            ios_dump(ios[i], 0, "\n");

            if (ios[i]->iod[0]->flags & IOD_R) {
                if (ios[i]->iod[1]->flags & IOD_W) {
                    if (!(ios[i]->iob.flags & IOB_NOFREEMEM)) {
                        FD_SET(ios[i]->iod[0]->fd, &rfds);
                        if (max < ios[i]->iod[0]->fd)
                            max = ios[i]->iod[0]->fd;
                    }
                }
            }
            if (ios[i]->iod[1]->flags & IOD_W) {
                if (ios[i]->iob.iofrq_len) {
                    struct iofr *p = TAILQ_FIRST(&ios[i]->iob.iofrq);
                    assert(p);
                    switch (p->iofr_state) {
                        case IOFR_NEW:
                            abort();
                        case IOFR_RECEIVING_HDR:
                        case IOFR_RECEIVING:
                            break;
                        case IOFR_RECEIVED:
                            abort();
                        case IOFR_READY:
                        case IOFR_SENDING:
                            FD_SET(ios[i]->iod[1]->fd, &wfds);
                            if (max < ios[i]->iod[1]->fd)
                                max = ios[i]->iod[1]->fd;
                            break;
                        case IOFR_SENT:
                            abort();
                        default:
                            abort();
                    }
                }
            }
        }
        if (max == -1)
            break;
        {
            char const *sep;
            fmemopen_ex_reset(&tmpfmemctl);
            fprintf(tmpfp, "select(%d, rfds={", max + 1);
            sep = "";
            for (int i = 0; i < max + 1; i++)
                if (FD_ISSET(i, &rfds)) {
                    fprintf(tmpfp, "%s%d", sep, i);
                    sep = ",";
                }
            fprintf(tmpfp, "}, wfds={");
            sep = "";
            for (int i = 0; i < max + 1; i++)
                if (FD_ISSET(i, &wfds)) {
                    fprintf(tmpfp, "%s%d", sep, i);
                    sep = ",";
                }
            fprintf(tmpfp, "}, 0, 0)");
            dlog("--> %s", tmpbuf);
        }
        tvp = NULL;
        if (do_exit) {
            tv.tv_sec = 3;
            tv.tv_usec = 0;
            tvp = &tv;
        }
        nfd = select(max + 1, &rfds, &wfds, NULL, tvp);
        {
            char const *sep;
            fmemopen_ex_reset(&tmpfmemctl);
            fprintf(tmpfp, "select(%d, rfds={", max + 1);
            sep = "";
            for (int i = 0; i < max + 1; i++)
                if (FD_ISSET(i, &rfds)) {
                    fprintf(tmpfp, "%s%d", sep, i);
                    sep = ",";
                }
            fprintf(tmpfp, "}, wfds={");
            sep = "";
            for (int i = 0; i < max + 1; i++)
                if (FD_ISSET(i, &wfds)) {
                    fprintf(tmpfp, "%s%d", sep, i);
                    sep = ",";
                }
            fprintf(tmpfp, "}, 0, 0): nfd=%d", nfd);
            dlog("--> %s", tmpbuf);
        }
        if (nfd < 0) {
            if (errno == EINTR) {
                do_exit = 1;
                for (int i = 0; i < (int)(sizeof ios/sizeof ios[0]); i++)
                    for (int k = 0; k < 2; k++) {
                        if (!(ios[i]->iod[k]->flags & IOD_R))
                            continue;
                        if (iod_shutdown(ios[i]->iod[k], SHUT_RD)) {
                            ios[i]->iod[k]->flags &= ~IOD_R;
                            elog2(errno, "iod_shutdown(SHUT_RD): iod={type=%s,fd=%d,flags=%d}",
                                iod_strtype_map[ios[i]->iod[k]->type],
                                ios[i]->iod[k]->fd, ios[i]->iod[k]->flags);
                        }
                    }
                continue;
            }
            egoto2(E0, errno, "select()");
        }
        if (!nfd) {
            if (do_exit) {
                dlog("Таймаут при завершении, выходим принудительно.");
                break;
            }
            continue;
        }
        for (int i = 0; i < (int)(sizeof ios/sizeof ios[0]); i++)
            if (FD_ISSET(ios[i]->iod[1]->fd, &wfds)) {
                while (1) {
                    struct iofr *p;
                    int bw;

                    bw = ios_write(ios[i], &p);
                    if (bw < 0)
                        dlog2(errno, "ios_write(): [%d] -> %d", i, bw);
                    else
                        dlog("ios_write(): [%d] -> %d", i, bw);
                    dprintf("ios[%d] -> ", i);
                    ios_dump(ios[i], 0, "\n");

                    if (bw < 0) {
                        if (errno == EAGAIN)
                            break;
                        if (errno == EINTR) {
                            do_exit = 1;
                            for (int k = 0; k < 2; k++)
                                if (iod_shutdown(ios[i]->iod[k], SHUT_RD)) {
                                    ios[i]->iod[k]->flags &= ~IOD_R;
                                    elog2(errno, "iod_shutdown(SHUT_RD): iod={type=%s,fd=%d,flags=%d}",
                                        iod_strtype_map[ios[i]->iod[k]->type],
                                        ios[i]->iod[k]->fd, ios[i]->iod[k]->flags);
                                }
                            iob_free_head(&ios[i]->iob);
                            break;
                        }
                        if (errno == EPIPE) {
                            ios[i]->iod[1]->flags &= ~IOD_W;
                            if (iod_shutdown(ios[i]->iod[0], SHUT_RD)) {
                                ios[i]->iod[0]->flags &= ~IOD_R;
                                elog2(errno, "iod_shutdown(SHUT_RD): iod={type=%s,fd=%d,flags=%d}",
                                    iod_strtype_map[ios[i]->iod[0]->type],
                                    ios[i]->iod[0]->fd, ios[i]->iod[0]->flags);
                            }
                            iob_free_all(&ios[i]->iob);
                            break;    
                        }
                        iob_free_all(&ios[i]->iob);
                        egoto2(E0, errno, "ios_write(): -> %d", ios[i]->iod[1]->fd);
                    }
                    if (!bw) {
                        dlog("[%d]: {type=%s,fd=%d,flags=%d}: Нет данных для отправки.",
                            i, iod_strtype_map[ios[i]->iod[1]->type],
                            ios[i]->iod[1]->fd, ios[i]->iod[1]->flags);
                        assert(!p);
                        /* если нет данных для отправки и читающая сторона закрыта
                         * мы тоже закрываем наш пишущий дескриптор.
                         */
                        if (!(ios[i]->iod[0]->flags & IOD_R)) {
                            if (iod_shutdown(ios[i]->iod[1], SHUT_WR)) {
                                ios[i]->iod[1]->flags &= ~IOD_W;
                                elog2(errno, "iod_shutdown(SHUT_WR): iod={type=%s,fd=%d,flags=%d}",
                                    iod_strtype_map[ios[i]->iod[1]->type],
                                    ios[i]->iod[1]->fd, ios[i]->iod[1]->flags);
                            }
                        }
                        break;
                    }
                    dlog("[%d]: fr_size=%d -> {type=%s,fd=%d,flags=%d}: Пакет отправлен.",
                        i, bw, iod_strtype_map[ios[i]->iod[1]->type],
                        ios[i]->iod[1]->fd, ios[i]->iod[1]->flags);
                    assert(p);
                    iob_free_head(&ios[i]->iob);
                }
            }
        for (int i = 0; i < (int)(sizeof ios/sizeof ios[0]); i++)
            if (FD_ISSET(ios[i]->iod[0]->fd, &rfds)) {
                while (1) {
                    struct iofr *p;
                    int br;
                    
                    br = ios_read(ios[i], &p);
                    if (br < 0)
                        dlog2(errno, "ios_read(): [%d] <- %d", i, br);
                    else
                        dlog("ios_read(): [%d] <- %d", i, br);
                    dprintf("ios[%d] -> ", i);
                    ios_dump(ios[i], 0, "\n");

                    if (br < 0) {
                        if (errno == EAGAIN)
                            break;
                        if (errno == ENOSPC) {
                            assert(!p);
                            assert(ios[i]->iob.flags & IOB_NOFREEMEM);
                            assert(ios[i]->iob.iofrq_len > 0);
                            break;
                        }
                        if (errno == EINTR) {
                            do_exit = 1;
                            for (int k = 0; k < 2; k++)
                                if (iod_shutdown(ios[i]->iod[k], SHUT_RD)) {
                                    ios[i]->iod[k]->flags &= ~IOD_R;
                                    elog2(errno, "iod_shutdown(SHUT_RD): {type=%s,fd=%d,flags=%d}",
                                        iod_strtype_map[ios[i]->iod[k]->type],
                                        ios[i]->iod[k]->fd, ios[i]->iod[k]->flags);
                                }
                            if (p)
                                iob_free_tail(&ios[i]->iob);
                            break;
                        }
                        ios[i]->iod[0]->flags &= ~IOD_R;
                        dlog("ios_read(): {type=%s,fd=%d,flags=%d}: Закрываем на чтение.",
                            iod_strtype_map[ios[i]->iod[0]->type], ios[i]->iod[0]->fd,
                            ios[i]->iod[0]->flags);
                        if (p)
                            iob_free_tail(&ios[i]->iob);
                        break;
                    } 
                    if (!br) {
                        ios[i]->iod[0]->flags &= ~IOD_R;
                        dlog("ios_read(): {type=%s,fd=%d,flags=%d}: Закрываем на чтение.",
                            iod_strtype_map[ios[i]->iod[0]->type], ios[i]->iod[0]->fd,
                            ios[i]->iod[0]->flags);
                        if (iod_shutdown(ios[i]->iod[1], SHUT_RD)) {
                            ios[i]->iod[1]->flags &= ~IOD_R;
                            elog2(errno, "iod_shutdown(SHUT_RD): {type=%s,fd=%d,flags=%d}",
                                iod_strtype_map[ios[i]->iod[1]->type], ios[i]->iod[1]->fd,
                                ios[i]->iod[1]->flags);
                        }
                        if (p) {
                            switch (p->iofr_state) {
                                case IOFR_NEW:
                                    abort();
                                case IOFR_RECEIVING_HDR:
                                case IOFR_RECEIVING:
                                    iob_free_tail(&ios[i]->iob);
                                    p = NULL;
                                    break;
                                case IOFR_RECEIVED:
                                case IOFR_READY:
                                case IOFR_SENDING:
                                case IOFR_SENT:
                                case IOFR_N:
                                    abort();
                            }
                        }
                        break;
                    }
                    dlog("[%d]: %d <- {type=%s,fd=%d,flags=%d}: Пакет получен.",
                        i, br, iod_strtype_map[ios[i]->iod[0]->type], ios[i]->iod[0]->fd,
                        ios[i]->iod[0]->flags);
                    iob_shrink(&ios[i]->iob);
                    assert(p);
                    assert(p->iofr_state == IOFR_READY);
                }
            }
    }

    close(tun_fd);
    close(net_fd);
    dlog("EXIT_SUCCESS");
    return 0;

E0: if (net_fd != -1)
        close(net_fd);
    if (tun_fd != -1)
        close(tun_fd);
    if (tmpfp)
        fclose(tmpfp);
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
