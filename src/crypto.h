#ifndef PS5SYNC_CRYPTO_H
#define PS5SYNC_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    unsigned char buf[64];
    size_t buflen;
} sha256_ctx_t;

void sha256_init(sha256_ctx_t *ctx);
void sha256_update(sha256_ctx_t *ctx, const void *data, size_t len);
void sha256_final(sha256_ctx_t *ctx, unsigned char out[32]);
void sha256_hex(const void *data, size_t len, char out[65]);
int sha256_file_hex(const char *path, char out[65]);
void hmac_sha256(const void *key, size_t keylen, const void *msg, size_t msglen, unsigned char out[32]);
void hmac_sha256_hex(const void *key, size_t keylen, const void *msg, size_t msglen, char out[65]);
void hex_encode(const unsigned char *in, size_t len, char *out);
void base64_encode(const unsigned char *in, size_t len, char *out, size_t outsz);

#endif
