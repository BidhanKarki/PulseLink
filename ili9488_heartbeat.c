/* ILI9488 heartbeat dashboard with a live PPG trace
 * SPI: USIC1_CH0, MOSI P0.5 (X1.3), SCLK P0.11 (X1.2)
 * CS P0.6 (X1.4), D/C P0.3 (X1.5), RESET P0.4 (X1.6)
 * SPI and GPIO are configured through Device Configurator.
 * SPI: master, 8-bit words/frames, MSB first, mode 0, 4 MHz.
 */

#include "ili9488_heartbeat.h"
#include "cybsp.h"
#include "cy_utils.h"
#include "xmc_common.h"
#include "xmc_gpio.h"
#include "xmc_spi.h"
#include <stdint.h>
#include <stdbool.h>

#define TFT_W 480
#define TFT_H 320

#define LCD_SPI   XMC_SPI1_CH0

#define CS_PORT   XMC_GPIO_PORT0
#define CS_PIN    6

#define DC_PORT   XMC_GPIO_PORT0
#define DC_PIN    3

#define RST_PORT  XMC_GPIO_PORT0
#define RST_PIN   4

#define HIGH(port,pin) XMC_GPIO_SetOutputHigh((port),(pin))
#define LOW(port,pin)  XMC_GPIO_SetOutputLow((port),(pin))

// Colors are 0xRRGGBB: each pixel uses three SPI bytes (RGB666)
#define BG       0x080D1D
#define PANEL    0x101A2E
#define WHITE    0xDDEBFF
#define CORAL    0xFC5278
#define DIM_PINK 0x4B203F
#define CYAN     0x5DE5DB
#define DIM_CYAN 0x16434D
#define GOLD     0xF9C977
#define RED      0xFF0000
#define GREEN    0x00FF00
#define BLUE     0x0000FF

/* The graph uses the existing bottom panel (y=209..296)
 * At 25 points/s and 2 pixels/point, one sweep covers 8 seconds.
 */
#define WAVE_X                    40
#define WAVE_Y                   223
#define WAVE_W                   400
#define WAVE_H                    64
#define WAVE_STRIPE_W              2
#define WAVE_QUEUE_CAP            64

/* Number of DC-removed IR counts per vertical LCD pixel.
 * Lower = taller wave; higher = smaller wave.
 */
#define WAVE_COUNTS_PER_PIXEL     35L

// The SPI peripheral generates SCLK and shifts each byte
static bool lcd_spi_fault = false;

bool display_spi_ok(void)
{
    return !lcd_spi_fault;
}

static void spi_write_byte(uint8_t value)
{
    if (lcd_spi_fault) return;

    XMC_SPI_CH_ClearStatusFlag(
        LCD_SPI,
        XMC_SPI_CH_STATUS_FLAG_TRANSMIT_SHIFT_INDICATION
    );

    XMC_SPI_CH_Transmit(
        LCD_SPI,
        value,
        XMC_SPI_CH_MODE_STANDARD
    );

    uint32_t remaining = 100000;

    while ((XMC_SPI_CH_GetStatusFlag(LCD_SPI) &
            XMC_SPI_CH_STATUS_FLAG_TRANSMIT_SHIFT_INDICATION) == 0)
    {
        if (--remaining == 0)
        {
            lcd_spi_fault = true;
            return;
        }
    }
    XMC_DelayUs(2);
}

// Send one display command and optional argument bytes
static void lcd_command(uint8_t command,
                        const uint8_t *args,
                        uint8_t count)
{
    LOW(CS_PORT, CS_PIN);
    LOW(DC_PORT, DC_PIN);  // 0 means COMMAND

    spi_write_byte(command);

    HIGH(DC_PORT, DC_PIN); // 1 means DATA

    for (uint8_t i = 0; i < count; ++i)
        spi_write_byte(args[i]);

    HIGH(CS_PORT, CS_PIN);
}

