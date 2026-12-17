# hoymiles-nrf52-probe

Hoymiles HM inverter to Bluetooth LE bridge on a nice!nano (nRF52840), with
a Web Bluetooth app.

The nRF52840 talks to the inverter directly with its own radio, without an
nRF24L01+: nRF24-compatible Enhanced ShockBurst at 250 kbit/s, a mode the
nRF52840 no longer documents (`RADIO->MODE = 2`) but still supports. The
values are printed on the USB console and offered in a GATT service; the web
app in `web/` shows them on a phone or PC.

Protocol (radio, packets, payload layouts, BLE record): [docs/protocol.md](docs/protocol.md).
It follows [AhoyDTU](https://github.com/lumapu/ahoy).

Supported: HM-300/350/400 (1 input), HM-600/700/800 (2 inputs),
HM-1200/1500 (4 inputs). Tested with a 2-input model. Not supported: HMS/HMT
(868 MHz radio).

## Firmware

- the inverter serial number is set in the web app or on the USB console
  and stored in flash
- polls the inverter every 5 s (every 30 s after 5 failed polls, e.g. at night)
- acknowledges every frame and requests missing frames again
- shares the radio with Bluetooth LE: each exchange runs in a 60 ms time
  slot granted by the Bluetooth link layer
- USB console: every request and every received packet as hex (packets
  the firmware could not use are marked `ignored`), then the decoded values,
  e.g. (invented)

```
TX ch23: 15 12 34 56 78 83 AB CD EF 80 0B 00 6B 21 D5 19 00 00 00 00 00 00 00 00 84 D8 46
RX ch03 -55dBm len27 frame 1 | 95 12 34 56 78 12 34 56 78 01 00 01 01 38 02 00 06 3D 01 31 01 F2 05 EF 00 01 BD
RX ch03 -55dBm len27 frame 2 | 95 12 34 56 78 12 34 56 78 02 E2 40 00 01 D4 C1 03 4D 03 2C 09 0E 13 86 0B 8A 53
RX ch40 -59dBm len23 frame 3 | 95 12 34 56 78 12 34 56 78 83 00 00 00 80 03 E8 FF DD 00 07 E2 60 DA
#42 HM-2ch -55dBm  AC 231.8V 1.28A 295.4W 49.98Hz PF 1.000 Q 0.0var -3.5C evt 7
   DC1 31.2V 5.12A 159.7W  today 845Wh  total 123.456kWh
   DC2 30.5V 4.98A 151.9W  today 812Wh  total 120.001kWh
```

## Web app and firmware on GitHub Pages

A GitHub Action (`.github/workflows/pages.yml`) builds the firmware, runs the
host test and publishes `web/index.html` together with the firmware image
(`firmware/hoymiles-ble.uf2`, `firmware/version.json`) on GitHub Pages. The
page needs Chrome or Edge (Web Bluetooth; not Firefox, not Safari/iOS).

With the page alone you can:

- connect to the bridge and see the values
- set the inverter serial number (stored in the chip's flash)
- update the firmware: start the bootloader over Bluetooth or USB
  (Web Serial, 1200 baud touch), then write the image onto the `NICENANO`
  drive (File System Access API, desktop Chrome/Edge) or download it and
  copy it yourself

## Setup

1. Flash the firmware (see below) and connect with the web app.
2. Enter the 12-digit serial number from the inverter's label and save.
   Changes over Bluetooth are only accepted during the first 5 minutes after
   power-up; press reset on the nice!nano if the time is over. On the USB
   console, `serial 114100000000` works at any time.

The serial number is not part of the firmware, so one image fits every
inverter, and it survives firmware updates.

## Build

```sh
scripts/build.sh            # build/zephyr/zephyr.uf2
scripts/build.sh flash      # build and flash
scripts/build.sh test       # host test of the protocol code
```

The script builds in podman (`containers/zephyr/Containerfile`, Zephyr
v4.0.0 with only the modules the nRF52840 needs, image tag
`localhost/zephyr-nrf52:v4.0.0`). The image is built on first use; podman's
layer cache reuses identical layers from other local builds.

Without the container, in a Zephyr v4.0 workspace (`ZEPHYR_BASE` set):

```sh
west build -b nice_nano .
```

## Flash

`scripts/build.sh flash [/dev/ttyACM0]` opens the USB port at 1200 baud
("1200 baud touch", as the Arduino IDE does); the firmware then writes 0x57
to GPREGRET (plus the double-reset marker for older bootloader versions) and
reboots into the Adafruit bootloader in UF2 mode. The script waits for the
`NICENANO` drive (mounting it with `udisksctl` if no desktop does) and copies
the image with `west flash -r uf2`. `stty -F /dev/ttyACM0 1200` alone starts
the bootloader too. Manually: double-tap reset and copy `zephyr.uf2` to the
drive.

## Console

```sh
picocom /dev/ttyACM0
```

On Android, e.g. the app "Serial USB Terminal". Commands: `serial`,
`serial <12 digits>`, `bootloader`, `help`.

## Web app locally

Web Bluetooth needs a secure context (https or localhost):

```sh
cd web && python3 -m http.server 8000    # then open http://localhost:8000
```
