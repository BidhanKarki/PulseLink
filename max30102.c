#include "max30102.h"

#include <stdint.h>
#include <stdio.h>
#include "XMC-i2c/i2c.h"
#include "cybsp.h"
#include "xmc_common.h"

#define SENSOR           XMC_I2C1_CH1
#define SENSOR_ADDR      0xAE        /* 0x57 << 1 */

#define REG_FIFO_WR_PTR  0x04        /* followed by OVF_COUNTER, FIFO_RD_PTR */
#define REG_FIFO_DATA    0x07
#define REG_MODE_CONFIG  0x09
#define REG_PART_ID      0xFF

#define FIFO_DEPTH       32          /* samples */
#define SAMPLE_BYTES     6           /* 3 bytes red, then 3 bytes IR */

/* Beat detection, in units of samples at 100 Hz */
#define FINGER_IR_MIN    30000       /* IR below this means no finger */
#define FINGER_LOST      3           /* low samples in a row before giving up */
#define MAX_STEP         6000        /* IR jump between samples that means movement */
#define SETTLE_SAMPLES   100         /* let the baseline settle after contact */
#define RISE_THRESHOLD   180         /* pulse rise that starts a beat */
#define FALL_THRESHOLD   250         /* drop from the peak that ends a beat */
#define MIN_INTERVAL     42          /* 143 BPM */
#define MAX_INTERVAL     150         /* 40 BPM */
#define NUM_INTERVALS    7           /* recent beat intervals kept */
#define MIN_INTERVALS    3           /* intervals needed before BPM is reported */

/* register, value */
static const uint8_t SETUP[][2] = {
    {0x0A, 0x27},   /* 100 samples/s, 18-bit, 4096 nA range */
    {0x0C, 0x24},   /* red LED current: ~7.2 mA */
    {0x0D, 0x24},   /* IR LED current: ~7.2 mA */
    {0x09, 0x03},   /* SpO2 mode: red and IR on */
};

typedef struct {
    bool     finger;
    uint32_t low_count;    /* samples in a row below FINGER_IR_MIN */
    uint32_t n;            /* samples since the finger was detected */
    int32_t  last_ir;      /* previous sample, to spot sudden jumps */
    int32_t  smooth;       /* fast average of IR, removes noise */
    int32_t  baseline;     /* slow average of IR, the DC level */
    bool     rising;       /* pulse is rising, waiting for it to peak */
    int32_t  trough;
    int32_t  peak;
    uint32_t peak_at;      /* sample number of the peak */
    uint32_t last_beat;    /* sample number of the last beat, 0 = none */
    uint32_t intervals[NUM_INTERVALS];   /* ring buffer */
    uint32_t count;        /* intervals recorded since the last restart */
    uint32_t bpm_x256;     /* smoothed BPM x 256, 0 = none yet */
} detector_t;

static detector_t d;
static max30102_waveform_cb_t waveform_callback;
static uint8_t graph_sample_div = 0;
static bool graph_beat_pending = false;

void max30102_set_waveform_callback(max30102_waveform_cb_t callback)
{
    waveform_callback = callback;
}

bool max30102_finger_present(void)
{
    return d.finger;
}

static uint8_t fifo[FIFO_DEPTH * SAMPLE_BYTES];

/* Last BPM printed. Kept while the detector restarts, so the output
 * doesn't stop on one bad beat; cleared when the finger is removed. */
static uint32_t bpm;

static bool write_reg(uint8_t reg, uint8_t value)
{
    const uint8_t cmd[2] = {reg, value};
    return i2c_write_bytes(SENSOR, SENSOR_ADDR, cmd, 2);
}

/* Reading past a register moves on to the next one, except at FIFO_DATA,
 * which returns successive FIFO bytes instead. */
static bool read_regs(uint8_t reg, uint8_t *data, uint32_t count)
{
    return i2c_write_bytes(SENSOR, SENSOR_ADDR, &reg, 1) &&
           i2c_read_bytes(SENSOR, SENSOR_ADDR, data, count);
}

/* Forget everything and start tracking a finger from this sample */
static void restart(int32_t ir)
{
    d = (detector_t){0};
    d.finger = true;
    d.last_ir = d.smooth = d.baseline = ir;
}

/* Forget the beat history, keeping the finger and filter state */
static void forget_beats(void)
{
    d.last_beat = 0;
    d.count = 0;
    d.bpm_x256 = 0;
}

/* Average of the stored intervals. With 5 or more, the shortest and
 * longest are left out so one bad beat can't skew it. */
static uint32_t average_interval(void)
{
    uint32_t n = d.count < NUM_INTERVALS ? d.count : NUM_INTERVALS;
    uint32_t sum = 0, shortest = UINT32_MAX, longest = 0;
    for (uint32_t i = 0; i < n; i++)
    {
        uint32_t v = d.intervals[i];
        sum += v;
        if (v < shortest) shortest = v;
        if (v > longest)  longest = v;
    }
    if (n >= 5)
    {
        sum -= shortest + longest;
        n -= 2;
    }
    return (sum + n / 2) / n;
}

