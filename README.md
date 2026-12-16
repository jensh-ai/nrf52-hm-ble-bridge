# hoymiles-nrf52-probe

Test firmware for the nice!nano (nRF52840): talks directly to a Hoymiles HM
inverter, without an nRF24L01+, and prints the received frames on the USB
console.

The nRF52840 radio sends the nRF24-compatible Enhanced ShockBurst frames
itself. The inverter uses 250 kbit/s, a radio mode the nRF52840 does not
document any more (`RADIO->MODE = 2`, "Nrf_250Kbit", deprecated). Finding out
whether it still works is the point of this probe.

Protocol details (radio addresses, request layout, CRCs, channels) follow
[AhoyDTU](https://github.com/lumapu/ahoy) (`src/hm/Radio.h`, `NrfRadio.h`,
`hmInverter.h`, `utils/crc.cpp`).

## What it does

- every 2 s: sends a `RealTimeRunData_Debug` request (0x15 / 0x0B, 27 bytes)
  to the inverter, cycling the TX channel through 3, 23, 40, 61, 75
- listens 500 ms on the two RX channels AhoyDTU uses for HM inverters
  (TX + 3 and TX + 2 in the channel list), 5 ms per hop
- prints every frame that passes the radio CRC as hex, with channel, RSSI,
  frame number and the result of the inner CRC-8

```
TX ch03: 15 00 00 00 00 81 00 17 65 80 0B 00 ...
RX ch61 -62dBm len27 crc8 ok frame 1 | 95 00 00 00 00 ...
```

The inverter is only on while the modules get light.

## Build

The serial number of the inverter (12 digits on its label) is passed at
build time and never stored in the repository:

```sh
INVERTER_SERIAL=114100000000 scripts/build.sh
```

The result is `build/zephyr/zephyr.uf2`. The script builds in podman with the
same image as esp32cam-audio-photo-logger (`containers/zephyr/Containerfile`,
Zephyr v4.0.0, tag `localhost/esp32cam-logger-zephyr:v4.0.0`), so an existing
image is reused; otherwise it is built on first use.

Without the container, in a Zephyr workspace (`ZEPHYR_BASE` set):

```sh
INVERTER_SERIAL=114100000000 west build -b nice_nano .
```

## Flash

```sh
INVERTER_SERIAL=114100000000 scripts/build.sh flash /dev/ttyACM0
```

Opens the USB port at 1200 baud; the firmware then reboots into the Adafruit
bootloader in UF2 mode and the script copies the image to the `NICENANO`
drive. Manually: double-tap reset and copy `zephyr.uf2` to the drive.

## Console

```sh
picocom /dev/ttyACM0
```

On Android, e.g. the app "Serial USB Terminal".

## If nothing is received

1. Radio address conversion in `nrf24_base()` (byte order, bit reversal
   between nRF24 and nRF52 address registers)
2. The 250 kbit/s mode itself
