/* STEVAL-FCU001V1 sensor registers, physical units and BlueST frames. */
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include "bus.h"
#include "fcu.h"

static uint8_t baro_raw[5];

static int read_reg(enum sensor_cs cs, uint8_t reg)
{
	uint8_t value;

	return sensor_transfer(cs, reg, &value, 1, true) ? -EIO : value;
}

static bool write_reg(enum sensor_cs cs, uint8_t reg, uint8_t value)
{
	return !sensor_transfer(cs, reg, &value, 1, false);
}

static bool start_imu(void)
{
	const uint8_t odr = IS_ENABLED(CONFIG_FCU_RC) ? 0x60 : 0x40; /* 416 or 104 Hz */

	/* Enable SIM before trying to read WHO_AM_I. BDU + IF_INC for a
	 * contiguous gyro/accel sample. CTRL4_C disables the I2C interface.
	 */
	return write_reg(IMU, 0x12, 0x4c) && read_reg(IMU, 0x0f) == 0x6a &&
	       write_reg(IMU, 0x13, 0x04) && write_reg(IMU, 0x0a, 0) &&
	       write_reg(IMU, 0x10, odr | 0x08) && write_reg(IMU, 0x11, odr | 0x0c) &&
	       read_reg(IMU, 0x10) == (odr | 0x08) && read_reg(IMU, 0x11) == (odr | 0x0c);
}

void baro_config(void)
{
	fcu_status.baro = false;
	if (!write_reg(BARO, 0x10, 1)) {
		return;
	}
	k_msleep(2);
	/* LPS22HB: SPI 3-wire, single-register reads, I2C_DIS only, 25 Hz + BDU. */
	fcu_status.baro = read_reg(BARO, 0x0f) == 0xb1 &&
			  write_reg(BARO, 0x11, 0x08) && write_reg(BARO, 0x10, 0x33);
}

void sensors_init(void)
{
	fcu_status.adc = battery_init();
	if (!sensor_bus_init()) {
		return;
	}
	k_msleep(20);
	fcu_status.imu = start_imu();
	/* LIS2MDL: I2C off, BDU, 3-wire, temp compensation, 100 Hz continuous. */
	fcu_status.mag = write_reg(MAG, 0x62, 0x30) && read_reg(MAG, 0x4f) == 0x40 &&
			 write_reg(MAG, 0x60, 0x8c);
	/* Configure the LPS22HB after the radio's final reset. */
}

uint16_t bench_voltage(void)
{
	int raw = fcu_status.adc ? battery_sample() : -EIO;

	if (raw < 0 || raw > 4095) {
		fcu_status.battery = 0;
		return 0;
	}
	/* 10k/20k divider, 3.3 V VDDA. Keep overvoltage values above 1000. */
	uint32_t mv = raw * 3300u * 30u / (4095u * 20u);

	fcu_status.battery = (mv * 1000u + 2100u) / 4200u;
	return fcu_status.battery;
}

/* ST orientation 3: -Y, X, Z. Convert to mg, 0.1 deg/s or mG before clipping. */
static void axes(int16_t out[3], const uint8_t *raw, int multiplier, int divisor)
{
	const int32_t oriented[] = {
		-(int32_t)(int16_t)sys_get_le16(raw + 2),
		(int16_t)sys_get_le16(raw),
		(int16_t)sys_get_le16(raw + 4)
	};

	for (int i = 0; i < 3; i++) {
		out[i] = CLAMP(oriented[i] * multiplier / divisor, INT16_MIN, INT16_MAX);
	}
}

static int read_imu(int16_t a[3], int16_t g[3])
{
	uint8_t raw[12];

	if (!fcu_status.imu || read_reg(IMU, 0x0f) != 0x6a) {
		return -EIO;
	}
	int status = read_reg(IMU, 0x1e);

	if (status < 0 || (status & 3) != 3) {
		return status < 0 ? status : 0;
	}
	if (sensor_transfer(IMU, 0x22, raw, sizeof(raw), true)) {
		return -EIO;
	}
	axes(a, raw + 6, 122, 1000);
	axes(g, raw, 70, 100);
	for (unsigned i = 0; i < 3; i++) {
		fcu_status.accel_mg[i] = a[i];
		fcu_status.gyro_deci_dps[i] = g[i];
	}
	fcu_status.imu_samples++;
	return 1;
}

#ifdef CONFIG_FCU_RC
int rc_sensor(int16_t a[3], int16_t g[3])
{
	int status = read_imu(a, g);

	if (status > 0) {
		bench_align(a);
		bench_align(g);
	}
	return status;
}
#endif

bool motion_frame(uint8_t data[20], uint32_t now)
{
	int16_t values[9] = {0};
	uint8_t raw[6];

	if (read_imu(values, values + 3) != 1) {
		return false;
	}
	if (fcu_status.mag && !sensor_transfer(MAG, 0x68, raw, sizeof(raw), true)) {
		axes(values + 6, raw, 3, 2);
	}
	for (unsigned i = 0; i < 3; i++) {
		fcu_status.mag_mgauss[i] = values[i + 6];
	}
	sys_put_le16(now >> 3, data);
	for (unsigned i = 0; i < ARRAY_SIZE(values); i++) {
		sys_put_le16(values[i], data + 2 + 2 * i);
	}
#ifdef CONFIG_FCU_CONTROLS
	bench_sample(data, now);
#endif
	return true;
}

void baro_diagnostic(char text[21])
{
	static const char hex[] = "0123456789ABCDEF";
	const uint8_t regs[] = { 0x0f, 0x10, 0x11, 0x27 };

	text[0] = 'E';
	for (unsigned i = 0; i < 9; i++) {
		uint8_t value = i < 4 ? read_reg(BARO, regs[i]) : baro_raw[i - 4];

		text[1 + 2 * i] = hex[value >> 4];
		text[2 + 2 * i] = hex[value & 15];
	}
	text[19] = 0;
}

void environment_frame(uint8_t data[12], uint32_t now, int8_t rssi)
{
	uint32_t pressure = 0;
	int16_t temperature = 0;
	bool ok = fcu_status.baro;

	/* PRESS_OUT_H releases BDU. Read temperature first and PRESS_OUT_H last. */
	for (unsigned i = 0; i < 5 && ok; i++) {
		unsigned index = (i + 3) % 5;
		int value = read_reg(BARO, 0x28 + index);

		ok = value >= 0;
		baro_raw[index] = value;
	}
	uint32_t raw = sys_get_le24(baro_raw);

	if (ok && raw >= 260u * 4096 && raw <= 1260u * 4096) {
		pressure = (raw * 100u + 2048u) / 4096u;
		temperature = (int16_t)sys_get_le16(baro_raw + 3) / 10;
	} else {
		baro_config();
	}
	fcu_status.pressure_pa = pressure;
	fcu_status.temperature_deci_c = temperature;
	sys_put_le16(now >> 3, data);
	sys_put_le32(pressure, data + 2);
	sys_put_le16(bench_voltage(), data + 6);
	sys_put_le16(temperature, data + 8);
	sys_put_le16(rssi * 10, data + 10);
}
