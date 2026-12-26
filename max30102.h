/*
 * MAX30102 pulse sensor over I2C (USIC1 CH1, 100 kHz).
 * Wiring: SDA -> P3.15, SCL -> P0.13, VIN -> 3.3V, GND -> GND
 *
 * The sensor samples red and IR at 100 Hz into its 32-sample FIFO. Beats
 * are detected in software from the IR signal, and BPM is the average of
 * recent beat intervals. Results go to stdout.
 *
 * I2C and its pins are set up in Device Configurator and started by
 * cybsp_init(), which must be called before any function here.
 */

#ifndef MAX30102_H
#define MAX30102_H

#include <stdbool.h>
#include <stdint.h>

/* Check the part ID, reset and configure the sensor, and start sampling.
 * Returns false if the sensor does not respond or setup fails. */
bool max30102_init(void);

/* Read new FIFO samples and run beat detection on them.
 * Returns true if a beat was confirmed in this batch.
 * Call every 20 ms or so: the FIFO overflows after 320 ms. */
bool max30102_task(void);

/* Latest heart rate in BPM, or 0 if there is no reading (no finger, or
 * not enough beats yet). Updated by max30102_task(). */
uint32_t max30102_bpm(void);

typedef void (*max30102_waveform_cb_t)(int32_t ac, bool beat);

void max30102_set_waveform_callback(max30102_waveform_cb_t callback);
bool max30102_finger_present(void);


#endif
