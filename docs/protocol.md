# Protocol

How the firmware talks to a Hoymiles HM inverter over the air, and how it
offers the values over Bluetooth LE.

The inverter protocol was reverse engineered by the community in the
mikrocontroller.net thread
[Wechselrichter Hoymiles HM-xxxx 2,4 GhZ Nordic Protokoll?](https://www.mikrocontroller.net/topic/525778)
and implemented in [AhoyDTU](https://github.com/lumapu/ahoy); this document
summarises what this firmware uses of it (reference: AhoyDTU's
`src/hm/Radio.h`, `NrfRadio.h`, `hmDefines.h`, `utils/crc.cpp` and its
[protocol description](https://github.com/lumapu/ahoy/blob/main/doc/hoymiles-format-description.md)).
New here are the nRF52840 radio settings (section 1), the observations on
timing and channels (section 5), the radio sharing with Bluetooth
(section 7) and the Bluetooth interface (section 8). Verified with an HM-2ch
inverter (HM-600/700/800 class). All serial numbers and values in this
document are invented examples. Not affiliated with Hoymiles.

## 1. Air interface

HM inverters (HM-300 … HM-1500, not the newer HMS/HMT) use a Nordic nRF24
compatible radio:

| Parameter | Value |
|---|---|
| Band | 2.4 GHz, channels 3, 23, 40, 61, 75 (2403 … 2475 MHz) |
| Data rate | 250 kbit/s, GFSK |
| Packet format | Enhanced ShockBurst with dynamic payload length |
| Address | 5 bytes |
| CRC | 16 bit, CRC-CCITT (poly 0x1021, init 0xFFFF), over address, control field and payload |
| Payload | up to 32 bytes |
| Acknowledgement | each packet requests an ESB ACK |

On air (nRF24 view, every field MSBit first):

```
preamble (1) | address (5) | PCF (9 bit) | payload (0..32) | CRC (2)
PCF = payload length (6 bit) | PID (2 bit) | NO_ACK (1 bit)
```

### nRF52840 radio settings

The nRF52840 can send and receive this format itself, without an nRF24L01+.
The 250 kbit/s mode is not documented any more for the nRF52840 but works:

| Register | Setting |
|---|---|
| `MODE` | `2` (former `Nrf_250Kbit`) |
| `PCNF0` | `LFLEN` 6, `S0LEN` 0, `S1LEN` 3 (PID and NO_ACK) |
| `PCNF1` | `MAXLEN` 32, `BALEN` 4, big endian, no whitening |
| `CRCCNF` | 2 bytes, address included; `CRCINIT` 0xFFFF, `CRCPOLY` 0x11021 |
| `FREQUENCY` | channel number (2400 MHz + n) |

In RAM a packet is `[length][S1][payload]`, `S1 = PID << 1 | NO_ACK`.

The nRF52 sends the base address LSByte first and each address byte LSBit
first, followed by the prefix; the nRF24 sends the whole address MSByte
first, MSBit first. For a 5-byte nRF24 address register value
`r[0..4]` (LSByte first) this gives:

```
PREFIXn = bitrev(r[0])
BASEn   = bitrev(r[4]) | bitrev(r[3]) << 8 | bitrev(r[2]) << 16 | bitrev(r[1]) << 24
```

## 2. Addresses and IDs

The serial number on the inverter label (12 digits, e.g. `114112345678`) is
read as a hexadecimal number. Its lower 32 bits are the inverter ID used in
the packets:

```
serial 1141 1234 5678  ->  ID 12 34 56 78
```

The DTU (the polling side, here the nice!nano) has its own 4-byte ID; AhoyDTU
uses `0x8xxxxxxx`. This firmware uses `83` followed by three bytes of the
chip's device ID, so it does not collide with other DTUs.

Radio address of a device = nRF24 register value `{ 0x01, ID[0], ID[1],
ID[2], ID[3] }`, i.e. on air `ID[3] ID[2] ID[1] ID[0] 01`.

Requests go to the inverter's address, responses come back to the DTU's
address.

## 3. Checksums

| Name | Parameters | Check value ("123456789") |
|---|---|---|
| CRC-8 | poly 0x01, init 0x00, no reflection, no final XOR | 0x31 |
| CRC-16 | CRC-16/MODBUS: poly 0x8005 reflected (0xA001), init 0xFFFF | 0x4B37 |

The CRC-16 is stored big endian.

## 4. Request

`RealTimeRunData_Debug` (live values), 27 bytes:

| Offset | Bytes | Content |
|---|---|---|
| 0 | 1 | `0x15` request type |
| 1 | 4 | inverter ID |
| 5 | 4 | DTU ID |
| 9 | 1 | `0x80` (all frames) |
| 10 | 1 | `0x0B` command `RealTimeRunData_Debug` |
| 11 | 1 | `0x00` |
| 12 | 4 | Unix time, big endian |
| 16 | 8 | `0x00` |
| 24 | 2 | CRC-16 over bytes 10 … 23 |
| 26 | 1 | CRC-8 over bytes 0 … 25 |

Example (inverter `114112345678`, DTU ID `83 AB CD EF`, time `0x6B21D519`):

```
15 12 34 56 78 83 AB CD EF 80 0B 00 6B 21 D5 19 00 00 00 00 00 00 00 00 84 D8 46
```

## 5. Response

The inverter answers with several frames (packets) of type `0x95`:

| Offset | Bytes | Content |
|---|---|---|
| 0 | 1 | `0x95` (request type `0x15` with bit 7 set) |
| 1 | 4 | inverter ID |
| 5 | 4 | inverter ID (again) |
| 9 | 1 | frame number 1 … n; bit 7 set on the last frame |
| 10 | 1 … 16 | data |
| last | 1 | CRC-8 over all preceding bytes |

The data of all frames in order of their numbers forms the payload. Its last
two bytes are the CRC-16 over the rest. An HM-2ch response has 42 bytes of
values plus CRC-16, sent as 16 + 16 + 12 bytes.

Example (invented values, decoded in section 6):

```
frame 1: 95 12 34 56 78 12 34 56 78 01 00 01 01 38 02 00 06 3D 01 31 01 F2 05 EF 00 01 BD
frame 2: 95 12 34 56 78 12 34 56 78 02 E2 40 00 01 D4 C1 03 4D 03 2C 09 0E 13 86 0B 8A 53
frame 3: 95 12 34 56 78 12 34 56 78 83 00 00 00 80 03 E8 FF DD 00 07 E2 60 DA
```

### Timing and channels

- The response starts about 20 ms after the request.
- Each frame is sent with ESB ACK request. Without ACK the inverter repeats
  the frame every 2 … 3 ms, 10 … 16 times, then goes on with the next frame.
  With ACK it moves on at once.
- The frames do not always come on the channel the request was sent on, and
  not all frames of one response on the same channel. The firmware hops over
  all five channels (4 ms each) and stays on a channel as long as it
  delivers.
- A request on one channel may stay unanswered while the next one works, so
  the firmware moves to the next TX channel after a failed attempt.

### ACK

An ESB acknowledgement is an empty packet (length 0) with the PID of the
received packet, sent to the address the packet was received on (the DTU
address), within the sender's retransmit delay (several 100 µs at
250 kbit/s).

### Requesting a missing frame

```
15 | inverter ID | DTU ID | 0x80 + frame number | CRC-8
```

11 bytes, no CRC-16. Example for frame 2:

```
15 12 34 56 78 83 AB CD EF 82 95
```

## 6. Payload layout

All values big endian, unsigned unless noted. The payload length tells the
model.

### HM-2ch (42 bytes): HM-600, HM-700, HM-800

| Offset | Bytes | Value | Unit | Example raw → value |
|---|---|---|---|---|
| 0 | 2 | ? (always `00 01` so far) | | |
| 2 | 2 | DC1 voltage | 0.1 V | `01 38` → 31.2 V |
| 4 | 2 | DC1 current | 0.01 A | `02 00` → 5.12 A |
| 6 | 2 | DC1 power | 0.1 W | `06 3D` → 159.7 W |
| 8 | 2 | DC2 voltage | 0.1 V | `01 31` → 30.5 V |
| 10 | 2 | DC2 current | 0.01 A | `01 F2` → 4.98 A |
| 12 | 2 | DC2 power | 0.1 W | `05 EF` → 151.9 W |
| 14 | 4 | DC1 energy total | Wh | `00 01 E2 40` → 123.456 kWh |
| 18 | 4 | DC2 energy total | Wh | `00 01 D4 C1` → 120.001 kWh |
| 22 | 2 | DC1 energy today | Wh | `03 4D` → 845 Wh |
| 24 | 2 | DC2 energy today | Wh | `03 2C` → 812 Wh |
| 26 | 2 | AC voltage | 0.1 V | `09 0E` → 231.8 V |
| 28 | 2 | AC frequency | 0.01 Hz | `13 86` → 49.98 Hz |
| 30 | 2 | AC power | 0.1 W | `0B 8A` → 295.4 W |
| 32 | 2 | reactive power, signed | 0.1 var | `00 00` → 0.0 var |
| 34 | 2 | AC current | 0.01 A | `00 80` → 1.28 A |
| 36 | 2 | power factor, signed | 0.001 | `03 E8` → 1.000 |
| 38 | 2 | temperature, signed | 0.1 °C | `FF DD` → −3.5 °C |
| 40 | 2 | event counter | | `00 07` → 7 |
| 42 | 2 | CRC-16 | | `E2 60` |

### HM-1ch (30 bytes): HM-300, HM-350, HM-400

| Offset | Value |
|---|---|
| 2 / 4 / 6 | DC voltage / current / power |
| 8 (4 bytes) | DC energy total |
| 12 | DC energy today |
| 14 / 16 / 18 | AC voltage / frequency / power |
| 20 / 22 / 24 | reactive power / AC current / power factor |
| 26 / 28 | temperature / event counter |

### HM-4ch (62 bytes): HM-1200, HM-1500

Two inputs each share one MPPT and therefore one voltage.

| Offset | Value |
|---|---|
| 2 | DC1 and DC2 voltage |
| 4 / 6 | DC1 / DC2 current |
| 8 / 10 | DC1 / DC2 power |
| 12 / 16 (4 bytes each) | DC1 / DC2 energy total |
| 20 / 22 | DC1 / DC2 energy today |
| 24 | DC3 and DC4 voltage |
| 26 / 28 | DC3 / DC4 current |
| 30 / 32 | DC3 / DC4 power |
| 34 / 38 (4 bytes each) | DC3 / DC4 energy total |
| 42 / 44 | DC3 / DC4 energy today |
| 46 / 48 / 50 | AC voltage / frequency / power |
| 52 / 54 / 56 | reactive power / AC current / power factor |
| 58 / 60 | temperature / event counter |

Scaling as for HM-2ch.

## 7. Sharing the radio with Bluetooth LE

The nRF52840 has one radio, and Zephyr's Bluetooth link layer owns it. The
firmware borrows it in one of two ways:

- **No client connected:** advertising is stopped for the exchange (about
  50 ms), the radio is used directly, then advertising starts again.
- **Client connected:** the exchange runs in a 60 ms time slot granted by
  the link layer's ticker, the mechanism the nRF flash driver uses to write
  flash while Bluetooth runs (`nrf_flash_sync_exe()`). The console marks
  such requests with `(slot)`.

In both cases the firmware sends the request, receives and acknowledges
frames and resets the radio afterwards. A poll uses up to four exchanges (a
missing frame is requested again in the next one). Every wait for the radio
is bounded, so a radio that does not respond cannot hang the firmware.

To leave room for the slots the device asks for a connection interval of
100 … 200 ms and advertises every 0.5 s.

## 8. Bluetooth LE interface

Device name `HM-BLE Bridge`, advertising the service UUID.

| | UUID |
|---|---|
| Service | `cdc20001-500c-4445-9023-0b9e91358410` |
| Data characteristic (read, notify) | `cdc20002-500c-4445-9023-0b9e91358410` |
| Config characteristic (read, write) | `cdc20003-500c-4445-9023-0b9e91358410` |
| Control point (write) | `cdc20004-500c-4445-9023-0b9e91358410` |
| Console log (notify) | `cdc20005-500c-4445-9023-0b9e91358410` |

After each poll the device notifies the 4-byte sequence number (little
endian). The client then reads the characteristic, which returns the record
below (a long read, so it works with any ATT MTU).

Record, version 1, little endian:

| Offset | Bytes | Content |
|---|---|---|
| 0 | 1 | version (1) |
| 1 | 1 | number of DC inputs n (0 = no data yet) |
| 2 | 1 | state: 0 no data, 1 ok, 2 stale (last poll failed, values older), 3 no serial number configured |
| 3 | 1 | RSSI of the last frame, dBm, signed |
| 4 | 4 | sequence number, counts every poll |
| 8 | 4 | device uptime at measurement, s |
| 12 | 4 | age of the values at read time, s |
| 16 | 2 | AC voltage, 0.1 V |
| 18 | 2 | AC current, 0.01 A |
| 20 | 2 | AC power, 0.1 W |
| 22 | 2 | reactive power, 0.1 var, signed |
| 24 | 2 | frequency, 0.01 Hz |
| 26 | 2 | power factor, 0.001, signed |
| 28 | 2 | temperature, 0.1 °C, signed |
| 30 | 2 | event counter |
| 32 + 12·i | 2 | DC voltage, 0.1 V |
| +2 | 2 | DC current, 0.01 A |
| +4 | 2 | DC power, 0.1 W |
| +6 | 2 | DC energy today, Wh |
| +8 | 4 | DC energy total, Wh |

Without data the record ends after byte 15.

### Configuration

Read: 32 bytes

| Offset | Bytes | Content |
|---|---|---|
| 0 | 1 | version (1) |
| 1 | 1 | flags: bit 0 serial number set, bit 1 serial number may be written |
| 2 | 2 | seconds left in which writes are accepted, little endian |
| 4 | 12 | inverter serial number, ASCII digits (zeros if not set) |
| 16 | 16 | firmware version (`git describe`), ASCII, zero padded |

Write: the serial number as 12 ASCII digits. Accepted are serial numbers of
HM inverters (prefix `1121`, `1141`, `1161`); other values are refused with
ATT error 0x13 (value not allowed). The firmware stores the number in flash
(Zephyr settings on the storage partition, which a firmware update does not
touch) and uses it from the next poll on.

### Control point

Write one byte: `0x01` reboots into the UF2 bootloader (the `NICENANO`
drive appears).

### Console log

Notifications with the USB console output as UTF-8 text, in chunks of up to
ATT MTU − 3 bytes (the firmware supports an MTU of 247). Subscribing first
delivers what is still in the 4 KB ring buffer, then new output as it comes.

### Write window

There is no pairing (the build has no crypto library for it). Instead,
changing a stored serial number and the control point are only accepted
during the first 5 minutes after power-up or reset; later they fail with ATT
error 0x03 (write not permitted). Pressing reset is the proof of physical
access. As long as no serial number is stored, the first one can be written
at any time, so the initial setup needs no reset.

## 9. USB console

The USB CDC ACM port prints every request and received packet as hex and the
decoded values. Commands:

| Command | Effect |
|---|---|
| `serial` | show the inverter serial number |
| `serial 114100000000` | set and store the serial number (no time limit) |
| `bootloader` | reboot into the UF2 bootloader |
| `help` | list the commands |

Opening the port at 1200 baud also reboots into the UF2 bootloader.
