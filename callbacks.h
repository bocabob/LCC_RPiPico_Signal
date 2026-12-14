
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
 * \file callbacks.h
 *
 *
 * @author Jim Kueneman
 * @date 31 Dec 2025
 */

// This is a guard condition so that contents of this file are not included
// more than once.
#ifndef __CALLBACKS__
#define __CALLBACKS__

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "src/openlcb/openlcb_types.h"
#include "src/drivers/canbus/can_types.h"
#include "src/openlcb/openlcb_gridconnect.h"

#ifdef __cplusplus
extern "C"
{
#endif /* __cplusplus */

    extern void Callbacks_initialize(void);

    extern void Callbacks_on_100ms_timer_callback(void);

    extern void Callbacks_on_can_rx_callback(can_msg_t *can_msg);

    extern void Callbacks_on_can_tx_callback(can_msg_t *can_msg);

    extern void Callbacks_alias_change_callback(uint16_t new_alias, node_id_t node_id);

    extern void Callbacks_operations_request_factory_reset(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *config_mem_operations_request_info);

    extern void Callbacks_write_firemware(openlcb_statemachine_info_t *statemachine_info, config_mem_write_request_info_t *config_mem_write_request_info, write_result_t write_result);
    
    extern void Callbacks_freeze(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *config_mem_operations_request_info);
    
    extern void Callbacks_unfreeze(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *config_mem_operations_request_info);

    extern void Callbacks_update_complete(openlcb_statemachine_info_t *statemachine_info, config_mem_operations_request_info_t *config_mem_operations_request_info);

    extern void Callbacks_on_pc_event_report(openlcb_node_t *openlcb_node, event_id_t *event_id);

    extern void Callbacks_on_pc_event_report_with_payload(openlcb_node_t *openlcb_node, event_id_t *event_id, uint16_t count, event_payload_t *payload);

    extern void Callbacks_on_producer_identified_set(openlcb_node_t *openlcb_node, event_id_t *event_id);

    extern bool Callbacks_toggle_log_messages(void);

    extern bool Callbacks_on_login_complete(openlcb_node_t *openlcb_node);

    // ---- The logic (logic_node.h), for the .ino and config_mem_helper.cpp ----

    // setup(), once the settings are in memory. Reads the saved states. Not "usable": the settings could
    // not be read from the chip, so the logic stays stopped and only its status can be read.
    extern void Callbacks_start_logic(bool usable);

    // Every loop(). It does a little at a time and never waits, apart from one page of saved states on the
    // chip (5 ms at the most).
    extern void Callbacks_run_logic(void);

    // The settings in memory changed. They take effect 3 s after the last write; "done" makes it now.
    extern void Callbacks_settings_written(void);
    extern void Callbacks_settings_done(void);

    // The live status page (logic_node_spec.md 7.4), for the library's reads of it, and the console's 's'.
    extern void Callbacks_read_status(uint32_t offset, uint8_t *bytes, uint16_t count);
    extern void Callbacks_print_status(void);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* __CALLBACKS__ */
