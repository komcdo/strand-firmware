# Strand firmware

The controller firmware the [Strand](https://strandled.com) app installs on LED controllers:
[WLED](https://github.com/wled/WLED) v16.0.1, unchanged, plus one usermod, `strand_engine`, which
plays Strand's layered looks on the controller itself, so the lights keep running with the phone
off or away.

This repository holds everything that is ours: the usermod, the effects engine it wraps, and the
build files. WLED itself is fetched at the pinned tag when you build.

## What it adds to WLED

- **An effect, "Strand"**, that renders a look of up to four layers (colors, an effect and its
  settings, which lights, how bright), sent as JSON in the `strand` key of `/json/state`.
- **Triggers**: looks stored on the controller that anything on the network can start.
  - `http://<controller>/trigger/<id>` plays trigger `<id>` for as long as it says, then goes back
  - `?seconds=20` plays it for 20 s this time (0 = until something else changes the lights)
  - `?color=00FF00` uses this color in its top layer this time
  - `http://<controller>/trigger/back` ends the trigger that is playing
  - `&key=...` when a key has been set
- **`strand` in `/json/info`**: engine version, frame time, layers playing, trigger list.

Everything else (Wi-Fi, LED settings, presets, the web interface, the JSON and UDP interfaces) is
WLED's and works as it does there.

## Images

Each image replaces the WLED release build of the same name and keeps that name, so a
controller's own update page accepts it and keeps its settings. The built files are attached to
this repository's [releases](../../releases).

| WLED release name | File | Bytes |
|---|---|---|
| ESP8266 | `strand-esp8266.bin` | 1,011,344 |
| ESP8266_160 | `strand-esp8266_160.bin` | 1,011,344 |
| ESP8266_compat | `strand-esp8266_compat.bin` | 1,009,744 |
| ESP32 | `strand-esp32.bin` | 1,370,864 |
| ESP32_Ethernet | `strand-esp32_ethernet.bin` | 1,389,808 |
| ESP32_WROVER | `strand-esp32_wrover.bin` | 1,409,056 |
| ESP32-C3 | `strand-esp32-c3.bin` | 1,344,720 |
| ESP32-C3-QIO | `strand-esp32-c3-qio.bin` | 1,347,488 |
| ESP32-S2 | `strand-esp32-s2.bin` | 1,308,608 |
| ESP32-S3_4M_qspi | `strand-esp32-s3_4m_qspi.bin` | 1,296,144 |
| ESP32-S3_8MB_opi | `strand-esp32-s3_8mb_opi.bin` | 1,297,840 |
| ESP32-S3_8MB_qspi | `strand-esp32-s3_8mb_qspi.bin` | 1,296,144 |
| ESP32-S3_8MB_none | `strand-esp32-s3_8mb_none.bin` | 1,295,376 |
| ESP32-S3_16MB_opi | `strand-esp32-s3_16mb_opi.bin` | 1,297,840 |
| ESP32-S3_WROOM-2 | `strand-esp32-s3_wroom-2.bin` | 1,297,424 |

**Tested on hardware: only `ESP8266` (a 4 MB board, 157 lights).** Every other image is
compile-checked only so far. ESP02 (2 MB) and ESP01 (1 MB) boards are not covered: the image does
not fit their update space. `ESP8266_compat` keeps less of the engine in fast memory and is
expected to draw more slowly.

To install by hand, open `http://<controller>/update` and upload the file whose name matches the
release name shown under Info on the controller. To go back, upload the stock WLED file the same way.

## Building

Needs Docker.

```sh
./build.sh                               # every board
./build.sh strand_esp8266 strand_esp32   # only these
```

Images and `manifest.json` (names, sizes, SHA-256 sums) land in `out/`.

## Layout

- `usermods/strand_engine/` the usermod: JSON in and out, triggers, memory budgeting
- `engine/` the effects engine, plain C++ with no Arduino dependency
- `engine/test/` host tests. They compare the engine against the app's reference implementation,
  which is not in this repository, so they do not run from here as they are.
- `platformio_override.ini` one build environment per board, each extending WLED's own
- `build.sh`, `manifest.py`, `docker/` the build

## License

[EUPL v1.2](LICENSE), the same as WLED, which is copyright Christian Schwinne and the WLED
contributors. Strand is not affiliated with or endorsed by the WLED project.
