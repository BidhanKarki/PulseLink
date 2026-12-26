/*
 * Heartbeat sound on the DAC (DAC0 output, P14.8), fed by DMA.
 *
 * The sound is a fixed clip of samples (heartbeat_audio.h). A CCU4 timer
 * slice ticks at the sample rate and each tick asks GPDMA0 channel 0 to
 * copy the next sample into the DAC, so playback runs without the CPU.
 * A clip longer than one DMA block (4095 samples) is sent as several
 * blocks, each started from the DMA interrupt.
 *
 * The DAC, the DMA channel and the sample timer are set up in Device
 * Configurator and started by cybsp_init(), which must be called before
 * any function here. audio_init() sets the timer's rate from
 * HEARTBEAT_SAMPLE_RATE, so the clip and the timer always agree.
 */

#ifndef AUDIO_H
#define AUDIO_H

/* Point the DMA channel at the DAC and enable its interrupt.
 * Leaves the output silent. */
void audio_init(void);

/* Start playing the heartbeat sound from the beginning.
 * Does nothing if it is already playing. */
void audio_play_heartbeat(void);

#endif
