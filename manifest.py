#!/usr/bin/env python3
"""Names the built images and lists them. Run by build.sh inside the build container, in firmware/wled.

  manifest.py envs              every [env:strand_*] of the project, one a line
  manifest.py collect <env>...  copies each env's update image to out/strand-<release name, lowercased>.bin
  manifest.py manifest          writes out/manifest.json from the images that are in out/

Boards with 2 MB of flash (their build's ldscript is a 2m one) take an update only in the room between
the running firmware and the file system (TWO_MB_ROOM in all), so theirs are listed gzipped (the boot
loader unpacks it): out/strand-<name>.bin.gz beside the .bin. An env whose name ends in _loader is the
small build the app sends first when ours doesn't fit beside what is running; it is listed inside the
entry of the image with the same release name, as "loader".

The release name is read from the image itself, at the place the controller looks for it when it is
sent an update, so a file listed here is one its board accepts.
"""
import gzip
import hashlib
import json
import os
import re
import shutil
import struct
import sys

from platformio.project.config import ProjectConfig

OUT = os.path.join("..", "out")
MAGIC = struct.pack("<I", 0x57535453)       # wled_metadata_t.magic
META = struct.Struct("<II48s48sI3s")        # magic, version, wled version, release name, hash, safe-from
# where the controller starts looking (ota_update.cpp METADATA_OFFSET) and how far (METADATA_SEARCH_RANGE)
META_AT = {"esp8266": 0x1000, "esp32": 256}
META_RANGE = 512
# chip id of an ESP32-family image (esp_image_header_t.chip_id) -> "arch" in /json/info
CHIP_ARCH = {0x0000: "esp32", 0x0002: "ESP32-S2", 0x0005: "ESP32-C3", 0x0009: "ESP32-S3"}
# the 2 MB layout stock ESP02 uses (eagle.flash.2m512.ld): the firmware and an update share the flash
# below the file system, which starts at 0x180000
TWO_MB_ROOM = {"eagle.flash.2m512.ld": 0x180000}
SECTOR = 4096


def fail(msg):
    sys.exit("manifest.py: " + msg)


def djb2(text):
    h = 5381
    for c in text:
        h = (h * 33 + c) & 0xFFFFFFFF
    return h


def image_release(data, family, name):
    """The release name the controller will read from this image."""
    start = META_AT[family]
    at = data.find(MAGIC, 0, start + META_RANGE)
    while at >= 0:
        if at + META.size <= start + META_RANGE:
            _, _, _, release, h, _ = META.unpack_from(data, at)
            release = release.split(b"\0")[0]
            if djb2(release) == h:
                return release.decode("ascii")
        at = data.find(MAGIC, at + 1, start + META_RANGE)
    fail("%s: no release name where the controller looks for it" % name)


def room(config, env):
    """bytes for the firmware and an update together on a 2 MB board, or 0 for any other"""
    script = config.get("env:" + env, "board_build.ldscript", "") or ""
    for k, v in TWO_MB_ROOM.items():
        if os.path.basename(script) == k:
            return v
    return 0


def sectors(n):
    return (n + SECTOR - 1) // SECTOR * SECTOR


def envs(config):
    """strand env -> (release name its build flags give it, chip family)"""
    found = {}
    for env in config.envs():
        if not env.startswith("strand_"):
            continue
        section = "env:" + env
        flags = " ".join(config.get(section, "build_flags"))
        names = re.findall(r'WLED_RELEASE_NAME=\\?"([^"\\]+)', flags)
        if not names:
            fail("%s has no WLED_RELEASE_NAME" % env)
        family = "esp8266" if "8266" in config.get(section, "platform") else "esp32"
        found[env] = (names[-1], family)
    return found


def out_name(release, env=""):
    return "strand-%s%s.bin" % (release.lower(), "-loader" if env.endswith("_loader") else "")


def gz(data):
    return gzip.compress(data, compresslevel=9, mtime=0)


def collect(config, wanted):
    known = envs(config)
    os.makedirs(OUT, exist_ok=True)
    for env in wanted:
        if env not in known:
            fail("no such env: " + env)
        release, family = known[env]
        src = os.path.join(".pio", "build", env, "firmware.bin")
        with open(src, "rb") as f:
            data = f.read()
        inside = image_release(data, family, src)
        if inside != release:
            fail("%s: built as release '%s', expected '%s'" % (env, inside, release))
        dst = os.path.join(OUT, out_name(release, env))
        shutil.copyfile(src, dst)
        print("%s -> out/%s (%d bytes)" % (env, os.path.basename(dst), len(data)))
        if room(config, env):
            z = gz(data)
            with open(dst + ".gz", "wb") as f:
                f.write(z)
            print("%s -> out/%s.gz (%d bytes)" % (env, os.path.basename(dst), len(z)))


def manifest(config):
    entries, loaders = [], {}
    for env, (release, family) in envs(config).items():
        name = out_name(release, env)
        path = os.path.join(OUT, name)
        if not os.path.isfile(path):
            continue
        with open(path, "rb") as f:
            data = f.read()
        inside = image_release(data, family, name)
        if inside != release:
            fail("out/%s holds release '%s', expected '%s'" % (name, inside, release))
        if family == "esp8266":
            arch = "esp8266"
        else:
            chip = struct.unpack_from("<H", data, 12)[0]
            if data[0] != 0xE9 or chip not in CHIP_ARCH:
                fail("out/%s is not an image for a chip we know" % name)
            arch = CHIP_ARCH[chip]
        entry = {"release": release, "arch": arch, "env": env, "file": name, "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        total = room(config, env)
        if total:
            with open(path + ".gz", "rb") as f:
                z = f.read()
            if gzip.decompress(z) != data:
                fail("out/%s.gz is not out/%s" % (name, name))
            entry.update({"file": name + ".gz", "bytes": len(z), "sha256": hashlib.sha256(z).hexdigest(),
                          "image": len(data), "room": total})
        if env.endswith("_loader"):
            loaders[release] = entry
        else:
            entries.append(entry)
    for e in entries:
        loader = loaders.pop(e["release"], None)
        if loader:
            e["loader"] = {k: loader[k] for k in ("env", "file", "bytes", "sha256", "image")}
            # each must fit beside the other: ours sent to the loader, the loader sent to ours
            if sectors(e["bytes"]) + sectors(loader["image"]) > e["room"] or sectors(loader["bytes"]) + sectors(e["image"]) > e["room"]:
                fail("%s: it and its loader don't fit beside each other in %d bytes" % (e["env"], e["room"]))
    if loaders:
        fail("loader without an image: " + ", ".join(loaders))
    with open(os.path.join(OUT, "manifest.json"), "w") as f:
        json.dump(entries, f, indent=2)
        f.write("\n")
    print("out/manifest.json: %d images" % len(entries))


def main():
    config = ProjectConfig.get_instance("platformio.ini")
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "envs":
        print("\n".join(envs(config)))
    elif cmd == "collect":
        collect(config, sys.argv[2:])
    elif cmd == "manifest":
        manifest(config)
    else:
        fail("usage: manifest.py envs | collect <env>... | manifest")


if __name__ == "__main__":
    main()
