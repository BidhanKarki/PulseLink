/*
 * PulseLink: MAX30102, heartbeat audio, haptics, LCD and LEDs
 * XMC4700 Relax Kit
 *
 * MAX30102 and DRV2605L: I2C USIC1_CH1, SDA P3.15, SCL P0.13
 * LCD: SPI USIC1_CH0, MOSI P0.5, SCK P0.11
 *      CS P0.6, DC P0.3, RESET P0.4
 * APA102: SPI USIC2_CH0, DI P3.8, CI P3.9
 * SG90: signal P0.12, external 5V, common GND
 * External LED: P3.4 through resistor to LED, then GND
 * Audio: DAC0 P14.8, DMA0 channel 0, CCU40 slice 1
 *
 * CCU40 slice 0: 50 Hz frame timer (generated)
 * CCU40 slice 3: SG90 PWM (servo.c)
 * CCU42 slice 2: heartbeat LED PWM (heartbeat_led.c)
 */

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include "cybsp.h"
#include "xmc_ccu4.h"
#include "xmc_uart.h"
#include "audio.h"
#include "max30102.h"
#include "drv2605.h"
#include "ili9488_heartbeat.h"
#include "led_strip.h"
#include "servo.h"
#include "heartbeat_led.h"
#include "uart_link.h"

#define FRAME_TIMER_HW CCU40_CC40
#define FRAMES_PER_MINUTE 3000

// 1 for board A, 0 for board B
#define LOCAL_IS_A 0

static volatile uint32_t frame_ticks = 0;

void CCU40_0_IRQHandler(void)
{
    XMC_CCU4_SLICE_ClearEvent(FRAME_TIMER_HW,
                               XMC_CCU4_SLICE_IRQ_ID_PERIOD_MATCH);
    frame_ticks++;
}

int _write(int file, char *ptr, int len)
{
    (void)file;
    for (int i = 0; i < len; ++i) {
        if (ptr[i] == '\n')
            XMC_UART_CH_Transmit(CYBSP_DEBUG_UART_HW, '\r');
        XMC_UART_CH_Transmit(CYBSP_DEBUG_UART_HW, ptr[i]);
    }
    return len;
}


int main(void)
{
    if (cybsp_init() != CY_RSLT_SUCCESS)
        while (1) { }

    
    // initialize communication between boards
    uart_link_init();

    __enable_irq();
    setvbuf(stdout, NULL, _IONBF, 0);

    // generated frame/audio timers are already set up by cybsp_init
    heartbeat_led_init();
    servo_init();
    audio_init();

    display_init();
    bool lcd_ok = display_spi_ok();
    if (lcd_ok)
        max30102_set_waveform_callback(display_waveform_push);
    else
        printf("Display SPI fault\n");

    
    // only board A updates LED strip
    if (LOCAL_IS_A) {
    led_strip_init();
    printf("APA102 SPI: %s\n",
           led_strip_spi_ok() ? "OK" : "FAILED");
    }

    bool sensor_ok = max30102_init();
    if (!sensor_ok)
        printf("Pulse sensor not found\n");

    // haptic driver shares the sensor I2C bus
    if (!drv2605_init())
        printf("Haptic driver not found, no vibration\n");

    NVIC_SetPriority(CCU40_0_IRQn, 63);
    NVIC_EnableIRQ(CCU40_0_IRQn);

    uint32_t last_frame = frame_ticks;
    uint64_t phase = FRAMES_PER_MINUTE;
    bool had_finger = false;
    bool heart_on = false;
    uint32_t heart_start = 0;
    uint32_t bpm = 0;
    bool finger = false;

    // other person's sensor data
    bool remote_finger = false;
    uint32_t remote_bpm = 0;

    // track communication timing
    uint32_t last_status_frame = frame_ticks;
    uint32_t last_remote_frame = frame_ticks;

    // heartbeat events waiting to animate
    bool local_beat_pending = false;
    bool remote_beat_pending = false;

    while (1) {
        uint32_t now = frame_ticks;
        uint32_t elapsed = now - last_frame;

        if (elapsed != 0) {
            last_frame = now;
            bpm = 0;
            finger = false;

            if (sensor_ok) {
                max30102_task();
                bpm = max30102_bpm();
                finger = max30102_finger_present();
            }

            // send our finger status and bpm every 200 ms
            if (now - last_status_frame >= 10) {
                last_status_frame = now;
                uart_link_send_status(finger, bpm);
            }

            if (had_finger && !finger) {
                if (lcd_ok)
                    display_no_finger();
                heart_on = false;
                heartbeat_led_off();
                servo_rest();
            }
            had_finger = finger;

            if (lcd_ok)
                display_set_sensor_state(finger, bpm > 0);


            if (bpm == 0 || !finger) {
                phase = FRAMES_PER_MINUTE;
            } else {
                phase += (uint64_t)bpm * elapsed;
                if (phase >= FRAMES_PER_MINUTE) {
                    phase %= FRAMES_PER_MINUTE;

                    // send our heartbeat to the other board
                    uart_link_send_beat(bpm);

                    // trigger our local outputs
                    //audio_play_heartbeat();
                    //drv2605_beat();
                    heartbeat_led_beat();
                    servo_beat();

                    // animate the led strip later in the loop
                    local_beat_pending = true;

                    if (lcd_ok) {
                        heart_start = frame_ticks;
                        heart_on = true;
                        display_beat_on(bpm);
                    }
                }
            }
        }

        if (heart_on && (uint32_t)(frame_ticks - heart_start) >= 9) {
            if (lcd_ok && finger && bpm > 0)
                display_beat_off();
            heart_on = false;
        }

        heartbeat_led_service();
        servo_service();
        
        if (lcd_ok && finger && bpm > 0)
            display_waveform_service();

        
        // receive the other person's sensor data
        char line[32];

        while (uart_link_get_line(line, sizeof(line))) {
            unsigned int received_finger = 0;
            unsigned long received_bpm = 0;

            if (sscanf(line, "S,%u,%lu",
                       &received_finger, &received_bpm) == 2) {

                remote_finger = (received_finger != 0);
                remote_bpm = remote_finger ? received_bpm : 0;
                if (!remote_finger)
                    remote_beat_pending = false;

                last_remote_frame = frame_ticks;

                // temporary debugging
                printf("Remote: finger=%u BPM=%lu\n",
                       received_finger, received_bpm);
            }
            else if (sscanf(line, "B,%lu", &received_bpm) == 1) {

                remote_beat_pending = true;
                last_remote_frame = frame_ticks;

                audio_play_heartbeat();
                drv2605_beat();

                printf("Remote heartbeat: %lu BPM\n",
                       received_bpm);
            }
        }

        // clear remote data if the other board disconnects
        if ((uint32_t)(frame_ticks - last_remote_frame) >= 50) {
            remote_finger = false;
            remote_bpm = 0;
            remote_beat_pending = false;
        }

        // only board A controls the addressable led strip
        if (LOCAL_IS_A) {

            // person A = local sensor, person B = uart data
            led_strip_set_rates(
                finger, bpm,
                remote_finger, remote_bpm
            );

            if (local_beat_pending) {
                led_strip_beat_a();
            }

            if (remote_beat_pending) {
                led_strip_beat_b();
            }

            led_strip_task();
        }

        // clear events after processing
        local_beat_pending = false;
        remote_beat_pending = false;

    }
}
