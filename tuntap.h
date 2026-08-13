#ifndef __TUNTAP_H__
#define __TUNTAP_H__

enum tuntap_mode {
    TUNTAP_MODE_POINTTOPOINT,
    TUNTAP_MODE_ETHERNET
};
extern char const *tuntap_strmode[];
int tuntap_open(int devno, enum tuntap_mode mode, char *ifname, int nifname);

#endif
// vi: ts=4:sts=4:sw=4:et:noai:nosi:nu:syn=off
