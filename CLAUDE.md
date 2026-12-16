# CLAUDE.md

Test firmware for the nice!nano (nRF52840) that queries a Hoymiles HM
inverter directly via nRF24-compatible ShockBurst at 250 kbit/s (undocumented
`RADIO->MODE = 2`) and prints the frames on the USB console. See README.md.

## Layout

- `src/main.c` the whole application (raw RADIO registers, no ESB library)
- `boards/nicekeyboards/nice_nano` board definition (same as in
  esp32cam-audio-photo-logger), `boards/nice_nano.overlay` USB console
- `containers/zephyr/Containerfile` identical to esp32cam-audio-photo-logger,
  so both projects share the image `localhost/esp32cam-logger-zephyr:v4.0.0`;
  change it only together with that repository
- `scripts/build.sh` container build and flash script

## Build

```sh
INVERTER_SERIAL=<serial> scripts/build.sh          # build
INVERTER_SERIAL=<serial> scripts/build.sh flash    # 1200 baud touch + UF2 copy
```

The inverter serial number comes only from the environment. Never commit it,
not in code, docs, examples or commit messages.

Builds must stay free of warnings.

## Code conventions

- Comments and identifiers in English
- Indentation with tabs (see `.editorconfig`)
- C, kernel-like style: short functions, early returns
