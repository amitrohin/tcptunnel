#include <inttypes.h>
#include <errno.h>
#include <assert.h>
#include <sys/types.h>
#include <sys/socket.h>

#include "foo.h"
#include "io.h"

#define ENUMSTR(Enum)   [Enum] = #Enum
char const *iofr_strstate_map[IOFR_N] = {
    ENUMSTR(IOFR_NEW),
    ENUMSTR(IOFR_RECEIVING_HDR),
    ENUMSTR(IOFR_RECEIVING),
    ENUMSTR(IOFR_RECEIVED),
    ENUMSTR(IOFR_READY),
    ENUMSTR(IOFR_SENDING),
    ENUMSTR(IOFR_SENT),
};
char const *iod_strtype_map[IOD_N] = {
    ENUMSTR(IOD_TUN),
    ENUMSTR(IOD_TCP),
};

void fr_dump(struct fr *fr, int l, char const *sfx) {
    dprintf("{\n");
    iprintf(l+1,    "fr_cap = ntohl: %" PRIu32 ",\n", ntohl(fr->fr_cap));
    iprintf(l+1,    "fr_len = ntohl: %" PRIu32 ",\n", ntohl(fr->fr_len));
    iprintf(l, "}%s", sfx);
}

void iofr_dump(struct iofr *iofr, int l, char const *sfx) {
    dprintf("{\n");
    iprintf(l+1, "iofr_state = %s(%d),\n", iofr_strstate(iofr->iofr_state), iofr->iofr_state);
    iprintf(l+1, "fr_cap = %" PRIu32 ",\n", iofr->fr_cap);
    iprintf(l+1, "fr_len = %" PRIu32 ",\n", iofr->fr_len);
    iprintf(l+1, "fr_pos = %" PRIu32 ",\n", iofr->fr_pos);
    iprintf(l+1, "fr = ");
    fr_dump(&iofr->fr, l+1, "\n");
    iprintf(l, "}%s", sfx);
}

void iofrq_dump(struct iofrq *iofrq, int l, char const *sfx) {
    struct iofr *p;

    dprintf("[");
    if (TAILQ_FIRST(iofrq)) {
        dprintf("\n");
        TAILQ_FOREACH(p, iofrq, ent) {
            iprintf(l+1, "");
            iofr_dump(p, l+1, ",\n");
        }
        iprintf(l, "]%s", sfx);
    } else
        dprintf("]%s", sfx);
}

void iob_dump(struct iob *iob, int l, char const *sfx) {
    dprintf("{\n");
    iprintf(l+1, "iofrq = ");
    iofrq_dump(&iob->iofrq, l+1, ",\n");
    iprintf(l+1, "iofr_qlen = %d, flags = %d {",
        iob->iofrq_len, iob->flags);
    if (iob->flags & IOB_NOFREEMEM)
        dprintf("IOB_NOFREEMEM(%d)", IOB_NOFREEMEM);
    dprintf("}, mem[%zu] = {...},\n", sizeof iob->mem);
    iprintf(l, "}%s", sfx);
}

void iod_dump(struct iod *iod, int l, char const *sfx) {
    dprintf("{iod_type = %s(%d), fd=%d, flags=%d {",
        iod_strtype(iod->type), iod->type, iod->fd, iod->flags);
    int append = 0;
    if (iod->flags & IOD_R) {
        dprintf("%sIOD_R(%d)", append ? "|" : "", IOD_R);
        append = 1;
    }
    if (iod->flags & IOD_W) {
        dprintf("%sIOD_W(%d)", append ? "|" : "", IOD_W);
        append = 1;
    }
    dprintf("}%s", sfx);
}

void ios_dump(struct ios *ios, int l, char const *sfx) {
    dprintf("{\n");
    iprintf(l+1, "ios = [\n");
    for (int i = 0; i < sizeof ios->iod/sizeof ios->iod[0]; i++) {
        iprintf(l+2, "[%d] -> ", i);
        iod_dump(ios->iod[i], l+2, ",\n");
    }
    iprintf(l+1, "],\n");
    iprintf(l+1, "iob = ");
    iob_dump(&ios->iob, l+1, ",\n");
    iprintf(l, "}%s", sfx);
}

