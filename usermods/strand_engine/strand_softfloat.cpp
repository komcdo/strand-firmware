// The compiler's float compare and float -> int routines, for the whole firmware, from RAM
// instead of flash: see engine/strand_softfloat.h for why. Defined here, the linker never takes
// libgcc's own (they are only pulled in for a name nobody has defined).
//
// ESP8266 only. The other boards keep their compiler's own routines (the ESP32s run code from a
// cache that is not direct-mapped, most have float hardware, and the calling convention here is the
// ESP8266's): for them this file is empty.
#if defined(ESP8266) || defined(ARDUINO_ARCH_ESP8266)
#include <Arduino.h>
#include "engine/strand_softfloat.h"

// A float argument arrives in the same register as a uint32 would (soft-float call0), so these
// take the bits directly and nothing here needs a float routine itself.
extern "C" {
IRAM_ATTR int __eqsf2(uint32_t a, uint32_t b) { return strand_sf::eq(a, b); }
IRAM_ATTR int __nesf2(uint32_t a, uint32_t b) { return strand_sf::eq(a, b); }
IRAM_ATTR int __gesf2(uint32_t a, uint32_t b) { return strand_sf::ge(a, b); }
IRAM_ATTR int __gtsf2(uint32_t a, uint32_t b) { return strand_sf::ge(a, b); }
IRAM_ATTR int __lesf2(uint32_t a, uint32_t b) { return strand_sf::le(a, b); }
IRAM_ATTR int __ltsf2(uint32_t a, uint32_t b) { return strand_sf::le(a, b); }
IRAM_ATTR int __unordsf2(uint32_t a, uint32_t b) { return strand_sf::unord(a, b); }
IRAM_ATTR int32_t __fixsfsi(uint32_t a) { return strand_sf::fix(a); }
}
#endif // ESP8266
