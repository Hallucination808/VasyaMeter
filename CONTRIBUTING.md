# Contributing

Thanks for helping test and improve VasyaMeter. Reports from real hardware are
especially valuable because the firmware cannot be fully validated in a
desktop build alone.

## Bug reports and hardware tests

Use the GitHub issue forms when available. Include:

- Firmware version or commit and PlatformIO environment
- Exact ESP32 board and display/keyboard setup
- INA228 module and shunt details
- SDA/SCL pins, power source, and wiring
- Steps to reproduce, expected result, and actual result
- Relevant build or serial output, with secrets and personal information removed
- Whether you compared readings with a trusted reference instrument

For cross-board testing, please say what built without changes and what needed
to be adapted. Testing on ESP32 boards other than Cardputer-Adv is welcome; the
current firmware configuration only targets Cardputer-Adv.

## Building

Install PlatformIO Core or the PlatformIO IDE extension. From the project root:

```sh
pio run -e cardputer-adv
```

For hardware validation, upload with:

```sh
pio run -e cardputer-adv -t upload
```

The versions of the PlatformIO platform and M5Cardputer library are pinned in
`platformio.ini`. PlatformIO installs these dependencies during the first
build.

## Code and pull requests

- Keep changes focused and explain the user-visible behavior.
- Keep all firmware UI text in English and do not add Cyrillic text to screens
  or firmware source strings.
- Include build results and hardware details in the pull request description.
- Update README or CHANGELOG when user-facing behavior changes.
- Do not claim a measurement or safety behavior has been hardware-tested unless
  it was actually tested.
- Contributions are expected to be offered under the project's Unlicense, to
  the extent you have the right to do so.

## Electrical safety

VasyaMeter is an experimental DC measurement project, not a certified
multimeter or protection device. Do not connect it directly to mains. Check the
module, shunt, wiring, and I2C logic levels before applying power. Capacity tests
need an external load, and the firmware cannot disconnect that load.
