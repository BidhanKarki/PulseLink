# PulseLink

PulseLink is a dual-microcontroller embedded system that acquires physiological sensor data and coordinates real-time audio, visual, and electromechanical outputs across two wirelessly connected stations.

Developed by a three-person team for EECS 373: Introduction to Embedded Systems at the University of Michigan and demonstrated at the end-of-semester design expo.

<img width="3628" height="1760" alt="Main" src="https://github.com/user-attachments/assets/7eb0ad8c-cb67-4e1e-86cd-5cbdb1b8641d" />

## Hardware

Board B runs the same firmware with its own sensor and outputs. The LED strip connects to
board A only.

| Part | Notes |
| --- | --- |
| [XMC4700 Relax Kit](https://www.infineon.com/cms/en/product/evaluation-boards/kit_xmc47_relax_v1/) (`KIT_XMC47_RELAX_V1`) | One per person; programmed and powered over the debug micro-USB port |
| MAX30102 pulse sensor breakout | Raw red/IR samples; beats are detected in software |
| ILI9488 3.5-inch TFT SPI display (480 × 320) | Shows instructions, live BPM, an animated heart, and a scrolling PPG waveform |
| Headphone breakout board + resistor and capacitor | Plays background music and the heartbeat sound through the DAC |
| DRV2605L haptic driver breakout | Drives the motor; shares the sensor's I2C bus at address 0x5A |
| Coin vibration motor (3V, ERM) | Buzzes once on every beat, driven by the DRV2605L |
| SG90 micro servo | Pumps the heart on each beat; powered from external regulated 5V |
| External heartbeat LED | Fades on each beat using hardware PWM |
| APA102 / SK9822 LED strip | Board A only; 30 LEDs by default (`NUM_LEDS` in `led_strip.c`) |
| Jumper wires | Board-to-board UART link (3 wires) |

### Wiring

Every pin the current firmware (`main.c`) uses:

| Signal | XMC4700 pin | Peripheral |
| --- | --- | --- |
| Sensor SDA | P3.15 | USIC1 CH1 I2C data |
| Sensor SCL | P0.13 | USIC1 CH1 I2C clock |
| Sensor VIN / GND | 3.3V / GND | |
| Haptic SDA | P3.15 | USIC1 CH1 I2C data (shared with the sensor) |
| Haptic SCL | P0.13 | USIC1 CH1 I2C clock (shared with the sensor) |
| Haptic VIN / GND | 3.3V / GND | |
| Haptic EN | 3.3V | Only if the board has an EN pin; low puts the chip in shutdown |
| Haptic IN/TRIG | GND | Unused (the firmware triggers over I2C) |
| Motor wires | DRV2605L OUT+ / OUT- | Red wire to OUT+ |
| Display MOSI (SDI) | P0.5 | USIC1 CH0 SPI MOSI |
| Display SCK | P0.11 | USIC1 CH0 SPI SCLK |
| Display CS | P0.6 | GPIO output, active low |
| Display DC | P0.3 | GPIO output, low = command, high = data |
| Display RESET | P0.4 | GPIO output, active low |
| Display MISO (SDO) | P1.14 | USIC1 CH0 SPI input; reserved but not wired (the display is write-only) |
| Display VCC / GND | 5V / GND | |
| Display LED (backlight) | 3.3V | |
| LED strip DI (data) | P3.8 | USIC2 CH0 SPI MOSI; board A only, through a 3.3V-to-5V level shifter |
| LED strip CI (clock) | P3.9 | USIC2 CH0 SPI clock; board A only, through a 3.3V-to-5V level shifter |
| LED strip 5V / GND | External regulated 5V / common GND | Do not power the strip through an XMC4700 GPIO |
| Servo signal (orange) | P0.12 | CCU40 slice 3 PWM |
| Servo power (red / brown) | External regulated 5V / common GND | Do not power the servo through an XMC4700 GPIO |
| External LED anode (+) | P3.4 through ~330 Ω resistor | CCU42 slice 2 PWM |
| External LED cathode (−) | GND | |
| Audio output | P14.8 | DAC channel 0, fed by GPDMA0 CH0 on CCU40 slice 1 ticks (32 kHz) |
| Board link TX | P6.4 | USIC0 CH1 UART; to the other board's P6.3 |
| Board link RX | P6.3 | USIC0 CH1 UART (pull-up); from the other board's P6.4 |
| Debug UART TX / RX | P1.5 / P1.4 | USIC0 CH0, routed to the on-board debugger's USB serial port |

The LED strip and servo should use an appropriately rated external 5V supply with a
**common ground** shared with the XMC4700. Keep external 5V separate from the
board's USB-powered 5V rail.

These pins are set up in `design.modus` but are not otherwise used by the current firmware:

| Signal | XMC4700 pin | Notes |
| --- | --- | --- |
| LED strip SPI input | P3.7 | USIC2 CH0 DX0, unused |
| P3.12 / P2.6 | P3.12 / P2.6 | GPIO outputs left over from the old MAX32664A sensor |
| Onboard LED1 | P5.9 | BSP default |
| Onboard buttons BTN1 / BTN2 | P15.13 / P15.12 | BSP defaults |

The onboard LED2 (P5.8) is also driven by `heartbeat_led.c`. `servo.c` and
`heartbeat_led.c` switch P0.12 and P3.4 to their PWM alternate functions at startup, so
those pins don't need `design.modus` entries (P3.4 has one anyway, which holds the LED
off until then).