/* Выделение блока памяти в iob->mem достаточного для хранения максимально
 * большого фрейма (FRAME_MAXSIZE) без добавления его в конец iob->iofrq.
 */
struct iofr *iob_alloc(struct iob *iob) {
    int iofr_size;
    uint32_t fr_cap;
    char *h, *p;
    struct iofr *iofr;

    if (iob->flags & IOB_NOFREEMEM)
        goto E0;
    fr_cap = roundup2(FRAME_MAXSIZE, FRAME_ALIGN);
    iofr_size = sizeof(struct iofr) + fr_cap;
    h = (char *)TAILQ_FIRST(&iob->iofrq);
    if (!h)
        h = iob->mem;
    p = (char *)TAILQ_LAST(&iob->iofrq, iofrq);
    if (!p)
        p = h;
    else {
        assert((uintptr_t)p % FRAME_ALIGN == 0);
        p += IOFR_SIZE((struct iofr *)p);
    }
    assert((uintptr_t)p % FRAME_ALIGN == 0);                /* p - должен быть выровнен */
    if (h < p || !iob->iofrq_len) {                         /* ? Место есть в [p, end). */
        if (p + iofr_size <= iob->mem + sizeof(iob->mem))   /* ? И места там достаточно. */
            ;
        else {                                      /* Места нет в [p, end). */
            if (iob->mem + iofr_size <= h) {        /* ? Место есть в [mem, h). */
                p = iob->mem;                       /* И перейдем к записи в начало буфера. */
            } else                                  /* Места нет */
                goto E1;
        }
    } else {
        assert(h >= p && iob->iofrq_len);
        if (p + iofr_size <= h)                     /* ? Место есть в [p, h) */
            ;
        else                                        /* Места нет */
            goto E1;
    }
    iofr = (struct iofr *)p;
    iofr->iofr_state = IOFR_NEW;
    iofr->fr_cap = sizeof(struct fr) + fr_cap;
    iofr->fr_len = 0;
    iofr->fr_pos = 0;
    iofr->fr.fr_cap = 0;
    iofr->fr.fr_len = 0;
    TAILQ_INSERT_TAIL(&iob->iofrq, iofr, ent);
    iob->iofrq_len++;
    return iofr;

E1: iob->flags |= IOB_NOFREEMEM;
E0: errno = ENOSPC;
    return NULL;
}

void iob_shrink(struct iob *iob) {
    struct iofr *p;

    p = TAILQ_LAST(&iob->iofrq, iofrq);
    if (p) {
        assert(p->iofr_state == IOFR_RECEIVED);
        assert(p->fr_len > sizeof(struct fr));
        assert(p->fr_cap >= p->fr_len);
        assert(p->fr_cap <= sizeof(struct fr) + FRAME_MAXSIZE);
        assert(p->fr_cap % FRAME_ALIGN == 0);
        
        p->fr_cap = roundup2(p->fr_len, FRAME_ALIGN);
        p->fr.fr_cap = htonl(p->fr_cap - sizeof(struct fr));
        p->iofr_state = IOFR_READY;
        
        assert(ntohl(p->fr.fr_cap) % FRAME_ALIGN == 0);
        iob->flags &= ~IOB_NOFREEMEM;
    }
}

void iob_free_head(struct iob *iob) {
    struct iofr *p;

    p = TAILQ_FIRST(&iob->iofrq);
    if (p) {
        assert(iob->iofrq_len > 0);
        TAILQ_REMOVE(&iob->iofrq, p, ent);
        iob->iofrq_len--;
        iob->flags &= ~IOB_NOFREEMEM;
    }
}

void iob_free_tail(struct iob *iob) {
    struct iofr *p;

    p = TAILQ_LAST(&iob->iofrq, iofrq);
    if (p) {
        assert(iob->iofrq_len > 0);
        TAILQ_REMOVE(&iob->iofrq, p, ent);
        iob->iofrq_len--;
        iob->flags &= ~IOB_NOFREEMEM;
    }
}

