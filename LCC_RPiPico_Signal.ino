/** \copyright
 * Copyright (c) 2026, Jim Kueneman & Bob Gamble
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 *  - Redistributions of source code must retain the above copyright notice,
 *    this list of conditions and the following disclaimer.
 *
 *  - Redistributions in binary form must reproduce the above copyright notice,
 *    this list of conditions and the following disclaimer in the documentation
 *    and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 *
 * \file LCC_RPiPico_Signal.ino
 *
 * The LCC Signal node: the Logic node's conditionals, lines and track circuits, with signal masts and
 * lamps set up as on an RR-CirKits Signal LCC-32H and lit on pixel strings. README.md says how to use it;
 * LCC_RPiPico_Common/logic_node_spec.md and signal_node_spec.md say what it does exactly. The logic and
 * the signals are in logic_engine.c, logic_node.c and signal_engine.c, which have no Arduino code in
 * them and are tested on a PC (test/run_tests.py).
 *
 * Core 0 does everything, the pixel strings too (their bytes go out by DMA). Core 1 only feeds the
 * hardware watchdog.
 *
 * @author Jim Kueneman, Bob Gamble
 * @date 7 Jan 2025 - 4 Mar 2026 (LCC_RPiPico_PixelLights); the Logic node 12 Dec 2026; this node 14 Dec 2026
 */

#include "Arduino.h"
#include <Wire.h>
#include <stdlib.h>

#include "BoardSettings.h"

#include "callbacks.h"
#include "openlcb_user_config.h"
#include "config_mem_helper.h"
#include "NodeIdentity.h"
#include "node_firmware.h"
#include "node_watchdog.h"

#include "src/pico/rpi_pico_drivers.h"
#include "src/pico/rpi_pico_can_drivers.h"

#include "src/drivers/canbus/can_config.h"
#include "src/openlcb/openlcb_config.h"
#include "src/openlcb/openlcb_application.h"

// Fallback used only until the protected NVM identity block is provisioned
// (see NodeIdentity.h / LCC_NODE_STANDARD.md §7.1). Provision a permanent ID
// with the 'N' serial command rather than relying on this for new boards.
#define NODE_ID_DEFAULT 0x0501010194FD      // 05 01 01 01 94 ** range assigned to Bob Gamble / Southern Piedmont (the Logic node has FE)

// CDI.xml's Reset Control: "Clear everything back to factory defaults"
#define _RESET_CONTROL_DEFAULTS 255

static const can_config_t can_config = {
    .transmit_raw_can_frame  = &RPiPicoCanDriver_transmit_raw_can_frame,
    .is_tx_buffer_clear      = &RPiPicoCanDriver_is_can_tx_buffer_clear,
    .lock_shared_resources   = &RPiPicoDrivers_lock_shared_resources,
    .unlock_shared_resources = &RPiPicoDrivers_unlock_shared_resources,
    .on_rx                   = &Callbacks_on_can_rx_callback,
    .on_tx                   = &Callbacks_on_can_tx_callback,
    .on_alias_change         = &Callbacks_alias_change_callback,
};

static const openlcb_config_t openlcb_config = {
    .lock_shared_resources           = &RPiPicoDrivers_lock_shared_resources,
    .unlock_shared_resources         = &RPiPicoDrivers_unlock_shared_resources,
    .config_mem_read                 = &ConfigMemHelper_config_mem_read,
    .config_mem_write                = &ConfigMemHelper_config_mem_write,
    .reboot                          = &RPiPicoDrivers_reboot,
    .factory_reset                   = &Callbacks_operations_request_factory_reset,
    .update_complete                 = &Callbacks_update_complete,
    .freeze                          = &Callbacks_freeze,
    .unfreeze                        = &Callbacks_unfreeze,
    .firmware_write                  = &Callbacks_write_firemware,
    .on_100ms_timer                  = &Callbacks_on_100ms_timer_callback,
    .on_login_complete               = &Callbacks_on_login_complete,
    .on_producer_identified_set      = &Callbacks_on_producer_identified_set,
    .on_pc_event_report              = &Callbacks_on_pc_event_report,
    .on_pc_event_report_with_payload = &Callbacks_on_pc_event_report_with_payload,
};

