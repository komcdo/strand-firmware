# Strand LED firmware

The controller firmware the [Strand LED](https://strandled.com) app installs on LED controllers:
[WLED](https://github.com/wled/WLED) v16.0.1 plus one usermod, `strand_engine`, which
plays Strand LED's layered looks on the controller itself, so the lights keep running with the phone
off or away.

This repository holds everything that is ours: the usermod, the effects engine it wraps, and the
build files. WLED itself is fetched at the pinned tag when you build.

## What it adds to WLED

- **An effect, "Strand LED"**, that renders a look of up to four layers (colors, an effect and its
  settings, which lights, how bright), sent as JSON in the `strand` key of `/json/state`.
- **Triggers**: looks stored on the controller that anything on the network can start.
  - `http://<controller>/trigger/<id>` plays trigger `<id>` for as long as it says, then goes back
  - `?seconds=20` plays it for 20 s this time (0 = until something else changes the lights)
  - `?color=00FF00` uses this color in its top layer this time
  - `http://<controller>/trigger/back` ends the trigger that is playing
  - `&key=...` when a key has been set
- **Pictures**: your own pictures for the Picture effect, stored on the controller as
  `/pic-<id>.rgb` and uploaded through WLED's `/upload`. `{"strand":{"pics":{"del":"<id>"}}}` deletes one.
- **A crash log**: each unexpected restart (crash, watchdog, out of memory) is kept in
  `/strand-resets.txt`, newest first, last 10, with where it crashed, uptime, lowest free memory and
  what was playing. `{"strand":{"resets":{"clear":true}}}` empties it.
- **`strand` in `/json/info`**: engine version, frame time, layers playing, triggers, pictures,
  free storage, restart log (`resets`) and crash count since it was last cleared (`crashes`).

Two changes to how WLED itself is built, both in `platformio_override.ini`:

- ESP8266 images are built with `WLED_DISABLE_2D` (matrix effects; Strand LED drives single strands),
  which makes room for the engine.
- `patches/esp_async_tcp_write.py` fixes a bug in the network library, ESPAsyncTCP on the ESP8266 and
  AsyncTCP on the ESP32s, that cut replies short when memory was low. See the script for details.

Everything else (Wi-Fi, LED settings, presets, the web interface, the JSON and UDP interfaces) is
WLED's and works as it does there.

## Images

Each image replaces the WLED release build of the same name and keeps that name, so a
controller's own update page accepts it and keeps its settings. The built files are attached to
this repository's [releases](../../releases).

| WLED release name | File | Bytes |
|---|---|---|
| ESP8266 | `strand-esp8266.bin` | 1,007,472 |
| ESP8266_160 | `strand-esp8266_160.bin` | 1,007,472 |
| ESP8266_compat | `strand-esp8266_compat.bin` | 1,005,056 |
| ESP02 | `strand-esp02.bin.gz` | 663,027 |
| ESP02 (loader) | `strand-esp02-loader.bin.gz` | 570,205 |
| ESP02_160 | `strand-esp02_160.bin.gz` | 663,028 |
| ESP02_160 (loader) | `strand-esp02_160-loader.bin.gz` | 570,232 |
| ESP02_compat | `strand-esp02_compat.bin.gz` | 662,914 |
| ESP02_compat (loader) | `strand-esp02_compat-loader.bin.gz` | 583,149 |
| ESP32 | `strand-esp32.bin` | 1,419,488 |
| ESP32_8M | `strand-esp32_8m.bin` | 1,419,488 |
| ESP32_16M | `strand-esp32_16m.bin` | 1,419,488 |
| ESP32_Ethernet | `strand-esp32_ethernet.bin` | 1,439,184 |
| ESP32_WROVER | `strand-esp32_wrover.bin` | 1,462,048 |
| ESP32-C3 | `strand-esp32-c3.bin` | 1,404,736 |
| ESP32-C3-QIO | `strand-esp32-c3-qio.bin` | 1,407,520 |
| ESP32-S2 | `strand-esp32-s2.bin` | 1,362,944 |
| ESP32-S3_4M_qspi | `strand-esp32-s3_4m_qspi.bin` | 1,345,696 |
| ESP32-S3_4M_none | `strand-esp32-s3_4m_none.bin` | 1,344,912 |
| ESP32-S3_8MB_opi | `strand-esp32-s3_8mb_opi.bin` | 1,347,392 |
| ESP32-S3_8MB_qspi | `strand-esp32-s3_8mb_qspi.bin` | 1,345,696 |
| ESP32-S3_8MB_none | `strand-esp32-s3_8mb_none.bin` | 1,344,912 |
| ESP32-S3_16MB_opi | `strand-esp32-s3_16mb_opi.bin` | 1,347,392 |
| ESP32-S3_WROOM-2 | `strand-esp32-s3_wroom-2.bin` | 1,346,992 |
| ESP32-S3_WROOM-2_32MB | `strand-esp32-s3_wroom-2_32mb.bin` | 1,346,992 |

**Tested on hardware: only `ESP8266` (a 4 MB board, 157 lights).** Every other image is
compile-checked only so far. ESP01 (1 MB) boards are not covered: the image does not fit them.
`ESP8266_compat` keeps less of the engine in fast memory and is expected to draw more slowly.

ESP02 (2 MB) boards take an update only in the room between the running firmware and the file
system, so theirs are a slimmer build (no sound reactive, Alexa, Hue, infrared, MQTT, Adalight,
Loxone, ESP-NOW, web sockets or pixel forge page) sent gzipped, in the stock layout so settings and
Wi-Fi stay. When it doesn't fit beside what the controller runs, upload its `-loader` file first
(a small stock build with the same name), then the image.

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
- `patches/` build-time fixes to libraries WLED downloads

## License

[EUPL v1.2](LICENSE), the same as WLED, which is copyright Christian Schwinne and the WLED
contributors. Strand LED is not affiliated with or endorsed by the WLED project.
