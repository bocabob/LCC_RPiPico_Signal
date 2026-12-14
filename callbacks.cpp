/** \copyright
 * Copyright (c) 2025, Jim Kueneman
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
 * \file callbacks.cpp
 *
 * Everything between the LCC library and the logic and signals (logic_node.h). Nothing else in the
 * node calls the library's event functions or is called by them.
 *
 * @author Jim Kueneman, Bob Gamble
 * @date 31 Dec 2025 (LCC_RPiPico_PixelLights); the Logic node 12 Dec 2026; this node 14 Dec 2026
 */

#include "callbacks.h"
#include "config_mem_helper.h"
#include "logic_node.h"
#include "openlcb_user_config.h"
#include "BoardSettings.h"
#include "src/pico/rpi_pico_drivers.h"
#include "node_firmware.h"
#include "signal_pixels.h"

#include "Arduino.h"

#include "src/openlcb/openlcb_utilities.h"
#include "src/openlcb/openlcb_application.h"
#include "src/openlcb/openlcb_application_broadcast_time.h"

static int16_t _100ms_ticks = 0;

static bool _log_messages = false;
static bool _can_transmission_valid = false;

void Callbacks_initialize(void) {
}

bool Callbacks_toggle_log_messages(void) {

  Serial.print("Current State of Logging is: ");
  if (!_log_messages) {
    Serial.println("ON");
    _log_messages = true;
  } else {
    Serial.println("OFF");
    _log_messages = false;
  }

  return _log_messages;
}

// ---- The logic ---------------------------------------------------------------------------------------

static LogicNode _logic;

// The fast clock that the Clock setting chose at startup, 0 for none (logic_node_spec.md 5.1). The library
// keeps it from the clock's events, which never reach Callbacks_on_pc_event_report() (spec 9).
static const event_id_t _clocks[] = { BROADCAST_TIME_ID_DEFAULT_FAST_CLOCK, BROADCAST_TIME_ID_DEFAULT_REALTIME_CLOCK,
                                      BROADCAST_TIME_ID_ALTERNATE_CLOCK_1, BROADCAST_TIME_ID_ALTERNATE_CLOCK_2 };
static event_id_t _clock_id = 0;
static bool _ask_the_clock = false;

// The board's 16 lines: pins 1-4 and 7-10 of IO1, then of IO2 (spec 2). On a v3.0 board line 16 is the Blue
// button's pin; on a v2.95 board lines 14 and 15 are the Blue and Gold buttons' pins.
static const uint8_t _line_pin[LOGIC_NODE_LINES] = {
  IO1_PIN1, IO1_PIN2, IO1_PIN3, IO1_PIN4, IO1_PIN7, IO1_PIN8, IO1_PIN9, IO1_PIN10,
  IO2_PIN1, IO2_PIN2, IO2_PIN3, IO2_PIN4, IO2_PIN7, IO2_PIN8, IO2_PIN9, IO2_PIN10
};

static event_status_enum _status_of(uint8_t state) {

  return state == LOGIC_TRUE ? EVENT_STATUS_SET : state == LOGIC_FALSE ? EVENT_STATUS_CLEAR : EVENT_STATUS_UNKNOWN;
}

// LogicNodeHooks.send. Only while the node is logged in: after an alias conflict it logs in again, and
// what was to be sent waits until it has.
static bool _send(LogicMessage message, uint64_t event, uint8_t state) {

  openlcb_node_t *node = OpenLcbUserConfig_node_id;
  const event_status_enum status = _status_of(state);
  uint16_t mti = 0;

  if (!node || node->state.run_state != RUNSTATE_RUN) {
    return false;
  }

  switch (message) {
    case LOGIC_REPORT_EVENT:
      return OpenLcbApplication_send_event_pc_report(node, event);
    case LOGIC_ASK_PRODUCER:
      mti = MTI_PRODUCER_IDENTIFY;
    break;
    case LOGIC_SAY_CONSUMER:
      mti = status == EVENT_STATUS_SET ? MTI_CONSUMER_IDENTIFIED_SET
          : status == EVENT_STATUS_CLEAR ? MTI_CONSUMER_IDENTIFIED_CLEAR : MTI_CONSUMER_IDENTIFIED_UNKNOWN;
    break;
    case LOGIC_SAY_CONSUMER_OF_8:
      mti = MTI_CONSUMER_RANGE_IDENTIFIED;
      event = OpenLcbUtilities_generate_event_range_id(event, EVENT_RANGE_COUNT_8);
    break;
    case LOGIC_SAY_PRODUCER:
      mti = status == EVENT_STATUS_SET ? MTI_PRODUCER_IDENTIFIED_SET
          : status == EVENT_STATUS_CLEAR ? MTI_PRODUCER_IDENTIFIED_CLEAR : MTI_PRODUCER_IDENTIFIED_UNKNOWN;
    break;
  }
  return OpenLcbApplication_send_event_with_mti(node, event, mti);
}

