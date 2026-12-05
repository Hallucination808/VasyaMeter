# Changelog

This is a chronological summary of development milestones, reconstructed from
the project history rather than a sequence of historical Git commits. Exact
dates for the earlier development milestones are not available.

## [0.1.0-beta.1] - 2026-12-05

### Project foundation and diagnostics

- Created the PlatformIO firmware project for M5Stack Cardputer-Adv.
- Added INA228 I2C discovery, device-ID verification, live register readings,
  and a raw register diagnostic view.
- Confirmed the reference Grove wiring as SDA=G1/GPIO1 and SCL=G2/GPIO2.
- Set the LCD to landscape orientation and kept firmware/UI strings in English.

### Measurement screens

- Added the LIVE dashboard and bottom icon carousel.
- Added the user-provided dashboard background as an embedded JPEG asset.
- Added GRAPH for seven INA228 metrics, per-signal timebase/Y-range/target-rate
  configuration, and NVS persistence of graph settings.
- Added BATTERY profiles, voltage limits, charge/discharge integration, SOC and
  runtime estimates, capacity testing, and persistent test history.
- Added MIN/MAX tracking and named CSV export to microSD.
- Added LOAD ANALYZER summary and startup analysis.
- Removed the standalone HISTORY menu page; battery capacity-test history
  remains available inside BATTERY.

### Calibration and device settings

- Added persistent shunt-resistance, voltage-gain, current-gain, and
  current-zero calibration controls, including guarded auto-zero and factory
  restore.
- Added persistent refresh, temperature-unit, brightness, sound, and software
  alert-threshold settings.
- Prepared public-facing setup/safety documentation and GitHub issue/PR
  templates, plus a build workflow for GitHub Actions.

### Known limitations

- All screens and implemented functions have been tested on the Cardputer-Adv
  reference setup and are reported working.
- The configured and built target is Cardputer-Adv; other ESP32 boards have
  not been validated yet.
- Calibration values are specific to each INA228 module, shunt, and measurement
  setup; each unit needs calibration against suitable reference instruments.
- Continuous measurement logging, external thermistors, INA228 hardware ALERT
  configuration, and automatic load shutdown are not implemented.
