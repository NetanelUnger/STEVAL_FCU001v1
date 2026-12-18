#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef CONFIG_FCU_CONTROLS
#include "bench_controls.h"
#endif
#ifdef CONFIG_FCU_RC
#include "remote.h"
#endif
#ifdef CONFIG_FCU_OTA
#include "ota.h"
#endif

/* Visible over SWD even with no console and no BLE connection. */
struct fcu_status {
	uint32_t loops;
	uint32_t ticks;
	uint32_t imu_samples;
	uint32_t radio_errors;
	uint32_t last_opcode;
	uint32_t stage;
	uint32_t pressure_pa;
	int16_t temperature_deci_c;
	int16_t accel_mg[3], gyro_deci_dps[3], mag_mgauss[3];
	uint16_t battery;
	bool imu, mag, baro, adc, connected;
};
extern volatile struct fcu_status fcu_status;

void sensors_init(void);
void baro_config(void);
void baro_diagnostic(char text[21]);
bool motion_frame(uint8_t data[20], uint32_t now);
void environment_frame(uint8_t data[12], uint32_t now, int8_t rssi);
uint16_t bench_voltage(void);

int transport_init(void);
void radio_reset(void);
bool transport_poll(void);
void transport_wait(void);
void transport_wake(void);
bool radio_init(const uint32_t id[3]);
void radio_poll(uint32_t now);
void radio_disconnect(void);
void link_led_set(bool on);
int radio_version(uint8_t *hw, uint16_t *fw);
