#ifndef __TUNTAP_H__
#define __TUNTAP_H__

enum tun_mode {TUN_MODE_POINTTOPOINT, TUN_MODE_ETHERNET};
extern char const *tun_strmode[];

int tun_open(int tun, enum tun_mode mode, char *ifname, int nifname);

#endif
