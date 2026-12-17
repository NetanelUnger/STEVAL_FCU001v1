/* STEVAL-FCU001V1 only. Standalone USB-free bench telemetry.
 * ST's 170120 BSP, HAL and BlueNRG library, plus the BlueST wire format.
 * Separate telemetry, single-channel test, and signed RC builds. */
#include <stdint.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "main.h"
#include "steval_fcu001_v1.h"
#include "steval_fcu001_v1_accelero.h"
#include "steval_fcu001_v1_gyro.h"
#include "steval_fcu001_v1_magneto.h"
#include "steval_fcu001_v1_pressure.h"
#include "steval_fcu001_v1_temperature.h"
#include "LPS22HB_Driver.h"
#include "ble_status.h"
#include "SPBTLE_RF.h"
#include "sensor_service.h"
#include "bluenrg_utils.h"
#include "uuid_ble_service.h"
#ifdef BENCH_CONTROLS
#include "bench_controls.h"
#endif
#ifdef RC_MODE
#include "remote.h"
#include "bluenrg_l2cap_aci.h"
static uint8_t requested_interval;
#ifdef OTA_MODE
#include "ota.h"
#endif
#endif

#define NAME "DRNTEST"
#define GATES (GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9)
#define OK(call) do { if ((call) != 0) return 0; } while (0)

volatile uint32_t HCI_ProcessEvent;
static ADC_HandleTypeDef adc;
static void *acc, *gyro, *mag, *baro, *thermo;
static uint8_t imu_ok, mag_ok, baro_ok, temp_ok, adc_ok;
static uint8_t online, advertise, hw_revision;
static uint16_t connection, sensors, motion, environment, disarmed, console, terminal, radio_fw;

/* ST's vector file supplies Reset_Handler and calls __libc_init_array. */
void _init(void) {}
void SysTick_Handler(void) {
    HAL_IncTick();
#ifdef RC_MODE
    if (rc_quiet()) {rc_tick(HAL_GetTick());return;}
#endif
#ifdef BENCH_CONTROLS
    bench_tick(HAL_GetTick());
#endif
}
void EXTI4_IRQHandler(void) { HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_4); }

static void fail(void) {
#ifdef BENCH_CONTROLS
    bench_stop();
#endif
    BSP_LED_Off(LED1);
    while (1) {
        HAL_GPIO_WritePin(GPIOB, GATES, GPIO_PIN_RESET);
        BSP_LED_Toggle(LED2);
        HAL_Delay(125);
    }
}

static int clock_init(void) {
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE2);
    RCC_OscInitTypeDef osc = {
        .OscillatorType = RCC_OSCILLATORTYPE_HSE, .HSEState = RCC_HSE_ON,
        .PLL = { .PLLState = RCC_PLL_ON, .PLLSource = RCC_PLLSOURCE_HSE,
                 .PLLM = 16, .PLLN = 336, .PLLP = RCC_PLLP_DIV4, .PLLQ = 7 }
    };
    OK(HAL_RCC_OscConfig(&osc));
    RCC_ClkInitTypeDef bus = {
        .ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2,
        .SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK, .AHBCLKDivider = RCC_SYSCLK_DIV1,
        .APB1CLKDivider = RCC_HCLK_DIV2, .APB2CLKDivider = RCC_HCLK_DIV1
    };
    OK(HAL_RCC_ClockConfig(&bus, FLASH_LATENCY_2));
    HAL_NVIC_SetPriority(SysTick_IRQn, 0, 0);
    return 1;
}

static int adc_init(void) {
    adc.Instance = ADC1;
    adc.Init.ClockPrescaler = ADC_CLOCKPRESCALER_PCLK_DIV4;
    adc.Init.Resolution = ADC_RESOLUTION12b;
    adc.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
    adc.Init.ExternalTrigConv = ADC_SOFTWARE_START;
    adc.Init.DataAlign = ADC_DATAALIGN_RIGHT;
    adc.Init.NbrOfConversion = 1;
    adc.Init.EOCSelection = EOC_SINGLE_CONV;
    OK(HAL_ADC_Init(&adc));
    ADC_ChannelConfTypeDef ch = { .Channel = ADC_CHANNEL_9, .Rank = 1, .SamplingTime = ADC_SAMPLETIME_144CYCLES };
    OK(HAL_ADC_ConfigChannel(&adc,&ch));
    return 1;
}