void iob_free_all(struct iob *iob) {
    TAILQ_INIT(&iob->iofrq);
    iob->iofrq_len = 0;
    iob->flags &= ~IOB_NOFREEMEM;
}


int iod_read(struct iod *restrict iod, char *restrict buf, int n) {
    int br;

    assert(iod->fd != -1);
    assert(n >= 0);
    if (!n) {
        br = -1;
        errno = ENOSPC;
    } else {
        br = 0;
        if (iod->flags & IOD_R)
            br = read(iod->fd, buf, (size_t)n);
    }
    return br;
}

int iod_readv(struct iod *restrict iod, struct iovec *restrict iov, int niov) {
    int nospc, br;

    assert(iod->fd != -1);
    nospc = 1;
    for (int i = 0; i < niov; i++)
        if (iov[i].iov_len) {
            nospc = 0;
            break;
        }
    if (nospc) {
        br = -1;
        errno = ENOSPC;
    } else {
        br = 0;
        if (iod->flags & IOD_R)
            br = readv(iod->fd, iov, niov);
    }
    return br;
}

int iod_write(struct iod *restrict iod, char const *restrict buf, int n) {
    int bw;

    assert(iod->fd != -1);
    if (iod->flags & IOD_W)
        bw = write(iod->fd, buf, n);
    else {
        bw = -1;
        errno = EPIPE;
    }
    return bw;
}

int iod_writev(struct iod *restrict iod, struct iovec const *restrict iov, int niov) {
    int bw;

    assert(iod->fd != -1);
    if (iod->flags & IOD_W)
        bw = writev(iod->fd, iov, niov);
    else {
        bw = -1;
        errno = EPIPE;
    }
    return bw;
}

int iod_shutdown(struct iod *iod, int how) {
    char *how_s;
    int mask;
    assert(iod->fd != -1);
    switch (how) {
        case SHUT_RD:
            mask = IOD_R;
            how_s = "SHUT_RD";
            break;
        case SHUT_WR:
            mask = IOD_W;
            how_s = "SHUT_WR";
            break;
        case SHUT_RDWR:
            mask = IOD_R|IOD_W;
            how_s = "SHUT_RDWR";
            break;
        default:
            abort();
    }
    if ((iod->type == IOD_TCP) && (iod->flags & mask))
        shutdown(iod->fd, how);
    iod->flags &= ~mask;
    dlog("fd: %d, how: %s(%d)", iod->fd, how_s, how);
    return iod->flags;
}

/* Чтение из ios->iod[0] в указанный буфер для фрейма.
 *
 * После чтения при удачном завершении, вызывающий получит размер принятых
 * данных и данные останутся в неужатом буфере, чтобы дать большую гибкость
 * в преобразовании данных при необходимости. После удачного чтения пакета
 * вызывающему нужно вызвать iob_shrink().
 */
