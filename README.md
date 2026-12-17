# CAN Bluetooth Wi-Fi Module

An evaluation kit for developers: an ESP32-C3 board with Wi-Fi, Bluetooth LE and a CAN transceiver that runs from a
12 V vehicle supply. Sold by [EmbeddedEra](https://embeddedera.com) with a printed case and a 30 cm harness.

![CAN BLE Module in its case, with the 30 cm harness](can-ble-module.png)

- **[Schematic, rev A (PDF)](CAN_BLE_Module-schematic-revA.pdf)**
- **[PCB 3D model, rev A (STEP)](CAN_BLE_Module-PCB-revA.step)**: the assembled board, 20 × 40 mm, with components
- **[Case 3D model (STEP)](CAN_BLE_Module-case.step)**: the two-part printed case (lid and strain-relief tray)

The two STEP files use different origins: in the case model the board's lower-left corner sits at (0, 0, 0); in the PCB
model it sits at (100, −140, 0) mm. Move the PCB by (−100, +140, 0) to seat it in the case.

## Specifications

| | |
|---|---|
| Processor | Espressif ESP32-C3-MINI-1 (RISC-V, 160 MHz, 4 MB flash) |
| Wireless | Wi-Fi 2.4 GHz and Bluetooth LE |
| CAN | Classic CAN 2.0A/B, 11- and 29-bit IDs, up to 1 Mbit/s (no CAN FD); SN65HVD230 transceiver |
| Receive-only mode | Transceiver standby pin on the MCU |
| Termination | None built in: a tap for a bus that is already terminated |
| Power | 12 V vehicle systems (500 mA resettable fuse, 18 V TVS) or 5 V USB-C. Not for 24 V systems |
| USB | USB-C to the ESP32-C3 native USB serial/JTAG: flashing, serial monitor, power |
| On board | LED, buzzer, user button, BOOT and RESET buttons |
| Size | Board 20 × 40 mm |

## Bus connector J101 and harness

JST GH 4-pin, 1.25 mm, locking.

| Pin | Signal | Harness wire |
|---|---|---|
| 1 | +12 V | Red |
| 2 | CANH | Yellow |
| 3 | CANL | Green |
| 4 | GND | Black |

Connect the red lead to a fused circuit, ideally a low-current fuse (1–5 A, for example an add-a-fuse tap), never
straight to the battery: the 28 AWG harness wire is protected only by the circuit you tap.

## Out of the box

Each module ships with a listen-only sniffer installed. It finds the bus bitrate by itself and never transmits.

- **Wi-Fi:** join the open network `CAN-BLE-xxxx`, open http://192.168.4.1 for a live table of every CAN ID.
  Anyone in range can read that page; load your own code to change it.
- **USB-C:** serial lines in candump format.
- **Bluetooth LE:** `CAN-BLE-xxxx`, Nordic UART service, the same lines.

## Program it

[`firmware/sniffer`](firmware/sniffer) is the firmware every board ships with: one 256-line `main.cpp`, a good
starting point. To build it and flash it back: `cd firmware/sniffer && pio run -t upload`.

Use a USB-C data cable with Arduino-ESP32 or PlatformIO (PlatformIO board `esp32-c3-devkitm-1`, with USB CDC on boot enabled). If an upload will not
connect, hold BOOT, tap RESET and upload again.

Listening is safe; sending is on you. Code that transmits, or even acknowledges frames, makes the board a full
node on the bus. Try every sending sketch on a bench bus first (two nodes, 120 Ω at each end) and never transmit
while driving. Not for safety-critical use.

## FCC

For evaluation only; not FCC approved for resale. Contains FCC ID: 2AC7Z-ESPC3MINI1.

FCC NOTICE: This kit is designed to allow: (1) Product developers to evaluate electronic components, circuitry, or
software associated with the kit to determine whether to incorporate such items in a finished product and (2)
Software developers to write software applications for use with the end product. This kit is not a finished product
and when assembled may not be resold or otherwise marketed unless all required FCC equipment authorizations are
first obtained. Operation is subject to the condition that this product not cause harmful interference to licensed
radio stations and that this product accept harmful interference. Unless the assembled kit is designed to operate
under part 15, part 18 or part 95 of this chapter, the operator of the kit must operate under the authority of an
FCC license holder or must secure an experimental authorization under part 5 of this chapter.

## Licence

Documentation, schematic, 3D models and pictures: [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), © 2026 EmbeddedEra LLC.
Firmware in `firmware/`: [MIT](LICENSE), © 2026 EmbeddedEra LLC.
