#define _GNU_SOURCE
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <linux/if_tun.h>
#include <errno.h>

#include "foo.h"
#include "tuntap.h"

#define TUN_CTLDEV  "/dev/net/tun"
int tun_open(int tun, enum tun_mode mode, char *ifname, int nifname) {
    int fd = -1;
    struct ifreq ifr;
    char const *ifname_fmt;
    int n;

    fd = open(TUN_CTLDEV, O_RDWR);
    if (fd < 0)
        egoto2(E0, errno, "open(\"" TUN_CTLDEV "\", O_RDWR)");
    memset(&ifr, 0, sizeof ifr);
    if (mode == TUN_MODE_ETHERNET) {
        ifr.ifr_flags = IFF_TAP;
        ifname_fmt = "tap%d";
    } else {
        ifr.ifr_flags = IFF_TUN;    
        ifname_fmt = "tun%d";
    }
    ifr.ifr_flags |= IFF_NO_PI;
    if (tun != -1)
        snprintf(ifr.ifr_name, sizeof ifr.ifr_name, ifname_fmt, tun);
    if (ioctl(fd, TUNSETIFF, &ifr) < 0)
        egoto2(E0, errno, "ioctl(fd, TUNSETIFF, '%s')", ifr.ifr_name);
    log(LOG_INFO, "%s: mode=%s", ifr.ifr_name, tun_strmode[mode]);
    n = strlen(ifr.ifr_name) + 1;
    if (nifname < n)
        egoto(E0, "Interface name does not fit in the provided buffer"
            " ifname[%d].", nifname);
    memcpy(ifname, ifr.ifr_name, n);
    return fd;

E0: if (fd != -1)
        close(fd);
    return -1;
}