// The wipe comes first, and the defaults' first byte is written last (config_mem_helper.cpp): if the power
// fails anywhere in between, the first byte is still 0xFF, so the next boot does it all again.
static void _write_factory_defaults(void) {
  ConfigMemHelper_reset_config_mem();   // the saved states too
  if (ConfigMemHelper_reset_and_write_default(OpenLcbUserConfig_node_id->id)) {
    NodeIdentity_write_eeprom_version(EEPROM_VERSION);  // this chip now matches the current layout
  }
}

// Factory-reset gesture: hold Blue + Gold buttons for 2s at boot to wipe and
// reinitialize configuration memory to CDI defaults. Does NOT touch the
// protected NVM identity region above CONFIG_MEM_SIZE (§7.1) — node ID
// survives this reset, same as it survives the 'erase'/'i' serial commands.
// Only where BoardSettings.h defines LOGIC_HAS_RESET_BUTTONS: not on a v2.95 board, whose buttons are lines.
#if defined(LOGIC_HAS_RESET_BUTTONS)
void _check_factory_reset_gesture(void) {
  pinMode(BLUE_BUTTON_PIN, INPUT_PULLUP);
  pinMode(GOLD_BUTTON_PIN, INPUT_PULLUP);

  if (digitalRead(BLUE_BUTTON_PIN) != LOW || digitalRead(GOLD_BUTTON_PIN) != LOW) {
    return;  // not held — normal boot
  }

  Serial.println("Blue+Gold held at boot — hold 2s to wipe and reinitialize NVM (release to cancel)...");
  uint32_t startMs = millis();
  while (digitalRead(BLUE_BUTTON_PIN) == LOW && digitalRead(GOLD_BUTTON_PIN) == LOW) {
    if (millis() - startMs >= 2000) {
      Serial.println("Wiping configuration memory to factory defaults...");
      _write_factory_defaults();
      Serial.println("NVM wiped and reinitialized. Continuing boot...");
      return;
    }
    delay(20);
  }
  Serial.println("Released early — factory reset cancelled.");
}
#endif

// LCC_NODE_STANDARD.md §7.1 (+12): the EEPROM_VERSION marker records which layout last wrote this chip's
// defaults. Every Logic and Signal node has had one from the start, so a chip without this version's marker holds
// nothing of this node's: it is new, or comes from another node, and gets the defaults. Other nodes keep a
// configuration that has no marker yet; this one must not, because it could only be another node's.
void _check_for_nvm_initialization(void) {

  Serial.println("Checking for initialized NVM");

  uint8_t stored_version = NodeIdentity_read_eeprom_version();

  if (stored_version != EEPROM_VERSION) {
    Serial.printf("EEPROM_VERSION on the chip is %u, this firmware's is %u: not this node's settings\n", stored_version, EEPROM_VERSION);
  } else if (ConfigMemHelper_is_config_mem_reset()) {
    Serial.println("The configuration was erased");
  } else {
    Serial.println("Configuration Memory has been previously initialized");
    return;
  }
  Serial.println("Writing default values to the Configuration Memory");
  _write_factory_defaults();
  Serial.println("Defaults set...");
}

// The settings, from the chip to memory. False when they can't be used: the chip doesn't answer, or is not
// the size this firmware is built for. Then the defaults are in memory, so that JMRI can show the node,
// and nothing is written to the chip.
static bool _load_settings(void) {

  ConfigMemHelper_chip_usable = RPiPicoDrivers_nvm_check_size();

  if (ConfigMemHelper_chip_usable) {

#if defined(LOGIC_HAS_RESET_BUTTONS)
    _check_factory_reset_gesture();
#endif
    _check_for_nvm_initialization();

    Serial.println("Loading NVM values into Config Mem data variable");
    if (ConfigMemHelper_read()) {
      if (ConfigMemHelper_config_data.resetControl == _RESET_CONTROL_DEFAULTS) {
        Serial.println("Reset Control asks for the factory defaults");
        _write_factory_defaults();
      }
      return true;
    }
    ConfigMemHelper_chip_usable = false;
  }

  Serial.println("*******************************************************************");
  Serial.printf("*** The settings chip doesn't answer or is not a %u KB chip.\n", I2C_DEVICESIZE / 1024);
  Serial.println("*** The logic is stopped, and settings can't be changed.");
  Serial.println("*******************************************************************");
  ConfigMemHelper_load_defaults(OpenLcbUserConfig_node_id->id);
  return false;
}

