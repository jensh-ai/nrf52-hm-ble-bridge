# CLAUDE.md

Hoymiles HM inverter to Bluetooth LE bridge for the nice!nano (nRF52840)
plus a Web Bluetooth app. The nRF52840 radio talks nRF24-compatible
ShockBurst at 250 kbit/s (undocumented `RADIO->MODE = 2`) directly to the
inverter. Protocol and BLE record: `docs/protocol.md`; keep it in sync with
`src/hm_proto.c`, `src/ble.c` and `web/index.html`.

## Layout

- `src/hm_proto.[ch]` packets, CRCs, frame assembly, decoding (portable C,
  also built by the host test)
- `src/hm_radio.[ch]` raw RADIO access inside link layer time slots
  (`nrf_flash_sync_exe()`, runs in interrupt context: no printing, no blocking)
- `src/ble.[ch]` GATT service, `src/main.c` polling loop and console output
- `web/index.html` Web Bluetooth app, single file, no dependencies
- `tests/test_proto.c` host test with the invented example from the docs
- `boards/nicekeyboards/nice_nano` board definition (same as in
  esp32cam-audio-photo-logger), `boards/nice_nano.overlay` USB console
- `containers/zephyr/Containerfile` identical to esp32cam-audio-photo-logger,
  so both projects share the image `localhost/esp32cam-logger-zephyr:v4.0.0`;
  change it only together with that repository. The image has only the
  hal_nordic and cmsis modules (no tinycrypt, no mbedtls).
- `scripts/build.sh` container build, flash and test script

## Build

```sh
INVERTER_SERIAL=<serial> scripts/build.sh          # build
INVERTER_SERIAL=<serial> scripts/build.sh flash    # 1200 baud touch + UF2 copy
scripts/build.sh test                              # host test
```

The inverter serial number comes only from the environment. Never commit it
or data from a real installation, not in code, docs, examples, tests or
commit messages; examples use invented values.

Builds must stay free of warnings.

## Code conventions

- Comments and identifiers in English
- Indentation with tabs (see `.editorconfig`)
- C, kernel-like style: short functions, early returns