int ios_read(struct ios *ios, struct iofr **iofr_p) {
    struct iofr *iofr;
    int br, n, fr_cap;

    if (ios->iod[0]->type == IOD_TUN) {
        /* Данные из iod, помеченные битом IOD_TUN, читаем блоками не более
         * FRAME_MAXSIZE байт. Если фреймы будут большего размера, то они
         * обрежутся, а непоместившаяся часть данных утеряна.
         */
#if !defined(NDEBUG)
        do {
            struct iofr *p = TAILQ_LAST(&ios->iob.iofrq, iofrq);
            if (p)
                assert(p->iofr_state == IOFR_READY 
                            || p->iofr_state == IOFR_SENDING
                            || p->iofr_state == IOFR_SENT);
        } while (0);
#endif
        iofr = iob_alloc(&ios->iob);
        if (!iofr) {
            assert(errno == ENOSPC);
            br = -1;
            goto L0;
        }
        iofr->fr_len = sizeof(struct fr);
        br = iod_read(ios->iod[0], iofr->fr.fr_buf, (int)(iofr->fr_cap - iofr->fr_len));
        if (br <= 0) {
            assert(iofr->iofr_state == IOFR_NEW);
            iob_free_tail(&ios->iob);
            iofr = NULL;
            goto L0;
        }
        /* мы не вызываем автоматически iob_shrink(), чтобы дать возможность
         * вклиниться после чтения и сделать какие-то правки принятых данных
         * в рамках большого буфера вызывающему ios_read() коду.
         */
        iofr->fr.fr_cap = htonl(roundup2(br, FRAME_ALIGN));
        iofr->fr.fr_len = htonl(br);
        iofr->fr_len += br;
        iofr->iofr_state = IOFR_RECEIVED;
    } else if (ios->iod[0]->type == IOD_TCP) {
        /* Подразумевается, что читаем из сети (SOCK_STREAM) нами уже размеченные
         * 'фреймированные' данные. Данные в потоке могут приходить произвольными
         * кусками.
         */
        iofr = TAILQ_LAST(&ios->iob.iofrq, iofrq);
        if (iofr) {
            assert(iofr->iofr_state != IOFR_RECEIVED);  /* iob_shrink() не выполнен после предидущего чтения */
            assert(iofr->iofr_state != IOFR_NEW);
            if (iofr->iofr_state != IOFR_RECEIVING) {
                if (iofr->iofr_state == IOFR_READY 
                          || iofr->iofr_state == IOFR_SENDING
                          || iofr->iofr_state == IOFR_SENT)
                    iofr = NULL;
            }
        }
        assert(!iofr || iofr->iofr_state == IOFR_RECEIVING_HDR || iofr->iofr_state == IOFR_RECEIVING);
        if (!iofr) {
            iofr = iob_alloc(&ios->iob);
            if (!iofr) {
                assert(errno == ENOSPC);
                br = -1;
                goto L0;
            }
            iofr->iofr_state = IOFR_RECEIVING_HDR;
            assert(!iofr->fr_len);
        }
        if (iofr->iofr_state == IOFR_RECEIVING_HDR) {
            assert(iofr->fr_len < sizeof(struct fr));
            n = (int)sizeof(struct fr) - (int)iofr->fr_len;
            for (;;) {
                br = iod_read(ios->iod[0], (char *)&iofr->fr + iofr->fr_len, n);
                if (br <= 0) {
                    if (!iofr->fr_len) {
                        iob_free_tail(&ios->iob);
                        iofr = NULL;
                    }
                    goto L0;
                }
                iofr->fr_len += br;
                n -= br;
                if (!n) {
                    iofr->iofr_state = IOFR_RECEIVING;
                    break;
                }
            }
            assert(iofr->fr_len == sizeof(struct fr));
        }
        assert(iofr->iofr_state == IOFR_RECEIVING);
        dlog("fr.fr_cap = %" PRIu32 ", fr.fr_len = %" PRIu32,
            ntohl(iofr->fr.fr_cap), ntohl(iofr->fr.fr_len));
        fr_cap = sizeof(struct fr) + ntohl(iofr->fr.fr_cap);
        n = fr_cap - (int)iofr->fr_len;
        for (;;) {
            br = iod_read(ios->iod[0], (char *)&iofr->fr + iofr->fr_len, n);
            if (br <= 0)
                goto L0;
            iofr->fr_len += br;
            n -= br;
            if (!n) {
                iofr->iofr_state = IOFR_RECEIVED;
                break;
            }
        }
        assert(iofr->iofr_state == IOFR_RECEIVED);
        br = ntohl(iofr->fr.fr_len);
    } else {
        elog("Недопустимое значение ios->iod[0]->type: %d", ios->iod[0]->type);
        abort();
    }
L0: if (iofr_p)
        *iofr_p = iofr;
    return br;
}

