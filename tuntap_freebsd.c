// vi: ts=4:sts=4:sw=4:et:noai:nosi:nu:syn=off
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <errno.h>
#include <net/if_tap.h>

#include "foo.h"
#include "tuntap.h"

int tuntap_open(int devno, enum tuntap_mode mode, char *ifname, int nifname) {
    char const *ctldev;
    int fd = -1;

    ctldev = "/dev/tun";
    if (mode == TUNTAP_MODE_ETHERNET)
        ctldev = "/dev/tap";

    if (devno != -1) {
        int n = snprintf(ifname, nifname, "%s%d", ctldev, devno);
        if (n >= nifname)
            egoto(E0, "Interface name '%s%d' does not fit in the "
                "buffer ifname[%d].", ctldev, devno, nifname);
        fd = open(ifname, O_RDWR);
        if (fd < 0)
            egoto2(E0, errno, "open(): %s", ifname);
    } else {
        fd = open(ctldev, O_RDWR);
        if (fd < 0)
            egoto2(E0, errno, "open(): %s", ctldev);
        char *devname = fdevname(fd);
        int n = snprintf(ifname, nifname, "/dev/%s", devname);
        if (n >= nifname)
            egoto(E0, "Interface name '/dev/%s' does not fit in the "
                "buffer ifname[%d].", devname, nifname);
    }

    if (mode == TUNTAP_MODE_ETHERNET) {
        struct tapinfo tapinfo;
        if (ioctl(fd, TAPGIFINFO, &tapinfo) < 0)
            egoto2(E0, errno, "ioctl(%s, TAPGIFINFO)", ifname);
        printf("%s:\n"
               "   baudrate: %d, mtu: %hu, type: %hhu\n"
               , ifname
               , tapinfo.baudrate
               , tapinfo.mtu
               , tapinfo.type);
        /* Будем удалять tap при закрытии файлового дескриптора
         * устройства (man tap(4)).
         */
        int opt = 1;
        if (ioctl(fd, TAPSTRANSIENT, &opt) < 0)
            egoto2(E0, errno, "ioctl(%s, TAPSTRANSIENT)", ifname);
        
    } else {
        struct tuninfo tuninfo;
        if (ioctl(fd, TUNGIFINFO, &tuninfo) < 0)
            egoto2(E0, errno, "ioctl(%s, TAPGIFINFO)", ifname);
        printf("%s:\n"
               "   baudrate: %d, mtu: %hu, type: %hhu\n"
               , ifname
               , tuninfo.baudrate
               , tuninfo.mtu
               , tuninfo.type);
        /* Для удаления tun при закрытии файлового дескриптора устройства
         * необходимо выполнить два вызова ioctl(): TUNSTRANSIENT и
         * TUNSIFPID (man tun(4)).
         */
        int opt = 1;
        if (ioctl(fd, TUNSTRANSIENT, &opt) < 0)
            egoto2(E0, errno, "ioctl(%s, TUNSTRANSIENT)", ifname);
        if (ioctl(fd, TUNSIFPID) < 0)
            egoto2(E0, errno, "ioctl(%s, TUNSIFPID)", ifname);
    }
    return fd;

E0: if (fd != -1)
        close(fd);
    return -1;
}

#if 0
/* cc -g -O0 foo.c tuntap.c tuntap_freebsd.c */
int main() {
    char ifname[16];
    int fd;

    log_fp = stderr;
    fd = tuntap_open(-1, TUNTAP_MODE_POINTTOPOINT, ifname, sizeof ifname);
    fgetc(stdin);
    if (fd != -1)
        close(fd);
    return 0;
}
#endif