// LogicNodeHooks.publish: the library's own lists, which it reads whenever it answers another node. It only
// does that from OpenLcbConfig_run(), in the same loop() as this, so it never sees a list half written.
static void _publish(const LogicNode *logic) {

  static_assert(USER_DEFINED_CONSUMER_COUNT >= LOGIC_NODE_EVENTS && USER_DEFINED_PRODUCER_COUNT >= LOGIC_NODE_EVENTS,
                "the library's lists hold the logic's (openlcb_user_config.h)");
  static_assert(USER_DEFINED_CONSUMER_RANGE_COUNT >= LOGIC_NODE_CIRCUITS + 2, "one range for each track circuit, two for the clock");
  static_assert(USER_DEFINED_PRODUCER_RANGE_COUNT >= SIGNAL_HEADS + 2, "one for each mast's track circuit, two for the clock");

  openlcb_node_t *node = OpenLcbUserConfig_node_id;

  OpenLcbApplication_clear_consumer_eventids(node);
  OpenLcbApplication_clear_consumer_ranges(node);
  OpenLcbApplication_clear_producer_eventids(node);
  OpenLcbApplication_clear_producer_ranges(node);

  // The clock's four ranges, as OpenLcbApplicationBroadcastTime_setup_consumer() registered them.
  if (_clock_id) {
    OpenLcbApplication_register_consumer_range(node, _clock_id | 0x0000, EVENT_RANGE_COUNT_32768);
    OpenLcbApplication_register_consumer_range(node, _clock_id | 0x8000, EVENT_RANGE_COUNT_32768);
    OpenLcbApplication_register_producer_range(node, _clock_id | 0x0000, EVENT_RANGE_COUNT_32768);
    OpenLcbApplication_register_producer_range(node, _clock_id | 0x8000, EVENT_RANGE_COUNT_32768);
  }

  // Signal: each mast's track circuit, when it can be one range (signal_node_spec.md 6).
  for (int head = 0; head < SIGNAL_HEADS; head++) {
    const uint64_t range = LogicNode_mastRange(logic, head);
    if (range) {
      OpenLcbApplication_register_producer_range(node, range, EVENT_RANGE_COUNT_8);
    }
  }

  for (int i = 0; i < logic->circuitCount; i++) {
    OpenLcbApplication_register_consumer_range(node, logic->circuit[i], EVENT_RANGE_COUNT_8);
  }
  for (int i = 0; i < logic->consumed.count; i++) {
    OpenLcbApplication_register_consumer_eventid(node, logic->consumed.event[i], _status_of(logic->consumed.state[i]));
  }
  for (int i = 0; i < logic->produced.count; i++) {
    OpenLcbApplication_register_producer_eventid(node, logic->produced.event[i], _status_of(logic->produced.state[i]));
  }
}

// LogicNodeHooks.save
static bool _save(uint16_t offset, const uint8_t bytes[LOGIC_PAGE_BYTES]) {

  return RPiPicoDrivers_nvm_write_page(LOGIC_RECORDS_ADDRESS + offset, bytes, LOGIC_PAGE_BYTES);
}

