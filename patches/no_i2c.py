# PlatformIO pre-build script for every board (see platformio_override.ini): lets a build leave out the
# I2C bus (-D STRAND_NO_I2C).
#
# The stock firmware starts I2C (Wire) when I2C pins are set in its hardware settings, for usermods that
# talk to sensors and displays, and it always builds in the driver for a DS1307 clock chip (for the RTC
# usermod). None of the usermods in our builds use either, but between them they link the I2C library,
# whose buffers take about 450 bytes of RAM on an ESP8266 from the start, set or not. With
# STRAND_NO_I2C the call and the clock driver are left out, and so is the library. The pins can still be set; nothing uses them.
# Without the flag (the ESP32 builds) nothing changes.
Import("env")
import os

path = os.path.join(env.subst("$PROJECT_DIR"), "wled00", "cfg.cpp")
OLD = """    #else
    Wire.begin(i2c_sda, i2c_scl);
    #endif"""
NEW = """    #elif !defined(STRAND_NO_I2C) // (strand) no I2C in this build: see patches/no_i2c.py
    Wire.begin(i2c_sda, i2c_scl);
    #endif"""

src = open(path).read()
if "(strand)" not in src:
    if OLD not in src:
        raise SystemExit("no_i2c.py: not the firmware version this patch is for: " + path)
    open(path, "w").write(src.replace(OLD, NEW))
    print("no_i2c.py: patched " + path)

rtc = os.path.join(env.subst("$PROJECT_DIR"), "wled00", "src", "dependencies", "time", "DS1307RTC.cpp")
src = open(rtc).read()
if "(strand)" not in src:
    open(rtc, "w").write("#ifndef STRAND_NO_I2C // (strand) no I2C in this build: see patches/no_i2c.py\n" + src + "\n#endif\n")
    print("no_i2c.py: patched " + rtc)
