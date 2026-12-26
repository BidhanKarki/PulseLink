#ifndef ILI9488_HEARTBEAT_H
#define ILI9488_HEARTBEAT_H

#include <stdbool.h>
#include <stdint.h>

void display_init(void);
void display_set_sensor_state(bool finger, bool bpm_ready);
bool display_spi_ok(void);

void display_beat_on(uint32_t bpm);
void display_beat_off(void);
void display_no_finger(void);

void display_waveform_reset(void);
void display_waveform_push(int32_t ac, bool beat);
void display_waveform_service(void);

#endif