// LogicNodeHooks.setupLine. An input on when high has no pull-down: on the RP2350 a pull-down can hold an
// input high (erratum E9), so whatever drives the line must drive it both ways. Signal: a pixel string's
// pin belongs to the PIO while it is one.
static void _setup_line(uint8_t line, uint8_t function) {

  const bool pixels = function == LOGIC_LINE_PIXELS_RGB || function == LOGIC_LINE_PIXELS_GRB;
  SignalPixels_setup(line, _line_pin[line], pixels);
  if (pixels) {
    return;
  }
  switch (function) {
    case LOGIC_LINE_INPUT_LOW:
      pinMode(_line_pin[line], INPUT_PULLUP);
    break;
    case LOGIC_LINE_OUTPUT_HIGH:
    case LOGIC_LINE_OUTPUT_LOW:
      pinMode(_line_pin[line], OUTPUT);
    break;
    default:
      pinMode(_line_pin[line], INPUT);
    break;
  }
}

// LogicNodeHooks.readLine
static bool _read_line(uint8_t line) {

  return digitalRead(_line_pin[line]) == HIGH;
}

// LogicNodeHooks.writeLine
static void _write_line(uint8_t line, bool high) {

  digitalWrite(_line_pin[line], high ? HIGH : LOW);
}

// LogicNodeHooks.showPixels
static void _show_pixels(uint8_t line, const uint8_t *bytes, uint16_t count) {

  SignalPixels_show(line, bytes, count);
}

void Callbacks_start_logic(bool usable) {

  static const LogicNodeHooks hooks = { _send, _publish, _save, _setup_line, _read_line, _write_line, _show_pixels };
  static uint8_t records[LOGIC_RECORDS * LOGIC_RECORD_BYTES];

  if (usable && RPiPicoDrivers_nvm_raw_read(LOGIC_RECORDS_ADDRESS, records, sizeof(records)) != sizeof(records)) {
    usable = false;
  }
  // The Clock setting takes effect at startup: the library can't give a clock back once it has one.
  const uint8_t clock = ConfigMemHelper_config_data.clock;
  if (usable && clock >= 1 && clock <= 4) {
    _clock_id = _clocks[clock - 1];
    OpenLcbApplicationBroadcastTime_setup_consumer(OpenLcbUserConfig_node_id, _clock_id);
  }
  LogicNode_init(&_logic, &ConfigMemHelper_config_data, usable ? records : NULL, I2C_DEVICESIZE / 1024, &hooks);
}

void Callbacks_run_logic(void) {

  const broadcast_clock_state_t *clock = _clock_id ? OpenLcbApplicationBroadcastTime_get_clock(_clock_id) : NULL;

  // Asks the clock for the time once, after login, so that the clock times are known at startup.
  if (_ask_the_clock && OpenLcbUserConfig_node_id->state.run_state == RUNSTATE_RUN
      && OpenLcbApplicationBroadcastTime_send_query(OpenLcbUserConfig_node_id, _clock_id)) {
    _ask_the_clock = false;
  }
  if (clock) {
    LogicNode_clock(&_logic, clock->time.valid, clock->time.hour, clock->time.minute);
  }
  LogicNode_run(&_logic, millis());
}

void Callbacks_settings_written(void) {

  LogicNode_settingsWritten(&_logic, millis());
}

void Callbacks_settings_done(void) {

  LogicNode_settingsDone(&_logic);
}

void Callbacks_read_status(uint32_t offset, uint8_t *bytes, uint16_t count) {

  LogicNode_readStatus(&_logic, offset, bytes, count);
}

// Signal: the masts and the lamps under individual control (signal_node_spec.md 7.4).
static void print_signals(void) {

  const SignalEngine *signal = &_logic.signal;
  const SignalSettings *stored = &ConfigMemHelper_config_data.signal;

  Serial.printf("Signals: %u masts, %u lamps under individual control. Events lost %u, stopped by the chain limit: %u\n",
                signal->masts, signal->individualLamps, signal->eventsLost, signal->chainStopped);
  for (int h = 0; h < SIGNAL_HEADS; h++) {
    const SignalHead *head = &signal->head[h];
    if (head->mast == SIGNAL_NO_RULE) {
      continue;
    }
    const uint8_t rule = SignalEngine_rule(signal, h);
    Serial.printf("  Head %2d%s line %u pixel %2u: ", h + 1, head->mast == h ? "" : " (linked)", head->line, head->position);
    if (rule == SIGNAL_NO_RULE) {
      Serial.print("no rule yet");
    } else {
      Serial.printf("rule %u (name %u)", rule + 1, signal->head[head->mast].rule[rule].name);
    }
    Serial.printf("  %.32s\n", stored->head[h].description);
  }
  for (int n = 0; n < SIGNAL_LAMP_HEADS; n++) {
    for (int i = 0; i < SIGNAL_LAMPS; i++) {
      if (SignalEngine_lamp(signal, n, i) != 2) {
        Serial.printf("  Lamp head %2d lamp %d: %s  %.16s\n", n + 1, i + 1, SignalEngine_lamp(signal, n, i) ? "ON" : "off",
                      stored->lampHead[n].lamp[i].description);
      }
    }
  }
}