### Linking two boards

| Board A | Board B |
| --- | --- |
| P6.4 (TX) | P6.3 (RX) |
| P6.3 (RX) | P6.4 (TX) |
| GND | GND |

Both boards run the same firmware. Before flashing, set `LOCAL_IS_A` in `main.c`:
**1 for board A** (the one wired to the LED strip), **0 for board B**.

The link runs at 115200 8N1 and sends one ASCII line per message:

| Message | When | Meaning |
| --- | --- | --- |
| `S,<finger>,<bpm>` | Every 200 ms | `finger` is 0 or 1; `bpm` is 0 until a rate is known |
| `B,<bpm>` | On every local beat | One heartbeat at the given rate |

Both boards use received heartbeat messages to trigger audio playback
and haptic feedback, allowing each person to hear and feel the other
person's heartbeat. Board A additionally uses board B's messages to
drive side B of the LED strip.

If no messages arrive for 1 s, the receiving board clears its remote
sensor state. With only one board, side B and the orb stay dark.

## Building and flashing

Requires [ModusToolbox](https://www.infineon.com/modustoolbox) 3.x (developed with 3.9)
and [SEGGER J-Link software](https://www.segger.com/downloads/jlink/) for flashing.
On Windows, run these commands in **modus-shell**. Set `LOCAL_IS_A` for the board you're
flashing first (see [Linking two boards](#linking-two-boards)).

```sh
make getlibs   # once after cloning: downloads the libraries into ../mtb_shared
make build     # build (also regenerates config code from design.modus)
make program   # build and flash the board
```

To work in VS Code, run `make vscode` and open the generated `.code-workspace` file.
That file is checked in, but it holds the tool paths of whoever generated it. After
running `make vscode`, tell git to ignore your local copy so your paths don't get
committed over everyone else's:

```sh
git update-index --skip-worktree mtb-example-xmc-empty-app.code-workspace
```

Run the same command with `--no-skip-worktree` to undo it.

## Serial output

Open the kit's USB serial port at **115200 8N1**. After a reset on board A, with board B
connected:

```
APA102 SPI: OK
MAX30102 ready, place finger on sensor
DRV2605L ready
Finger detected, hold still
Remote: finger=1 BPM=0
BPM: 72
Remote: finger=1 BPM=68
Remote heartbeat: 68 BPM
BPM: 73
Finger removed
```

- `APA102 SPI` prints on board A only.
- A `BPM` line prints on every confirmed beat once 3 beat intervals have been measured.
- `Remote:` lines print every 200 ms while the other board is connected, and a
  `Remote heartbeat:` line prints on each of its beats. These are temporary debug output.

If a part doesn't respond at boot, the program prints `Pulse sensor not found`,
`Haptic driver not found, no vibration`, `Display SPI fault`, or `APA102 SPI: FAILED`
and keeps running without it.

## How it works

CCU40 slice 0 generates a **50 Hz frame tick** interrupt. On each tick the main loop
drains the pulse sensor, sends its status over the link, and advances the beat schedule.
The outputs follow the measured BPM like a metronome rather than firing on raw detected
beats: each frame adds the BPM to a counter, and a beat fires each time the counter
reaches 3000 (frames per minute). On each beat:

### Local heartbeat events

- **Servo:** Contracts (1200 µs pulse) for 160 ms, then returns to
  rest (1700 µs).
- **External LED:** Jumps to full brightness and fades out over
  250 ms; onboard LED2 blinks for 150 ms.
- **LCD:** Heart turns coral and the BPM updates; the heart dims
  again after 180 ms.
- **UART link:** Sends `B,<bpm>` to the other board. On board A,
  the beat also starts a pulse on side A of the LED strip.

### Remote heartbeat events

- **Audio:** Mixes the received heartbeat sound into the
  continuously playing background music.
- **Haptics:** The DRV2605L triggers a click on the vibration motor.
- **LED strip:** On board A, the received beat starts a pulse
  on side B of the LED strip.

This separation allows each person to visualize their own heartbeat
while hearing and feeling the other person's heartbeat.

When the finger is removed, the servo returns to rest, the LEDs turn off, and the LCD
goes back to its "place finger" screen. The servo, LED, and strip timing use the
Cortex-M4 DWT cycle counter rather than the frame tick.

### Beat detection

The sensor samples at 100 Hz, so each frame drains about 2 samples from the MAX30102's
FIFO (which holds 32) and runs each IR sample through the beat detector.

The beat detector removes the slow DC level from the IR signal, then looks for the pulse
to rise and fall by set thresholds; each peak is a beat. A peak less than 42 samples after
the last beat is ignored, and a gap over 150 samples restarts the count (40-143 BPM).
Once 3 intervals are known, a beat that comes too early (under 80% of the average
interval) is ignored, and one that comes too late (over 130%) restarts the count. BPM is
the average of the last 7 intervals, dropping the shortest and longest, and is smoothed
so it doesn't jump from beat to beat. A sudden jump in the IR level means the finger
moved, and detection starts over.

### Audio

The DAC plays continuously at 32 kHz from two 256-sample DMA buffers; CCU40 slice 1
paces the transfers. While one buffer plays, the DMA interrupt refills the other by
mixing two clips and clamping the result to the DAC's signed 12-bit range:

- **Background music** (`background_audio.h`): a ~19.5 s loop of signed 16-bit samples,
  divided by `MUSIC_DIVISOR`. It plays all the time, even with no finger on the sensor.
- **Heartbeat** (`heartbeat_audio.h`): a 310 ms "lub-dub", scaled by
  `HEARTBEAT_GAIN / HEARTBEAT_DIV`. A beat starts it at the next buffer refill, so it
  is heard 8-16 ms later. A beat that arrives while the clip is still playing is skipped.

To replace the background music, convert a WAV file (needs `numpy` and `scipy`):

```sh
python tools/gen_background.py --from-wav song.wav --start 30 --duration 20
```

This writes `background_audio.h`, resampled to 32 kHz mono, with the last 0.5 s
crossfaded into the start so the loop is seamless. Each second of music takes 64 kB of
flash; the default 20 s uses about 1.25 MB of the XMC4700's 2 MB.

The heartbeat is made from a recording. `--louder` saturates it and removes its deep
bass, which earbuds can't play, so it sounds about 10 dB louder at the same peak level:

```sh
python tools/gen_heartbeat.py --from-wav "ES_Human, Heartbeat - Epidemic Sound - 8297-9347.wav" --louder
```

### LED strip (board A)

| LEDs | Role |
| --- | --- |
| 0-10 | Person A's path (board A's sensor), starting at the strip's DI/CI end |
| 11-18 | Orb |
| 19-29 | Person B's path (board B's sensor, over the link) |

- At startup the whole strip flashes red, green, then blue for 250 ms each as a wiring
  test.
- When a finger is detected, that person's path lights up one LED every 80 ms from the
  outer end toward the orb (blue for A, pink for B). Removing the finger clears it.
- Each beat sends a brighter pulse along the lit path toward the orb, one LED every
  60 ms, with up to 3 pulses per side at once.
- The orb stays off unless both fingers are detected. It breathes white until both BPMs
  are known, then shows a color picked from both BPMs:
  hue = 8 × (BPM<sub>B</sub> − 45) − 5 × (BPM<sub>A</sub> − 45) + 95 degrees.
  For example, A = 70 and B = 80 gives blue-purple, and A = 60 and B = 95 gives yellow.
  The BPMs behind the color update once per second, ignore changes under 4 BPM, and move
  only a quarter of the way to a new reading each time, and the color fades toward its
  target, so the orb drifts rather than jumps. Beats don't flash the orb.

### LCD

The display steps through three screens:

1. **PLACE FINGER** until a finger is detected.
2. **HOLD STILL... / DETECTING BPM** while the beat detector locks on.
3. The heart, the BPM, and a scrolling PPG waveform, with the heart lighting up on
   each beat.

## Project layout

```
main.c                  Frame-tick interrupt, printf -> UART, beat scheduling, task loop
uart_link.c/.h          Board-to-board UART link (USIC0 CH1)
audio.c/.h              Continuous DAC/DMA playback: background music + heartbeat mix
background_audio.h      Background music loop (generated by tools/gen_background.py)
heartbeat_audio.h       Heartbeat sound (generated by tools/gen_heartbeat.py)
led_strip.c/.h          APA102 SPI driver, heart paths, and orb animation
heartbeat_led.c/.h      External/onboard LED PWM and fade
servo.c/.h              SG90 servo PWM and contraction timing
max30102.c/.h           MAX30102 I2C driver, FIFO reading, and beat detection
drv2605.c/.h            DRV2605L haptic driver: plays a click on every beat
ili9488_heartbeat.c/.h  LCD instructions, dashboard, and PPG waveform
tools/                  Python scripts that generate the audio headers
XMC-i2c/                Blocking I2C read/write helpers (EECS373/XMC-i2c, MIT license)
bsps/TARGET_APP_KIT_XMC47_RELAX_V1/
  config/design.modus   Peripheral, pin, and clock configuration
Makefile                ModusToolbox build settings
```

Peripheral and pin setup lives in `design.modus` and in the respective driver
initialization functions; `cybsp_init()` applies the generated configuration at startup.
Edit `design.modus` with the Device Configurator (`make config`).
The generated code in `config/GeneratedSource/` is rebuilt on every build and is not
checked in.

## Settings

| Setting | File | Default | Meaning |
| --- | --- | --- | --- |
| `LOCAL_IS_A` | `main.c` | 1 | 1 on board A (drives the LED strip), 0 on board B |
| `NUM_LEDS` | `led_strip.c` | 30 | LEDs on the strip |
| `ORB_FIRST` / `ORB_LAST` | `led_strip.c` | 11 / 18 | First and last orb LEDs; LEDs below are path A, above are path B |
| `LED_BRIGHTNESS` | `led_strip.c` | 3 | Global APA102 brightness, 0-31 |
| `MUSIC_DIVISOR` | `audio.c` | 96 | Background music is divided by this; higher is quieter |
| `HEARTBEAT_GAIN` / `HEARTBEAT_DIV` | `audio.c` | 3 / 4 | Heartbeat volume is the clip × `GAIN` / `DIV` |
| `SERVO_IN_US` / `SERVO_OUT_US` | `servo.c` | 1200 / 1700 | Servo contraction / rest pulse widths in µs |
| `SERVO_IN_TIME_MS` | `servo.c` | 160 | Servo contraction duration in ms |
| `HEART_LED_PULSE_MS` | `heartbeat_led.c` | 250 | External heartbeat LED fade duration in ms |
| `FINGER_IR_MIN` | `max30102.c` | 30000 | IR level below which no finger is detected |
| `RISE_THRESHOLD` / `FALL_THRESHOLD` | `max30102.c` | 180 / 250 | Pulse rise and fall needed to count a beat |
| `NUM_INTERVALS` | `max30102.c` | 7 | Recent beat intervals averaged for BPM |

## Credits

- I2C helpers: [EECS373/XMC-i2c](https://github.com/EECS373/XMC-i2c) (MIT license, see `XMC-i2c/LICENSE`)
- Board support package and XMCLib: Infineon Technologies (see the BSP's `LICENSE` and `EULA`)
