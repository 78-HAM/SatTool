/*
 * Fast Baseline JPEG Huffman Scanner & Resynchronizer (C Core)
 * Compile on Linux/macOS: gcc -O3 -shared -fPIC jpeg_resync.c -o libjpeg_resync.so
 * Compile on Windows (MinGW): gcc -O3 -shared jpeg_resync.c -o jpeg_resync.dll
 */
#include "jpeg_resync.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    int maxcode[17];
    int mincode[17];
    int valptr[17];
    uint8_t huffval[256];
    uint16_t fast[1024];
} HuffTable;

static void build_huff(HuffTable *ht, const uint8_t bits[16], const uint8_t *vals) {
    memset(ht, 0, sizeof(*ht));
    int code = 0;
    int p = 0;
    for (int l = 1; l <= 16; l++) {
        if (bits[l-1] == 0) {
            ht->maxcode[l] = -1;
            ht->mincode[l] = 0;
            ht->valptr[l] = 0;
        } else {
            ht->valptr[l] = p;
            ht->mincode[l] = code;
            for (int i = 0; i < bits[l-1]; i++) {
                uint8_t v = vals[p++];
                ht->huffval[p-1] = v;
                if (l <= 10) {
                    int shift = 10 - l;
                    int base = code << shift;
                    int cnt = 1 << shift;
                    uint16_t entry = (uint16_t)((l << 8) | v);
                    for (int k = 0; k < cnt; k++) {
                        ht->fast[base + k] = entry;
                    }
                }
                code++;
            }
            ht->maxcode[l] = code - 1;
        }
        code <<= 1;
    }
}

typedef struct {
    const uint8_t *data;
    int64_t total_bits;
    int64_t pos;
    uint64_t buf;
    int cnt;
} BitReader;

static inline void br_init(BitReader *br, const uint8_t *data, int64_t total_bits, int64_t start_bit) {
    br->data = data;
    br->total_bits = total_bits;
    br->pos = start_bit;
    br->buf = 0;
    br->cnt = 0;
}

static inline void br_fill(BitReader *br) {
    while (br->cnt <= 56 && br->pos < br->total_bits) {
        int64_t byte_idx = br->pos >> 3;
        int bit_off = (int)(br->pos & 7);
        if (bit_off == 0 && br->pos + 8 <= br->total_bits) {
            br->buf = (br->buf << 8) | br->data[byte_idx];
            br->cnt += 8;
            br->pos += 8;
        } else {
            int rem = 8 - bit_off;
            if (br->pos + rem > br->total_bits) rem = (int)(br->total_bits - br->pos);
            uint8_t b = (br->data[byte_idx] >> (8 - bit_off - rem)) & ((1 << rem) - 1);
            br->buf = (br->buf << rem) | b;
            br->cnt += rem;
            br->pos += rem;
        }
    }
}

static inline int64_t br_tell(const BitReader *br) {
    return br->pos - br->cnt;
}

static inline int br_read_bits(BitReader *br, int n) {
    if (n == 0) return 0;
    if (br->cnt < n) br_fill(br);
    if (br->cnt < n) return -1;
    br->cnt -= n;
    return (int)((br->buf >> br->cnt) & ((1ULL << n) - 1));
}

static inline int br_decode_huff(BitReader *br, const HuffTable *ht) {
    if (br->cnt < 16) br_fill(br);
    if (br->cnt >= 10) {
        int idx = (int)((br->buf >> (br->cnt - 10)) & 0x3FF);
        uint16_t e = ht->fast[idx];
        if (e) {
            br->cnt -= (e >> 8);
            return e & 0xFF;
        }
    }
    int code = 0;
    for (int l = 1; l <= 16; l++) {
        if (br->cnt < 1) {
            br_fill(br);
            if (br->cnt < 1) return -1;
        }
        br->cnt--;
        code = (code << 1) | (int)((br->buf >> br->cnt) & 1);
        if (ht->maxcode[l] >= 0 && code <= ht->maxcode[l]) {
            return ht->huffval[ht->valptr[l] + (code - ht->mincode[l])];
        }
    }
    return -2;
}

static inline int extend_val(int v, int t) {
    if (t == 0) return 0;
    int vt = 1 << (t - 1);
    if (v < vt) return v - (1 << t) + 1;
    return v;
}

static int decode_mcu(
    BitReader *br, int n_blocks, const int *blk_comp,
    const HuffTable *dc_tbls, const HuffTable *ac_tbls,
    const int *blk_dc_id, const int *blk_ac_id, int *dc_pred
) {
    for (int b = 0; b < n_blocks; b++) {
        int s = br_decode_huff(br, &dc_tbls[blk_dc_id[b]]);
        if (s < 0) return s;
        if (s > 11) return -2;
        int diff = 0;
        if (s > 0) {
            int bits = br_read_bits(br, s);
            if (bits < 0) return -1;
            diff = extend_val(bits, s);
        }
        dc_pred[blk_comp[b]] += diff;

        int k = 1;
        while (k < 64) {
            int rs = br_decode_huff(br, &ac_tbls[blk_ac_id[b]]);
            if (rs < 0) return rs;
            if (rs == 0) break;
            int r = rs >> 4;
            int sz = rs & 0x0F;
            if (sz == 0) {
                if (r != 15) return -2;
                k += 16;
                if (k > 64) return -2;
                continue;
            }
            if (sz > 10) return -2;
            k += r;
            if (k >= 64) return -2;
            int abits = br_read_bits(br, sz);
            if (abits < 0) return -1;
            k++;
        }
    }
    return 0;
}

