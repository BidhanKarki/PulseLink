/*
 * APA102 / SK9822 strip with 30 LEDs
 * USIC2_CH0 SPI, MOSI P3.8, SCK P3.9 (configured in design.modus)
 * data goes into the end marked DI and CI
 * LEDs 0-10: heart A, 11-18: orb, 19-29: heart B
 * first finger contact fills the path; beats travel over the lit path
 */

#include "led_strip.h"
#include "cybsp.h"
#include "cy_utils.h"
#include "xmc_common.h"
#include "xmc_gpio.h"
#include "xmc_spi.h"

#define STRIP_SPI XMC_SPI2_CH0

#define NUM_LEDS 30
#define ORB_FIRST 11
#define ORB_LAST 18
#define LED_BRIGHTNESS 3      // APA102 brightness from 0 to 31
#define FRAME_RATE 50
#define FRAMES_PER_STEP 3
#define FILL_FRAMES_PER_STEP 4  // 80 ms per LED at 50 Hz
#define MAX_PULSES 3

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} rgb_t;

static rgb_t leds[NUM_LEDS];
static bool spi_fault = false;
static bool active_a = false;
static bool active_b = false;
static uint32_t bpm_a = 0;
static uint32_t bpm_b = 0;
static int fill_a = 0;
static int fill_b = 0;
static int pulse_a[MAX_PULSES];
static int pulse_b[MAX_PULSES];
static uint32_t frame_number = 0;
static uint32_t last_frame_cycles = 0;
static uint32_t frame_cycles = 0;

// keep the orb color steady even when BPM changes by 1 or 2
static int color_bpm_a = 0;
static int color_bpm_b = 0;
static uint8_t orb_red = 0;
static uint8_t orb_green = 0;
static uint8_t orb_blue = 0;


bool led_strip_spi_ok(void)
{
    return !spi_fault;
}

static void send_byte(uint8_t value)
{
    if (spi_fault) return;

    XMC_SPI_CH_ClearStatusFlag(STRIP_SPI,
        XMC_SPI_CH_STATUS_FLAG_TRANSMIT_SHIFT_INDICATION);
    XMC_SPI_CH_Transmit(STRIP_SPI, value, XMC_SPI_CH_MODE_STANDARD);

    uint32_t remaining = 100000;
    while ((XMC_SPI_CH_GetStatusFlag(STRIP_SPI) &
            XMC_SPI_CH_STATUS_FLAG_TRANSMIT_SHIFT_INDICATION) == 0) {
        if (--remaining == 0) {
            spi_fault = true;
            return;
        }
    }
}

static void show(void)
{
    // start frame
    for (int i = 0; i < 4; ++i) send_byte(0x00);

    // each LED takes brightness, blue, green, red
    for (int i = 0; i < NUM_LEDS; ++i) {
        send_byte(0xE0 | LED_BRIGHTNESS);
        send_byte(leds[i].b);
        send_byte(leds[i].g);
        send_byte(leds[i].r);
    }

    // extra clocks for the last LEDs
    for (int i = 0; i < 4; ++i) send_byte(0xFF);
}

static void clear_leds(void)
{
    for (int i = 0; i < NUM_LEDS; ++i)
        leds[i] = (rgb_t){0, 0, 0};
}

static void add_color(int i, uint8_t r, uint8_t g, uint8_t b)
{
    if (i < 0 || i >= NUM_LEDS) return;

    // clamp the combined brightness if two pulses overlap
    uint16_t red = leds[i].r + r;
    uint16_t green = leds[i].g + g;
    uint16_t blue = leds[i].b + b;
    leds[i].r = red > 255 ? 255 : red;
    leds[i].g = green > 255 ? 255 : green;
    leds[i].b = blue > 255 ? 255 : blue;
}

static void add_pulse(int positions[], int start)
{
    for (int i = 0; i < MAX_PULSES; ++i) {
        if (positions[i] < 0) {
            positions[i] = start;
            return;
        }
    }

    // replace the oldest pulse if all slots are used
    positions[0] = start;
}

