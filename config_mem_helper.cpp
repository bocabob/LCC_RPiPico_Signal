/*
 * config_mem_helper.cpp -- see config_mem_helper.h. From LCC_RPiPico_PixelLights' file of the same name.
 */

#include "Arduino.h"
#include <string.h>

#include "config_mem_helper.h"
#include "BoardSettings.h"
#include "callbacks.h"
#if I2C_DEVICESIZE == 65536
#include "cdi_layout_64kb.h"
#else
#include "cdi_layout.h"
#endif
#include "logic_node.h"
#include "node_watchdog.h"
#include "src/pico/rpi_pico_drivers.h"

// logic_settings.h against CDI.xml, or CDI_64KB.xml on a 64 KB chip (LCC_NODE_STANDARD.md §7). cdi_layout.h
// and cdi_layout_64kb.h are generated from them. The end of the space can't be used for this here: the live
// status, the CDI's last segment, is not a setting.
#define _STARTS(member, ADDR) \
  static_assert(offsetof(config_mem_t, member) == ADDR, #member ": where CDI.xml puts it (cdi_layout.h)")
#define _ENDS(next, END) \
  static_assert(offsetof(config_mem_t, next) == END, "CDI.xml's segment ends where " #next " starts (cdi_layout.h)")

_STARTS(name, CDI_NODE_ADDR);
_ENDS(resetControl, CDI_NODE_END);
_STARTS(resetControl, CDI_RESET_CONTROL_ADDR);
_ENDS(atStartup, CDI_RESET_CONTROL_END);
_STARTS(atStartup, CDI_LOGIC_SETTINGS_AT_STARTUP_ADDR);
_STARTS(waitSeconds, CDI_LOGIC_SETTINGS_WAIT_FOR_ANSWERS_ADDR);
_STARTS(clock, CDI_LOGIC_SETTINGS_CLOCK_ADDR);
_ENDS(spare1, CDI_LOGIC_SETTINGS_END);
_STARTS(circuitReceived, CDI_TRACK_CIRCUITS_RECEIVED_ADDR);
#if LOGIC_NODE_CIRCUITS == 8
_ENDS(circuitSent, CDI_TRACK_CIRCUITS_RECEIVED_END);
#else
_ENDS(signal, CDI_TRACK_CIRCUITS_RECEIVED_END);
#endif
_STARTS(circuitSent, CDI_TRACK_CIRCUITS_SENT_ADDR);
_ENDS(clockTime, CDI_TRACK_CIRCUITS_SENT_END);
_STARTS(clockTime, CDI_CLOCK_TIMES_ADDR);
_STARTS(clockTime[0].fromHour, CDI_CLOCK_TIMES_ADDR + 20);
_ENDS(line, CDI_CLOCK_TIMES_END);
_STARTS(line, CDI_LINES_ADDR);
_STARTS(line[0].onEvent, CDI_LINES_ADDR + 24);
_ENDS(spare2, CDI_LINES_END);
_STARTS(conditional, CDI_CONDITIONALS_ADDR);
#if LOGIC_NODE_CIRCUITS == 8
_ENDS(signal, CDI_CONDITIONALS_END);
#else
_ENDS(circuitReceived, CDI_CONDITIONALS_END);
#endif
// Signal (signal_node_spec.md 7.1).
_STARTS(signal.head, CDI_RULE_TO_ASPECT_ADDR);
_STARTS(signal.head[0].rule, CDI_RULE_TO_ASPECT_ADDR + 48);
_STARTS(signal.head[1], CDI_RULE_TO_ASPECT_ADDR + sizeof(SignalStoredHead));
_ENDS(signal.lampHead, CDI_RULE_TO_ASPECT_END);
_STARTS(signal.lampHead, CDI_INDIVIDUAL_LAMP_CONTROL_ADDR);
_STARTS(signal.lampHead[0].lamp[1], CDI_INDIVIDUAL_LAMP_CONTROL_ADDR + 2 + sizeof(SignalStoredLamp));
static_assert(sizeof(config_mem_t) == CDI_INDIVIDUAL_LAMP_CONTROL_END, "CDI.xml's lamp heads end where config_mem_t does");
static_assert(LOGIC_STATUS_ADDRESS == CDI_LIVE_STATUS_ADDR && LOGIC_STATUS_ADDRESS + LOGIC_STATUS_HEADER == CDI_LIVE_STATUS_CONDITIONALS_ADDR
              && LOGIC_STATUS_ADDRESS + LOGIC_STATUS_BYTES == CDI_LIVE_STATUS_END
              && LOGIC_STATUS_ADDRESS + 24 == CDI_LIVE_STATUS_LINES_ADDR && LOGIC_STATUS_ADDRESS + 40 == CDI_LIVE_STATUS_CLOCK_TIMES_ADDR
              && LOGIC_STATUS_ADDRESS + 48 == CDI_LIVE_STATUS_SIGNALS_ADDR
              && LOGIC_STATUS_ADDRESS + SIGNAL_STATUS_AT == CDI_LIVE_STATUS_SIGNAL_HEADS_ADDR
              && LOGIC_STATUS_ADDRESS + SIGNAL_STATUS_AT + SIGNAL_HEADS == CDI_LIVE_STATUS_LAMP_HEADS_ADDR,
              "the live status, where CDI.xml puts it");

// On the chip: the settings, the saved states, then the protected region.
static_assert(sizeof(config_mem_t) <= LOGIC_RECORDS_ADDRESS && LOGIC_RECORDS_ADDRESS + LOGIC_RECORDS * LOGIC_RECORD_BYTES <= CONFIG_MEM_SIZE,
              "the saved states lie between the settings and the protected region");
static_assert(LOGIC_RECORDS_ADDRESS % LOGIC_RECORD_BYTES == 0, "each saved record has pages of its own");

config_mem_t ConfigMemHelper_config_data;
bool ConfigMemHelper_chip_usable = false;
static bool _log_access = false;

bool ConfigMemHelper_toggle_log_access(void) {

  _log_access = !_log_access;

  return _log_access;
}

static void _log(const char *what, uint32_t address, uint16_t count) {

  if (_log_access) {
    Serial.printf("Config memory %s: address %lu, count %u\n", what, (unsigned long)address, count);
  }
}

// ---- The chip ------------------------------------------------------------------------------------

#define _PAGE 64   // a 24LC256's page. Larger chips have larger ones, which 64 divides.

bool ConfigMemHelper_read(void) {

  if (!ConfigMemHelper_chip_usable) {
    return false;
  }
  return RPiPicoDrivers_nvm_raw_read(0, (uint8_t *)&ConfigMemHelper_config_data, sizeof(config_mem_t)) == sizeof(config_mem_t);
}

void ConfigMemHelper_load_defaults(node_id_t node_id) {

  LogicNode_loadDefaults(&ConfigMemHelper_config_data, node_id);
}

bool ConfigMemHelper_reset_and_write_default(node_id_t node_id) {

  ConfigMemHelper_load_defaults(node_id);
  if (!ConfigMemHelper_chip_usable) {
    return false;
  }
  static_assert(sizeof(config_mem_t) % _PAGE == 0, "whole pages");
  for (uint32_t address = sizeof(config_mem_t); address > 0; ) {   // the first page last: see the .ino
    address -= _PAGE;
    NodeWatchdog_feed();
    if (!RPiPicoDrivers_nvm_write_page(address, (const uint8_t *)&ConfigMemHelper_config_data + address, _PAGE)) {
      Serial.println("*** writing the default settings to the chip failed");
      return false;
    }
  }
  return true;
}

static void _wipe(uint8_t value) {

  uint8_t page[_PAGE];
  memset(page, value, sizeof(page));

  static_assert(CONFIG_MEM_SIZE % _PAGE == 0, "the protected region starts on a page of its own");
  for (uint32_t address = 0; ConfigMemHelper_chip_usable && address < CONFIG_MEM_SIZE; address += _PAGE) {
    NodeWatchdog_feed();   // about 3 s in all, the watchdog's time
    if (!RPiPicoDrivers_nvm_write_page(address, page, _PAGE)) {
      Serial.println("*** wiping the settings chip failed");
      return;
    }
  }
}

void ConfigMemHelper_reset_config_mem(void) {

  _wipe(0xFF);
}

void ConfigMemHelper_clear_config_mem(void) {

  _wipe(0x00);
}

bool ConfigMemHelper_is_config_mem_reset(void) {

  uint8_t first = 0xFF;

  RPiPicoDrivers_nvm_raw_read(0, &first, 1);

  return first == 0xFF;
}

int32_t ConfigMemHelper_verify(void) {

  uint8_t page[_PAGE];
  int32_t different = 0;

  for (uint32_t address = 0; address < sizeof(config_mem_t); address += _PAGE) {
    NodeWatchdog_feed();
    if (!ConfigMemHelper_chip_usable || RPiPicoDrivers_nvm_raw_read(address, page, _PAGE) != _PAGE) {
      return -1;
    }
    const uint8_t *in_memory = (const uint8_t *)&ConfigMemHelper_config_data + address;
    for (int i = 0; i < _PAGE; i++) {
      different += (page[i] != in_memory[i]);
    }
  }
  return different;
}

// ---- From the bus --------------------------------------------------------------------------------

// Only the settings can be written. The library checks no more than the end of the space, which here is the
// end of the live status. A count of 0 makes the library answer that the write failed.
uint16_t ConfigMemHelper_config_mem_write(openlcb_node_t *openlcb_node, uint32_t address, uint16_t count, configuration_memory_buffer_t *buffer) {

  _log("write", address, count);

  if (!ConfigMemHelper_chip_usable || address >= sizeof(config_mem_t) || count > sizeof(config_mem_t) - address) {
    return 0;
  }
  if (RPiPicoDrivers_config_mem_write(openlcb_node, address, count, buffer) != count) {
    return 0;
  }
  memcpy((uint8_t *)&ConfigMemHelper_config_data + address, buffer, count);
  Callbacks_settings_written();

  return count;
}

// The settings from memory, or the live status. Nothing else can be read.
uint16_t ConfigMemHelper_config_mem_read(openlcb_node_t *openlcb_node, uint32_t address, uint16_t count, configuration_memory_buffer_t *buffer) {

  _log("read", address, count);

  if (address < sizeof(config_mem_t) && count <= sizeof(config_mem_t) - address) {
    memcpy(buffer, (const uint8_t *)&ConfigMemHelper_config_data + address, count);
    return count;
  }
  if (address >= LOGIC_STATUS_ADDRESS && address < LOGIC_STATUS_ADDRESS + LOGIC_STATUS_BYTES
      && count <= LOGIC_STATUS_ADDRESS + LOGIC_STATUS_BYTES - address) {
    Callbacks_read_status(address - LOGIC_STATUS_ADDRESS, (uint8_t *)buffer, count);
    return count;
  }
  return 0;
}
