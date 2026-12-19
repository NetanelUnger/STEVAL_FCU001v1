/* Run the real Zephyr HCI queue, ST ACI encoders and sensor conversion code.
 * Only the bus transfers, battery sample and link LED are simulated.
 */
#include <zephyr/ztest.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>
#include "bus.h"
#include "fcu.h"
#include "hci_const.h"
#include "bluenrg_aci_const.h"

volatile struct fcu_status fcu_status;
static uint8_t registers[3][128];
static int adc_value;
static const int *adc_samples;
static size_t adc_left;
static bool led, inject, advertised, timeout;
static uint8_t pending[128], complete[128], last[21], last_len;
static uint16_t handle, last_handle;
static unsigned writes, resets;

bool sensor_bus_init(void) { return true; }
bool battery_init(void) { return true; }
int battery_sample(void)
{
	if (!adc_left) {
		return adc_value;
	}
	adc_left--;
	return *adc_samples++;
}
void link_led_set(bool on) { led = on; }

int sensor_transfer(enum sensor_cs sensor, uint8_t reg, uint8_t *buf, size_t n, bool read)
{
	zassert_true(reg + n <= sizeof(registers[0]));
	if (read) {
		memcpy(buf, registers[sensor] + reg, n);
	} else {
		memcpy(registers[sensor] + reg, buf, n);
	}
	return 0;
}

int radio_bus_reset(void)
{
	/* Simulate the module holding write capacity at zero until first read. */
	uint8_t boot[] = {4, 0xff, 3, 1, 0, 1};

	memcpy(pending, boot, sizeof(boot));
	resets++;
	return 0;
}

static void write_terminal(const char *s)
{
	/* GATT attribute modified, connection 7, value handle 17. */
	uint8_t e[] = {4, 0xff, 9, 1, 12, 7, 0, 17, 0, 0, 0, 0};

	memcpy(pending, e, sizeof(e));
	pending[2] += strlen(s);
	pending[9] = strlen(s);
	memcpy(pending + 12, s, strlen(s));
}

int radio_transfer(bool read, uint8_t *data, size_t len)
{
	if (read) {
		uint8_t *event = pending[0] ? pending : complete;
		int n = 3 + event[2];

		if (!event[0]) {
			return -EAGAIN;
		}
		zassert_true(n <= len);
		memcpy(data, event, n);
		event[0] = 0;
		return n;
	}
	if (pending[0]) {
		return -EAGAIN;
	}
	zassert_equal(data[0], HCI_COMMAND_PKT);
	zassert_equal(data[3] + 4, len);
	if (timeout) {
		return 0;
	}
	uint16_t opcode = sys_get_le16(data + 1);
	uint8_t ack[] = {4, EVT_CMD_COMPLETE, 4, 1, data[1], data[2], 0};

	memset(complete, 0, sizeof(complete));
	memcpy(complete, ack, sizeof(ack));
	if (opcode == cmd_opcode_pack(OGF_INFO_PARAM, OCF_READ_LOCAL_VERSION)) {
		complete[2] = 12;
		sys_put_le16(0x3007, complete + 8);
		sys_put_le16(0x1234, complete + 13);
	} else if (opcode == cmd_opcode_pack(OGF_STATUS_PARAM, OCF_READ_RSSI)) {
		complete[2] = 7;
		complete[9] = (uint8_t)-50;
	} else if (cmd_opcode_ogf(opcode) == OGF_VENDOR_CMD) {
		switch (cmd_opcode_ocf(opcode)) {
		case OCF_GAP_INIT:
			complete[2] = 10;
			complete[7] = 1;
			complete[9] = 2;
			break;
		case OCF_GATT_ADD_SERV:
		case OCF_GATT_ADD_CHAR:
			complete[2] = 6;
			sys_put_le16(++handle, complete + 7);
			break;
		case OCF_GAP_SET_DISCOVERABLE:
			zassert_mem_equal(data + 12, "\x09" "DRNTEST", 8);
			advertised = true;
			break;
		case OCF_GATT_UPD_CHAR_VAL:
			last_handle = sys_get_le16(data + 6);
			last_len = data[9];
			zassert_true(last_len <= 20);
			memcpy(last, data + 10, last_len);
			last[last_len] = 0;
			writes++;
			if (inject) {
				/* A second client write arrives before this command's ACK. */
				write_terminal("info");
				inject = false;
			}
			break;
		}
	}
	return 0;
}

