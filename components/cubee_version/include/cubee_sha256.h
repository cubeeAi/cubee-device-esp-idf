// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "mbedtls/build_info.h"

// 版本报告和 OTA 对相同的镜像原始字节求摘要，旧项目不要求开启 PSA。
#if MBEDTLS_VERSION_MAJOR >= 4
#include "psa/crypto.h"
typedef psa_hash_operation_t cubee_sha256_t;
#define CUBEE_SHA256_INIT PSA_HASH_OPERATION_INIT
#else
#include "mbedtls/sha256.h"
typedef mbedtls_sha256_context cubee_sha256_t;
#define CUBEE_SHA256_INIT {0}
#endif

// 失败或中途停止下载也需执行清理。
static inline bool cubee_sha256_begin(cubee_sha256_t *sha)
{
#if MBEDTLS_VERSION_MAJOR >= 4
    return psa_crypto_init() == PSA_SUCCESS && psa_hash_setup(sha, PSA_ALG_SHA_256) == PSA_SUCCESS;
#else
    mbedtls_sha256_init(sha);
    return mbedtls_sha256_starts(sha, 0) == 0;
#endif
}

static inline bool cubee_sha256_update(cubee_sha256_t *sha, const unsigned char *data, size_t size)
{
#if MBEDTLS_VERSION_MAJOR >= 4
    return psa_hash_update(sha, data, size) == PSA_SUCCESS;
#else
    return mbedtls_sha256_update(sha, data, size) == 0;
#endif
}

static inline bool cubee_sha256_finish(cubee_sha256_t *sha, unsigned char digest[32])
{
#if MBEDTLS_VERSION_MAJOR >= 4
    size_t written = 0;
    return psa_hash_finish(sha, digest, 32, &written) == PSA_SUCCESS && written == 32;
#else
    return mbedtls_sha256_finish(sha, digest) == 0;
#endif
}

static inline void cubee_sha256_free(cubee_sha256_t *sha)
{
#if MBEDTLS_VERSION_MAJOR >= 4
    psa_hash_abort(sha);
#else
    mbedtls_sha256_free(sha);
#endif
}

// 单次摘要用于设备报告标识、公钥指纹和签名清单。
static inline bool cubee_sha256(const unsigned char *data, size_t size, unsigned char digest[32])
{
    cubee_sha256_t sha = CUBEE_SHA256_INIT;
    bool ok = cubee_sha256_begin(&sha) && cubee_sha256_update(&sha, data, size) &&
              cubee_sha256_finish(&sha, digest);
    cubee_sha256_free(&sha);
    return ok;
}
