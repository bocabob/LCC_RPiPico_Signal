/*
 * The pieces of Arduino, Wire and the Pico SDK that this firmware uses, for test_firmware.cpp, which
 * holds what they do: a clock, a console, pins and a settings chip.
 */
#ifndef PC_ARDUINO_H
#define PC_ARDUINO_H

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define ARDUINO_ARCH_RP2040
typedef uint8_t byte;

enum { LOW, HIGH };
enum { INPUT, OUTPUT, INPUT_PULLUP };
enum { LED_BUILTIN = 25 };
enum { DEC = 10, HEX = 16 };

#ifdef __cplusplus           /* openlcb_user_config.c includes this file too, and needs none of it */
extern "C" {
uint32_t millis(void);
uint32_t micros(void);
void delay(uint32_t ms);
static inline void yield(void) {}
int digitalRead(int pin);
void digitalWrite(int pin, int level);
static inline int digitalReadFast(int) { return LOW; }
void pinMode(int pin, int mode);
static inline void delayMicroseconds(uint32_t) {}
}

/* Only text is kept. Numbers are not turned into text here. */
class Console {
public:
    void begin(uint32_t) {}
    void flush() {}
    explicit operator bool() const { return true; }
    void print(const char *text);
    void print(char c) { const char text[2] = { c, 0 }; print(text); }
    template <typename T> void print(T) { print("#"); }
    template <typename T> void print(T, int) { print("#"); }
    void println() { print("\n"); }
    template <typename T> void println(T value) { print(value); println(); }
    template <typename T> void println(T value, int) { print(value); println(); }
    template <typename... T> void printf(const char *format, T...) { print(format); }
    int available();
    int read();
    size_t readBytesUntil(char end, char *to, size_t most);
};
extern Console Serial;

class Board {
public:
    void reboot();
};
extern Board rp2040;

class TwoWire {
public:
    void setSDA(int) {}
    void setSCL(int) {}
    void begin() {}
    void setClock(uint32_t) {}
    void beginTransmission(int address);
    size_t write(uint8_t value);
    size_t write(const uint8_t *bytes, size_t count);
    int endTransmission(bool stop = true);
    size_t requestFrom(int address, int count);
    int read();
};
extern TwoWire Wire, Wire1;

struct repeating_timer { int unused; };
typedef bool (*repeating_timer_callback_t)(struct repeating_timer *);
bool add_repeating_timer_ms(int32_t ms, repeating_timer_callback_t callback, void *context, struct repeating_timer *timer);
#endif

#endif