ZTEST(fcu, test_voltage_bursts)
{
	/* Same 12-byte environment packet for noise around full scale, a
	 * dropout, a persistent fault, recovery and a genuine voltage change. */
	const int samples[] = {
		3476, 3475, 3477, 3300, 4095,
		3478, 0, 3479, 3478, 3474, 3478,
		-EIO, 3300, 3300, 3300, 3300, 3300,
		0, 3300, 0,
		-ETIMEDOUT, 4096,
		4095, 4095, 4095, 4095, 4095,
		2800, 2800, 2800, 2800, 2800,
	};
	const uint16_t expected[] = {1000, 1001, 950, 0, 0, 1179, 806};
	uint8_t data[12];

	fcu_status.adc = true;
	adc_samples = samples;
	adc_left = ARRAY_SIZE(samples);
	for (size_t i = 0; i < ARRAY_SIZE(expected); i++) {
		environment_frame(data, i * 500, -50);
		zassert_equal(sys_get_le16(data + 6), expected[i], "burst %u", (unsigned)i);
		zassert_equal(fcu_status.battery, expected[i]);
	}
	zassert_equal(adc_left, 0);
}

ZTEST(fcu, test_measurements)
{
	uint8_t data[20];
	const int16_t sample[] = {100, -200, 300, 1000, -2000, 8197};
	const int16_t expected[] = {244, 122, 1000, 140, 70, 210, -300, 150, -450};

	registers[IMU][0x0f] = 0x6a;
	registers[MAG][0x4f] = 0x40;
	registers[BARO][0x0f] = 0xb1;
	sensors_init();
	baro_config();
	zassert_true(fcu_status.imu && fcu_status.mag && fcu_status.baro && fcu_status.adc);
	zassert_equal(registers[IMU][0x10], 0x48);
	zassert_equal(registers[IMU][0x11], 0x4c);
	zassert_false(motion_frame(data, 800));
	registers[IMU][0x1e] = 3;
	memcpy(registers[IMU] + 0x22, sample, sizeof(sample));
	sys_put_le16(100, registers[MAG] + 0x68);
	sys_put_le16(200, registers[MAG] + 0x6a);
	sys_put_le16(-300, registers[MAG] + 0x6c);
	zassert_true(motion_frame(data, 800));
	zassert_equal(sys_get_le16(data), 100);
	zassert_mem_equal(data + 2, expected, sizeof(expected));
	registers[IMU][0x0f] = 0;
	zassert_false(motion_frame(data, 801));

	sys_put_le24(1013 * 4096, registers[BARO] + 0x28);
	sys_put_le16(-1234, registers[BARO] + 0x2b);
	adc_value = 3300;
	environment_frame(data, 4000, -50);
	zassert_equal(sys_get_le32(data + 2), 101300);
	zassert_equal(sys_get_le16(data + 6), 950);
	zassert_equal((int16_t)sys_get_le16(data + 8), -123);
	zassert_equal((int16_t)sys_get_le16(data + 10), -500);
	adc_value = 4095;
	zassert_true(bench_voltage() > 1000);
	adc_value = -EIO;
	zassert_equal(bench_voltage(), 0);
	registers[BARO][0x11] = 0xff;
	memset(registers[BARO] + 0x28, 0, 3);
	environment_frame(data, 4010, 0);
	zassert_equal(sys_get_le32(data + 2), 0);
	zassert_equal(registers[BARO][0x11], 0x08);
}

ZTEST(fcu, test_radio)
{
	const uint32_t id[3] = {1, 2, 3};
	const uint8_t connected[] = {4, 0x3e, 4, 1, 0, 7, 0};
	const uint8_t disconnected[] = {4, 5, 4, 0, 7, 0, 19};

	handle = 10;
	zassert_true(radio_init(id));
	zassert_equal(resets, 2);
	zassert_equal(handle, 16);
	radio_poll(0);
	zassert_true(advertised);
	memcpy(pending, connected, sizeof(connected));
	zassert_true(transport_poll());
	zassert_true(led && fcu_status.connected);
	write_terminal("versionFw");
	zassert_true(transport_poll());
	zassert_equal(last_handle, 16);
	zassert_str_equal(last, "DRNTEST 1.1 / V1");
	write_terminal("versionBle");
	zassert_true(transport_poll());
	zassert_str_equal(last, "BLE HW30 FW0734");
	unsigned before = writes;

	write_terminal("info");
	pending[9] = 21;
	zassert_true(transport_poll());
	zassert_equal(writes, before);
	inject = true;
	write_terminal("versionFw");
	zassert_true(transport_poll());
	zassert_equal(writes, before + 2);
	zassert_equal(last_len, 20);
	zassert_mem_equal(last, "IMU", 3);
	memcpy(pending, disconnected, sizeof(disconnected));
	zassert_true(transport_poll());
	zassert_false(led || fcu_status.connected);
	timeout = true;
	uint8_t nonce[8];

	zassert_not_equal(hci_le_rand(nonce), 0);
	zassert_false(transport_poll());
	zassert_equal(fcu_status.radio_errors, 1);
}

ZTEST_SUITE(fcu, NULL, NULL, NULL, NULL, NULL);
