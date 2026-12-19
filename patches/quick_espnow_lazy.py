# PlatformIO pre-build script for every board (see platformio_override.ini): the ESP-NOW library's
# message queues take their memory only once ESP-NOW is used.
#
# QuickEspNow's global object made its send and receive queues (3 messages of ~265 bytes each) when
# the firmware started, whether ESP-NOW was on or not: on an ESP8266 that is about 1.6 KB of heap held
# for nothing on every controller with ESP-NOW off, which is most of them (measured 2026-12-18 on an
# ESP8266 with 157 lights: 10.1 KB free with ESP-NOW built in and off, 12.3 KB without it). Now a queue is made
# on its first message, so ESP-NOW stays in the firmware and costs its memory only when it is on. The
# ESP32's QuickEspNow does not use this ring buffer; the patch changes nothing there.
Import("env")
import os

path = os.path.join(env.subst("$PROJECT_LIBDEPS_DIR"), env.subst("$PIOENV"), "QuickEspNow", "src", "RingBuffer.h")
PAIRS = [
    ("""    RingBuffer <Telement> (int range) : maxSize (range) {
        buffer = new Telement[maxSize];
    }""",
     """    RingBuffer <Telement> (int range) : maxSize (range) {
        buffer = NULL; // (strand) made on the first push: no memory held while ESP-NOW is off
    }"""),
    ("""        maxSize = 0;
        delete[] (buffer);""",
     """        maxSize = 0;
        free (buffer);"""),
    ("""    bool push (Telement* item) {
        bool wasFull = isFull ();""",
     """    bool push (Telement* item) {
        if (!buffer && !(buffer = (Telement*)malloc (sizeof (Telement) * maxSize))) return false; // (strand)
        bool wasFull = isFull ();"""),
]

if os.path.isfile(path):
    src = open(path).read()
    if "(strand)" not in src:
        for old, new in PAIRS:
            if old not in src:
                raise SystemExit("quick_espnow_lazy.py: not the library version this patch is for: " + path)
            src = src.replace(old, new)
        open(path, "w").write(src)
        print("quick_espnow_lazy.py: patched " + path)
else:
    print("quick_espnow_lazy.py: no ESP-NOW library in " + env.subst("$PIOENV"))
