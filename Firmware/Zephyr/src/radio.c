/* BlueST services and commands used by FCU-Panel. All callbacks run on main. */
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>
#include "fcu.h"
#include "ble_status.h"
#include "hci_const.h"
#include "bluenrg_gap.h"
#include "bluenrg_aci.h"
#include "uuid_ble_service.h"

#define NAME "DRNTEST"
#define CHECK(op) do { if ((op) != BLE_STATUS_SUCCESS) { return false; } } while (0)

static uint16_t connection, sensors, motion, environment, state, console, terminal;
static uint16_t radio_fw;
static uint8_t revision;
static bool advertise;
#ifdef CONFIG_FCU_RC
static bool requested_interval;
#endif

bool radio_init(const uint32_t id[3])
{
	uint16_t gap, devname, appearance;
	uint8_t uuid[16];
	uint32_t u = id[0] ^ id[1] ^ id[2];
	uint8_t address[6] = { u, u >> 8, u >> 16, u >> 24, (id[0] >> 8) ^ id[1], 0xd7 };

#ifdef CONFIG_FCU_RC
	address[5] = 0xe3;
	bench_select_mount(u, address[4]);
#endif
	radio_reset();
	CHECK(radio_version(&revision, &radio_fw));
	radio_reset();
	CHECK(aci_gatt_init());
	CHECK(aci_gap_init_IDB05A1(GAP_PERIPHERAL_ROLE_IDB05A1, 0, sizeof(NAME) - 1,
				   &gap, &devname, &appearance));
	CHECK(hci_le_set_random_address(address));
	CHECK(aci_gatt_update_char_value(gap, devname, 0, sizeof(NAME) - 1, (uint8_t *)NAME));
	(void)aci_hal_set_tx_power_level(1, 4);

	COPY_HW_SENS_W2ST_SERVICE_UUID(uuid);
	CHECK(aci_gatt_add_serv(UUID_TYPE_128, uuid, PRIMARY_SERVICE, 10, &sensors));
	COPY_ACC_GYRO_MAG_W2ST_CHAR_UUID(uuid);
	CHECK(aci_gatt_add_char(sensors, UUID_TYPE_128, uuid, 20, CHAR_PROP_NOTIFY,
				ATTR_PERMISSION_NONE, GATT_DONT_NOTIFY_EVENTS, 16, 0, &motion));
	COPY_ENVIRONMENTAL_W2ST_CHAR_UUID(uuid);
	uuid[14] |= 0x1d;
	CHECK(aci_gatt_add_char(sensors, UUID_TYPE_128, uuid, 12, CHAR_PROP_NOTIFY | CHAR_PROP_READ,
				ATTR_PERMISSION_NONE, GATT_DONT_NOTIFY_EVENTS, 16, 0, &environment));
	COPY_ARMING_W2ST_CHAR_UUID(uuid);
	CHECK(aci_gatt_add_char(sensors, UUID_TYPE_128, uuid, 3, CHAR_PROP_NOTIFY | CHAR_PROP_READ,
				ATTR_PERMISSION_NONE, GATT_DONT_NOTIFY_EVENTS, 16, 0, &state));
	COPY_CONSOLE_SERVICE_UUID(uuid);
	CHECK(aci_gatt_add_serv(UUID_TYPE_128, uuid, PRIMARY_SERVICE, 4, &console));
	COPY_TERM_CHAR_UUID(uuid);
	CHECK(aci_gatt_add_char(console, UUID_TYPE_128, uuid, 20, CHAR_PROP_NOTIFY | CHAR_PROP_WRITE,
				ATTR_PERMISSION_NONE, GATT_NOTIFY_ATTRIBUTE_WRITE, 16, 1, &terminal));
	CHECK(hci_le_set_scan_resp_data(0, NULL));
	advertise = true;
	return true;
}

void bench_send(const uint8_t *bytes, unsigned n)
{
	if (fcu_status.connected && n && n <= 20) {
		aci_gatt_update_char_value(console, terminal, 0, n, (uint8_t *)bytes);
	}
}