static void lcd_cmd0(uint8_t command)
{
    lcd_command(command, 0, 0);
}

static void lcd_cmd1(uint8_t command, uint8_t value)
{
    lcd_command(command, &value, 1);
}

/* Known ILI9488 init sequence, using the SPI-specific RGB666 format.
 * Initialization values adapted from TFT_eSPI's ILI9488_Init.h.
 */
static void lcd_init(void)
{
    static const uint8_t gamma_positive[15] = {
        0x00,0x03,0x09,0x08,0x16,0x0A,0x3F,0x78,
        0x4C,0x09,0x0A,0x08,0x16,0x1A,0x0F
    };

    static const uint8_t gamma_negative[15] = {
        0x00,0x16,0x19,0x03,0x0F,0x05,0x32,0x45,
        0x46,0x04,0x0E,0x0D,0x35,0x37,0x0F
    };

    static const uint8_t pwr1[2] = {
        0x17, 0x15
    };

    static const uint8_t vcom[3] = {
        0x00, 0x12, 0x80
    };

    static const uint8_t dispfunc[3] = {
        0x02, 0x02, 0x3B
    };

    static const uint8_t adjust[4] = {
        0xA9, 0x51, 0x2C, 0x82
    };

    HIGH(RST_PORT, RST_PIN);
    XMC_Delay(20);

    LOW(RST_PORT, RST_PIN);
    XMC_Delay(20);

    HIGH(RST_PORT, RST_PIN);
    XMC_Delay(150);

    lcd_cmd0(0x01); // Software reset
    XMC_Delay(150);

    lcd_command(0xE0, gamma_positive, 15);
    lcd_command(0xE1, gamma_negative, 15);
    lcd_command(0xC0, pwr1, 2);
    lcd_cmd1(0xC1, 0x41);
    lcd_command(0xC5, vcom, 3);
    lcd_cmd1(0x36, 0x28); // Landscape 480x320
    lcd_cmd1(0x3A, 0x66); // RGB666: 3 bytes per pixel
    lcd_cmd1(0xB0, 0x00);
    lcd_cmd1(0xB1, 0xA0);
    lcd_cmd1(0xB4, 0x02);
    lcd_command(0xB6, dispfunc, 3);
    lcd_cmd1(0xB7, 0xC6);
    lcd_command(0xF7, adjust, 4);

    lcd_cmd0(0x11); // Exit sleep
    XMC_Delay(150);

    lcd_cmd0(0x29); // Display ON
    XMC_Delay(30);
}

/* Select a rectangular address window, then start a continuous RAM write.
 * Caller must send exactly width*height pixels then call lcd_pixels_end().
 */
static void lcd_pixels_begin(uint16_t x0, uint16_t y0,
                             uint16_t x1, uint16_t y1)
{
    uint8_t col[4] = {
        (uint8_t)(x0 >> 8),
        (uint8_t)(x0 & 0xFF),
        (uint8_t)(x1 >> 8),
        (uint8_t)(x1 & 0xFF)
    };

    uint8_t row[4] = {
        (uint8_t)(y0 >> 8),
        (uint8_t)(y0 & 0xFF),
        (uint8_t)(y1 >> 8),
        (uint8_t)(y1 & 0xFF)
    };

    lcd_command(0x2A, col, 4); // Column address set
    lcd_command(0x2B, row, 4); // Page/row address set

    LOW(CS_PORT, CS_PIN);
    LOW(DC_PORT, DC_PIN);

    spi_write_byte(0x2C); // Memory write

    HIGH(DC_PORT, DC_PIN);
}

static void lcd_pixel_color(uint32_t color)
{
    // Send R, G, B in separate bytes, top 6 bits used
    spi_write_byte((uint8_t)((color >> 16) & 0xFC));
    spi_write_byte((uint8_t)((color >> 8) & 0xFC));
    spi_write_byte((uint8_t)(color & 0xFC));
}

