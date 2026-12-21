/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>
void firmware_assert(void);
#define LWIP_PLATFORM_DIAG(x) do {} while(0)
#define LWIP_PLATFORM_ASSERT(x) firmware_assert()
#define LWIP_NO_STDIO_H 1
#define LWIP_NO_CTYPE_H 1
#define LWIP_RAND() ((uint32_t)0x72531a01)
