/* SPBTLE-RF / BlueNRG-MS. EXTI4 only wakes main. The SPI bus, command
 * responses and pending GATT events are all owned by that same thread.
 */
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>
#include "bus.h"
#include "fcu.h"
#include "hci_const.h"

static K_SEM_DEFINE(wakeup, 0, 1);
K_MSGQ_DEFINE_STATIC(events, HCI_READ_PACKET_SIZE, 8, 4);
static bool failed;

void transport_wake(void)
{
	k_sem_give(&wakeup);
}

void transport_wait(void)
{
	k_sem_take(&wakeup, K_FOREVER);
}

static int read_event(uint8_t *packet)
{
	int n = radio_transfer(true, packet, HCI_READ_PACKET_SIZE);

	if (n < 0) {
		return n;
	}
	if (n < 3 || packet[0] != HCI_EVENT_PKT || n != packet[2] + 3 ||
	    packet[1] == EVT_HARDWARE_ERROR) {
		return -EPROTO;
	}
	return 0;
}

static int fault(void)
{
	fcu_status.radio_errors++;
	failed = true;
	return -EIO;
}

void radio_reset(void)
{
	k_msgq_purge(&events);
	if (radio_bus_reset()) {
		fault();
	}
}

bool transport_poll(void)
{
	/* Bound work per iteration so a burst cannot starve rc_poll(). */
	for (unsigned i = 0; i < 4 && !failed; i++) {
		uint8_t packet[HCI_READ_PACKET_SIZE];

		if (k_msgq_get(&events, packet, K_NO_WAIT)) {
			int err = read_event(packet);

			if (err == -EAGAIN) {
				break;
			}
			if (err) {
				fault();
				break;
			}
		}
		HCI_Event_CB(packet);
	}
	return !failed;
}

/* ST ACI uses synchronous HCI requests. Preserve unrelated events in order
 * without re-entering the GATT callbacks from inside an outstanding request.
 */
int hci_send_req(struct hci_request *req, BOOL async)
{
	uint8_t command[4 + HCI_MAX_PAYLOAD_SIZE] = {HCI_COMMAND_PKT};
	uint16_t opcode = cmd_opcode_pack(req->ogf, req->ocf);
	uint32_t start = k_uptime_get_32();

	if (failed || async || req->clen < 0 || req->clen > HCI_MAX_PAYLOAD_SIZE ||
	    req->rlen < 1 || !req->rparam) {
		return -EINVAL;
	}
	fcu_status.last_opcode = opcode;
	sys_put_le16(opcode, command + 1);
	command[3] = req->clen;
	if (req->clen) {
		memcpy(command + 4, req->cparam, req->clen);
	}
	int err;

	while ((err = radio_transfer(false, command, 4 + req->clen)) == -EAGAIN) {
		/* Some revisions keep write capacity at zero while a reset or
		 * connection event is still waiting on the IRQ line.
		 */
		uint8_t pending[HCI_READ_PACKET_SIZE] = {0};
		int rc = read_event(pending);

		if ((!rc && k_msgq_put(&events, pending, K_NO_WAIT)) ||
		    (rc && rc != -EAGAIN)) {
			return fault();
		}
		if (k_uptime_get_32() - start >= 15) {
			return fault();
		}
		k_busy_wait(50);
	}
	if (err) {
		return fault();
	}
	while (k_uptime_get_32() - start < 100) {
		uint8_t packet[HCI_READ_PACKET_SIZE] = {0};

		err = read_event(packet);
		if (err == -EAGAIN) {
			k_sem_take(&wakeup, K_TICKS(1));
			continue;
		}
		if (err) {
			return fault();
		}
		uint8_t *p = packet + 3;
		int n = packet[2];

		if (packet[1] == EVT_CMD_STATUS) {
			if (n < 4 || sys_get_le16(p + 2) != opcode) {
				return fault();
			}
			if (req->event != EVT_CMD_STATUS && !p[0]) {
				continue;
			}
			n = 1;
		} else if (packet[1] == EVT_CMD_COMPLETE) {
			if (n < 4 || sys_get_le16(p + 1) != opcode) {
				return fault();
			}
			p += 3;
			n -= 3;
		} else {
			if (k_msgq_put(&events, packet, K_NO_WAIT)) {
				return fault();
			}
			continue;
		}
		if (n < req->rlen && !p[0]) {
			return fault();
		}
		memcpy(req->rparam, p, MIN(n, req->rlen));
		return 0;
	}
	return fault();
}

static int request(uint16_t group, uint16_t op, void *in, int size, void *out, int len)
{
	struct hci_request r = {
		.ogf = group, .ocf = op, .cparam = in, .clen = size, .rparam = out, .rlen = len,
	};

	return hci_send_req(&r, FALSE) ? -EIO : *(uint8_t *)out;
}

int radio_version(uint8_t *hw, uint16_t *fw)
{
	read_local_version_rp v;
	int rc = request(OGF_INFO_PARAM, OCF_READ_LOCAL_VERSION, NULL, 0, &v, sizeof(v));

	if (!rc) {
		*hw = v.hci_revision >> 8;
		*fw = (v.hci_revision << 8) | (v.lmp_pal_subversion & 0xff);
	}
	return rc;
}

int hci_le_set_random_address(tBDAddr address)
{
	uint8_t status;

	return request(OGF_LE_CTL, OCF_LE_SET_RANDOM_ADDRESS, address, 6, &status, 1);
}

int hci_le_set_scan_resp_data(uint8_t length, const uint8_t data[])
{
	uint8_t scan[32] = {length};
	uint8_t status;

	if (length > 31) {
		return -EINVAL;
	}
	if (length) {
		memcpy(scan + 1, data, length);
	}
	return request(OGF_LE_CTL, OCF_LE_SET_SCAN_RESPONSE_DATA, scan, sizeof(scan), &status, 1);
}

int hci_le_rand(uint8_t bytes[8])
{
	le_rand_rp r;
	int rc = request(OGF_LE_CTL, OCF_LE_RAND, NULL, 0, &r, sizeof(r));

	if (!rc) {
		memcpy(bytes, r.random, 8);
	}
	return rc;
}

int hci_read_rssi(uint16_t *handle, int8_t *rssi)
{
	read_rssi_rp r;
	int rc = request(OGF_STATUS_PARAM, OCF_READ_RSSI, handle, 2, &r, sizeof(r));

	if (!rc) {
		*rssi = r.rssi;
	}
	return rc;
}