/* The 170120 driver shifts ~state into CTRL_REG2 and also sets BOOT,
 * FIFO_EN, STOP_ON_FTH and IF_ADD_INC. Only I2C_DIS should change here.
 * Interpose at link time to keep ST's reference project intact. */
LPS22HB_Error_et __wrap_LPS22HB_Set_I2C(void *handle, LPS22HB_State_et state) {
    uint8_t ctrl;
    if (!IS_LPS22HB_State(state) ||
        LPS22HB_ReadReg(handle, LPS22HB_CTRL_REG2, 1, &ctrl) != LPS22HB_OK)
        return LPS22HB_ERROR;
    ctrl &= (uint8_t)~LPS22HB_I2C_MASK;
    if (state == LPS22HB_DISABLE) ctrl |= LPS22HB_I2C_MASK;
    return LPS22HB_WriteReg(handle, LPS22HB_CTRL_REG2, 1, &ctrl);
}

/* Keep a gap between separate 3-wire transactions on the PC13 chip select. */
static void baro_gap(void) { for (volatile unsigned i=0;i<32;i++) __NOP(); }
static uint8_t baro_reg(uint8_t reg) {
    uint8_t v=0;
    baro_gap();
    if (baro) LPS22HB_ReadReg(baro,reg,1,&v);
    return v;
}
static uint8_t baro_raw[5];
static void baro_config(void) {
    /* The BSP checks WHO_AM_I at init. After an interface reset, reads are
     * unavailable on the single data wire until we write SIM=1 again. */
    if (!baro_ok) return;
    /* 3-wire power-down, single-register SPI with I2C off, 25 Hz + BDU. */
    uint8_t off=1, ctrl2=0x08, run=0x33;
    baro_gap(); LPS22HB_WriteReg(baro,LPS22HB_CTRL_REG1,1,&off);
    HAL_Delay(2);
    if (baro_reg(LPS22HB_WHO_AM_I_REG)!=LPS22HB_WHO_AM_I_VAL) return;
    baro_gap(); LPS22HB_WriteReg(baro,LPS22HB_CTRL_REG2,1,&ctrl2);
    baro_gap(); LPS22HB_WriteReg(baro,LPS22HB_CTRL_REG1,1,&run);
    baro_gap();
}
static void sensors_init(void) {
    Sensor_IO_SPI_CS_Init_All();
    imu_ok = BSP_ACCELERO_Init(LSM6DSL_X_0,&acc) == COMPONENT_OK &&
             BSP_GYRO_Init(LSM6DSL_G_0,&gyro) == COMPONENT_OK &&
             BSP_ACCELERO_Sensor_Enable(acc) == COMPONENT_OK &&
             BSP_GYRO_Sensor_Enable(gyro) == COMPONENT_OK;
    if (imu_ok) {
#ifdef RC_MODE
        imu_ok=BSP_ACCELERO_Set_FS_Value(acc,4.0f)==COMPONENT_OK &&
            BSP_ACCELERO_Set_ODR_Value(acc,416.0f)==COMPONENT_OK &&
            BSP_GYRO_Set_FS_Value(gyro,2000.0f)==COMPONENT_OK &&
            BSP_GYRO_Set_ODR_Value(gyro,416.0f)==COMPONENT_OK;
#else
        BSP_ACCELERO_Set_FS_Value(acc,4.0f);
        BSP_ACCELERO_Set_ODR_Value(acc,104.0f);
        BSP_GYRO_Set_FS_Value(gyro,2000.0f);
        BSP_GYRO_Set_ODR_Value(gyro,104.0f);
#endif
    }
    mag_ok = BSP_MAGNETO_Init(LIS2MDL_M_0,&mag) == COMPONENT_OK &&
             BSP_MAGNETO_Sensor_Enable(mag) == COMPONENT_OK;
    if (mag_ok) BSP_MAGNETO_Write_Reg(mag,0x60,0x8c);
    baro_ok = BSP_PRESSURE_Init(LPS22HB_P_0,&baro) == COMPONENT_OK;
    temp_ok = BSP_TEMPERATURE_Init(LPS22HB_T_0,&thermo) == COMPONENT_OK;
    if (baro_ok) baro_ok = BSP_PRESSURE_Sensor_Enable(baro) == COMPONENT_OK;
    if (temp_ok) temp_ok = BSP_TEMPERATURE_Sensor_Enable(thermo) == COMPONENT_OK;
}

