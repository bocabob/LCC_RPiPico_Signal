/*
 *  This is the configuration file for the Raspberry Pi Pico node hardware.
 */

#ifndef DEFINES_H
#define DEFINES_H

// ProjectConfig.h is the single source of truth for board selection.
// It is included here so that ALL translation units (.cpp files) get the same
// defines through their BoardSettings.h include chain.
#include "ProjectConfig.h"

#define ARDUINO_COMPATIBLE

#define UNUSED_PIN  127
#define PWR_VCC     126   // connector pin carries VCC — not a GPIO
#define PWR_GND     125   // connector pin carries GND — not a GPIO
#define PWR_AGND    124   // analog ground rail
#define PWR_VREF    123   // analog voltage reference

// --------------------------------------------
//  Board hardware selection
//  Set in ProjectConfig.h — do not define here or in individual .cpp files.
// --------------------------------------------
#if defined(LCC_BOARD_NODE_V30) && defined(LCC_BOARD_NODE_V295)
  #error "Two boards defined. Set only one in ProjectConfig.h"
#elif defined(LCC_BOARD_NODE_V30)
  #include "board_configs/BoardPins_Node_v30.h"
#elif defined(LCC_BOARD_NODE_V295)
  #include "board_configs/BoardPins_Node_v295.h"
#else
  #error "No board version defined. Set LCC_BOARD_NODE_V30 or LCC_BOARD_NODE_V295 in ProjectConfig.h"
#endif

// --------------------------------------------
//  SNIP hardware_version string — derived from the board macro above so it
//  can't drift from the board actually selected. See LCC_NODE_STANDARD.md §7.3.
// --------------------------------------------
#if defined(LCC_BOARD_NODE_V30)
  #define BOARD_HARDWARE_VERSION_STR "3.0"
#elif defined(LCC_BOARD_NODE_V295)
  #define BOARD_HARDWARE_VERSION_STR "2.95"
#endif

// The Blue+Gold factory reset at power-up (LCC_NODE_STANDARD.md §7.2), on the v3.0 board only. On a v2.95
// board both buttons are line pins (lines 14 and 15), and two inputs there that read low at power-up, such as
// two occupied blocks, would wipe the settings. There the console's "erase" does it instead.
#if defined(LCC_BOARD_NODE_V30)
  #define LOGIC_HAS_RESET_BUTTONS
#endif

// --------------------------------------------
// Select ONE of these for Non-volatile Memory Storage
// --------------------------------------------
// #define USE_INTERNAL_FLASH_STORAGE
#define USE_I2C_STORAGE

// if using external NVM storage, select ONE of these supported types, otherwise use none
#define EXTERNAL_EEPROM     // if uncommented uses external eeprom, using Adafruit library
// #define EXTERNAL_FRAM         // if uncommented uses externalFRAM, using Adafruit library

// if using external NVM, use either Tillaart library or default to Adafruit library
#define USE_TILLAART       // if uncommented then uses Rob Tillaart EEPROM and/or FRAM library

// --------------------------------------------

// Define the size of the EEPROM chip or use 4096 if using emulated internal flash storage.
// This node builds for 32768 (64 conditionals, 32 track circuits received) or 65536 (128 and 64).
// The #ifndef lets the PC tests build both (test/run_tests.py).
#ifndef I2C_DEVICESIZE
#define I2C_DEVICESIZE      65536  // 24LC512
// #define I2C_DEVICESIZE      32768  // 24LC256
// #define I2C_DEVICESIZE      16384  // 24LC128
// #define I2C_DEVICESIZE       8192  // 24LC64
// #define I2C_DEVICESIZE       4096  // 24LC32    // this is the size to use for internal FLASH EEPROM emulation
// #define I2C_DEVICESIZE       2048  // 24LC16
// #define I2C_DEVICESIZE       1024  // 24LC08
// #define I2C_DEVICESIZE        512  // 24LC04
// #define I2C_DEVICESIZE        256  // 24LC02
// #define I2C_DEVICESIZE        128  // 24LC01
#endif

// The board in the firmware image's identity marker (node_firmware.cpp, Node Standard §10.1): a 64 KB
// build's image names the chip too, so an update over LCC refuses an image built for the other chip size.
// A 32 KB image would otherwise be taken by a 64 KB node, miss its node ID and write its own defaults over
// the conditionals. A 32 KB build keeps the plain board name, as before.
#if I2C_DEVICESIZE == 65536
  #define NODE_FIRMWARE_BOARD "node-v" BOARD_HARDWARE_VERSION_STR "-64kb"
#endif

// -------------------------------------------
// Configuration Memory Size — derived from I2C_DEVICESIZE above
// --------------------------------------------
// subtract 64 bytes reserved for the protected NVM region above config
// memory (node identity block + headroom — see LCC_NODE_STANDARD.md §7.1)
// Parenthesized deliberately: unparenthesized "I2C_DEVICESIZE-64" expands
// wrong wherever CONFIG_MEM_SIZE is used in a division, e.g.
// "CONFIG_MEM_SIZE / sizeof(buffer)" becomes "I2C_DEVICESIZE-64 / sizeof(buffer)"
// = I2C_DEVICESIZE - (64/sizeof(buffer)), not (I2C_DEVICESIZE-64) / sizeof(buffer).
// Found 2026-06-28 (LCC_RPiPico_Turntable): this silently made
// ConfigMemHelper_reset_config_mem()/_clear_config_mem() ('r'/'c' commands)
// loop ~32767 times instead of 511, hammering the same clamped address with
// rapid-fire writes and producing consistent I2C Wire timeouts (error code 5).
#define CONFIG_MEM_SIZE      (I2C_DEVICESIZE-64)
// --------------------------------------------

#define STORAGE_ADDR 0x50  // the settings chip (IC5), with its address jumpers open

// The speed of the settings chip's I2C bus. The other nodes use the default 100 kHz; at 400 kHz this
// node's 31-39 KB of settings load in about a second. The board's pull-ups (10 k) are on the weak side
// for 400 kHz: check with the console's 'v', and go back to 100000 if it finds differences.
#define I2C_CLOCK_HZ 400000

// STOR_WIRE, I2C_SDA, I2C_SCL, MCP2517_*, the buttons and the IOx_PINy connector topology
// are defined in the board_configs/BoardPins_*.h file selected above.

// The version of the settings' layout on the chip (logic_settings.h, CDI.xml). Bump it when anything in it
// moves: the next boot then writes the defaults. The other nodes' versions are 8, 9 and 0xC1, and the
// Logic node's count from 0xA1; this one counts from 0xB1, so a board that comes from another node, the
// Logic node too, is recognized and starts with this node's defaults. 0xB2: 32 track circuits received on a
// 32 KB chip, after the conditionals.
#define EEPROM_VERSION 0xB2

// The hardware watchdog (node_watchdog.h): the board resets this long after either core's loop was
// last seen running. 0 turns it off; otherwise 1500-8000 ms. 3 s, as the CommandStation and the Booster.
#define NODE_WATCHDOG_TIMEOUT_MS 3000

#endif