void Callbacks_print_status(void) {

  static const char *const phase[] = { "starting", "asking the layout", "starting the logic", "repeating what applies", "running" };
  static const char *const state[] = { "false", "true", "-" };
  int used = 0;

  Serial.printf("Logic: %s\n", _logic.stopped ? "STOPPED, the settings can't be used" : phase[_logic.engine.phase]);
  Serial.printf("  Events consumed %u, produced %u, not listed %u, lost %u. Last event %08lX%08lX\n",
                _logic.consumed.count + 8 * _logic.circuitCount, _logic.produced.count, _logic.notListed,
                _logic.engine.eventsLost, (unsigned long)(_logic.engine.lastEvent >> 32), (unsigned long)_logic.engine.lastEvent);
  Serial.printf("  Stopped by the chain limit: %u. Paused by the rate limit: %u. Failed state saves: %u\n",
                _logic.engine.chainStopped, _logic.engine.ratePaused, _logic.failedSaves);

  if (!_clock_id) {
    Serial.println("  Clock: none");
  } else if (!_logic.clockKnown) {
    Serial.println("  Clock: not heard from yet");
  } else {
    Serial.printf("  Clock: %02u:%02u. Clock times on:", _logic.clockHour, _logic.clockMinute);
    for (int i = 0; i < LOGIC_CLOCK_TIMES; i++) {
      if (_logic.clockTimesOn >> i & 1) {
        Serial.printf(" %d", i + 1);
      }
    }
    Serial.println();
  }
  Serial.print("  Lines:");
  for (int i = 0; i < LOGIC_NODE_LINES; i++) {
    const LogicLine *line = &_logic.line[i];
    const bool input = line->function == LOGIC_LINE_INPUT_LOW || line->function == LOGIC_LINE_INPUT_HIGH;
    const bool output = line->function == LOGIC_LINE_OUTPUT_HIGH || line->function == LOGIC_LINE_OUTPUT_LOW;
    Serial.printf(" %d%s", i + 1, input ? (line->on ? "in-ON" : "in-off") : output ? (line->on ? "out-ON" : "out-off")
                  : line->function == LOGIC_LINE_PIXELS_RGB || line->function == LOGIC_LINE_PIXELS_GRB ? "pixels"
                  : line->tooMany ? "pixels-NOT-DRIVEN" : "-");
  }
  Serial.println();

  for (int i = 0; i < LOGIC_NODE_CONDITIONALS; i++) {
    if (_logic.engine.conditional[i].group == LOGIC_GROUP_BLOCKED) {
      continue;
    }
    const LogicStatus status = LogicEngine_status(&_logic.engine, i);
    if (used++ == 0) {
      Serial.println("   No  V1     V2     Value  Stands  Delay ms  Description");
    }
    Serial.printf("  %3d  %-5s  %-5s  %-5s  %-6s  %8lu  %.32s\n", i + 1, state[status.variable1], state[status.variable2],
                  state[status.value], state[status.outcome], (unsigned long)status.delayLeftMs,
                  ConfigMemHelper_config_data.conditional[i].description);
  }
  if (used == 0) {
    Serial.println("  No conditionals in use");
  }
  print_signals();
}

// ---- From the library --------------------------------------------------------------------------------

// Every event on the bus, not only the ones in the node's lists: the engine looks for the conditionals that
// use it, so the ones that did not fit in the lists work too. The node's own events don't come back here.
void Callbacks_on_pc_event_report(openlcb_node_t *openlcb_node, event_id_t *event_id) {

  LogicNode_event(&_logic, *event_id);
}

