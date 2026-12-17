# PlatformIO pre-build script for every board (see platformio_override.ini): fixes AsyncClient::write() in the
# TCP library the stock firmware uses, ESPAsyncTCP on the ESP8266 and AsyncTCP on the ESP32s.
#
# write() is add() (the data goes into the network stack's send queue) and send() (tcp_output()). When
# tcp_output() fails for want of memory, write() returned 0 although the data was already queued, and
# send() dropped it from the bytes awaiting acknowledgement. The web server then sent the same bytes
# again: a reply came out with a stretch repeated, cut off at its Content-Length (measured 2026-12-17:
# /json/info and /json/state repeating from byte 0 after their first 861 bytes, about 1 in 60 replies
# with ~10 KB free, more with less). Queued data is the stack's to send: a later tcp_output() (the next
# write, an incoming acknowledgement or the stack's own timer) sends it. So write() reports what was
# queued, and (ESP8266) send() counts it as awaiting acknowledgement either way. The ESP32's AsyncTCP has
# the same write(); its send() keeps no such count.
Import("env")
import os

path = os.path.join(env.subst("$PROJECT_LIBDEPS_DIR"), env.subst("$PIOENV"), "ESPAsyncTCP", "src", "ESPAsyncTCP.cpp")
OLD_WRITE = """  size_t will_send = add(data, size, apiflags);

  if(!will_send || !send())
    return 0;
  return will_send;"""
NEW_WRITE = """  size_t will_send = add(data, size, apiflags);

  if(!will_send)
    return 0;
  send(); // (strand) queued is queued: a failed tcp_output() leaves it to a later one
  return will_send;"""
OLD_SEND = """  err_t err = tcp_output(_pcb);
  if(err == ERR_OK){
    _pcb_busy = true;
    _pcb_sent_at = millis();
    _tx_unacked_len += _tx_unsent_len;
    _tx_unsent_len = 0;
    return true;
  }

  ASYNC_TCP_DEBUG("send[%u]: tcp_output() returned err: %s(%ld)", getConnectionId(), errorToString(err), err);
  _tx_unsent_len = 0;
  return false;"""
NEW_SEND = """  err_t err = tcp_output(_pcb);
  // (strand) what tcp_write() took goes out with this output or a later one: it awaits acknowledgement either way
  if(err == ERR_OK || _tx_unsent_len){
    _pcb_busy = true;
    _pcb_sent_at = millis();
  }
  _tx_unacked_len += _tx_unsent_len;
  _tx_unsent_len = 0;
  if(err == ERR_OK)
    return true;

  ASYNC_TCP_DEBUG("send[%u]: tcp_output() returned err: %s(%ld)", getConnectionId(), errorToString(err), err);
  return false;"""

OLD_WRITE32 = """  size_t will_send = add(data, size, apiflags);
  if (!will_send || !send()) {
    return 0;
  }
  return will_send;"""
NEW_WRITE32 = """  size_t will_send = add(data, size, apiflags);
  if (!will_send) {
    return 0;
  }
  send(); // (strand) queued is queued: a failed tcp_output() leaves it to a later one
  return will_send;"""
path32 = os.path.join(env.subst("$PROJECT_LIBDEPS_DIR"), env.subst("$PIOENV"), "AsyncTCP", "src", "AsyncTCP.cpp")

def patch(path, pairs):
    src = open(path).read()
    if "(strand)" in src:
        return
    for old, new in pairs:
        if old not in src:
            raise SystemExit("esp_async_tcp_write.py: not the library version this patch is for: " + path)
        src = src.replace(old, new)
    open(path, "w").write(src)
    print("esp_async_tcp_write.py: patched " + path)

if os.path.isfile(path):
    patch(path, [(OLD_WRITE, NEW_WRITE), (OLD_SEND, NEW_SEND)])
elif os.path.isfile(path32):
    patch(path32, [(OLD_WRITE32, NEW_WRITE32)])
else:
    print("esp_async_tcp_write.py: no TCP library to patch for " + env.subst("$PIOENV"))
