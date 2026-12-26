#include "heartbeat_led.h"
#include <stdbool.h>
#include <stdint.h>
#include "cybsp.h"
#include "xmc_ccu4.h"
#include "xmc_gpio.h"

#define HEART_LED_PORT XMC_GPIO_PORT3
#define HEART_LED_PIN 4
#define BOARD_LED_PORT XMC_GPIO_PORT5
#define BOARD_LED_PIN 8
#define HEART_LED_PULSE_MS 250
#define BOARD_LED_PULSE_MS 150
#define HEART_PWM_PERIOD 999

// CCU42 PWM on P3.4
static bool led_active = false;
static uint32_t led_start_cycles = 0;
static uint32_t led_fade_cycles = 0;
static uint32_t board_led_cycles = 0;
static uint16_t last_pwm_percent = 0;

static void led_set_duty(uint16_t percent)
{
    if (percent > 100) percent = 100;
    if (percent == last_pwm_percent) return;
    last_pwm_percent = percent;

    // compare value is inverted: 0 means full brightness
    const uint16_t compare = (uint16_t)(
        ((uint32_t)(HEART_PWM_PERIOD + 1) * (100 - percent)) / 100);
    XMC_CCU4_SLICE_SetTimerCompareMatch(CCU42_CC42, compare);
    XMC_CCU4_EnableShadowTransfer(CCU42, XMC_CCU4_SHADOW_TRANSFER_SLICE_2);
}

static void leds_off(void)
{
    led_set_duty(0);
    XMC_GPIO_SetOutputLow(BOARD_LED_PORT, BOARD_LED_PIN);
    led_active = false;
}

static void leds_on(void)
{
    led_set_duty(100);
    XMC_GPIO_SetOutputHigh(BOARD_LED_PORT, BOARD_LED_PIN);
}

void heartbeat_led_init(void)
{
    // use cycle counter for LED fade timing
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    led_fade_cycles = (SystemCoreClock / 1000) * HEART_LED_PULSE_MS;
    board_led_cycles = (SystemCoreClock / 1000) * BOARD_LED_PULSE_MS;

    XMC_GPIO_SetOutputLow(HEART_LED_PORT, HEART_LED_PIN);
    XMC_GPIO_SetMode(BOARD_LED_PORT, BOARD_LED_PIN,
                     XMC_GPIO_MODE_OUTPUT_PUSH_PULL);
    XMC_GPIO_SetOutputLow(BOARD_LED_PORT, BOARD_LED_PIN);

    // CCU42 slice 2 generates about 1 kHz PWM
    XMC_CCU4_Init(CCU42, XMC_CCU4_SLICE_MCMS_ACTION_TRANSFER_PR_CR);
    XMC_CCU4_SetModuleClock(CCU42, XMC_CCU4_CLOCK_SCU);
    const XMC_CCU4_SLICE_COMPARE_CONFIG_t config = {
        .timer_mode = XMC_CCU4_SLICE_TIMER_COUNT_MODE_EA,
        .monoshot = XMC_CCU4_SLICE_TIMER_REPEAT_MODE_REPEAT,
        .prescaler_initval = XMC_CCU4_SLICE_PRESCALER_128,
        .prescaler_mode = XMC_CCU4_SLICE_PRESCALER_MODE_NORMAL,
        .passive_level = XMC_CCU4_SLICE_OUTPUT_PASSIVE_LEVEL_LOW
    };
    XMC_CCU4_SLICE_CompareInit(CCU42_CC42, &config);
    XMC_CCU4_SLICE_SetTimerPeriodMatch(CCU42_CC42, HEART_PWM_PERIOD);
    XMC_CCU4_SLICE_SetTimerCompareMatch(CCU42_CC42, HEART_PWM_PERIOD + 1);
    XMC_CCU4_EnableShadowTransfer(CCU42,
              XMC_CCU4_SHADOW_TRANSFER_SLICE_2 |
              XMC_CCU4_SHADOW_TRANSFER_PRESCALER_SLICE_2);
    XMC_CCU4_EnableClock(CCU42, 2);
    XMC_CCU4_StartPrescaler(CCU42);
    XMC_CCU4_SLICE_StartTimer(CCU42_CC42);

    // route PWM output to P3.4
    XMC_GPIO_SetMode(HEART_LED_PORT, HEART_LED_PIN,
                     XMC_GPIO_MODE_OUTPUT_PUSH_PULL_ALT3);
}

void heartbeat_led_beat(void)
{
    led_start_cycles = DWT->CYCCNT;
    led_active = true;
    leds_on();
}

void heartbeat_led_service(void)
{
    if (!led_active) return;
    const uint32_t elapsed = (uint32_t)(DWT->CYCCNT - led_start_cycles);
    if (elapsed >= led_fade_cycles) {
        leds_off();
        return;
    }
    // quadratic LED fade
    const uint32_t time_left_ms =
        (led_fade_cycles - elapsed) / (SystemCoreClock / 1000);
    const uint32_t level =
        (time_left_ms * time_left_ms * 100) /
        (HEART_LED_PULSE_MS * HEART_LED_PULSE_MS);
    led_set_duty((uint16_t)level);
    if (elapsed >= board_led_cycles) {
        XMC_GPIO_SetOutputLow(BOARD_LED_PORT, BOARD_LED_PIN);
    }
}

void heartbeat_led_off(void)
{
    leds_off();
}
