/* STEVAL-FCU001V1 physical interfaces. Main owns both buses. */
#include <zephyr/kernel.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>
#include "bus.h"
#include "fcu.h"
#include "hci_const.h"

#define USER DT_PATH(zephyr_user)
#define PIN(name) GPIO_DT_SPEC_GET(USER, name##_gpios)

static const struct gpio_dt_spec sck = PIN(sck);
static const struct gpio_dt_spec sdio = PIN(sdio);
static const struct gpio_dt_spec selects[] = {
	[IMU] = PIN(imu_cs), [MAG] = PIN(mag_cs), [BARO] = PIN(baro_cs),
};
static const struct adc_dt_spec battery = ADC_DT_SPEC_GET(USER);
static const struct device *const bus = DEVICE_DT_GET(DT_NODELABEL(spi1));
static const struct spi_config config = {
	.operation = SPI_OP_MODE_CONTROLLER | SPI_WORD_SET(8) | SPI_TRANSFER_MSB,
	.frequency = 5250000,
};
static const struct gpio_dt_spec reset = PIN(radio_reset);
static const struct gpio_dt_spec cs = PIN(radio_cs);
static const struct gpio_dt_spec irq = PIN(radio_irq);
static struct gpio_callback irq_cb;
static bool bus_ready;

/* Mode 3, MSB first. On F401 a receive-only hardware SPI master keeps
 * clocking until SPE is cleared. Generate exact edges instead, so a Zephyr
 * preemption cannot clock an extra register or leave the host driving SDIO.
 * The main thread is the sole bus owner. No IRQ masking or unbounded waits.
 */
static int shift_out(uint8_t byte)
{
	for (unsigned mask = 0x80; mask; mask >>= 1) {
		if (gpio_pin_set_dt(&sck, 0) || gpio_pin_set_dt(&sdio, !!(byte & mask)) ||
		    gpio_pin_set_dt(&sck, 1)) {
			return -EIO;
		}
	}
	return 0;
}

static int shift_in(uint8_t *byte)
{
	unsigned value = 0;

	for (unsigned bit = 0; bit < 8; bit++) {
		if (gpio_pin_set_dt(&sck, 0) || gpio_pin_set_dt(&sck, 1)) {
			return -EIO;
		}
		int level = gpio_pin_get_dt(&sdio);

		if (level < 0) {
			return level;
		}
		value = (value << 1) | level;
	}
	*byte = value;
	return 0;
}

int sensor_transfer(enum sensor_cs sensor, uint8_t reg, uint8_t *data, size_t count, bool read)
{
	const struct gpio_dt_spec *select = &selects[sensor];

	if (!bus_ready || gpio_pin_configure_dt(&sdio, GPIO_OUTPUT_HIGH)) {
		return -EIO;
	}
	int err = gpio_pin_set_dt(select, 1);

	if (!err) {
		err = shift_out(read ? reg | 0x80 : reg);
	}
	if (!err && read) {
		err = gpio_pin_configure_dt(&sdio, GPIO_INPUT);
	}
	for (size_t i = 0; i < count && !err; i++) {
		err = read ? shift_in(data + i) : shift_out(data[i]);
	}
	err |= gpio_pin_set_dt(select, 0);
	err |= gpio_pin_set_dt(&sck, 1);
	k_busy_wait(1);
	return err;
}

bool sensor_bus_init(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(selects); i++) {
		if (!gpio_is_ready_dt(&selects[i]) ||
		    gpio_pin_configure_dt(&selects[i], GPIO_OUTPUT_INACTIVE)) {
			return false;
		}
	}
	bus_ready = gpio_is_ready_dt(&sck) && gpio_is_ready_dt(&sdio) &&
		    !gpio_pin_configure_dt(&sck, GPIO_OUTPUT_HIGH);
	return bus_ready;
}

bool battery_init(void)
{
	return adc_is_ready_dt(&battery) && !adc_channel_setup_dt(&battery);
}

int battery_sample(void)
{
	uint16_t raw;
	struct adc_sequence seq = { .buffer = &raw, .buffer_size = sizeof(raw) };

	if (adc_sequence_init_dt(&battery, &seq) ||
	    adc_read_dt(&battery, &seq)) {
		return -EIO;
	}
	return raw;
}

static void ready(const struct device *port, struct gpio_callback *cb, gpio_port_pins_t pins)
{
	ARG_UNUSED(port);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	transport_wake();
}

int transport_init(void)
{
	if (!device_is_ready(bus) || !gpio_is_ready_dt(&reset) ||
	    !gpio_is_ready_dt(&cs) || !gpio_is_ready_dt(&irq)) {
		return -ENODEV;
	}
	gpio_init_callback(&irq_cb, ready, BIT(irq.pin));
	if (gpio_pin_configure_dt(&cs, GPIO_OUTPUT_INACTIVE) ||
	    gpio_pin_configure_dt(&reset, GPIO_OUTPUT_ACTIVE) ||
	    gpio_pin_configure_dt(&irq, GPIO_INPUT) ||
	    gpio_add_callback(irq.port, &irq_cb) ||
	    gpio_pin_interrupt_configure_dt(&irq, GPIO_INT_EDGE_TO_ACTIVE)) {
		return -EIO;
	}
	return 0;
}

int radio_bus_reset(void)
{
	int err = gpio_pin_set_dt(&reset, 1);

	k_msleep(5);
	err |= gpio_pin_set_dt(&reset, 0);
	k_msleep(5);
	return err;
}

static int exchange(uint8_t *tx, uint8_t *rx, size_t len)
{
	const struct spi_buf t = { .buf = tx, .len = len };
	const struct spi_buf r = { .buf = rx, .len = len };
	const struct spi_buf_set out = { .buffers = &t, .count = 1 };
	const struct spi_buf_set in = { .buffers = &r, .count = 1 };

	return spi_transceive(bus, &config, &out, &in);
}

/* Keep CS asserted from the 5-byte status header through the payload. */
int radio_transfer(bool read, uint8_t *data, size_t len)
{
	uint8_t header[5] = {read ? 0x0b : 0x0a};
	uint8_t status[5];
	uint8_t dummy[HCI_MAX_PAYLOAD_SIZE + 4];
	int result = -EAGAIN;

	if (len > sizeof(dummy)) {
		return -EMSGSIZE;
	}
	if (read) {
		int level = gpio_pin_get_dt(&irq);

		if (level <= 0) {
			return level ? level : -EAGAIN;
		}
	}
	if (gpio_pin_set_dt(&cs, 1) || exchange(header, status, sizeof(header))) {
		result = -EIO;
	} else if (status[0] == 2) {
		if (read) {
			size_t n = sys_get_le16(status + 3);

			if (n > len) {
				result = -EMSGSIZE;
			} else if (n) {
				memset(dummy, 0xff, n);
				result = exchange(dummy, data, n) ? -EIO : (int)n;
			}
		} else if (status[1] >= len) {
			result = exchange(data, dummy, len) ? -EIO : 0;
		}
	}
	if (gpio_pin_set_dt(&cs, 0)) {
		result = -EIO;
	}
	k_busy_wait(1);
	return result;
}