// The library passes an unusable payload pointer here. The logic has no use for it.
void Callbacks_on_pc_event_report_with_payload(openlcb_node_t *openlcb_node, event_id_t *event_id, uint16_t count, event_payload_t *payload) {

  LogicNode_event(&_logic, *event_id);
}

// Producer Identified Valid: the answers to the questions at startup. At any other time the logic ignores it.
void Callbacks_on_producer_identified_set(openlcb_node_t *openlcb_node, event_id_t *event_id) {

  LogicNode_answer(&_logic, *event_id);
}

// "Update Complete" in JMRI's configuration window. Without it the settings take effect 3 s after the last write.
void Callbacks_update_complete(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *config_mem_operations_request_info) {

  Callbacks_settings_done();
}

void Callbacks_on_100ms_timer_callback(void) {
  
    if (!_can_transmission_valid) {

      if (_100ms_ticks > 10) {
   
        digitalWrite(LED_BUILTIN, !digitalReadFast(LED_BUILTIN)); // Toggle on LED for a heart beat

        _100ms_ticks = 0;  // Keep it on for 5 ticks (500ms)

      }

    } else {

      digitalWrite(LED_BUILTIN, LOW); // Turn off LED

      _can_transmission_valid = false;

    }

  _100ms_ticks++;
}

void Callbacks_on_can_rx_callback(can_msg_t *can_msg) {

  if (_log_messages) {
    gridconnect_buffer_t gridconnect;

    OpenLcbGridConnect_from_can_msg(&gridconnect, can_msg);

    unsigned int i = 0;
    Serial.print("Rx: ");
    while ((gridconnect[i] != 0x00) && (i < sizeof(gridconnect_buffer_t))) {
      Serial.print((char)gridconnect[i]);
      i++;
    }
    Serial.println();
  }

  _can_transmission_valid = true;
  digitalWrite(LED_BUILTIN, HIGH);
}

void Callbacks_on_can_tx_callback(can_msg_t *can_msg) {

  if (_log_messages) {
    gridconnect_buffer_t gridconnect;

    OpenLcbGridConnect_from_can_msg(&gridconnect, can_msg);

    unsigned int i = 0;
    Serial.print("Tx: ");
    while ((gridconnect[i] != 0x00) && (i < sizeof(gridconnect_buffer_t))) {
      Serial.print((char)gridconnect[i]);
      i++;
    }
    Serial.println();
  }

  _can_transmission_valid = true;
  digitalWrite(LED_BUILTIN, HIGH);
}

void Callbacks_alias_change_callback(uint16_t new_alias, node_id_t node_id) {

  // Print out the allocated Alias
  Serial.printf("Alias Allocation: 0x%03X  NodeID: 0x%04lX%08lX\n\n", new_alias, (unsigned long)(node_id >> 32), (unsigned long)node_id);
}

void Callbacks_operations_request_factory_reset(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *config_mem_operations_request_info) {

  ConfigMemHelper_reset_config_mem();   // the saved states too
  ConfigMemHelper_reset_and_write_default(OpenLcbUserConfig_node_id->id);
  Callbacks_settings_written();
  Callbacks_settings_done();

  Serial.println("Factory Reset from LCC: the defaults are written");
}

// Firmware upgrade over LCC, JMRI's Download Firmware: node_firmware.h (2026-12-07, from the Booster's;
// LCC_RPiPico_Common/node_backport_plan.md Phase 2).
void Callbacks_write_firemware(openlcb_statemachine_info_t *statemachine_info, config_mem_write_request_info_t *config_mem_write_request_info, write_result_t write_result) {

  NodeFirmware_write(statemachine_info, config_mem_write_request_info, write_result);
}

void Callbacks_freeze(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *config_mem_operations_request_info) {

  NodeFirmware_freeze(statemachine_info, config_mem_operations_request_info);
}

void Callbacks_unfreeze(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *config_mem_operations_request_info) {

  NodeFirmware_unfreeze(statemachine_info, config_mem_operations_request_info);
}

// The library has announced the node's events. Now the logic starts (logic_node_spec.md 6).
bool Callbacks_on_login_complete(openlcb_node_t *openlcb_node) {

  LogicNode_online(&_logic, millis());
  _ask_the_clock = _clock_id != 0 && !_logic.stopped;

  return true;
}
