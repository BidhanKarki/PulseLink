/*
 * DRV2605L haptic driver with a coin (ERM) vibration motor.
 *
 * Shares the pulse sensor's I2C bus (USIC1 CH1, 100 kHz) at address 0x5A.
 * Wiring: SDA -> P3.15, SCL -> P0.13, VIN -> 3.3V, GND -> GND,
 *         EN -> 3.3V (if the board has an EN pin), IN/TRIG -> GND,
 *         motor -> OUT+ / OUT- (red wire to OUT+).
 *
 * The chip stores a click waveform at startup and plays it from its own
 * effect library each time drv2605_beat() is called, so a beat costs one
 * short I2C write.
 *
 * I2C and its pins are set up in Device Configurator and started by
 * cybsp_init(), which must be called before any function here.
 */

#ifndef DRV2605_H
#define DRV2605_H

#include <stdbool.h>

/* Check the chip ID, reset it, set it up for an ERM motor, and load the
 * beat effect. Returns false if the chip does not respond or setup fails. */
bool drv2605_init(void);

/* Play the beat effect once. Does nothing if drv2605_init() failed. */
void drv2605_beat(void);

#endif
