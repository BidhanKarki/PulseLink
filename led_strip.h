#ifndef LED_STRIP_H
#define LED_STRIP_H

#include <stdint.h>
#include <stdbool.h>

// start the APA102 strip on generated USIC2_CH0
void led_strip_init(void);
bool led_strip_spi_ok(void);

// queue a heartbeat pulse over the already lit path
void led_strip_beat_a(void);
void led_strip_beat_b(void);

// contact starts a sticky fill; losing contact clears that side
void led_strip_set_rates(bool active_a, uint32_t bpm_a,
                         bool active_b, uint32_t bpm_b);

// call every pass through main; sends frames at 50 Hz
void led_strip_task(void);

#endif