typedef struct {
    HuffTable dc[4];
    HuffTable ac[4];
    int n_comps;
    int n_blocks;
    int blk_comp[10];
    int blk_dc_id[10];
    int blk_ac_id[10];
} JpegScanCtx;

void* ctx_create(
    int n_comps, int n_blocks,
    const int *blk_comp, const int *blk_dc_id, const int *blk_ac_id
) {
    JpegScanCtx *ctx = (JpegScanCtx*)calloc(1, sizeof(JpegScanCtx));
    if (!ctx) return NULL;
    ctx->n_comps = n_comps;
    ctx->n_blocks = n_blocks;
    for (int i = 0; i < n_blocks; i++) {
        ctx->blk_comp[i] = blk_comp[i];
        ctx->blk_dc_id[i] = blk_dc_id[i];
        ctx->blk_ac_id[i] = blk_ac_id[i];
    }
    return ctx;
}

void ctx_set_huff(void *vctx, int is_ac, int tid, const uint8_t bits[16], const uint8_t *vals) {
    JpegScanCtx *ctx = (JpegScanCtx*)vctx;
    if (is_ac) build_huff(&ctx->ac[tid], bits, vals);
    else build_huff(&ctx->dc[tid], bits, vals);
}

void ctx_free(void *vctx) { free(vctx); }

int scan_mcus(
    void *vctx, const uint8_t *data, int64_t total_bits,
    int64_t start_bit, int64_t max_bit, int max_mcus,
    int *init_dc, int64_t *out_bits, int *out_dcs,
    int *out_err, int64_t *out_end_bit
) {
    JpegScanCtx *ctx = (JpegScanCtx*)vctx;
    BitReader br;
    br_init(&br, data, total_bits, start_bit);
    int dc[4] = {0, 0, 0, 0};
    for (int c = 0; c < ctx->n_comps; c++) dc[c] = init_dc[c];

    int count = 0;
    int err = 0;
    int64_t last_good_bit = start_bit;
    int last_good_dc[4];
    memcpy(last_good_dc, dc, sizeof(dc));

    while (count < max_mcus) {
        int64_t cur_bit = br_tell(&br);
        if (cur_bit >= max_bit) break;
        int prev_dc[4];
        memcpy(prev_dc, dc, sizeof(dc));
        int r = decode_mcu(&br, ctx->n_blocks, ctx->blk_comp, ctx->dc, ctx->ac,
                           ctx->blk_dc_id, ctx->blk_ac_id, dc);
        int64_t next_bit = br_tell(&br);
        if (r != 0 || next_bit > max_bit) {
            err = (r != 0) ? r : 0;
            memcpy(dc, prev_dc, sizeof(dc));
            break;
        }
        if (out_bits) out_bits[count] = cur_bit;
        if (out_dcs) {
            for (int c = 0; c < ctx->n_comps; c++) {
                out_dcs[count * ctx->n_comps + c] = dc[c];
            }
        }
        last_good_bit = next_bit;
        memcpy(last_good_dc, dc, sizeof(dc));
        count++;
    }
    if (out_bits) out_bits[count] = last_good_bit;
    for (int c = 0; c < ctx->n_comps; c++) init_dc[c] = last_good_dc[c];
    if (out_err) *out_err = err;
    if (out_end_bit) *out_end_bit = last_good_bit;
    return count;
}

int64_t find_resync_bit(
    void *vctx, const uint8_t *data, int64_t total_bits,
    int64_t search_start, int search_window, int64_t seg_end_bit,
    int skip_mcus, int *out_mcu_count, int64_t *out_end_bit
) {
    int64_t best_start = -1;
    int64_t best_end = -1;
    int best_count = -1;
    int64_t best_rem = 1LL << 60;

    for (int off = 0; off < search_window; off++) {
        int64_t sbit = search_start + off;
        if (sbit >= seg_end_bit) break;
        int dc[4] = {0, 0, 0, 0};
        int err = 0;
        int64_t end_bit = sbit;
        int probe = scan_mcus(vctx, data, total_bits, sbit, seg_end_bit, 200, dc, NULL, NULL, &err, &end_bit);
        if (err == -2 && probe < 200) continue;

        memset(dc, 0, sizeof(dc));
        int cnt = scan_mcus(vctx, data, total_bits, sbit, seg_end_bit, 1000000, dc, NULL, NULL, &err, &end_bit);
        int64_t rem = seg_end_bit - end_bit;
        if (err != -2 && cnt > skip_mcus + 10) {
            if (rem < best_rem || (rem == best_rem && cnt > best_count)) {
                best_rem = rem;
                best_count = cnt;
                best_end = end_bit;
                best_start = sbit;
                if (rem <= 128) break; // Fast exit: reached segment end cleanly (within 1 MCU)!
            }
        }
    }

    if (best_start < 0) return -1;

    int dc[4] = {0, 0, 0, 0};
    int err = 0;
    int64_t conv_bit = best_start;
    int skipped = scan_mcus(vctx, data, total_bits, best_start, seg_end_bit, skip_mcus, dc, NULL, NULL, &err, &conv_bit);
    if (skipped < skip_mcus) return -1;

    memset(dc, 0, sizeof(dc));
    int final_cnt = scan_mcus(vctx, data, total_bits, conv_bit, seg_end_bit, 1000000, dc, NULL, NULL, &err, &best_end);
    if (out_mcu_count) *out_mcu_count = final_cnt;
    if (out_end_bit) *out_end_bit = best_end;
    return conv_bit;
}