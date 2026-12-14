// Object sizes on a 32-bit target (pointers are 4 bytes, as on the ESP8266). The Makefile compiles
// this for ARMv6-M and reads the numbers out of the assembly: nothing here ever runs.
#include "../strand_engine.h"
extern const unsigned strand_sizeof_engine = sizeof(strand::Engine);
extern const unsigned strand_sizeof_stack = sizeof(strand::Stack);
extern const unsigned strand_sizeof_config = sizeof(strand::Config);
