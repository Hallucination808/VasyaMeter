# VasyaMeter

Open-source INA228 DC power meter firmware for the M5Stack Cardputer-Adv.

[Руководство пользователя на русском языке](MANUAL_RU.md)

## Project status

**Beta - first public version: `v0.1.0-beta.1`.**

All screens and implemented functions have been tested on the M5Stack
Cardputer-Adv reference setup and are reported working. This is a
hardware-dependent project; verify measurements with a trusted meter.

Calibration values are specific to the individual INA228 module, shunt, and
measurement setup. Calibrate each unit against suitable reference instruments;
different units are not expected to use identical calibration values.

Testing on other ESP32 boards is very welcome. Cardputer-Adv is currently the
only configured and tested target. Other boards may need different display,
keyboard, I2C, SD, or PlatformIO settings. Please include the exact board and
changes needed in a test report.

## Features

- **LIVE:** voltage, current, power, energy, charge, and INA228 die temperature.
- **I2C TEST:** scans INA228 addresses, checks device IDs, and provides
  measurement summaries and a raw register view.
- **GRAPH:** plots voltage, current, power, energy, charge, shunt voltage, or
  chip temperature. Timebase, Y range, and target sample rate are configurable
  per signal and saved in NVS.
- **BATTERY:** charge/discharge totals, coulomb-counted SOC estimate, runtime
  estimate, voltage limits, configurable battery profiles, capacity tests, and
  recent test history.
- **MIN/MAX:** tracks the seven INA228 metrics and saves a named CSV summary to
  a microSD card.
- **LOAD ANALYZER:** estimates power statistics, energy, runtime, duty ratio,
  startup peak, voltage sag, and settling time from sampled readings.
- **CALIBRATION:** configurable shunt resistance, voltage/current gain, current
  zero offset, auto-zero check, and factory restore. Calibration is stored in
  NVS.
- **SETTINGS:** refresh rate, temperature units, display brightness, sound, and
  software voltage/current/power warning thresholds. Settings are stored in
  NVS.
- **THERMAL:** currently intended for the INA228 chip temperature. External
  thermistors are not implemented.

The UI is English-only and uses landscape orientation.

## Hardware

### Reference setup

- M5Stack Cardputer-Adv
- INA228 measurement module; the development module reports device address
  `0x40` and uses an R002 (2 mOhm) shunt
- HY2.0-4P Grove I2C connection
- Optional microSD card for MIN/MAX CSV export

### Grove I2C wiring

| Signal | Cardputer-Adv Grove pin |
| --- | --- |
| SDA | G1 / GPIO1 |
| SCL | G2 / GPIO2 |
| Power | Grove supply |
| Ground | GND |

The firmware explicitly configures SDA=GPIO1 and SCL=GPIO2. Check the INA228
module's pull-up voltage before connecting it: the Grove power wire may be 5 V,
but ESP32 I/O is not 5 V tolerant.

The optional SD interface uses the pins configured in the firmware:
SCK=GPIO40, MISO=GPIO39, MOSI=GPIO14, CS=GPIO12.

### Electrical and measurement safety

- This is a **DC power monitor**, not a general-purpose multimeter. Do not
  connect it directly to mains or mains-derived circuits.
- The INA228 supports bus-voltage measurements up to 85 V, but that is not a
  safety rating for the breakout board, wiring, Grove connector, or user.
- The R002 shunt and ADC provide a nominal 20.48 A measurement span. This is
  not a verified continuous-current rating. Confirm the module's shunt and PCB
  thermal limits before measuring high current.
- Use appropriate fusing, wiring, isolation, and a current-limited test source.
  Never connect or disconnect a live high-current circuit.
- Battery capacity tests require an external load. The firmware can report a
  cutoff condition but cannot disconnect the load.
- Software alerts only indicate configured threshold crossings. They do not
  operate a relay/MOSFET and are not a safety protection system.

## Build and upload

### Requirements

- PlatformIO Core or the PlatformIO IDE extension for Visual Studio Code
- Internet access on the first build so PlatformIO can install the pinned
  platform and library dependencies

The tested project dependencies are pinned in [platformio.ini](platformio.ini):

- Espressif32 PlatformIO platform `7.0.1`
- M5Stack `M5Cardputer` library `1.1.1`
- Arduino framework-provided `Preferences`, `SD`, and `SPI` libraries

No separate `requirements.txt` or manual library installation is needed.

### Project files

- `src/main.cpp` - firmware and user interface
- `src/mainScreenJpg.h` - embedded dashboard background
- `mainScreen.jpg` - original source image for the embedded background
- `platformio.ini` - board, framework, and pinned library configuration

The firmware uses the embedded header at build time. Replacing `mainScreen.jpg`
alone does not update the image shown on the device; update
`src/mainScreenJpg.h` as well.

### Commands

Run these commands from the project directory:

```powershell
pio run -e cardputer-adv
pio run -e cardputer-adv -t upload
pio device monitor -e cardputer-adv
```

The firmware image is generated at:

```text
.pio/build/cardputer-adv/firmware.bin
```

GitHub Actions also builds the `cardputer-adv` environment for pushes and pull
requests. A passing build verifies compilation only, not hardware behavior or
measurement accuracy.

If PlatformIO is not installed, install PlatformIO Core with Python:

```powershell
python -m pip install --upgrade platformio
```

### Other ESP32 boards

The `cardputer-adv` environment currently selects the Cardputer-Adv setup.
Testing a port on another ESP32 board is encouraged, but may require board
configuration and hardware-specific changes. Share the board name, wiring,
build result, and which screens you tested when reporting compatibility.

## Controls

- Dashboard: `,` / `/` move through the bottom icon carousel; Enter opens a page.
- `;` / `.` move through lists or switch between applicable pages.
- Backspace returns to the dashboard.
- I2C TEST: `R` rescans; `D` reads DIAG_ALRT. Reading DIAG_ALRT acknowledges
  and clears latched alert flags on the INA228.
- GRAPH: `;` / `.` select a signal; Enter opens graph settings; `,` / `/`
  change the selected setting.
- BATTERY: Enter opens the profile; `T` starts/stops a capacity test; `R`
  resets session totals; `H` opens battery test history. Leaving is blocked
  while a capacity test is active.
- MIN/MAX: `R` resets extrema; `F` opens the CSV filename field.
- LOAD ANALYZER: Enter starts/stops; `R` resets; `;` / `.` switch summary and
  startup analysis. While stopped, `,` / `/` change the idle-current threshold.
  Start the session before switching on the load to capture startup behavior.
- CALIBRATION: `;` / `.` select an item; Enter edits a value or runs an action.
  Shunt resistance is entered in mOhm, gain as a multiplier, and current offset
  in mA. Auto-zero requires the load to be disconnected and refuses to run if
  current exceeds 0.1 A.
- SETTINGS: `;` / `.` select an item; `,` / `/` change refresh, temperature
  units, brightness, and sound. Enter edits alert thresholds; setting a
  threshold to zero disables that alert.

Graph settings, battery profile/session/history, calibration, and general
settings are stored in ESP32 NVS and survive restart.

## Measurement notes and known limitations

- INA228 conversion timing and I2C traffic affect actual sample timing. GRAPH
  rates are targets, not guaranteed rates; the display redraw is limited to
  10 frames per second.
- Dashboard and I2C TEST register refresh can be set to 0.25, 0.5, 1, or 2
  seconds. GRAPH, BATTERY, MIN/MAX, and LOAD ANALYZER use their own sampling
  schedules.
- The I2C TEST raw-register view is not software-corrected. Its engineering
  summary uses the configured shunt resistance but does not apply software
  gain or current-zero corrections.
- Current-zero correction applies to instantaneous current and software
  integrations. It cannot retroactively correct INA228 hardware-accumulated
  energy or charge.
- Battery SOC is coulomb-counted from the user-entered starting SOC and rated
  capacity; it is not inferred from a chemistry-specific voltage curve.
- Changing calibration can make existing BATTERY session totals inconsistent
  with later readings. Reset the battery session after changing calibration if
  you need one consistent calibration basis.
- The INA228 shunt cannot measure a battery's internal self-discharge.
- Hardware INA228 ALERT configuration, automatic load shutdown, continuous
  measurement logging, and external thermistors are not implemented.

## Reporting bugs and testing

Please use the GitHub issue forms to report reproducible bugs or hardware test
results. Include:

- Firmware version or commit, PlatformIO environment, and exact ESP32 board
- INA228 module/shunt details and SDA/SCL wiring
- What you expected, what happened, and steps to reproduce
- Relevant build or serial output, with secrets and personal data removed
- Whether the result was measured against a trusted reference instrument

Testing on boards beyond the Cardputer-Adv is particularly welcome. See
[CONTRIBUTING.md](CONTRIBUTING.md) and [HARDWARE_TESTING.md](HARDWARE_TESTING.md).

## License

The project source and included project assets are released under the
[Unlicense](LICENSE), placing them in the public domain to the extent permitted
by law. You may use, modify, and redistribute them without attribution or
permission. Third-party dependencies remain subject to their own licenses.

## References

- [M5Stack Cardputer-Adv documentation](https://docs.m5stack.com/en/core/Cardputer-Adv)
- [M5Cardputer Arduino setup guide](https://docs.m5stack.com/en/arduino/m5cardputer/program)
- [Texas Instruments INA228 datasheet](https://www.ti.com/lit/ds/symlink/ina228.pdf)
- [INA228 breakout-board notes](https://github.com/TobiasPSP/doneland_sources/blob/ce141372f6ac61f276ccdee238253865dca90b2a/Components/Power/Measuring%20Current/Via%20Shunt/INA228/README.md)
