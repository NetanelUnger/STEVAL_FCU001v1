#pragma once
#include <stdint.h>
#include <stddef.h>
/* Only the command terminal is active between rc:on and rc:off. */
uint8_t rc_quiet(void);
uint8_t rc_command(const uint8_t *data,size_t n);
void rc_reset(void);
void rc_poll(uint32_t now);
void rc_tick(uint32_t now);
int rc_sensor(int16_t a[3],int16_t g[3]);
