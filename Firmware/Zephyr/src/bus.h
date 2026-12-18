#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Hardware boundary shared with the offline Zephyr protocol test. */
enum sensor_cs { IMU, MAG, BARO };

bool sensor_bus_init(void);
int sensor_transfer(enum sensor_cs sensor, uint8_t reg, uint8_t *bytes, size_t count, bool read);
bool battery_init(void);
int battery_sample(void);
int radio_bus_reset(void);
int radio_transfer(bool read, uint8_t *data, size_t len);