static int radio_init(void) {
    BNRG_SPI_Init();
    HCI_Init();
    BlueNRG_RST();
    OK(getBlueNRGVersion(&hw_revision,&radio_fw));
    BlueNRG_RST();
    OK(aci_gatt_init());
    uint16_t gap, devname, appearance;
    OK(aci_gap_init_IDB05A1(GAP_PERIPHERAL_ROLE_IDB05A1,0,sizeof(NAME)-1,&gap,&devname,&appearance));
    const uint32_t *id = STM32_UUID;
    uint32_t u = id[0] ^ id[1] ^ id[2];
    uint8_t address[6] = { u, u>>8, u>>16, u>>24, (id[0]>>8)^id[1], 0xd7 };
#ifdef RC_MODE
    /* Keep the remote profile separate from a cached bench-only connection. */
    address[5] = 0xe3;
    bench_select_mount(u,address[4]);
#endif
    OK(hci_le_set_random_address(address));
    OK(aci_gatt_update_char_value(gap,devname,0,sizeof(NAME)-1,(uint8_t *)NAME));
    aci_hal_set_tx_power_level(1,4);

    uint8_t uuid[16];
    COPY_HW_SENS_W2ST_SERVICE_UUID(uuid);
    OK(aci_gatt_add_serv(UUID_TYPE_128,uuid,PRIMARY_SERVICE,10,&sensors));
    COPY_ACC_GYRO_MAG_W2ST_CHAR_UUID(uuid);
    OK(aci_gatt_add_char(sensors,UUID_TYPE_128,uuid,20,CHAR_PROP_NOTIFY,
                         ATTR_PERMISSION_NONE,GATT_DONT_NOTIFY_EVENTS,16,0,&motion));
    COPY_ENVIRONMENTAL_W2ST_CHAR_UUID(uuid);
    uuid[14] |= 0x1d;
    OK(aci_gatt_add_char(sensors,UUID_TYPE_128,uuid,12,CHAR_PROP_NOTIFY|CHAR_PROP_READ,
                         ATTR_PERMISSION_NONE,GATT_DONT_NOTIFY_EVENTS,16,0,&environment));
    COPY_ARMING_W2ST_CHAR_UUID(uuid);
    OK(aci_gatt_add_char(sensors,UUID_TYPE_128,uuid,3,CHAR_PROP_NOTIFY|CHAR_PROP_READ,
                         ATTR_PERMISSION_NONE,GATT_DONT_NOTIFY_EVENTS,16,0,&disarmed));
    COPY_CONSOLE_SERVICE_UUID(uuid);
    OK(aci_gatt_add_serv(UUID_TYPE_128,uuid,PRIMARY_SERVICE,4,&console));
    COPY_TERM_CHAR_UUID(uuid);
    OK(aci_gatt_add_char(console,UUID_TYPE_128,uuid,20,CHAR_PROP_NOTIFY|CHAR_PROP_WRITE,
                         ATTR_PERMISSION_NONE,GATT_NOTIFY_ATTRIBUTE_WRITE,16,1,&terminal));
    OK(hci_le_set_scan_resp_data(0,NULL));
    return 1;
}