static void lcd_pixels_end(void)
{
    HIGH(CS_PORT, CS_PIN);
}

// Filled rectangle with clipping
static void fill_rect(int x, int y, int w, int h, uint32_t color)
{
    if (w <= 0 || h <= 0) return;

    int x1 = x + w;
    int y1 = y + h;

    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > TFT_W) x1 = TFT_W;
    if (y1 > TFT_H) y1 = TFT_H;

    if (x >= x1 || y >= y1) return;

    lcd_pixels_begin(
        (uint16_t)x,
        (uint16_t)y,
        (uint16_t)(x1 - 1),
        (uint16_t)(y1 - 1)
    );

    uint32_t count = (uint32_t)(x1 - x) *
                     (uint32_t)(y1 - y);

    while (count-- > 0)
        lcd_pixel_color(color);

    lcd_pixels_end();
}

static void fill_screen(uint32_t color)
{
    fill_rect(0, 0, TFT_W, TFT_H, color);
}

static void draw_line(int x0, int y0,
                      int x1, int y1,
                      uint32_t color)
{
    // Integer Bresenham algorithm
    int dx = (x0 < x1) ? x1-x0 : x0-x1;
    int sx = (x0 < x1) ? 1 : -1;

    int dy = -((y0 < y1) ? y1-y0 : y0-y1);
    int sy = (y0 < y1) ? 1 : -1;

    int err = dx + dy;

    while (1)
    {
        fill_rect(x0, y0, 2, 2, color);

        if (x0 == x1 && y0 == y1)
            break;

        int twice = 2 * err;

        if (twice >= dy)
        {
            err += dy;
            x0 += sx;
        }

        if (twice <= dx)
        {
            err += dx;
            y0 += sy;
        }
    }
}

static void draw_heart(int cx, int cy, uint32_t color)
{
    static const int8_t px[] = {
        0,-12,-27,-43,-54,-55,-49,-35,
        0,35,49,55,54,43,27,12,0
    };

    static const int8_t py[] = {
        -18,-36,-41,-34,-20,-4,13,29,
        57,29,13,-4,-20,-34,-41,-36,-18
    };

    for (uint8_t i = 1; i < sizeof(px); ++i)
    {
        draw_line(
            cx + px[i-1],
            cy + py[i-1],
            cx + px[i],
            cy + py[i],
            color
        );
    }
}

static void draw_digit(int x, int y,
                       int digit, int scale,
                       uint32_t color)
{
    static const uint8_t segments[10] = {
        0x3F,0x06,0x5B,0x4F,0x66,
        0x6D,0x7D,0x07,0x7F,0x6F
    };

    if (digit < 0 || digit > 9)
        return;

    const int t = scale;
    const int length = 5 * scale;
    const int height = 6 * scale;

    uint8_t s = segments[digit];

    if (s & 0x01)
        fill_rect(x+t, y, length, t, color);

    if (s & 0x02)
        fill_rect(x+t+length, y+t, t, height, color);

    if (s & 0x04)
        fill_rect(x+t+length, y+2*t+height, t, height, color);

    if (s & 0x08)
        fill_rect(x+t, y+2*height+2*t, length, t, color);

    if (s & 0x10)
        fill_rect(x, y+2*t+height, t, height, color);

    if (s & 0x20)
        fill_rect(x, y+t, t, height, color);

    if (s & 0x40)
        fill_rect(x+t, y+t+height, length, t, color);
}

// Queue waveform samples so drawing stays outside the sensor loop
typedef struct {
    int32_t ac;
    bool beat;
} wave_point_t;

static wave_point_t wave_queue[WAVE_QUEUE_CAP];

static uint8_t wave_head = 0;
static uint8_t wave_tail = 0;
static uint8_t wave_count = 0;

static uint16_t wave_x = WAVE_X;
static int wave_prev_y = 0;
static bool wave_prev_valid = false;

