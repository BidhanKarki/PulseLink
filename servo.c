#include "servo.h"
#include <stdbool.h>
#include <stdint.h>
#include "cybsp.h"
#include "xmc_ccu4.h"
#include "xmc_gpio.h"
#include "xmc_scu.h"

// SG90 uses CCU40 slice 3 for a continuous servo control signal
#define SERVO_PORT                XMC_GPIO_PORT0
#define SERVO_PIN                 12     // board pin P0.12
#define SERVO_FREQUENCY_HZ        50
#define SERVO_PRESCALER_DIV       128
#define SERVO_IN_US               1200
#define SERVO_OUT_US              1700
#define SERVO_IN_TIME_MS          160

static bool servo_pumping = false;
static uint32_t servo_start_cycles = 0;
static uint32_t servo_in_cycles = 0;
static uint32_t servo_period_ticks = 20000;
static uint32_t servo_ticks_per_second = 1000000;

static void servo_set_pulse(uint16_t pulse_us)
{
    // with passive level low, compare = period - high pulse width
    uint32_t high_ticks = (servo_ticks_per_second * pulse_us) / 1000000;
    uint16_t compare = (uint16_t)(servo_period_ticks - high_ticks);
    XMC_CCU4_SLICE_SetTimerCompareMatch(CCU40_CC43, compare);
    XMC_CCU4_EnableShadowTransfer(CCU40, XMC_CCU4_SHADOW_TRANSFER_SLICE_3);
}

void servo_init(void)
{
    servo_in_cycles = (SystemCoreClock / 1000) * SERVO_IN_TIME_MS;

    // CCU40 is already initialized by Device Configurator for frame and audio
    // only configure slice 3, so slices 0 and 1 keep running
    servo_ticks_per_second = XMC_SCU_CLOCK_GetCcuClockFrequency() / SERVO_PRESCALER_DIV;
    servo_period_ticks = servo_ticks_per_second / SERVO_FREQUENCY_HZ;

    const XMC_CCU4_SLICE_COMPARE_CONFIG_t cfg = {
        .timer_mode = XMC_CCU4_SLICE_TIMER_COUNT_MODE_EA,
        .monoshot = XMC_CCU4_SLICE_TIMER_REPEAT_MODE_REPEAT,
        .prescaler_initval = XMC_CCU4_SLICE_PRESCALER_128,
        .prescaler_mode = XMC_CCU4_SLICE_PRESCALER_MODE_NORMAL,
        .passive_level = XMC_CCU4_SLICE_OUTPUT_PASSIVE_LEVEL_LOW
    };

    XMC_CCU4_SLICE_CompareInit(CCU40_CC43, &cfg);
    XMC_CCU4_SLICE_SetTimerPeriodMatch(CCU40_CC43, (uint16_t)(servo_period_ticks - 1));
    uint32_t rest_ticks = (servo_ticks_per_second * SERVO_OUT_US) / 1000000;
    XMC_CCU4_SLICE_SetTimerCompareMatch(CCU40_CC43,
                                         (uint16_t)(servo_period_ticks - rest_ticks));
    XMC_CCU4_EnableShadowTransfer(CCU40,
                XMC_CCU4_SHADOW_TRANSFER_SLICE_3 |
                XMC_CCU4_SHADOW_TRANSFER_PRESCALER_SLICE_3);
    XMC_CCU4_EnableClock(CCU40, 3);
    // CCU40 prescaler was already started by generated frame timer setup
    XMC_CCU4_SLICE_StartTimer(CCU40_CC43);

    // P0.12 ALT3 is CCU40.OUT3
    XMC_GPIO_SetMode(SERVO_PORT, SERVO_PIN,
                     XMC_GPIO_MODE_OUTPUT_PUSH_PULL_ALT3);
}

void servo_beat(void)
{
    servo_set_pulse(SERVO_IN_US);
    servo_start_cycles = DWT->CYCCNT;
    servo_pumping = true;
}

void servo_service(void)
{
    if (servo_pumping &&
        (uint32_t)(DWT->CYCCNT - servo_start_cycles) >= servo_in_cycles) {
        servo_set_pulse(SERVO_OUT_US);
        servo_pumping = false;
    }
}

void servo_rest(void)
{
    servo_set_pulse(SERVO_OUT_US);
    servo_pumping = false;
}
