#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
void *ctx_create(int components, int blocks, const int *block_comp, const int *block_dc, const int *block_ac);
void ctx_free(void *context);
void ctx_set_huff(void *context, int ac, int index, const uint8_t bits[16], const uint8_t *values);
int scan_mcus(void *context, const uint8_t *data, int64_t total_bits, int64_t start_bit,
              int64_t max_bit, int max_mcus, int *dc, int64_t *positions, int *dcs,
              int *error, int64_t *end_bit);
int64_t find_resync_bit(void *context, const uint8_t *data, int64_t total_bits,
                        int64_t start, int window, int64_t end, int skip, int *count, int64_t *end_bit);
#ifdef __cplusplus
}
#endif