static void answer(const uint8_t *data, size_t n)
{
	char text[21];

#ifdef CONFIG_FCU_OTA
	if (!rc_quiet() && ota_command(data, n)) {
		return;
	}
#endif
#ifdef CONFIG_FCU_RC
	if (rc_command(data, n)) {
		return;
	}
#endif
	if (n == 9 && !memcmp(data, "versionFw", 9)) {
#ifdef CONFIG_FCU_OTA
		strcpy(text, ota_trial() ? NAME " 3.1 / T1" : NAME " 3.1 / V1");
#elif defined(CONFIG_FCU_REMOTE)
		strcpy(text, NAME " 3.0 / V1");
#elif defined(CONFIG_FCU_BENCH)
		strcpy(text, NAME " 2.0 / V1");
#else
		strcpy(text, NAME " 1.1 / V1");
#endif
	} else if (n == 10 && !memcmp(data, "versionBle", 10)) {
		const char *hex = "0123456789ABCDEF";

		strcpy(text, "BLE HW00 FW0000");
		text[6] = hex[revision >> 4];
		text[7] = hex[revision & 15];
		for (unsigned i = 0; i < 4; i++) {
			text[14 - i] = hex[(radio_fw >> (4 * i)) & 15];
		}
	} else if (n == 4 && !memcmp(data, "env?", 4)) {
		baro_diagnostic(text);
	} else if (n == 4 && !memcmp(data, "info", 4)) {
		strcpy(text, "IMU- MAG- P- T- ADC-");
		if (fcu_status.imu) {
			text[3] = '+';
		}
		if (fcu_status.mag) {
			text[8] = '+';
		}
		if (fcu_status.baro) {
			text[11] = text[14] = '+';
		}
		if (fcu_status.adc) {
			text[19] = '+';
		}
	} else {
#ifdef CONFIG_FCU_CONTROLS
		bench_command(data, n);
#endif
		return;
	}
	bench_send((const uint8_t *)text, strlen(text));
}

void radio_disconnect(void)
{
#ifdef CONFIG_FCU_OTA
	ota_disconnect();
#endif
#ifdef CONFIG_FCU_RC
	rc_reset();
	requested_interval = false;
#endif
#ifdef CONFIG_FCU_CONTROLS
	bench_link_reset();
#endif
	fcu_status.connected = false;
	advertise = true;
	link_led_set(false);
}

void HCI_Event_CB(void *packet)
{
	hci_uart_pckt *h = packet;
	hci_event_pckt *e = (void *)h->data;

	if (e->evt == EVT_DISCONN_COMPLETE) {
		radio_disconnect();
	} else if (e->evt == EVT_LE_META_EVENT && e->plen >= 4 &&
		   e->data[0] == EVT_LE_CONN_COMPLETE) {
		radio_disconnect();
		if (e->data[1] == 0) {
			connection = sys_get_le16(e->data + 2);
			advertise = false;
			fcu_status.connected = true;
			link_led_set(true);
		}
	} else if (e->evt == EVT_VENDOR && fcu_status.connected && e->plen >= 9 &&
		   sys_get_le16(e->data) == EVT_BLUE_GATT_ATTRIBUTE_MODIFIED) {
		evt_gatt_attr_modified_IDB05A1 *w = (void *)(e->data + 2);

		if (w->conn_handle == connection && w->attr_handle == terminal + 1 &&
		    !w->offset && w->data_length <= 20 && 9 + w->data_length <= e->plen) {
			answer(w->att_data, w->data_length);
		}
	}
}

static void send_environment(uint32_t now)
{
	uint8_t data[12], armed[3] = {0};
	uint16_t handle = connection;
	int8_t rssi;

	if (!fcu_status.connected || hci_read_rssi(&handle, &rssi)) {
		rssi = 0;
	}
	environment_frame(data, now, rssi);
	if (!fcu_status.connected) {
		return;
	}
	aci_gatt_update_char_value(sensors, environment, 0, sizeof(data), data);
	sys_put_le16(now >> 3, armed);
#ifdef CONFIG_FCU_CONTROLS
	armed[2] = !!bench_active();
#endif
	aci_gatt_update_char_value(sensors, state, 0, sizeof(armed), armed);
}

void radio_poll(uint32_t now)
{
	static uint32_t slow, fast, retry = (uint32_t)-1000;
	static const char name[] = "\x09" NAME; /* complete local name AD type */

#ifdef CONFIG_FCU_RC
	bool quiet = rc_quiet();

#ifdef CONFIG_FCU_OTA
	quiet |= ota_busy();
#endif
	if (quiet) {
		if (fcu_status.connected && !requested_interval) {
			requested_interval = true;
			(void)aci_l2cap_connection_parameter_update_request(connection, 6, 12, 0, 200);
			now = k_uptime_get_32();
		}
		if (rc_quiet()) {
			rc_poll(now);
		}
		return;
	}
#endif
#ifdef CONFIG_FCU_CONTROLS
	bench_poll();
#endif
	if (advertise && now - retry >= 1000) {
		retry = now;
		advertise = aci_gap_set_discoverable(ADV_IND, 0, 0, STATIC_RANDOM_ADDR,
						     NO_WHITE_LIST_USE, sizeof(name) - 1,
						     name, 0, NULL, 0, 0) != BLE_STATUS_SUCCESS;
	}
	/* Collect snapshots for SWD before a phone/browser is connected too. */
	if (now - slow >= 500) {
		slow = now;
		send_environment(now);
	} else if (now - fast >= 50) {
		uint8_t data[20];

		fast = now;
		if (motion_frame(data, now) && fcu_status.connected) {
			aci_gatt_update_char_value(sensors, motion, 0, sizeof(data), data);
		}
	}
}
