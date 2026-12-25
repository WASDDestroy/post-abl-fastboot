#define _GNU_SOURCE
#include "common.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

uint32_t pabl_crc32_update(uint32_t prev_crc, const void *data, size_t len)
{
    static int init = 0;
    static uint32_t table[256];
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = ~prev_crc;

    if (!init) {
        for (uint32_t i = 0; i < 256U; i++) {
            uint32_t c = i;
            for (uint32_t k = 0; k < 8U; k++) {
                c = (c & 1U) ? ((c >> 1) ^ 0xEDB88320U) : (c >> 1);
            }
            table[i] = c;
        }
        init = 1;
    }

    if (!p || len == 0) {
        return prev_crc;
    }

    for (size_t i = 0; i < len; i++) {
        crc = (crc >> 8) ^ table[(crc ^ p[i]) & 0xFFU];
    }
    return ~crc;
}

static inline uint32_t rotr32(uint32_t x, uint32_t n)
{
    return (x >> n) | (x << (32 - n));
}

static const uint32_t K256[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

static void sha256_transform(pabl_sha256_ctx_t *ctx, const uint8_t data[64])
{
    uint32_t m[64];
    for (int i = 0, j = 0; i < 16; i++, j += 4) {
        m[i] = ((uint32_t)data[j] << 24) | ((uint32_t)data[j + 1] << 16) |
               ((uint32_t)data[j + 2] << 8) | ((uint32_t)data[j + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(m[i - 15], 7) ^ rotr32(m[i - 15], 18) ^ (m[i - 15] >> 3);
        uint32_t s1 = rotr32(m[i - 2], 17) ^ rotr32(m[i - 2], 19) ^ (m[i - 2] >> 10);
        m[i] = m[i - 16] + s0 + m[i - 7] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + K256[i] + m[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

void pabl_sha256_init(pabl_sha256_ctx_t *ctx)
{
    ctx->datalen = 0;
    ctx->bitlen = 0;
    ctx->state[0] = 0x6a09e667U;
    ctx->state[1] = 0xbb67ae85U;
    ctx->state[2] = 0x3c6ef372U;
    ctx->state[3] = 0xa54ff53aU;
    ctx->state[4] = 0x510e527fU;
    ctx->state[5] = 0x9b05688cU;
    ctx->state[6] = 0x1f83d9abU;
    ctx->state[7] = 0x5be0cd19U;
}

void pabl_sha256_update(pabl_sha256_ctx_t *ctx, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t rem = len;
    if (rem == 0) {
        return;
    }
    if (ctx->datalen > 0) {
        size_t space = 64U - ctx->datalen;
        size_t take = (rem < space) ? rem : space;
        memcpy(ctx->data + ctx->datalen, p, take);
        ctx->datalen += take;
        p += take;
        rem -= take;
        if (ctx->datalen == 64U) {
            sha256_transform(ctx, ctx->data);
            ctx->bitlen += 512ULL;
            ctx->datalen = 0;
        }
    }
    while (rem >= 64U) {
        sha256_transform(ctx, p);
        ctx->bitlen += 512ULL;
        p += 64U;
        rem -= 64U;
    }
    if (rem > 0) {
        memcpy(ctx->data, p, rem);
        ctx->datalen = rem;
    }
}

void pabl_sha256_final(pabl_sha256_ctx_t *ctx, uint8_t hash[32])
{
    size_t i = ctx->datalen;

    if (ctx->datalen < 56) {
        ctx->data[i++] = 0x80;
        while (i < 56) {
            ctx->data[i++] = 0x00;
        }
    } else {
        ctx->data[i++] = 0x80;
        while (i < 64) {
            ctx->data[i++] = 0x00;
        }
        sha256_transform(ctx, ctx->data);
        memset(ctx->data, 0, 56);
    }

    ctx->bitlen += ctx->datalen * 8ULL;
    ctx->data[63] = (uint8_t)(ctx->bitlen);
    ctx->data[62] = (uint8_t)(ctx->bitlen >> 8);
    ctx->data[61] = (uint8_t)(ctx->bitlen >> 16);
    ctx->data[60] = (uint8_t)(ctx->bitlen >> 24);
    ctx->data[59] = (uint8_t)(ctx->bitlen >> 32);
    ctx->data[58] = (uint8_t)(ctx->bitlen >> 40);
    ctx->data[57] = (uint8_t)(ctx->bitlen >> 48);
    ctx->data[56] = (uint8_t)(ctx->bitlen >> 56);
    sha256_transform(ctx, ctx->data);

    for (int k = 0; k < 8; k++) {
        hash[k * 4 + 0] = (uint8_t)(ctx->state[k] >> 24);
        hash[k * 4 + 1] = (uint8_t)(ctx->state[k] >> 16);
        hash[k * 4 + 2] = (uint8_t)(ctx->state[k] >> 8);
        hash[k * 4 + 3] = (uint8_t)(ctx->state[k]);
    }
}

void pabl_sha256_hex(const uint8_t hash[32], char out_hex[65])
{
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out_hex[i * 2 + 0] = hex[(hash[i] >> 4) & 0xF];
        out_hex[i * 2 + 1] = hex[hash[i] & 0xF];
    }
    out_hex[64] = '\0';
}

int pabl_sha256_fd(int fd, uint64_t offset, uint64_t len, uint8_t hash[32])
{
    uint8_t buf[65536];
    pabl_sha256_ctx_t ctx;
    pabl_sha256_init(&ctx);
    uint64_t rem = len;
    uint64_t pos = offset;
    while (rem > 0) {
        size_t chunk = (rem > sizeof(buf)) ? sizeof(buf) : (size_t)rem;
        ssize_t n = pread(fd, buf, chunk, (off_t)pos);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        pabl_sha256_update(&ctx, buf, (size_t)n);
        pos += (uint64_t)n;
        rem -= (uint64_t)n;
    }
    pabl_sha256_final(&ctx, hash);
    return 0;
}

static inline uint64_t rotr64(uint64_t x, uint64_t n)
{
    return (x >> n) | (x << (64U - n));
}

static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

static void sha512_transform(pabl_sha512_ctx_t *ctx, const uint8_t data[128])
{
    uint64_t m[80];
    for (int i = 0, j = 0; i < 16; i++, j += 8) {
        m[i] = ((uint64_t)data[j + 0] << 56) | ((uint64_t)data[j + 1] << 48) |
               ((uint64_t)data[j + 2] << 40) | ((uint64_t)data[j + 3] << 32) |
               ((uint64_t)data[j + 4] << 24) | ((uint64_t)data[j + 5] << 16) |
               ((uint64_t)data[j + 6] << 8)  | ((uint64_t)data[j + 7]);
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = rotr64(m[i - 15], 1) ^ rotr64(m[i - 15], 8) ^ (m[i - 15] >> 7);
        uint64_t s1 = rotr64(m[i - 2], 19) ^ rotr64(m[i - 2], 61) ^ (m[i - 2] >> 6);
        m[i] = m[i - 16] + s0 + m[i - 7] + s1;
    }

    uint64_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint64_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (int i = 0; i < 80; i++) {
        uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
        uint64_t ch = (e & f) ^ ((~e) & g);
        uint64_t temp1 = h + S1 + ch + K512[i] + m[i];
        uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

static void sha512_add_bits(pabl_sha512_ctx_t *ctx, uint64_t bits)
{
    uint64_t prev = ctx->bitlen_lo;
    ctx->bitlen_lo += bits;
    if (ctx->bitlen_lo < prev) {
        ctx->bitlen_hi += 1ULL;
    }
}

void pabl_sha512_init(pabl_sha512_ctx_t *ctx)
{
    ctx->datalen = 0;
    ctx->bitlen_lo = 0;
    ctx->bitlen_hi = 0;
    ctx->state[0] = 0x6a09e667f3bcc908ULL;
    ctx->state[1] = 0xbb67ae8584caa73bULL;
    ctx->state[2] = 0x3c6ef372fe94f82bULL;
    ctx->state[3] = 0xa54ff53a5f1d36f1ULL;
    ctx->state[4] = 0x510e527fade682d1ULL;
    ctx->state[5] = 0x9b05688c2b3e6c1fULL;
    ctx->state[6] = 0x1f83d9abfb41bd6bULL;
    ctx->state[7] = 0x5be0cd19137e2179ULL;
}

void pabl_sha512_update(pabl_sha512_ctx_t *ctx, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t rem = len;
    if (rem == 0) {
        return;
    }
    if (ctx->datalen > 0) {
        size_t space = 128U - ctx->datalen;
        size_t take = (rem < space) ? rem : space;
        memcpy(ctx->data + ctx->datalen, p, take);
        ctx->datalen += take;
        p += take;
        rem -= take;
        if (ctx->datalen == 128U) {
            sha512_transform(ctx, ctx->data);
            sha512_add_bits(ctx, 1024ULL);
            ctx->datalen = 0;
        }
    }
    while (rem >= 128U) {
        sha512_transform(ctx, p);
        sha512_add_bits(ctx, 1024ULL);
        p += 128U;
        rem -= 128U;
    }
    if (rem > 0) {
        memcpy(ctx->data, p, rem);
        ctx->datalen = rem;
    }
}

void pabl_sha512_final(pabl_sha512_ctx_t *ctx, uint8_t hash[64])
{
    size_t i = ctx->datalen;
    sha512_add_bits(ctx, (uint64_t)ctx->datalen * 8ULL);

    if (ctx->datalen < 112U) {
        ctx->data[i++] = 0x80;
        while (i < 112U) {
            ctx->data[i++] = 0x00;
        }
    } else {
        ctx->data[i++] = 0x80;
        while (i < 128U) {
            ctx->data[i++] = 0x00;
        }
        sha512_transform(ctx, ctx->data);
        memset(ctx->data, 0, 112U);
    }

    for (int k = 0; k < 8; k++) {
        ctx->data[112 + k] = (uint8_t)(ctx->bitlen_hi >> (56 - k * 8));
        ctx->data[120 + k] = (uint8_t)(ctx->bitlen_lo >> (56 - k * 8));
    }
    sha512_transform(ctx, ctx->data);

    for (int k = 0; k < 8; k++) {
        hash[k * 8 + 0] = (uint8_t)(ctx->state[k] >> 56);
        hash[k * 8 + 1] = (uint8_t)(ctx->state[k] >> 48);
        hash[k * 8 + 2] = (uint8_t)(ctx->state[k] >> 40);
        hash[k * 8 + 3] = (uint8_t)(ctx->state[k] >> 32);
        hash[k * 8 + 4] = (uint8_t)(ctx->state[k] >> 24);
        hash[k * 8 + 5] = (uint8_t)(ctx->state[k] >> 16);
        hash[k * 8 + 6] = (uint8_t)(ctx->state[k] >> 8);
        hash[k * 8 + 7] = (uint8_t)(ctx->state[k]);
    }
}

void pabl_sha512_hex(const uint8_t hash[64], char out_hex[129])
{
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 64; i++) {
        out_hex[i * 2 + 0] = hex[(hash[i] >> 4) & 0xF];
        out_hex[i * 2 + 1] = hex[hash[i] & 0xF];
    }
    out_hex[128] = '\0';
}
