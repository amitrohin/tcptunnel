// vi: ts=4:sts=4:sw=4:et:syn=no:nu:noai:nosi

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

#include "foo.h"
#include "io.h"
#include "ios_thread.h"

void *ios_thread(void *arg) {
    struct ios_thread_args *args = arg;
    thread_name = args->thread_name;
    struct ios *ios = args->ios;
    int exit_fd = args->exit_fd;
    fd_set rfds, wfds;
    struct timeval tv, *tvp;
    int max, nfd;
    int iod_flags[2];
    struct fmemctl tmpfmemctl;
    FILE *tmpfp;
    char tmpbuf[8192];
    int do_exit = 0;

    tmpfp = fmemopen_ex(tmpbuf, sizeof tmpbuf, "w+", &tmpfmemctl);
    if (!tmpfp)
        egoto2(E0, errno, "fmemopen()");

    for (;;) {
        dlog("===>>> Новая итерация.");
        max = -1;
        FD_ZERO(&rfds);
        FD_ZERO(&wfds);
        ios_dump(ios, 0, "\n");

        iod_flags[0] = atomic_load(&ios->iod[0]->flags);
        iod_flags[1] = atomic_load(&ios->iod[1]->flags);

        if ((iod_flags[0] & IOD_R) && (iod_flags[1] & IOD_W)) {
            if (!(ios->iob.flags & IOB_NOFREEMEM)) {
                /* [!] есть место в ios->iob, чтобы принять пакет */
                FD_SET(ios->iod[0]->fd, &rfds);
                if (max < ios->iod[0]->fd)
                    max = ios->iod[0]->fd;
            }
        }
        if (iod_flags[1] & IOD_W) {
            if (ios->iob.iofrq_len) {
                struct iofr *p = TAILQ_FIRST(&ios->iob.iofrq);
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
                        FD_SET(ios->iod[1]->fd, &wfds);
                        if (max < ios->iod[1]->fd)
                            max = ios->iod[1]->fd;
                        break;
                    case IOFR_SENT:
                        abort();
                    default:
                        abort();
                }
            }
        }
        if (max == -1)
            break;
        FD_SET(exit_fd, &rfds);
        if (max < exit_fd)
            max = exit_fd;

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
        /* Если находимся в состоянии выхода, будем ждать не более 3-х
         * секунд, до появления возможности записи.
         */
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

        if (!nfd) {
            if (do_exit)
                break;
            continue;
        }
        iod_flags[0] = atomic_load(&ios->iod[0]->flags);
        iod_flags[1] = atomic_load(&ios->iod[1]->flags);
        if (nfd < 0) {
            if (errno == EINTR) {
                do_exit = 1;
                iod_flags[0] = iod_shutdown(ios->iod[0], SHUT_RD);
                iod_flags[1] = iod_shutdown(ios->iod[1], SHUT_RD);
                continue;
            }
            egoto2(E0, errno, "select()");
        }

        if (FD_ISSET(exit_fd, &rfds)) {
            do_exit = 1;
            iod_flags[0] = iod_shutdown(ios->iod[0], SHUT_RD);
            iod_flags[1] = iod_shutdown(ios->iod[1], SHUT_RD);
        }

        /* сначала выталкиваем все данные, которые есть в ios->iob */
        if (FD_ISSET(ios->iod[1]->fd, &wfds)) {
            while (1) {
                struct iofr *p;
                int bw;

                bw = ios_write(ios, &p);
                if (bw < 0)
                    dlog2(errno, "ios_write(): -> %d", bw);
                else
                    dlog("ios_write(): -> %d", bw);
                dprintf("ios -> ");
                ios_dump(ios, 0, "\n");

                if (bw < 0) {
                    if (errno == EAGAIN)
                        break;
                    if (errno == EINTR) {
                        do_exit = 1;
                        iod_flags[0] = iod_shutdown(ios->iod[0], SHUT_RD);
                        iod_flags[1] = iod_shutdown(ios->iod[1], SHUT_RD);
                        iob_free_head(&ios->iob);
                        break;
                    }
                    if (errno == EPIPE) {
                        iod_flags[0] = iod_shutdown(ios->iod[0], SHUT_RD);
                        iod_flags[1] = iod_shutdown(ios->iod[1], SHUT_WR);
                        iob_free_all(&ios->iob);
                        break;    
                    }
                    iob_free_all(&ios->iob);
                    egoto2(E0, errno, "ios_write(): -> %d", ios->iod[1]->fd);
                }
                if (!bw) {
                    /* нет данных для отправки и читающая сторона закрыта -
                     * закрываем второй конец соединения.
                     */
                    assert(!p);
                    if (!(iod_flags[0] & IOD_R))
                        iod_flags[1] = iod_shutdown(ios->iod[1], SHUT_WR);
                    break;
                }
                assert(p);
                iob_free_head(&ios->iob);
            }
        }

        /* теперь все вычитываем */
        if (FD_ISSET(ios->iod[0]->fd, &rfds)) {
            while (1) {
                struct iofr *p;
                int br;
                
                br = ios_read(ios, &p);
                if (br < 0)
                    dlog2(errno, "ios_read(): <- %d", br);
                else
                    dlog("ios_read(): <- %d", br);
                dprintf("ios -> ");
                ios_dump(ios, 0, "\n");

                if (br < 0) {
                    if (errno == EAGAIN)
                        break;
                    if (errno == ENOSPC) {
                        assert(!p);
                        assert(ios->iob.flags & IOB_NOFREEMEM);
                        assert(ios->iob.iofrq_len > 0);
                        break;
                    }
                    if (errno == EINTR) {
                        do_exit = 1;
                        iod_flags[0] = iod_shutdown(ios->iod[0], SHUT_RD);
                        iod_flags[1] = iod_shutdown(ios->iod[1], SHUT_RD);
                        if (p)
                            iob_free_tail(&ios->iob);
                        break;
                    }
                    iod_flags[0] = iod_shutdown(ios->iod[0], SHUT_RD);
                    if (p)
                        iob_free_tail(&ios->iob);
                    break;
                } 
                if (!br) {
                    iod_flags[0] = iod_shutdown(ios->iod[0], SHUT_RD);
                    iod_flags[1] = iod_shutdown(ios->iod[1], SHUT_RD);
                    if (p) {
                        switch (p->iofr_state) {
                            case IOFR_NEW:
                                abort();
                            case IOFR_RECEIVING_HDR:
                            case IOFR_RECEIVING:
                                iob_free_tail(&ios->iob);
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
                iob_shrink(&ios->iob);
                assert(p);
                assert(p->iofr_state == IOFR_READY);
            }
        }
    }
    iod_shutdown(ios->iod[0], SHUT_RD);
    iod_shutdown(ios->iod[1], SHUT_WR);
    fclose(tmpfp);
    dlog("EXIT_SUCCESS");
    args->exit_code = 0;
    return &args->exit_code;

E0: iod_shutdown(ios->iod[0], SHUT_RD);
    iod_shutdown(ios->iod[1], SHUT_WR);
    if (tmpfp)
        fclose(tmpfp);
    dlog("EXIT_FAILURE");
    args->exit_code = -1;
    return &args->exit_code;
}
