/* Zephyr owns the clocks, exception table, SysTick and sleep state. */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/drivers/gpio.h>
#include <soc.h>
#include <stm32_ll_gpio.h>
#include "fcu.h"

#define USER DT_PATH(zephyr_user)
#define GATES (BIT(6) | BIT(7) | BIT(8) | BIT(9))
#define GATE(i) GPIO_DT_SPEC_GET_BY_IDX(USER, gate_gpios, i)

static const struct gpio_dt_spec led1 = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
static const struct gpio_dt_spec led2 = GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios);
static const struct gpio_dt_spec gates[] = { GATE(0), GATE(1), GATE(2), GATE(3) };
volatile struct fcu_status fcu_status;

BUILD_ASSERT(DT_REG_SIZE(DT_NODELABEL(flash0)) == 256 * 1024);
BUILD_ASSERT(DT_REG_SIZE(DT_NODELABEL(sram0)) == 64 * 1024);
BUILD_ASSERT(!DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(timers4)));
BUILD_ASSERT(CONFIG_SYS_CLOCK_TICKS_PER_SEC == 1000);
BUILD_ASSERT(DT_PROP(DT_NODELABEL(rcc), clock_frequency) == 84000000);
BUILD_ASSERT(DT_PROP(DT_NODELABEL(rcc), apb1_prescaler) == 2);
#ifdef CONFIG_FCU_OTA
BUILD_ASSERT(APP_SLOT == SLOT_A || APP_SLOT == SLOT_B);
BUILD_ASSERT(DT_REG_ADDR(DT_CHOSEN(zephyr_code_partition)) == APP_SLOT);
BUILD_ASSERT(DT_REG_SIZE(DT_CHOSEN(zephyr_code_partition)) == IMAGE_LIMIT);
#endif

/* Drive PB6..9 low before peripheral drivers start, also on a standalone boot. */
static int hold_gates(void)
{
	__HAL_RCC_GPIOB_CLK_ENABLE();
	GPIOB->BSRR = GATES << 16;
	MODIFY_REG(GPIOB->PUPDR, 0xff000, 0xaa000);
	MODIFY_REG(GPIOB->MODER, 0xff000, 0x55000);
	return 0;
}
SYS_INIT(hold_gates, PRE_KERNEL_1, 0);

static bool lock_gates(void)
{
	for (unsigned i = 0; i < ARRAY_SIZE(gates); i++) {
		if (gates[i].pin != i + 6 || gates[i].port != DEVICE_DT_GET(DT_NODELABEL(gpiob)) ||
		    !gpio_is_ready_dt(&gates[i]) ||
		    gpio_pin_configure_dt(&gates[i], GPIO_OUTPUT_INACTIVE)) {
			return false;
		}
	}
#ifdef CONFIG_FCU_CONTROLS
	bench_init();
	for (unsigned i = 0; i < ARRAY_SIZE(gates); i++) {
		uint32_t pin = BIT(gates[i].pin);

		if (i < 2) {
			LL_GPIO_SetAFPin_0_7(GPIOB, pin, LL_GPIO_AF_2);
		} else {
			LL_GPIO_SetAFPin_8_15(GPIOB, pin, LL_GPIO_AF_2);
		}
		LL_GPIO_SetPinMode(GPIOB, pin, LL_GPIO_MODE_ALTERNATE);
	}
#endif
	LL_GPIO_LockPin(GPIOB, GATES);
	return LL_GPIO_IsPinLocked(GPIOB, GATES) && (GPIOB->LCKR & GPIO_LCKR_LCKK);
}

void link_led_set(bool on)
{
	gpio_pin_set_dt(&led2, on);
}

static void fail(void)
{
#ifdef CONFIG_FCU_CONTROLS
	bench_stop();
#endif
	gpio_pin_set_dt(&led1, 0);
	for (;;) {
		gpio_pin_toggle_dt(&led2);
		k_msleep(125);
	}
}

/* No bus transfers in the timer callback. TIM4 ends each pulse in hardware. */
static void tick(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	fcu_status.ticks++;
#ifdef CONFIG_FCU_CONTROLS
	uint32_t now = k_uptime_get_32();

#ifdef CONFIG_FCU_RC
	if (rc_quiet()) {
		rc_tick(now);
	} else
#endif
	{
		bench_tick(now);
	}
#endif
	transport_wake();
}
K_TIMER_DEFINE(control_timer, tick, NULL);

int main(void)
{
	fcu_status.stage = 1;
	if (!gpio_is_ready_dt(&led1) || !gpio_is_ready_dt(&led2) ||
	    gpio_pin_configure_dt(&led1, GPIO_OUTPUT_INACTIVE) ||
	    gpio_pin_configure_dt(&led2, GPIO_OUTPUT_INACTIVE)) {
		return -ENODEV;
	}
#ifdef CONFIG_FCU_OTA
	const Footer *footer = FOOTER(APP_SLOT);

	/* A raw west flash of a slot is not a provisioned FCU1 installation. */
	if (footer->attempted != ATTEMPT || !valid_image(APP_SLOT, &footer->image)) {
		fail();
	}
	ota_init();
#endif
	fcu_status.stage = 2;
	if (!lock_gates()) {
		fail();
	}
	fcu_status.stage = 3;
	sensors_init();
	fcu_status.stage = 4;
	if (transport_init() || !radio_init((const uint32_t *)UID_BASE)) {
		fail();
	}
	baro_config();
	fcu_status.stage = 5;
	k_timer_start(&control_timer, K_MSEC(1), K_MSEC(1));
	uint32_t blink = 0;

	for (;;) {
		if (!transport_poll()) {
			radio_disconnect();
			fcu_status.stage = 6;
			fail();
		}
		uint32_t now = k_uptime_get_32();

		fcu_status.loops++;
#ifdef CONFIG_FCU_OTA
		ota_poll(now);
#endif
		radio_poll(now);
		if (now - blink >= 500) {
			blink = now;
			gpio_pin_toggle_dt(&led1);
		}
		transport_wait();
	}
}
