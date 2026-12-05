# Hardware testing checklist

This is a beta firmware. Start with a low-voltage, current-limited DC source
and a non-critical load. Compare readings against a trusted instrument. Do not
connect the project directly to mains.

## Before power-up

- Identify the INA228 breakout, shunt marking, current path, and board ratings.
- Verify SDA/SCL pull-ups are safe for the ESP32's 3.3 V I/O.
- Confirm Grove wiring: SDA=G1/GPIO1, SCL=G2/GPIO2, plus correct power and GND.
- Keep current below the verified continuous limit of the breakout and shunt.
- Use a fuse and suitable wiring for the test source and load.

## Basic Cardputer-Adv test

- Build and upload with `pio run -e cardputer-adv` and
  `pio run -e cardputer-adv -t upload`.
- Confirm I2C TEST finds the expected INA228 address and device IDs.
- Check voltage/current readings against a reference at low, safe levels.
- Open each menu page and check that landscape layout, text, and keyboard
  navigation remain usable.
- Change GRAPH and SETTINGS values, restart, and confirm NVS persistence.
- If an SD card is available, save a MIN/MAX CSV and inspect the file.
- Test auto-zero only with the load disconnected; it should reject measured
  current above 0.1 A.
- Verify software alert indicators and sound using low-risk thresholds.

## Battery and load tests

- Configure the correct chemistry/profile, cell count, capacity, voltage limits,
  and current polarity before relying on SOC or ETA.
- Confirm current polarity with a known charge/discharge direction.
- For capacity tests, use a suitable external load and supervise the test.
  The firmware cannot switch off the load at cutoff.
- Do not use the software alert thresholds as a substitute for electrical
  protection or a hardware disconnect.

## Testing another ESP32 board

Cross-board testing is encouraged. Record:

- Exact board, MCU, display, and keyboard
- PlatformIO environment and any changes needed to build/upload
- SDA/SCL and SD pin assignments, if applicable
- Screens and features tested
- Build/serial output and readings compared with a reference

An alternate board may need a different M5Unified board selection, display
driver, input handling, I2C pin setup, or SD configuration. A successful build
alone does not verify measurement accuracy or electrical safety.
