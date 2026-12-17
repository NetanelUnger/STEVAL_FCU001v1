#pragma once
#include <stdint.h>
#include <stddef.h>

void bench_init(void);
void bench_select_mount(uint32_t board,uint8_t suffix);
void bench_align(int16_t axes[3]);
void bench_link_reset(void);
void bench_tick(uint32_t now);
void bench_poll(void);
void bench_stop(void);
uint8_t bench_active(void);
void bench_command(const uint8_t *data, size_t n);
void bench_sample(uint8_t frame[20],uint32_t now);
void bench_send(const uint8_t *bytes, unsigned n);
uint16_t bench_voltage(void);
uint8_t verify_packet(const uint8_t nonce[8],const uint8_t data[20],unsigned header);
void bench_copy_trim(int16_t out[6]);
