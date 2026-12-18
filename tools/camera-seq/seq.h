// SPDX-License-Identifier: MIT-0
/* tools/camera-seq: the trace and the model (seq_fake.c, seq_model.c) */
#ifndef SEQ_H
#define SEQ_H
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
void seq_trace(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void seq_set_bootargs(const char *s);
void seq_set_limit(uint64_t seconds);
void seq_traps(void);
bool seq_run_next_thread(void);
extern jmp_buf seq_cut;
extern int seq_cut_armed;
uint32_t seq_shadow(uint64_t pa);
void seq_shadow_put(uint64_t pa, uint32_t v);
void seq_store(uint64_t pa, uint32_t v);
void *seq_ring(void);
uint64_t seq_ring_size(void);
uint64_t seq_ring_pa(void);
void seq_set_absent(const char *list);
void seq_set_shot(uint64_t seconds, uint32_t n, uint32_t tp);
/* the model (seq_model.c) */
uint32_t seq_model_reset(uint64_t pa);
uint32_t seq_model_read(uint64_t pa, uint32_t shadow);
void seq_model_write(uint64_t pa, uint32_t v);
uint32_t seq_i2c_read(const char *bus, uint8_t addr, uint8_t *buf, uint32_t len);
uint32_t seq_i2c_write(const char *bus, uint8_t addr, const uint8_t *buf, uint32_t len);
#endif
