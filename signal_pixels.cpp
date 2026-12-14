/* signal_pixels.cpp -- see signal_pixels.h. */
#include "signal_pixels.h"

#include <string.h>

#include <NeoPixelBus.h>

#include "logic_node.h"                 /* LOGIC_NODE_LINES, SIGNAL_POSITIONS */

// The bytes come in the order they go down the wire (signal_engine.c puts them there), so the feature
// is the one that changes nothing: RGB. WS2811 timing, as LCC_RPiPico_PixelLights uses: 800 kHz.
typedef NeoPixelBus<NeoRgbFeature, Rp2040x4Pio1Ws2811Method> SignalString;

static SignalString *_string[LOGIC_NODE_LINES];

void SignalPixels_setup(uint8_t line, uint8_t pin, bool on) {

  if (line >= LOGIC_NODE_LINES) {
    return;
  }
  if (_string[line]) {
    delete _string[line];               // waits for the last frame, then frees the state machine
    _string[line] = nullptr;
  }
  if (!on) {
    return;
  }
  _string[line] = new SignalString(SIGNAL_POSITIONS, pin);
  _string[line]->Begin();
  _string[line]->ClearTo(RgbColor(0));
  _string[line]->Show();
}

void SignalPixels_show(uint8_t line, const uint8_t *bytes, uint16_t count) {

  SignalString *string = line < LOGIC_NODE_LINES ? _string[line] : nullptr;
  if (!string) {
    return;
  }
  memcpy(string->Pixels(), bytes, count < string->PixelsSize() ? count : string->PixelsSize());
  string->Dirty();
  string->Show();                       // DMA: waits only if the last frame (2 ms) is still going out
}
