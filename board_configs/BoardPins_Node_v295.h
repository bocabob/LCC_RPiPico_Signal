/*
 * Physical pin topology for LCC RPi Pico Node board v2.95
 *
 * Do not include this file directly — it is selected automatically
 * by BoardSettings.h based on the LCC_BOARD_NODE_V295 define in ProjectConfig.h.
 *
 * This file describes PHYSICAL connector layout only, in the same form as
 * BoardPins_Node_v30.h. Checked 2026-12-13 against netlists exported from the
 * KiCad schematics LCC-Pico-Node_v2_95 (0805, and "- 1206"): all wire the Pico alike.
 *
 * Connector layout — 10-pin IDC (IO1 = J21, IO2 = J4):
 *   Pins 1-4  signal | Pin 5 GND | Pin 6 Vselect (jumper-selectable 3.3V/5V) | Pins 7-10 signal
 *
 * IO3 (J15) is the analog header:
 *   Pin 1-2 signal | Pin 3 AGND | Pin 4 VREF | Pin 5 signal | Pin 6 GND
 *
 * Differences from v3.0:
 *   - IO2_PIN10 is gp26, the same pin as IO3_PIN1. (v3.0 moved IO2 Pin10 to gp5.)
 *   - Blue/Gold buttons are on gp21/gp22, shared with IO2 Pin8/Pin9. (v3.0: gp5/gp28.)
 *     As on v3.0, each button pin also has an LED to ground through 560 ohms (D12, D1).
 *   - gp5 is not on any connector.
 *   - The settings chip's bus (I2C1) also goes to the I2C header J5 and the FRAM breakout
 *     socket J9. J16 is labeled "FRAM Power Sel" (v3.0: "NVM Power Sel"); it does the same.
 */

#ifndef BOARDPINS_NODE_V295_H
#define BOARDPINS_NODE_V295_H

// --------------------------------------------
//  IO1 — 10-pin IDC connector (J21)
// --------------------------------------------
#define IO1_PIN1    8
#define IO1_PIN2    9
#define IO1_PIN3   10
#define IO1_PIN4   11
#define IO1_PIN5   PWR_GND
#define IO1_PIN6   PWR_VCC   // Vselect — jumper-selectable 3.3V/5V, not fixed VCC
#define IO1_PIN7   12
#define IO1_PIN8   13
#define IO1_PIN9   14
#define IO1_PIN10  15

// --------------------------------------------
//  IO2 — 10-pin IDC connector (J4)
//  gp21 = Pin8 (also Blue Button), gp22 = Pin9 (also Gold Button)
//  gp26 = Pin10, also IO3 Pin1
// --------------------------------------------
#define IO2_PIN1   16
#define IO2_PIN2   17
#define IO2_PIN3   18
#define IO2_PIN4   19
#define IO2_PIN5   PWR_GND
#define IO2_PIN6   PWR_VCC   // Vselect — jumper-selectable 3.3V/5V, not fixed VCC
#define IO2_PIN7   20
#define IO2_PIN8   21
#define IO2_PIN9   22
#define IO2_PIN10  26

// --------------------------------------------
//  IO3 — analog header (J15)
//  Pin 3 = AGND, Pin 4 = VREF (not assignable GPIOs)
//  gp26 = Pin1, also IO2 Pin10
// --------------------------------------------
#define IO3_PIN1   26
#define IO3_PIN2   27
#define IO3_PIN3   PWR_AGND
#define IO3_PIN4   PWR_VREF
#define IO3_PIN5   28

// --------------------------------------------
//  Buttons
// --------------------------------------------
#define BLUE_BUTTON_PIN  21   // shared with IO2_PIN8
#define GOLD_BUTTON_PIN  22   // shared with IO2_PIN9

// --------------------------------------------
//  I2C1 — EEPROM storage (Wire1, gp6/gp7)
//  Not on IO1-IO3; also on the I2C header J5 and the FRAM breakout socket J9.
// --------------------------------------------
#define I2C_SDA      6
#define I2C_SCL      7
#define STOR_WIRE    Wire1

// --------------------------------------------
//  CAN transceiver — MCP2517/18 via SPI0 (gp0-gp4)
//  Fixed-function traces — not on any connector.
// --------------------------------------------
#define MCP2517_SPI  SPI
#define MCP2517_SDO   0   // MISO (ACAN_RX_PIN)
#define MCP2517_CS    1
#define MCP2517_SCK   2
#define MCP2517_SDI   3   // MOSI (ACAN_TX_PIN)
#define MCP2517_INT   4

#endif  // BOARDPINS_NODE_V295_H