void led_strip_beat_a(void)
{
    add_pulse(pulse_a, 0);
}

void led_strip_beat_b(void)
{
    add_pulse(pulse_b, NUM_LEDS - 1);
}

void led_strip_set_rates(bool a, uint32_t rate_a,
                         bool b, uint32_t rate_b)
{
    // a new finger starts a fresh fill from that heart
    if (a && !active_a) {
        fill_a = 0;
        for (int i = 0; i < MAX_PULSES; ++i) pulse_a[i] = -1;
    }
    if (b && !active_b) {
        fill_b = 0;
        for (int i = 0; i < MAX_PULSES; ++i) pulse_b[i] = -1;
    }

    // removing a finger turns off that heart's path
    if (!a) {
        fill_a = 0;
        for (int i = 0; i < MAX_PULSES; ++i) pulse_a[i] = -1;
    }
    if (!b) {
        fill_b = 0;
        for (int i = 0; i < MAX_PULSES; ++i) pulse_b[i] = -1;
    }

    active_a = a;
    active_b = b;
    bpm_a = rate_a;
    bpm_b = rate_b;
}

static void advance_fill(void)
{
    if (active_a && fill_a < ORB_FIRST) ++fill_a;
    if (active_b && fill_b < NUM_LEDS - ORB_LAST - 1) ++fill_b;
}

static void draw_filled_paths(void)
{
    // keep the path on after the first-touch animation passes
    for (int i = 0; i < fill_a; ++i)
        add_color(i, 6, 0, 0);

    for (int i = 0; i < fill_b; ++i)
        add_color(NUM_LEDS - 1 - i, 65, 0, 0);
}

// change a color channel a little at a time
static uint8_t fade_color(uint8_t current, uint8_t target)
{
    if (current < target) {
        if (target - current <= 2) return target;
        return current + 2;
    }
    if (current > target) {
        if (current - target <= 2) return target;
        return current - 2;
    }
    return current;
}

// move our stored BPM slowly toward the latest measurement
static int update_color_bpm(int current, int measured)
{
    int difference = measured - current;
    if (difference > -4 && difference < 4) return current;

    // only make a small change each second
    int step = difference / 4;
    if (step == 0) step = difference > 0 ? 1 : -1;
    return current + step;
}

// color wheel: hue 0=red, 60=yellow, 120=green,
// 180=cyan, 240=blue, 300=purple, 360=red
static void hue_to_rgb(int hue, uint8_t *red,
                       uint8_t *green, uint8_t *blue)
{
    int part = hue / 60;
    int amount = (hue % 60) * 140 / 60;
    int low = 10;
    int high = 150;

    if (part == 0)      { *red = high;         *green = low + amount; *blue = low; }
    else if (part == 1) { *red = high - amount; *green = high;         *blue = low; }
    else if (part == 2) { *red = low;          *green = high;         *blue = low + amount; }
    else if (part == 3) { *red = low;          *green = high - amount; *blue = high; }
    else if (part == 4) { *red = low + amount; *green = low;          *blue = high; }
    else                { *red = high;         *green = low;          *blue = high - amount; }
}

