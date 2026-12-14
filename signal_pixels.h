/*
 * signal_pixels.h -- the pixel strings that light the signal heads (signal_node_spec.md 5.2): WS2811
 * driver boards or WS2812 pixels on up to four of the board's lines, through NeoPixelBus and the
 * RP2350's PIO 1. callbacks.cpp calls it from Core 0. The PC tests put their own in its place.
 */
#ifndef SIGNAL_PIXELS_H
#define SIGNAL_PIXELS_H

#include <stdbool.h>
#include <stdint.h>

/* Starts a string on line's pin, or stops it (on false). A stopped string gives back its PIO state
   machine and DMA channel, and its pin is an input again. */
void SignalPixels_setup(uint8_t line, uint8_t pin, bool on);

/* Sends a string's bytes, three for each pixel in the order they go down the wire. */
void SignalPixels_show(uint8_t line, const uint8_t *bytes, uint16_t count);

#endif