int ios_write(struct ios *ios, struct iofr **iofr_p) {
    struct iofr *iofr;
    int bw = -1;

    iofr = TAILQ_FIRST(&ios->iob.iofrq);
    if (!iofr) {
        bw = 0;         /* возвращаем 0, если нечего записывать */
        goto L0;
    }
    if (ios->iod[1]->type == IOD_TUN) {
        switch (iofr->iofr_state) {
            case IOFR_NEW:
                elog("Записываемый буфер не может иметь состояние %s.",
                    iofr_strstate_map[iofr->iofr_state]);
                errno = EINVAL;
                assert(bw == -1);
                break;
            case IOFR_RECEIVING_HDR:
            case IOFR_RECEIVING:
                bw = 0;
                iofr = NULL;
                break;
            case IOFR_RECEIVED:
                elog("Записываемый буфер в состоянии %s. Был пропущен вызов "
                    "iofr_shrink()?", iofr_strstate_map[iofr->iofr_state]);
                errno = EINVAL;
                assert(bw == -1);
                break;
            case IOFR_READY: {
                /* iofr->fr_pos не используется при записи в tuntap */
                int n = ntohl(iofr->fr.fr_len);
                assert(n);
                bw = iod_write(ios->iod[1], iofr->fr.fr_buf, n);
                if (bw < 0)
                    break;
                if (bw != n) {
                    elog ("Не получилось передать (в tun/tap) пакет полностью. "
                        "Записалось байт: %d (из %d).", bw, n);
                    errno = EIO;
                    bw = -1;
                    break;
                }
                iofr->iofr_state = IOFR_SENT;
                break;
            }   
            case IOFR_SENDING:
            case IOFR_SENT:
                elog("Записываемый буфер не может иметь состояние %s. "
                    "Это ответственность вызывающего кода освобождать "
                    "переданные получателю фреймы.",
                    iofr_strstate_map[iofr->iofr_state]);
                errno = EINVAL;
                assert(bw == -1);
                break;
            default:
                elog("Внутренняя ошибка. Неизвестное значение для enum iofr_state: %d.",
                    iofr->iofr_state);
                errno = EINVAL;
                assert(bw == -1);
        }
    } else if (ios->iod[1]->type == IOD_TCP) {
        switch (iofr->iofr_state) {
            case IOFR_NEW:
                elog("Записываемый буфер не может иметь состояние %s.",
                    iofr_strstate_map[iofr->iofr_state]);
                errno = EINVAL;
                assert(bw == -1);
                break;
            case IOFR_RECEIVING_HDR:
            case IOFR_RECEIVING:
                bw = 0;     /* возвращаем 0, если нечего записывать */
                iofr = NULL;
                break;
            case IOFR_RECEIVED:
                elog("Записываемый буфер в состоянии %s. Пропущен вызов "
                    "iofr_shrink()?", iofr_strstate_map[iofr->iofr_state]);
                errno = EINVAL;
                assert(bw == -1);
                break;
            case IOFR_READY:
                assert(!iofr->fr_pos);
                iofr->iofr_state = IOFR_SENDING;
                /* fallthrough */
            case IOFR_SENDING: {
                assert(iofr->fr_cap == sizeof(struct fr) + ntohl(iofr->fr.fr_cap));
                assert(iofr->fr_len <= iofr->fr_cap);
                assert(iofr->fr_pos < iofr->fr_cap);
                int n = iofr->fr_cap - iofr->fr_pos;
                assert(n);  /* Передаваемые данные не должны иметь нулевую длину */
                bw = iod_write(ios->iod[1], (char const *)&iofr->fr + iofr->fr_pos, n);
                if (bw < 0)
                    break;
                iofr->fr_pos += bw;
                if (iofr->fr_pos == iofr->fr_cap) {
                    iofr->iofr_state = IOFR_SENT;
                    bw = ntohl(iofr->fr.fr_len);
                } else {
                    errno = EAGAIN;
                    bw = -1;
                }
                break;
            }
            case IOFR_SENT:
                elog("Буфер сейчас не может иметь состояние %s. "
                    "Ответственность вызывающего кода освобождать "
                    "переданные получателю фреймы.",
                    iofr_strstate_map[iofr->iofr_state]);
                errno = EINVAL;
                assert(bw == -1);
                break;
            default:
                elog("Внутренняя ошибка. Неизвестное значение для enum iofr_state: %d.",
                    iofr->iofr_state);
                errno = EINVAL;
                assert(bw == -1);
        }
    } else {
        elog("Недопустимое значение ios->iod[0]->type: %d", ios->iod[0]->type);
        abort();
    }
L0: if (iofr_p)
        *iofr_p = iofr;
    return bw;
}

// vi: ts=4:sts=4:sw=4:et:syn=no:nu:noai:nosi
