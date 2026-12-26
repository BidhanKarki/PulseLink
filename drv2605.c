#include "drv2605.h"

#include <stdint.h>
#include <stdio.h>
#include "XMC-i2c/i2c.h"
#include "cybsp.h"
#include "xmc_common.h"

#define HAPTIC           XMC_I2C1_CH1   /* same bus as the MAX30102 */
#define HAPTIC_ADDR      0xB4           /* 0x5A << 1 */

#define REG_STATUS       0x00
#define REG_MODE         0x01
#define REG_LIBRARY      0x03
#define REG_WAVESEQ1     0x04           /* WAVESEQ1-8 are 0x04-0x0B */
#define REG_GO           0x0C
#define REG_FEEDBACK     0x1A
#define REG_CONTROL3     0x1D

#define MODE_RESET       0x80
#define MODE_INTERNAL    0x00           /* active, play on GO */
#define LIBRARY_ERM_A    0x01           /* TS2200 library A, for ERM motors */
#define FEEDBACK_LRA     0x80           /* N_ERM_LRA bit: clear for ERM */
#define CONTROL3_ERM_OPEN_LOOP 0x20

/* Effect played on each beat, from the DRV2605L's ERM library
 * (datasheet table "Waveform Library Effects List"). Some options:
 *   1  Strong Click 100%      10  Double Click 100% (lub-dub)
 *   4  Sharp Click 100%       14  Strong Buzz 100%
 *   7  Soft Bump 100%         47  Buzz 1 100% */
#define BEAT_EFFECT      1

static bool ready = false;

static bool write_reg(uint8_t reg, uint8_t value)
{
    uint8_t cmd[2] = {reg, value};
    return i2c_write_bytes(HAPTIC, HAPTIC_ADDR, cmd, 2);
}

static bool read_reg(uint8_t reg, uint8_t *value)
{
    return i2c_write_bytes(HAPTIC, HAPTIC_ADDR, &reg, 1) &&
           i2c_read_bytes(HAPTIC, HAPTIC_ADDR, value, 1);
}

bool drv2605_init(void)
{
    ready = false;

    /* DEVICE_ID is STATUS bits 7:5: 7 = DRV2605L, 3 = DRV2605 */
    uint8_t status = 0;
    uint8_t id = 0;
    if (read_reg(REG_STATUS, &status))
        id = status >> 5;
    if (id != 7 && id != 3)
    {
        printf("DRV2605L not found\n");
        return false;
    }

    /* Reset to defaults; the reset bit clears itself when done */
    if (!write_reg(REG_MODE, MODE_RESET))
        return false;
    XMC_Delay(5);

    uint8_t feedback = 0;
    uint8_t control3 = 0;
    if (!read_reg(REG_FEEDBACK, &feedback) || !read_reg(REG_CONTROL3, &control3))
        return false;

    /* register, value */
    const uint8_t setup[][2] = {
        {REG_MODE,         MODE_INTERNAL},       /* leave standby */
        {REG_FEEDBACK,     feedback & (uint8_t)~FEEDBACK_LRA},
        {REG_CONTROL3,     control3 | CONTROL3_ERM_OPEN_LOOP},
        {REG_LIBRARY,      LIBRARY_ERM_A},
        {REG_WAVESEQ1,     BEAT_EFFECT},
        {REG_WAVESEQ1 + 1, 0},                   /* end of sequence */
    };

    for (uint32_t i = 0; i < sizeof setup / sizeof setup[0]; i++)
    {
        if (!write_reg(setup[i][0], setup[i][1]))
        {
            printf("DRV2605L setup step %lu failed\n", (unsigned long)i);
            return false;
        }
    }

    ready = true;
    printf("DRV2605L ready\n");
    return true;
}

void drv2605_beat(void)
{
    if (ready)
        write_reg(REG_GO, 0x01);
}