static int start_advertising(void) {
    const char name[] = { AD_TYPE_COMPLETE_LOCAL_NAME,'D','R','N','T','E','S','T' };
    return aci_gap_set_discoverable(ADV_IND,0,0,STATIC_RANDOM_ADDR,NO_WHITE_LIST_USE,
                                     sizeof(name),name,0,NULL,0,0) == BLE_STATUS_SUCCESS;
}

#ifdef BENCH_CONTROLS
void bench_send(const uint8_t *bytes, unsigned n) {
    if (online && n && n<=20)
        aci_gatt_update_char_value(console,terminal,0,n,(uint8_t *)bytes);
}
#endif
static void answer(const uint8_t *data, size_t n) {
    char text[21];
#ifdef OTA_MODE
    if (!rc_quiet() && ota_command(data,n)) return;
#endif
#ifdef RC_MODE
    if (rc_command(data,n)) return;
#endif
    if (n == 9 && !memcmp(data,"versionFw",9)) {
#ifdef OTA_MODE
        strcpy(text,ota_trial()?NAME " 3.1 / T1":NAME " 3.1 / V1");
#elif defined(RC_MODE)
        strcpy(text,NAME " 3.0 / V1");
#elif defined(BENCH_CONTROLS)
        strcpy(text,NAME " 2.0 / V1");
#else
        strcpy(text,NAME " 1.1 / V1");
#endif
    } else if (n == 10 && !memcmp(data,"versionBle",10)) {
        const char *hex = "0123456789ABCDEF";
        strcpy(text,"BLE HW00 FW0000");
        text[6] = hex[hw_revision>>4];
        text[7] = hex[hw_revision&15];
        for (unsigned i=0; i<4; ++i) text[14-i] = hex[(radio_fw>>(4*i))&15];
    } else if (n==4 && !memcmp(data,"env?",4)) {
        const char *hex="0123456789ABCDEF";
        uint8_t status[9]={baro_reg(0x0f),baro_reg(0x10),baro_reg(0x11),baro_reg(0x27)};
        memcpy(status+4,baro_raw,5);
        text[0]='E';
        for(unsigned i=0;i<9;i++) {
            text[1+2*i]=hex[status[i]>>4];text[2+2*i]=hex[status[i]&15];
        }
        text[19]=0;
    } else if (n == 4 && !memcmp(data,"info",4)) {
        strcpy(text,"IMU- MAG- P- T- ADC-");
        if (imu_ok) text[3] = '+';
        if (mag_ok) text[8] = '+';
        if (baro_ok) text[11] = '+';
        if (temp_ok) text[14] = '+';
        if (adc_ok) text[19] = '+';
    } else {
#ifdef BENCH_CONTROLS
        bench_command(data,n);
#endif
        return;
    }
    aci_gatt_update_char_value(console,terminal,0,strlen(text),(uint8_t *)text);
}

/* Called in the main loop by HCI_Process(), not in the EXTI handler. */
void HCI_Event_CB(void *packet) {
    hci_uart_pckt *h = packet;
    if (h->type != HCI_EVENT_PKT) return;
    hci_event_pckt *e = (void *)h->data;
    if (e->evt == EVT_DISCONN_COMPLETE) {
#ifdef OTA_MODE
        ota_disconnect();
#endif
#ifdef RC_MODE
        rc_reset();
#endif
#ifdef BENCH_CONTROLS
        bench_link_reset();
#endif
        online = 0;
        advertise = 1;
        BSP_LED_Off(LED2);
    } else if (e->evt == EVT_LE_META_EVENT && e->plen >= 4) {
        evt_le_meta_event *meta = (void *)e->data;
        if (meta->subevent != EVT_LE_CONN_COMPLETE) return;
#ifdef RC_MODE
        rc_reset();
#endif
#ifdef BENCH_CONTROLS
        bench_link_reset();
#endif
        evt_le_connection_complete *cc = (void *)meta->data;
        if (cc->status) { advertise = 1; return; }
        connection = cc->handle;
#ifdef RC_MODE
        requested_interval=0;
#endif
        advertise = 0;
        online = 1;
        BSP_LED_On(LED2);
    } else if (e->evt == EVT_VENDOR && online && e->plen >= 9) {
        evt_blue_aci *b = (void *)e->data;
        if (b->ecode != EVT_BLUE_GATT_ATTRIBUTE_MODIFIED) return;
        evt_gatt_attr_modified_IDB05A1 *w = (void *)b->data;
        if (w->conn_handle == connection && w->attr_handle == terminal+1 &&
            !w->offset && w->data_length <= 20 && 9+w->data_length <= e->plen)
            answer(w->att_data,w->data_length);
    }
}

