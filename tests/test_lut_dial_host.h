/* SPDX-License-Identifier: GPL-3.0-only */
/* Force-included into the C files of lut-dial for the host test. Addresses of the camera become lookups. */
#ifndef TEST_LUT_DIAL_HOST_H
#define TEST_LUT_DIAL_HOST_H

#include <stdint.h>

void *host_function(uint64_t address);
void *host_variable(uint64_t address);

#define CALL(address, result, ...) ((result (*)(__VA_ARGS__))host_function(UINT64_C(address)))
#define STOCK(type, address) (*(const volatile type *)host_variable(UINT64_C(address)))
#define IN_RAM(p) ((p) != 0 && !((p) & 7u))

#endif /* TEST_LUT_DIAL_HOST_H */
