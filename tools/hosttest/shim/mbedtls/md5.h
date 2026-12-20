// SPDX-License-Identifier: MIT
// Host stand-in for <mbedtls/md5.h> on top of OpenSSL (link with -lcrypto).
#ifndef HOSTTEST_MBEDTLS_MD5_H
#define HOSTTEST_MBEDTLS_MD5_H
#include <stddef.h>
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/md5.h>
typedef MD5_CTX mbedtls_md5_context;
static inline void mbedtls_md5_init(mbedtls_md5_context *c) { (void)c; }
static inline void mbedtls_md5_free(mbedtls_md5_context *c) { (void)c; }
static inline int mbedtls_md5_starts(mbedtls_md5_context *c) { return !MD5_Init(c); }
static inline int mbedtls_md5_update(mbedtls_md5_context *c, const unsigned char *d, size_t n)
{
    return !MD5_Update(c, d, n);
}
static inline int mbedtls_md5_finish(mbedtls_md5_context *c, unsigned char out[16])
{
    return !MD5_Final(out, c);
}
static inline int mbedtls_md5(const unsigned char *d, size_t n, unsigned char out[16])
{
    MD5(d, n, out);
    return 0;
}
#endif
