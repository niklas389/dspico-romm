// SPDX-License-Identifier: MIT
// Host stand-in for <dswifi9.h>.
#ifndef HOSTTEST_DSWIFI9_H
#define HOSTTEST_DSWIFI9_H
#define WIFIGETDATA_MACADDRESS 0
static inline int Wifi_GetData(int what, int len, unsigned char *out)
{
    (void)what;
    for (int i = 0; i < len; i++)
        out[i] = (unsigned char)(0x10 + i);
    return len;
}
#endif
