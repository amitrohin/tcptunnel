#ifndef __FOO_IO_H__
#define __FOO_IO_H__

#include <sys/cdefs.h>
#include <stdalign.h>
#include <unistd.h>
#include <sys/uio.h>
#include <arpa/inet.h>
#include <stdatomic.h>

#include "queue.h"

#define FRAME_MINSIZE   64
#define FRAME_MAXSIZE   1536
#define FRAME_ALIGN     8

struct fr {
    uint32_t fr_cap;    // полный объем fr_buf с учетом FRAME_ALIGN (network order)
    uint32_t fr_len;    // полезные данные в fr_buf (network order)
    alignas(FRAME_ALIGN) char fr_buf[];
};
#define FR_SIZE(p)      (sizeof(struct fr) + ntohl((p)->fr_cap))
void fr_dump(struct fr *fr, int l, char const *sfx);

enum iofr_state {
    IOFR_NEW,           // буфер алоцирован, но ещё не используется
    IOFR_RECEIVING_HDR, // чтение заголовка данных в буфер
    IOFR_RECEIVING,     // чтение самих данных в буфер
    IOFR_RECEIVED,      // данные прочитаны (но буфер ещё под максимально большой фрейм)
    IOFR_READY,         // готов к передаче (буфер поджат под актуальные данные)
    IOFR_SENDING,       // передача данных
    IOFR_SENT,          // данные переданы
    IOFR_N,             // кол-во элементов (состояний) в iofr_state
};
extern char const *iofr_strstate_map[IOFR_N];
static inline char const *iofr_strstate(enum iofr_state st) {
    char const *p = "wrong-iofr-state";
    if (0 <= st && st < IOFR_N)
        p = iofr_strstate_map[st];
    return p;
}
struct iofr {
    TAILQ_ENTRY(iofr) ent;
    enum iofr_state iofr_state;
    uint32_t fr_cap;    // полный размер fr
    uint32_t fr_len;    // размер полезных данных в fr
    uint32_t fr_pos;    // смещение, после которого данные ещё не отправлены.
    struct fr fr;       // буфер для байтов фреймированного потока (network order)
};
#define IOFR_SIZE(p)    (sizeof(struct iofr) + (p)->fr_cap)
void iofr_dump(struct iofr *iofr, int l, char const *sfx);
TAILQ_HEAD(iofrq, iofr);
void iofrq_dump(struct iofrq *iofrq, int l, char const *sfx);

/* IOB_NOFREEMEM
 *      Последняя операция iob_alloc() не смогла выделить место под максимальный
 *      фрейм. Нужно дождаться какой-то операции освобождения, чтобы этот флаг
 *      сбросился.
 */
#define IOB_NOFREEMEM   1
struct iob {
    struct iofrq iofrq; // очередь выделенных iofr
    int iofrq_len;
    int flags;
    alignas(FRAME_ALIGN) char mem[0x10000];
};
struct iofr *iob_alloc(struct iob *iob);
void iob_shrink(struct iob *iob);
void iob_free_head(struct iob *iob);
void iob_free_tail(struct iob *iob);
void iob_free_all(struct iob *iob);
void iob_dump(struct iob *iob, int l, char const *sfx);

#define IOD_R       1
#define IOD_W       2
enum iod_type {
    IOD_TUN,
    IOD_TCP,
    IOD_N,
};
extern char const *iod_strtype_map[IOD_N];
static inline char const *iod_strtype(enum iod_type t) {
    char const *p = "wrong-iod-type";
    if (0 <= t && t < IOD_N)
        p = iod_strtype_map[t];
    return p;
}
struct iod {
    enum iod_type type;
    int fd;
    _Atomic(int) flags;
};
int iod_read(struct iod *restrict iod, char *restrict buf, int n);
int iod_readv(struct iod *restrict iod, struct iovec *restrict iov, int niov);
int iod_write(struct iod *restrict iod, char const *restrict buf, int n);
int iod_writev(struct iod *restrict iod, struct iovec const *restrict iov, int niov);
int iod_shutdown(struct iod *iod, int how);
void iod_dump(struct iod *iod, int l, char const *sfx);

struct ios {
    struct iod *iod[2];
    struct iob iob;
};
int ios_read(struct ios *, struct iofr **);
int ios_write(struct ios *, struct iofr **);
void ios_dump(struct ios *ios, int l, char const *sfx);

// vi: ts=4:sts=4:sw=4:et:syn=no:nu:noai:nosi
#endif
