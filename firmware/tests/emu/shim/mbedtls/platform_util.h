/* What p256-m.c wants from the rest of mbedTLS, for the made-up phone only */
#pragma once
#define MBEDTLS_PSA_P256M_DRIVER_ENABLED
#include <string.h>
static inline void mbedtls_platform_zeroize(void *p, size_t n) { memset(p, 0, n); }
