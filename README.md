# esphome-updi-flasher

ESPHome external component that turns an ESP32 into a **wireless UPDI programmer**
for **tinyAVR 0/1/2-series** chips (ATtiny202 ... ATtiny3227). The connected chip is
detected automatically from its signature.
Open a web page on the ESP32, upload a `.hex`, and it erases, writes, verifies and
resets the ATtiny. No PC involved except for building the hex.

> [!NOTE]
> **Tested:** ESP32-S3 as the programmer, flashing an ATtiny1616 (1-series) and an ATtiny202 (0-series).
> The UPDI implementation follows the protocol logic of pyupdi and pymcuprog.
> Issues and PRs are welcome!

## Usage

`web_server` is required: the flasher page is served by ESPHome's web server, and the
config is rejected at validation time if it is missing.

```yaml
web_server:
  port: 80

external_components:
  - source: github://mahipat99/esphome-updi-flasher@main
    components: [updi_flasher]

updi_flasher:
  pin: GPIO17        # any output-capable GPIO
  uart_num: 1        # optional, default 1
  baud_rate: 115200
```

Then browse to `http://<device>/updi`, choose your `.hex` (e.g. exported from
Arduino IDE with megaTinyCore: *Sketch > Export Compiled Binary*), and press **Flash**.
The status (detected chip, erasing, writing/verifying progress, done or error) updates live
on the page.

### Web page

The `/updi` page has no styling of its own. It loads the same frontend your device's main
page uses (the `web_server` `version: 2` or `3` bundle, `local: true`, `js_url`, `css_url`,
`css_include`) and borrows the stylesheets of ESPHome's own `<esp-app>` element, so it
matches the ESPHome web UI, including dark mode, and follows it when ESPHome updates.
If that bundle can't be loaded (for example the default CDN bundle with no internet access),
the page falls back to plain HTML and still works.

Endpoints: `GET /updi` (page), `POST /updi` (multipart upload, field `fw`),
`GET /updi/status` (`{"status": "...", "busy": true|false}`).

See `examples/` for full configs.

## Options

| Option | Default | Meaning |
|---|---|---|
| `pin` | required | GPIO used as the single UPDI wire (`GPIO21`, `TX`, ... all accepted). |
| `uart_num` | `1` | Which of the chip's internal UART peripherals generates the UPDI signal. Independent of the pin (the GPIO matrix maps any pin to any UART). Don't pick the one the ESPHome logger uses (UART0 by default); this is checked at compile time, as is the chip's UART count. `uart_num: 0` is allowed when the logger is moved to USB (`USB_SERIAL_JTAG` / `USB_CDC`) or disabled. |
| `baud_rate` | `115200` | UPDI baud rate. |

UART peripherals per chip: ESP32 / S3 = 3 (0-2), S2 / C2 / C3 / C5 / C6 / H2 = 2 (0-1), P4 = 5 (0-4).

## Supported chips

All tinyAVR 0/1/2-series parts. Before flashing, the component reads the chip's signature,
looks it up in a built-in table (taken from Microchip's pymcuprog device files) and uses that
chip's flash and page size.

| Flash | Page | Chips |
|---|---|---|
| 2 KB | 64 B | ATtiny202, 204, 212, 214 |
| 4 KB | 64 B | ATtiny402, 404, 406, 412, 414, 416, 417, 424, 426, 427 |
| 8 KB | 64 B | ATtiny804, 806, 807, 814, 816, 817, 824, 826, 827 |
| 16 KB | 64 B | ATtiny1604, 1606, 1607, 1614, 1616, 1617, 1624, 1626, 1627 |
| 32 KB | 128 B | ATtiny3216, 3217, 3224, 3226, 3227 |

- **Hex too big for the chip:** flashing stops with e.g. `hex needs 3100 B but ATtiny202 has 2048 B of flash`.
  This is checked before the chip is erased. A locked chip can only be identified after the erase
  that unlocks it, so there the check happens after the erase but still before anything is written.
- **Unknown signature** (megaAVR 0, AVR Dx/Ex, or a bad connection): flashing stops with the
  signature it read, and nothing is erased or written.

## Wiring

```
ESP32 GPIO17 ───────────┬── ATtiny UPDI
                        └── 4.7k–10k pull-up to 3V3 (recommended)
ESP32 GND ───────────────── ATtiny GND
ESP32 3V3 ───────────────── ATtiny VCC
```

The pin is configured open-drain and the hardware UART's TX and RX are both routed to
it through the GPIO matrix, so no series resistor is needed. Each byte sent is echoed
back; the component discards the echo. Use a UART that is not used by the ESPHome logger.
**ESP-IDF framework only.**

## How it works

1. Break (0x00 @ 300 baud, 8E2), then UPDI init. Read the signature and check the hex fits.
2. Chip erase via `NVMErase` key, reset.
3. Enter programming mode via `NVMProg` key, reset.
4. Write flash page by page (blank pages skipped), then read back and verify.
5. Leave programming mode and reset the target.

## Known caveats

- tinyAVR only. megaAVR 0 (ATmega4809 etc.) and AVR Dx/Ex use a different flash layout or NVM controller and are refused.
- The 2-series and 32 KB parts use the same programming steps as the tested chips but have not been tested on hardware yet.
- Web-handler signatures vary between ESPHome versions; you may need small tweaks.
- `/updi` is registered through `web_server_base`, so on recent ESPHome versions it is protected by
  `web_server: auth:` like the rest of the web UI. Without `auth`, anyone on your network can flash the target.
- After flashing, UPDI is disabled until power-cycle (normal avrdude behaviour). If you want to reflash without power-cycling, remove the final `CTRLB` write in `flash_()`.
- Do not change the UPDI pin fuse to GPIO/RESET unless you have a high-voltage programmer.

## License

MIT
