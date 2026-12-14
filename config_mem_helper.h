/*
 * config_mem_helper.h -- the settings on the chip, and their copy in memory (LCC_NODE_STANDARD.md §7).
 *
 * Everything reads the copy in memory. Writes from JMRI go to the chip and to the copy. The layout is
 * logic_settings.h's, which config_mem_helper.cpp checks against CDI.xml when it is compiled.
 */
#ifndef CONFIG_MEM_HELPER_H
#define CONFIG_MEM_HELPER_H

#include <stdbool.h>
#include <stdint.h>

#include "logic_settings.h"
#include "src/openlcb/openlcb_types.h"

typedef LogicSettings config_mem_t;

#ifdef __cplusplus
extern "C" {
#endif

extern config_mem_t ConfigMemHelper_config_data;

// Set false when the chip can't be used (RPiPicoDrivers_nvm_check_size()): then nothing reads or writes it.
extern bool ConfigMemHelper_chip_usable;

// The chip to memory. The wait between chunks that the other nodes have is only needed for writes.
extern bool ConfigMemHelper_read(void);

// The defaults, in memory only, or in memory and on the chip.
extern void ConfigMemHelper_load_defaults(node_id_t node_id);
extern bool ConfigMemHelper_reset_and_write_default(node_id_t node_id);

// Every byte below the protected region to 0xFF or 0x00, on the chip only. That includes the saved states.
extern void ConfigMemHelper_reset_config_mem(void);
extern void ConfigMemHelper_clear_config_mem(void);

// Whether the chip's first byte is 0xFF: never initialized, or wiped with "erase".
extern bool ConfigMemHelper_is_config_mem_reset(void);

// How many bytes of the settings on the chip differ from memory, or -1 if it can't be read.
extern int32_t ConfigMemHelper_verify(void);

// The library's reads and writes of configuration space 253.
extern uint16_t ConfigMemHelper_config_mem_write(openlcb_node_t *openlcb_node, uint32_t address, uint16_t count, configuration_memory_buffer_t *buffer);
extern uint16_t ConfigMemHelper_config_mem_read(openlcb_node_t *openlcb_node, uint32_t address, uint16_t count, configuration_memory_buffer_t *buffer);

extern bool ConfigMemHelper_toggle_log_access(void);

#ifdef __cplusplus
}
#endif

#endif // CONFIG_MEM_HELPER_H