bool node_initiated = false;

void setup() {
  // put your setup code here, to run once:

  pinMode(LED_BUILTIN, OUTPUT);
  
  Serial.begin(115200);
  uint32_t stimer = millis();
  while (!Serial && (millis() - stimer < 3000)) {   // wait for 3 secs for USB/serial connection to be established
    delay(100);
  }

  NodeWatchdog_print_boot_report();   // loudly, if the previous reset was the watchdog

  Serial.println("Can Statemachine init.....");
  
  RPiPicoCanDriver_setup();
  RPiPicoDriver_setup();

  CanConfig_initialize(&can_config);
  OpenLcbConfig_initialize(&openlcb_config);

  Callbacks_initialize();

  Serial.println("Creating Node.....");

  uint64_t node_id = NodeIdentity_read();
  if (node_id == 0) {
    Serial.println("*** Node identity not provisioned in protected NVM ***");
    Serial.println("Using built-in default ID for this boot. Provision a permanent ID with 'N<12-hex-digit-id>' then 'Y' to confirm.");
    node_id = NODE_ID_DEFAULT;
  }
  // The upgrade over LCC is offered only when LittleFS has room for an image (node_firmware.h).
  OpenLcbUserConfig_node_id = OpenLcbConfig_create_node(node_id, NodeFirmware_node_parameters(&OpenLcbUserConfig_node_parameters));

  Callbacks_start_logic(_load_settings());   // this fills the node's event lists, before the login announces them

  node_initiated = true;
}


void setup1() {
  while (!node_initiated)
  {
    delay(1000);  /* wait */
    Serial.print(" . ");
  }
  
  Serial.println("Loop 1 started \n");
}

// The console's two wipes of the configuration (LCC_NODE_STANDARD.md §11, Rev 32): whole words,
// "erase" (to 0xFF: the boot then writes the CDI's defaults) and "clear" (to 0x00), each confirmed
// with 'Y' within 15 s; any other key cancels. Each ends with a reboot: CDI reads and writes go
// through the RAM copy (config_mem_helper.cpp), which a wipe leaves as it was, so without the reboot
// the node and JMRI went on showing the old settings, and a CDI write then landed alone in the wiped
// EEPROM. Until 2026-11-26 they were the single letters 'r' and 'c'; an 'r' typed for 't' wiped the
// Booster's settings on its layout. Neither touches the protected region above CONFIG_MEM_SIZE
// (node ID, EEPROM_VERSION marker).
typedef enum { _WIPE_NONE = 0, _WIPE_ERASE, _WIPE_CLEAR } _wipe_t;
#define _WIPE_CONFIRM_MS 15000UL
static _wipe_t _wipe_pending = _WIPE_NONE;
static uint32_t _wipe_asked_ms = 0;

// 'e' and 'c': the rest of the line must make the word "erase" or "clear".
static void _console_wipe_word(char first) {
  char buf[16];
  size_t n = Serial.readBytesUntil('\n', buf, sizeof(buf) - 1);
  while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
    n--;
  }
  buf[n] = '\0';
  bool erase = (first == 'e');
  if (strcmp(buf, erase ? "rase" : "lear") != 0) {
    Serial.println("The configuration's wipes are whole words, \"erase\" and \"clear\" ('h' for help). Nothing done.");
    return;
  }
  NodeIdentity_cancel_provision();   // one confirmation waits at a time
  _wipe_pending = erase ? _WIPE_ERASE : _WIPE_CLEAR;
  _wipe_asked_ms = millis();
  if (erase) {
    Serial.println("erase: every byte of the configuration to 0xFF, then a reboot, and the boot writes the CDI's defaults.");
    Serial.println("  The node name and every setting go. The node ID stays (the protected region).");
  } else {
    Serial.println("clear: every byte of the configuration to 0x00, then a reboot. The node then runs on zeros");
    Serial.println("  (no name, every setting and event 0) until 'i' writes the CDI's defaults. The node ID stays.");
  }
  Serial.println("  'Y' within 15 s to go ahead; any other key cancels.");
}