static void draw_orb(void)
{
    // the orb is off unless both fingers are detected
    if (!active_a || !active_b) {
        color_bpm_a = 0;
        color_bpm_b = 0;
        orb_red = 0;
        orb_green = 0;
        orb_blue = 0;
        return;
    }

    // wait for both sensors to report a BPM
    if (bpm_a == 0 || bpm_b == 0) {
        color_bpm_a = 0;
        color_bpm_b = 0;

        // softly breathe from dim white to brighter white and back
        int phase = frame_number % 120;
        int white = phase < 60 ? 15 + phase : 15 + (119 - phase);
        for (int i = ORB_FIRST; i <= ORB_LAST; ++i)
            add_color(i, white, white, white);
        return;
    }

    // establish a new pair's initial color
    if (color_bpm_a == 0 || color_bpm_b == 0) {
        color_bpm_a = (int)bpm_a;
        color_bpm_b = (int)bpm_b;
        orb_red = 35;
        orb_green = 35;
        orb_blue = 35;
    }

    // update the BPMs used for color only once per second
    if (frame_number % FRAME_RATE == 0) {
        color_bpm_a = update_color_bpm(color_bpm_a, (int)bpm_a);
        color_bpm_b = update_color_bpm(color_bpm_b, (int)bpm_b);
    }

    // each person's BPM contributes independently to the hue
    // 70 and 80 BPM -> blue-purple; 60 and 95 BPM -> yellow
    int hue = (color_bpm_b - 45) * 8 - (color_bpm_a - 45) * 5 + 95;
    hue = ((hue % 360) + 360) % 360;

    uint8_t target_red, target_green, target_blue;
    hue_to_rgb(hue, &target_red, &target_green, &target_blue);

    // make RGB changes gradual rather than switching immediately
    orb_red = fade_color(orb_red, target_red);
    orb_green = fade_color(orb_green, target_green);
    orb_blue = fade_color(orb_blue, target_blue);

    // the orb only shows its mapped color, not heartbeat flashes
    for (int i = ORB_FIRST; i <= ORB_LAST; ++i)
        add_color(i, orb_red, orb_green, orb_blue);
}

static void draw_pulses(void)
{
    for (int i = 0; i < MAX_PULSES; ++i) {
        int a = pulse_a[i];
        if (active_a && a >= 0 && a < fill_a && a < ORB_FIRST) {
            add_color(a, 175, 0, 0);
            add_color(a - 1, 75, 0, 0);
            add_color(a - 2, 25, 0, 0);
        }

        int b = pulse_b[i];
        if (active_b && b >= 0 && b >= NUM_LEDS - fill_b && b > ORB_LAST) {
            add_color(b, 175, 0, 0);
            add_color(b + 1, 75, 0, 0);
            add_color(b + 2, 25, 0, 0);
        }
    }
}

static void advance_pulses(void)
{
    for (int i = 0; i < MAX_PULSES; ++i) {
        if (pulse_a[i] >= 0 && ++pulse_a[i] >= ORB_FIRST) {
            pulse_a[i] = -1;
        }
        if (pulse_b[i] >= 0 && --pulse_b[i] <= ORB_LAST) {
            pulse_b[i] = -1;
        }
    }
}

void led_strip_init(void)
{
    // USIC2_CH0 and P3.8/P3.9 are initialized by cybsp_init
    spi_fault = false;

    for (int i = 0; i < MAX_PULSES; ++i) {
        pulse_a[i] = -1;
        pulse_b[i] = -1;
    }
    fill_a = 0;
    fill_b = 0;
    frame_number = 0;
    color_bpm_a = 0;
    color_bpm_b = 0;
    orb_red = orb_green = orb_blue = 0;
    active_a = false;
    active_b = false;
    frame_cycles = SystemCoreClock / FRAME_RATE;
    last_frame_cycles = DWT->CYCCNT;

    // quick red, green, blue startup test
    for (int color = 0; color < 3; ++color) {
        for (int i = 0; i < NUM_LEDS; ++i) {
            leds[i] = (rgb_t){color == 0 ? 80 : 0,
                              color == 1 ? 80 : 0,
                              color == 2 ? 80 : 0};
        }
        show();
        XMC_Delay(250);
    }
    clear_leds();
    show();
    last_frame_cycles = DWT->CYCCNT;
}

void led_strip_task(void)
{
    uint32_t now = DWT->CYCCNT;
    if ((uint32_t)(now - last_frame_cycles) < frame_cycles) return;
    last_frame_cycles = now;

    if (frame_number != 0 && frame_number % FILL_FRAMES_PER_STEP == 0)
        advance_fill();
    if (frame_number != 0 && frame_number % FRAMES_PER_STEP == 0)
        advance_pulses();

    clear_leds();
    draw_filled_paths();
    draw_orb();
    draw_pulses();
    show();
    ++frame_number;
}