static bool wave_clearing = false;
static uint16_t wave_clear_x = WAVE_X;

// Update one two-pixel column per waveform point
static void wave_draw_stripe(uint16_t x,
                             int old_y,
                             int new_y,
                             bool valid,
                             bool marker)
{
    lcd_pixels_begin(
        x,
        WAVE_Y,
        (uint16_t)(x + WAVE_STRIPE_W - 1),
        (uint16_t)(WAVE_Y + WAVE_H - 1)
    );

    int low = old_y < new_y ? old_y : new_y;
    int high = old_y > new_y ? old_y : new_y;

    for (uint16_t row = 0; row < WAVE_H; ++row)
    {
        int y = (int)WAVE_Y + (int)row;
        uint32_t color = PANEL;

        // Midpoint reference, beat marker and actual IR trace
        if (row == WAVE_H / 2)
            color = DIM_CYAN;

        if (valid && y >= low - 1 && y <= high + 1)
            color = CYAN;

        if (marker && row < 7)
            color = CORAL;

        for (uint8_t col = 0; col < WAVE_STRIPE_W; ++col)
            lcd_pixel_color(color);
    }

    lcd_pixels_end();
}

void display_waveform_reset(void)
{
    wave_head = 0;
    wave_tail = 0;
    wave_count = 0;

    wave_x = WAVE_X;
    wave_prev_valid = false;
    wave_prev_y = (int)(WAVE_Y + WAVE_H / 2);

    wave_clearing = true;
    wave_clear_x = WAVE_X;
}

void display_waveform_push(int32_t ac, bool beat)
{
    if (wave_count == WAVE_QUEUE_CAP)
    {
        // Prefer recent data to an increasingly delayed trace
        wave_tail = (uint8_t)((wave_tail + 1) % WAVE_QUEUE_CAP);
        --wave_count;
    }

    wave_queue[wave_head] = (wave_point_t){
        .ac = ac,
        .beat = beat
    };

    wave_head = (uint8_t)((wave_head + 1) % WAVE_QUEUE_CAP);
    ++wave_count;
}

void display_waveform_service(void)
{
    if (wave_clearing)
    {
        // Erase at most four stripes per call
        for (uint8_t n = 0; n < 4 && wave_clearing; ++n)
        {
            wave_draw_stripe(wave_clear_x, 0, 0, false, false);

            wave_clear_x += WAVE_STRIPE_W;

            if (wave_clear_x >= WAVE_X + WAVE_W)
                wave_clearing = false;
        }

        return;
    }

    // Draw up to two queued points per pass
    for (uint8_t n = 0; n < 2 && wave_count != 0; ++n)
    {
        wave_point_t point = wave_queue[wave_tail];

        wave_tail = (uint8_t)((wave_tail + 1) % WAVE_QUEUE_CAP);
        --wave_count;

        int y = (int)(WAVE_Y + WAVE_H / 2)
                - (int)(point.ac / WAVE_COUNTS_PER_PIXEL);

        if (y < (int)WAVE_Y + 2)
            y = (int)WAVE_Y + 2;

        if (y > (int)(WAVE_Y + WAVE_H - 3))
            y = (int)(WAVE_Y + WAVE_H - 3);

        wave_draw_stripe(
            wave_x,
            wave_prev_valid ? wave_prev_y : y,
            y,
            true,
            point.beat
        );

        // Create a blank gap ahead of the waveform
        uint16_t gap_x = (uint16_t)(wave_x + WAVE_STRIPE_W);

        if (gap_x >= WAVE_X + WAVE_W)
            gap_x = WAVE_X;

        wave_draw_stripe(gap_x, 0, 0, false, false);

        wave_prev_y = y;
        wave_prev_valid = true;

        wave_x += WAVE_STRIPE_W;

        if (wave_x >= WAVE_X + WAVE_W)
        {
            wave_x = WAVE_X;

            // No line from right edge back to left
            wave_prev_valid = false;
        }
    }
}