static void put16(uint8_t *p, uint16_t value) {
    p[0] = value;
    p[1] = value >> 8;
}

#ifdef RC_MODE
int rc_sensor(int16_t a[3],int16_t g[3]) {
    uint8_t status=0,id=0;
    SensorAxes_t av,gv;
    if(!imu_ok || BSP_ACCELERO_Read_Reg(acc,0x0f,&id)!=COMPONENT_OK || id!=0x6a ||
       BSP_ACCELERO_Read_Reg(acc,0x1e,&status)!=COMPONENT_OK) return -1;
    if((status&3)!=3) return 0;
    if(BSP_ACCELERO_Get_Axes(acc,&av)!=COMPONENT_OK ||
       BSP_GYRO_Get_Axes(gyro,&gv)!=COMPONENT_OK) return -1;
    a[0]=-av.AXIS_Y;a[1]=av.AXIS_X;a[2]=av.AXIS_Z;
    g[0]=-gv.AXIS_Y/100;g[1]=gv.AXIS_X/100;g[2]=gv.AXIS_Z/100;
    bench_align(a);bench_align(g);
    return 1;
}
#endif
static void send_motion(uint32_t now) {
    SensorAxes_t a, g, m = {0};
    if (!imu_ok || BSP_ACCELERO_Get_Axes(acc,&a) != COMPONENT_OK ||
        BSP_GYRO_Get_Axes(gyro,&g) != COMPONENT_OK) return;
    if (mag_ok && BSP_MAGNETO_Get_Axes(mag,&m) != COMPONENT_OK) m = (SensorAxes_t){0};
    /* ST orientation 3, accelerometer in mg, gyro in 0.1 degree/s, magnetometer in mG. */
    uint8_t frame[20];
    put16(frame,now>>3);
    put16(frame+2,-a.AXIS_Y);
    put16(frame+4,a.AXIS_X);
    put16(frame+6,a.AXIS_Z);
    put16(frame+8,-g.AXIS_Y/100);
    put16(frame+10,g.AXIS_X/100);
    put16(frame+12,g.AXIS_Z/100);
    put16(frame+14,-m.AXIS_Y);
    put16(frame+16,m.AXIS_X);
    put16(frame+18,m.AXIS_Z);
#ifdef BENCH_CONTROLS
    bench_sample(frame,now);
#endif
    aci_gatt_update_char_value(sensors,motion,0,sizeof frame,frame);
}

static uint16_t battery_ratio(void) {
    if (!adc_ok || HAL_ADC_Start(&adc) != HAL_OK) return 0;
    uint32_t ratio = 0;
    if (HAL_ADC_PollForConversion(&adc,10) == HAL_OK) {
        uint32_t millivolts = HAL_ADC_GetValue(&adc)*3300u*(BAT_RUP+BAT_RDW)/(4095u*BAT_RDW);
        ratio = (millivolts*1000u+2100u)/4200u;
    }
    HAL_ADC_Stop(&adc);
    /* Values over 1000 are deliberately not clamped to a reassuring 4.20 V. */
    return ratio;
}

