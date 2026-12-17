# CLAUDE.md

HM-BLE Bridge: Hoymiles HM inverter to Bluetooth LE bridge for the nice!nano (nRF52840)
plus a Web Bluetooth app. The nRF52840 radio talks nRF24-compatible
ShockBurst at 250 kbit/s (undocumented `RADIO->MODE = 2`) directly to the
inverter. Protocol and BLE record: `docs/protocol.md`; keep it in sync with
`src/hm_proto.c`, `src/ble.c` and `web/index.html`.

## Layout

- `src/hm_proto.[ch]` packets, CRCs, frame assembly, decoding (portable C,
  also built by the host test)
- `src/hm_radio.[ch]` raw RADIO access inside link layer time slots
  (`nrf_flash_sync_exe()`, runs in interrupt context: no printing, no blocking)
- `src/ble.[ch]` GATT service (data, config, control point),
  `src/main.c` polling loop and console output
- `src/hmcfg.[ch]` serial number in flash (settings/NVS); BLE and console
  only make a change pending, the polling thread saves it between radio
  slots (flash writes and radio slots share the link layer mechanism)
- `src/blelog.[ch]` printk hook keeping the console output in a ring
  buffer for the BLE console log characteristic
- `src/console.[ch]` USB console commands, `src/bootloader.[ch]` reboot into
  the UF2 bootloader (1200 baud touch, BLE, console)
- `.github/workflows/pages.yml` CI: host test, firmware build, GitHub Pages
  with web app and `firmware/hm-ble-bridge.uf2`
- `web/index.html` Web Bluetooth app, single file, no dependencies
- `tests/test_proto.c` host test with the invented example from the docs
- `boards/nicekeyboards/nice_nano` board definition,
  `boards/nice_nano.overlay` USB console
- `containers/zephyr/Containerfile` build image
  `localhost/zephyr-nrf52:v4.0.0`; keep it unchanged so that identical
  layers from other local builds are reused. The image has only the
  hal_nordic and cmsis modules (no tinycrypt, no mbedtls).
- Docs and code must not refer to other (private) repositories.
- `THIRD_PARTY_NOTICES.md` licenses of code in the firmware image; update it
  when modules or libraries change. Credits for the protocol work are in
  README.md; keep them when editing.
- Independent project, not affiliated with Hoymiles: no Hoymiles logos, no
  product names that suggest an official product, and no commands that
  change the inverter's behaviour (read only).
- `scripts/build.sh` container build, flash and test script

## Build

```sh
scripts/build.sh          # build
scripts/build.sh flash    # 1200 baud touch + UF2 copy
scripts/build.sh test     # host test
```

The inverter serial number is configured at run time (web app or console)
and stored in flash. Never commit a real serial number or data from a real
installation, not in code, docs, examples, tests or commit messages;
examples use invented values.

Builds must stay free of warnings.

## Code conventions

- Comments and identifiers in English
- Indentation with tabs (see `.editorconfig`)
- C, kernel-like style: short functions, early returns