static uint32_t last_display_bpm = 0;

static void draw_bpm(uint32_t bpm)
{
    if (bpm == last_display_bpm)
        return;

    last_display_bpm = bpm;

    // Redraw only the BPM region
    fill_rect(300, 86, 110, 55, PANEL);

    if (bpm == 0)
    {
        fill_rect(321, 111, 22, 5, DIM_CYAN);
        fill_rect(358, 111, 22, 5, DIM_CYAN);
        return;
    }

    if (bpm > 999)
        bpm = 999;

    if (bpm >= 100)
    {
        draw_digit(304, 90, (int)((bpm / 100) % 10), 3, WHITE);
        draw_digit(341, 90, (int)((bpm / 10) % 10), 3, WHITE);
        draw_digit(378, 90, (int)(bpm % 10), 3, WHITE);
    }
    else
    {
        draw_digit(341, 90, (int)((bpm / 10) % 10), 3, WHITE);
        draw_digit(378, 90, (int)(bpm % 10), 3, WHITE);
    }
}
// simple 5x7 letters for the initial instructions
static void draw_letter(int x, int y, char letter, uint32_t color)
{
    const char *pattern = 0;
    switch (letter) {
        case 'A': pattern = "01110100011000111111100011000110001"; break;
        case 'B': pattern = "11110100011000111110100011000111110"; break;
        case 'C': pattern = "01111100001000010000100001000001111"; break;
        case 'D': pattern = "11110100011000110001100011000111110"; break;
        case 'E': pattern = "11111100001000011110100001000011111"; break;
        case 'F': pattern = "11111100001000011110100001000010000"; break;
        case 'G': pattern = "01111100001000010111100011000101111"; break;
        case 'H': pattern = "10001100011000111111100011000110001"; break;
        case 'I': pattern = "11111001000010000100001000010011111"; break;
        case 'L': pattern = "10000100001000010000100001000011111"; break;
        case 'M': pattern = "10001110111010110101100011000110001"; break;
        case 'N': pattern = "10001110011010110011100011000110001"; break;
        case 'O': pattern = "01110100011000110001100011000101110"; break;
        case 'P': pattern = "11110100011000111110100001000010000"; break;
        case 'R': pattern = "11110100011000111110101001001010001"; break;
        case 'S': pattern = "01111100001000001110000010000111110"; break;
        case 'T': pattern = "11111001000010000100001000010000100"; break;
        case '.': pattern = "00000000000000000000000000011000110"; break;
        default: return; // spaces are blank
    }
    for (int row = 0; row < 7; ++row) {
        for (int col = 0; col < 5; ++col) {
            if (pattern[row * 5 + col] == '1')
                fill_rect(x + col * 3, y + row * 3, 3, 3, color);
        }
    }
}

static void draw_message(int y, const char *message, uint32_t color)
{
    int length = 0;
    while (message[length] != '\0') ++length;
    int x = (TFT_W - length * 18) / 2;
    for (int i = 0; i < length; ++i)
        draw_letter(x + i * 18, y, message[i], color);
}

// 0 = waiting for finger, 1 = detecting BPM, 2 = ready
static int display_state = -1;

void display_set_sensor_state(bool finger, bool bpm_ready)
{
    int next = !finger ? 0 : (!bpm_ready ? 1 : 2);
    if (next == display_state) return;
    display_state = next;

    // clear just the areas that contain text or the normal heart/BPM
    // a full-panel redraw would take too long at 4 MHz SPI
    fill_rect(105, 78, 270, 78, PANEL);
    if (next != 2) {
        fill_rect(88, 68, 115, 105, PANEL);
        fill_rect(300, 86, 110, 55, PANEL);
    }
    if (next == 0) {
        draw_message(105, "PLACE FINGER", WHITE);
    } else if (next == 1) {
        draw_message(83, "HOLD STILL...", WHITE);
        draw_message(127, "DETECTING BPM", CYAN);
    } else {
        draw_heart(145, 112, DIM_PINK);
        last_display_bpm = UINT32_MAX;
        draw_bpm(0);
        display_waveform_reset();
    }
}