/* Feed one IR sample to the beat detector. Returns true on a beat. */
static bool detect_beat(int32_t ir)
{
    /* Finger contact: a few low samples in a row mean it was lifted */
    if (ir < FINGER_IR_MIN)
    {
        if (++d.low_count >= FINGER_LOST)
        {
            if (d.finger)
                printf("Finger removed\n");
            d = (detector_t){0};
            bpm = 0;
        }
        return false;
    }
    d.low_count = 0;
    if (!d.finger)
    {
        printf("Finger detected, hold still\n");
        restart(ir);
        return false;
    }

    /* A sudden jump means the finger moved: start over */
    int32_t step = ir - d.last_ir;
    d.last_ir = ir;
    if (step > MAX_STEP || step < -MAX_STEP)
    {
        restart(ir);
        return false;
    }
    d.n++;

    /* The pulse is the small wave left after removing the DC level */
    d.smooth   += (ir - d.smooth) / 4;
    d.baseline += (ir - d.baseline) / 64;
    int32_t pulse = d.smooth - d.baseline;

    if (d.n <= SETTLE_SAMPLES)
    {
        d.trough = pulse;
        return false;
    }

    /* Wait for the pulse to rise well above its trough... */
    if (!d.rising)
    {
        if (pulse < d.trough)
            d.trough = pulse;
        if (pulse - d.trough >= RISE_THRESHOLD)
        {
            d.rising = true;
            d.peak = pulse;
            d.peak_at = d.n;
        }
        return false;
    }

    /* ...then fall well below its peak. That peak is a beat. */
    if (pulse > d.peak)
    {
        d.peak = pulse;
        d.peak_at = d.n;
    }
    if (d.peak - pulse < FALL_THRESHOLD)
        return false;
    d.rising = false;
    d.trough = pulse;

    uint32_t beat_at = d.peak_at;
    if (d.last_beat == 0)
    {
        d.last_beat = beat_at;          /* first beat: nothing to measure yet */
        return false;
    }

    uint32_t interval = beat_at - d.last_beat;
    if (interval < MIN_INTERVAL)
        return false;                   /* too soon: part of the same beat */
    if (interval > MAX_INTERVAL)
    {
        forget_beats();                 /* beats were missed: start over */
        d.last_beat = beat_at;
        return false;
    }

    /* Once the rhythm is known, check the beat fits it */
    if (d.count >= MIN_INTERVALS)
    {
        uint32_t expected = average_interval();
        if (interval * 100 < expected * 80)
            return false;               /* too early: probably noise */
        if (interval * 100 > expected * 130)
        {
            forget_beats();             /* too late: a beat was missed */
            d.last_beat = beat_at;
            return false;
        }
    }

    d.last_beat = beat_at;
    d.intervals[d.count % NUM_INTERVALS] = interval;
    d.count++;
    if (d.count < MIN_INTERVALS)
        return false;

    /* 6000 samples per minute at 100 Hz. Each new BPM moves the shown
     * value a quarter of the way, so it doesn't jump beat to beat. */
    uint32_t avg = average_interval();
    uint32_t bpm_x256 = (6000 * 256 + avg / 2) / avg;
    if (d.bpm_x256 == 0)
        d.bpm_x256 = bpm_x256;
    else
        d.bpm_x256 = (3 * d.bpm_x256 + bpm_x256 + 2) / 4;

    bpm = (d.bpm_x256 + 128) / 256;
    printf("BPM: %lu\n", (unsigned long)bpm);
    return true;
}

uint32_t max30102_bpm(void)
{
    return bpm;
}

bool max30102_init(void)
{
    uint8_t id = 0;
    if (!read_regs(REG_PART_ID, &id, 1) || id != 0x15)
    {
        printf("MAX30102 not found\n");
        return false;
    }

    /* Reset to defaults, then configure */
    if (!write_reg(REG_MODE_CONFIG, 0x40))
        return false;
    XMC_Delay(10);

    for (uint32_t i = 0; i < sizeof SETUP / sizeof SETUP[0]; i++)
    {
        if (!write_reg(SETUP[i][0], SETUP[i][1]))
        {
            printf("MAX30102 setup step %lu failed\n", (unsigned long)i);
            return false;
        }
    }

    printf("MAX30102 ready, place finger on sensor\n");
    return true;
}

bool max30102_task(void)
{
    /* Write pointer, overflow counter, read pointer */
    uint8_t ptr[3];
    if (!read_regs(REG_FIFO_WR_PTR, ptr, 3))
        return false;

    uint32_t count = (ptr[0] - ptr[2]) & 0x1F;
    if (count == 0 && ptr[1] != 0)
        count = FIFO_DEPTH;             /* full: the pointers caught up */
    if (count == 0 || !read_regs(REG_FIFO_DATA, fifo, count * SAMPLE_BYTES))
        return false;

    bool beat = false;
    for (uint32_t i = 0; i < count; i++)
    {
        const uint8_t *ir = &fifo[i * SAMPLE_BYTES + 3];
        int32_t value = ((ir[0] << 16) | (ir[1] << 8) | ir[2]) & 0x3FFFF;
        if (detect_beat(value))
        {
            beat = true;
            graph_beat_pending = true;
        }

        if (d.finger)
        {
            /* Reduce 100 Hz sensor data to 25 Hz waveform data */
            if (++graph_sample_div >= 4)
            {
                graph_sample_div = 0;

                if (waveform_callback)
                    waveform_callback(d.smooth - d.baseline, graph_beat_pending);

                graph_beat_pending = false;
            }
        }
        else
        {
            graph_sample_div = 0;
            graph_beat_pending = false;
        }
    }
    return beat;
}