#ifdef BENCH_CONTROLS
uint16_t bench_voltage(void) { return battery_ratio(); }
#endif
static void send_environment(uint32_t now) {
    uint8_t frame[12];
    int16_t t=0;
    uint32_t pressure=0;
    /* BDU releases the sample when PRESS_OUT_H is read. Read it last. */
    if (baro_ok) {
        baro_raw[3]=baro_reg(0x2b);
        baro_raw[4]=baro_reg(0x2c);
        for(unsigned i=0;i<3;i++) baro_raw[i]=baro_reg(0x28+i);
        uint32_t raw=baro_raw[0]|(baro_raw[1]<<8)|(baro_raw[2]<<16);
        if (raw>=260u*4096 && raw<=1260u*4096) {
            pressure=(raw*100u+2048u)/4096u;
            if(temp_ok) t=(int16_t)(baro_raw[3]|(baro_raw[4]<<8))/10;
        } else {
            baro_config();
        }
    }
    int8_t rssi = 0;
    uint16_t handle = connection;
    if (hci_read_rssi(&handle,&rssi) != 0) rssi = 0;
    put16(frame,now>>3);
    put16(frame+2,pressure);
    put16(frame+4,pressure>>16);
    put16(frame+6,battery_ratio());
    put16(frame+8,t);
    put16(frame+10,rssi*10);
    aci_gatt_update_char_value(sensors,environment,0,sizeof frame,frame);
    uint8_t state[3] = {0};
    put16(state,now>>3);
#ifdef BENCH_CONTROLS
    state[2] = !!bench_active();
#endif
    aci_gatt_update_char_value(sensors,disarmed,0,sizeof state,state);
}

int main(void) {
    HAL_Init();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    HAL_GPIO_WritePin(GPIOB,GATES,GPIO_PIN_RESET);
    GPIO_InitTypeDef pins = { .Pin = GATES, .Mode = GPIO_MODE_OUTPUT_PP,
                              .Pull = GPIO_PULLDOWN, .Speed = GPIO_SPEED_FREQ_LOW };
    HAL_GPIO_Init(GPIOB,&pins);
#ifdef BENCH_CONTROLS
    bench_init();
    pins.Mode=GPIO_MODE_AF_PP;
    pins.Alternate=GPIO_AF2_TIM4;
    HAL_GPIO_Init(GPIOB,&pins);
#endif
    HAL_StatusTypeDef locked = HAL_GPIO_LockPin(GPIOB,GATES);
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_SYSCFG_CLK_ENABLE();
    BSP_LED_Init(LED1);
    BSP_LED_Init(LED2);
    BSP_LED_Off(LED1);
    BSP_LED_Off(LED2);
    if (locked != HAL_OK || !clock_init()) fail();
    adc_ok = adc_init();
#ifdef OTA_MODE
    ota_init();
#endif
    sensors_init();
    if (!radio_init()) fail();
    baro_config();
    advertise = 1;
    uint32_t slow = 0, fast = 0, blink = 0, retry = HAL_GetTick()-1000u;
    while (1) {
        if (HCI_ProcessEvent) {
            HCI_ProcessEvent = 0;
            HCI_Process();
        }
        uint32_t now = HAL_GetTick();
#ifdef OTA_MODE
        ota_poll(now);
#endif
#ifdef RC_MODE
        if (rc_quiet()
#ifdef OTA_MODE
            || ota_busy()
#endif
        ) {
            if (!requested_interval) {
                /* Ask once while disarmed. The central can decline this hint.
                 * 7.5-15 ms, no skipped events, 2 s supervision (UM1865).
                 * The separate 250 ms command deadline always applies. */
                requested_interval=1;
                (void)aci_l2cap_connection_parameter_update_request(connection,6,12,0,200);
                now=HAL_GetTick();
            }
            if(rc_quiet())rc_poll(now);
            if(now-blink>=500){blink=now;BSP_LED_Toggle(LED1);}
            __WFI();
            continue;
        }
#endif
#ifdef BENCH_CONTROLS
        bench_poll();
#endif
        if (!online && advertise && now-retry >= 1000) {
            retry = now;
            if (start_advertising()) advertise = 0;
        }
        if (now-blink >= 500) {
            blink = now;
            BSP_LED_Toggle(LED1);
        }
        if (online && now-slow >= 500) {
            slow = now;
            send_environment(now);
        } else if (online && now-fast >= 50) {
            fast = now;
            send_motion(now);
        }
        __WFI();
    }
}