static void lcd_gpio_init(void)
{
    const XMC_GPIO_CONFIG_t gpio_out = {
        .mode = XMC_GPIO_MODE_OUTPUT_PUSH_PULL,
        .output_level = XMC_GPIO_OUTPUT_LEVEL_HIGH,
        .output_strength = XMC_GPIO_OUTPUT_STRENGTH_MEDIUM
    };

    XMC_GPIO_Init(CS_PORT, CS_PIN, &gpio_out);
    XMC_GPIO_Init(DC_PORT, DC_PIN, &gpio_out);
    XMC_GPIO_Init(RST_PORT, RST_PIN, &gpio_out);

    HIGH(CS_PORT, CS_PIN);
    HIGH(DC_PORT, DC_PIN);
    HIGH(RST_PORT, RST_PIN);

    // MOSI: P0.5
    XMC_GPIO_SetMode(XMC_GPIO_PORT0, 5,
                     XMC_GPIO_MODE_OUTPUT_PUSH_PULL_ALT2);

    // SCLK: P0.11
    XMC_GPIO_SetMode(XMC_GPIO_PORT0, 11,
                     XMC_GPIO_MODE_OUTPUT_PUSH_PULL_ALT2);
}

static void lcd_spi_init(void)
{
    XMC_SPI_CH_Stop(LCD_SPI);

    const XMC_SPI_CH_CONFIG_t spi_cfg = {
        .baudrate = 4000000,
        .bus_mode = XMC_SPI_CH_BUS_MODE_MASTER,
        .parity_mode = XMC_USIC_CH_PARITY_MODE_NONE
    };

    XMC_SPI_CH_Init(LCD_SPI, &spi_cfg);
    XMC_SPI_CH_SetWordLength(LCD_SPI, 8);
    XMC_SPI_CH_SetFrameLength(LCD_SPI, 8);
    XMC_SPI_CH_SetBitOrderMsbFirst(LCD_SPI);

    XMC_SPI_CH_ConfigureShiftClockOutput(
        LCD_SPI,
        XMC_SPI_CH_BRG_SHIFT_CLOCK_PASSIVE_LEVEL_0_DELAY_ENABLED,
        XMC_SPI_CH_BRG_SHIFT_CLOCK_OUTPUT_SCLK
    );

    XMC_SPI_CH_Start(LCD_SPI);
}

void display_init(void)
{
    lcd_spi_fault = false;

    lcd_gpio_init();
    lcd_spi_init();

    XMC_Delay(100);

    lcd_init();


    // Draw the dashboard
    fill_screen(BG);

    fill_rect(0, 0, 480, 8, CORAL);
    fill_rect(28, 28, 424, 2, DIM_CYAN);
    fill_rect(28, 42, 424, 155, PANEL);
    fill_rect(28, 209, 424, 87, PANEL);
    fill_rect(36, 215, 408, 2, DIM_CYAN);
    fill_rect(36, 294, 408, 2, DIM_CYAN);

    draw_heart(145, 112, DIM_PINK);

    last_display_bpm = UINT32_MAX;
    draw_bpm(0);

    display_waveform_reset();
    wave_clearing = false;
    display_state = -1;
    display_set_sensor_state(false, false);
}

void display_beat_on(uint32_t bpm)
{
    draw_heart(145, 112, CORAL);
    draw_bpm(bpm);
}

void display_beat_off(void)
{
    draw_heart(145, 112, DIM_PINK);
}

void display_no_finger(void)
{
    display_beat_off();
    draw_bpm(0);
    display_waveform_reset();
}