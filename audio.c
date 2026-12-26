#include "audio.h"

#include <stdbool.h>
#include <stdint.h>
#include "cybsp.h"
#include "xmc_ccu4.h"
#include "xmc_dma.h"
#include "heartbeat_audio.h"
#include "background_audio.h"

#define AUDIO_DMA       XMC_DMA0
#define AUDIO_DMA_CH    0U
#define SAMPLE_TIMER    CCU40_CC41
#define BUFFER_SIZE     256U

// 1 = steady test tone. 0 = normal music and heartbeat.
#define AUDIO_SCOPE_TEST 0

#define MUSIC_DIVISOR   96
#define HEARTBEAT_GAIN  4
#define HEARTBEAT_DIV   4

// One cycle of a 1 kHz sine wave at a 32 kHz sample rate.
#define SCOPE_TONE_SAMPLES 32U
static const int16_t scope_tone[SCOPE_TONE_SAMPLES] = {
       0,  100,  196,  284,  362,  426,  473,  502,
     512,  502,  473,  426,  362,  284,  196,  100,
       0, -100, -196, -284, -362, -426, -473, -502,
    -512, -502, -473, -426, -362, -284, -196, -100
};

static uint32_t audio_buffers[2][BUFFER_SIZE];
static uint32_t active_buffer = 0;

static uint32_t music_index = 0;
static uint32_t heartbeat_index = HEARTBEAT_SAMPLES;
static volatile bool heartbeat_requested = false;

void gpdma_0_ch_0_EventHandler(XMC_DMA_CH_EVENT_t event);

static int32_t get_music_sample(void)
{
    int32_t sample = background_audio[music_index];
    music_index++;

    if (music_index >= BACKGROUND_SAMPLES)
        music_index = 0;

    return sample / MUSIC_DIVISOR;
}

static int32_t get_heartbeat_sample(void)
{
    if (heartbeat_index >= HEARTBEAT_SAMPLES)
        return 0;

    int32_t sample =
        (int32_t)(heartbeat_audio[heartbeat_index] & 0xFFFU);
    heartbeat_index++;

    // Decode signed 12-bit two's complement.
    if (sample & 0x800)
        sample -= 4096;

    return (sample * HEARTBEAT_GAIN) / HEARTBEAT_DIV;
}

static void fill_buffer(uint32_t buffer)
{
    if (AUDIO_SCOPE_TEST) {
        for (uint32_t i = 0; i < BUFFER_SIZE; i++) {
            int32_t sample = scope_tone[i % SCOPE_TONE_SAMPLES];
            audio_buffers[buffer][i] = (uint32_t)sample & 0xFFFU;
        }
        return;
    }

    if (heartbeat_requested) {
        if (heartbeat_index >= HEARTBEAT_SAMPLES)
            heartbeat_index = 0;

        heartbeat_requested = false;
    }

    for (uint32_t i = 0; i < BUFFER_SIZE; i++) {
        int32_t music = get_music_sample();
        int32_t heartbeat = get_heartbeat_sample();
        int32_t mixed = music + heartbeat;

        if (mixed > 2047)
            mixed = 2047;

        if (mixed < -2048)
            mixed = -2048;

        audio_buffers[buffer][i] = (uint32_t)mixed & 0xFFFU;
    }
}

static void start_buffer(uint32_t buffer)
{
    XMC_DMA_CH_SetSourceAddress(
        AUDIO_DMA, AUDIO_DMA_CH, (uint32_t)&audio_buffers[buffer][0]);

    XMC_DMA_CH_SetBlockSize(
        AUDIO_DMA, AUDIO_DMA_CH, BUFFER_SIZE);

    XMC_DMA_CH_Enable(AUDIO_DMA, AUDIO_DMA_CH);
}

void audio_init(void)
{
    XMC_CCU4_EnableShadowTransfer(
        CCU40,
        XMC_CCU4_SHADOW_TRANSFER_SLICE_1 |
        XMC_CCU4_SHADOW_TRANSFER_PRESCALER_SLICE_1);

    NVIC_EnableIRQ(GPDMA0_0_IRQn);

    fill_buffer(0);
    fill_buffer(1);
    active_buffer = 0;

    start_buffer(active_buffer);
    XMC_CCU4_SLICE_StartTimer(SAMPLE_TIMER);
}

void audio_play_heartbeat(void)
{
    heartbeat_requested = true;
}

void gpdma_0_ch_0_EventHandler(XMC_DMA_CH_EVENT_t event)
{
    if (event & XMC_DMA_CH_EVENT_BLOCK_TRANSFER_COMPLETE) {
        uint32_t completed_buffer = active_buffer;

        active_buffer ^= 1U;
        start_buffer(active_buffer);
        fill_buffer(completed_buffer);
    }
}

void GPDMA0_0_IRQHandler(void)
{
    XMC_DMA_IRQHandler(XMC_DMA0);
}