static void _console_wipe_confirmed(void) {
  _wipe_t which = _wipe_pending;
  _wipe_pending = _WIPE_NONE;
  if ((uint32_t)(millis() - _wipe_asked_ms) > _WIPE_CONFIRM_MS) {
    Serial.println("Too late: more than 15 s. Nothing done; type the word again.");
    return;
  }
  if (which == _WIPE_ERASE) {
    Serial.println("Setting NVM to 0xFF (factory fresh configuration)...");
    ConfigMemHelper_reset_config_mem();
  } else {
    Serial.println("Setting NVM to 0x00...");
    ConfigMemHelper_clear_config_mem();
  }
  Serial.println("COMPLETE. Rebooting...");
  Serial.flush();
  delay(100);
  rp2040.reboot();
}

// ==== Loop One for LCC processes ==========================
void loop() {

  NodeWatchdog_core0_tick();   // this loop's heartbeat, for the hardware watchdog (node_watchdog.h)

  if (Serial.available()) {

    char ch = (char)Serial.read();

    if (_wipe_pending != _WIPE_NONE && ch != 'Y' && ch != '\r' && ch != '\n') {
      _wipe_pending = _WIPE_NONE;
      Serial.println("Configuration wipe cancelled: nothing done");
    }

    switch (ch) {

      case 'h':
        Serial.println("'h': Help");
        Serial.println("'i': Resetting NVM to CDI default values");
        Serial.println("'erase': the configuration to 0xFF, then a reboot: the boot writes the CDI's defaults (confirm with 'Y')");
        Serial.println("'clear': the configuration to 0x00, then a reboot: zeros until 'i' (confirm with 'Y')");
        Serial.println("  Neither touches the node ID.");
        Serial.println("'p': Toggle Message Logging");
        Serial.println("'m': Toggle Config Mem read/write Logging");
        Serial.println("'s': Status of the logic, every conditional in use, the masts and the individual lamps");
        Serial.println("'v': Verify: compare the settings on the chip with the ones in memory");
        Serial.println("'f': Firmware: this image's identity and CRC, and the upgrade over LCC");
        Serial.println("'w': Watchdog: its state, and the longest turn of each loop since the last 'w'");
        Serial.println("'W0' / 'W1': stop loop() / loop1() on purpose, to test the watchdog (the board resets)");
        Serial.println("'N<12 hex digits>': Provision node identity, e.g. N05.01.01.01.94.22 or N050101019422 — confirm with 'Y'");
      break;
      case 'e':
      case 'c':
        _console_wipe_word(ch);   // "erase" or "clear", then 'Y' (above)
      break;
      case 'i':
        Serial.println("Resetting NVM to default values...");
        if (ConfigMemHelper_reset_and_write_default(OpenLcbUserConfig_node_id->id)) {  // all settings to the defaults
          NodeIdentity_write_eeprom_version(EEPROM_VERSION);  // this chip now matches the current layout
          Serial.println("Resetting NVM to default values COMPLETE");
        } else {
          Serial.println("*** not written to the chip");
        }
        Callbacks_settings_written();   // the logic takes them at once
        Callbacks_settings_done();
      break;
      case 'p':
        Serial.print("Toggling Message Logging...)");
        Serial.println();
        Callbacks_toggle_log_messages(); 
      break;
      case 'm':
        Serial.print("Toggling Config Mem Logging...");
        Serial.println();
        if (ConfigMemHelper_toggle_log_access()) {
          Serial.println("Logging Access");
        } else {
          Serial.println("Not Logging Access");
        }
      break;
      case 'f':
        NodeFirmware_print_status();
      break;
      case 'w':
        NodeWatchdog_print_status();
      break;
      case 'W': {   // 'W0' or 'W1'
        char which[4];
        size_t n = Serial.readBytesUntil('\n', which, sizeof(which) - 1);
        while (n > 0 && (which[n - 1] == '\r' || which[n - 1] == ' ')) {
          n--;
        }
        NodeWatchdog_hang((n == 1 && (which[0] == '0' || which[0] == '1')) ? (uint8_t)(which[0] - '0') : 2);
      }
      break;
      case 's':
        Callbacks_print_status();
      break;
      case 'v': {
        int32_t different = ConfigMemHelper_verify();
        if (different < 0) {
          Serial.println("Verify: *** the chip can't be read");
        } else {
          Serial.printf("Verify: %ld of %u bytes differ\n", (long)different, (unsigned)sizeof(config_mem_t));
        }
      }
      break;
      case 'N': {
        // The whole line, so nothing of it is left to run as other commands. The ID's 12 hex
        // digits may be split by dots, colons, dashes or spaces, as JMRI shows it: 05.01.01.01.94.1A.
        char line[48];
        size_t n = Serial.readBytesUntil('\n', line, sizeof(line));
        bool ok = n < sizeof(line);
        if (!ok) {
          while (Serial.available() && Serial.read() != '\n') {}   // the rest of a long line
        }
        uint64_t id = 0;
        int digits = 0;
        for (size_t i = 0; ok && i < n; i++) {
          const char c = line[i];
          if (c >= '0' && c <= '9') {
            id = (id << 4) | (uint64_t)(c - '0');
          } else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') {
            id = (id << 4) | (uint64_t)((c | 0x20) - 'a' + 10);
          } else {
            ok = (c == '.' || c == ':' || c == '-' || c == ' ' || c == '\r');
            continue;
          }
          digits++;
        }
        if (!ok || digits != 12) {
          Serial.println("Usage: N<12 hex digits>, e.g. N05.01.01.01.94.22 or N050101019422");
        } else {
          NodeIdentity_begin_provision(id);
          Serial.printf("Confirm with 'Y' to write node ID %02X.%02X.%02X.%02X.%02X.%02X\n",
                        (unsigned)(id >> 40) & 0xFF, (unsigned)(id >> 32) & 0xFF, (unsigned)(id >> 24) & 0xFF,
                        (unsigned)(id >> 16) & 0xFF, (unsigned)(id >> 8) & 0xFF, (unsigned)id & 0xFF);
        }
      }
      break;
      case 'Y':
        if (_wipe_pending != _WIPE_NONE) {
          _console_wipe_confirmed();   // reboots, unless too late
        } else if (NodeIdentity_provision_pending()) {
          if (NodeIdentity_confirm_provision()) {
            // Config memory (including node-ID-based default event IDs) was
            // written using whatever ID was active at the time — NODE_ID_DEFAULT
            // if this is a fresh board provisioned before its first boot's
            // defaults were ever written. Wipe to 0xFF (fresh) so
            // _check_for_nvm_initialization() rewrites the defaults next boot
            // using the just-provisioned real ID. Safe: the identity block
            // itself lives in the protected NVM region above CONFIG_MEM_SIZE,
            // untouched by this reset.
            ConfigMemHelper_reset_config_mem();
            Serial.println("Node identity written. Rebooting to regenerate event IDs from the new node ID...");
            delay(100);
            rp2040.reboot();
          } else {
            Serial.println("Failed to write node identity.");
          }
        } else {
          Serial.println("Nothing is waiting for 'Y' (N<node ID>, erase, clear).");
        }
      break;
    };
  }

  RPiPicoCanDriver_process_receive();

  OpenLcbConfig_run();

  Callbacks_run_logic();

  NodeFirmware_run();    // a firmware upgrade's "ready" retry and its 30 s timeout
}

// ==== Loop Two ==========================
// This node has nothing for Core 1 to do, but the watchdog needs its loop (LCC_NODE_STANDARD.md §8.1).
void loop1() {
  NodeWatchdog_core1_tick();   // this loop's heartbeat; feeds the hardware watchdog while loop() runs too
  delay(1);
}
