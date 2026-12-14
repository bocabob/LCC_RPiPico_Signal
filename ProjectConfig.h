/*
 * ProjectConfig.h — select the target board hardware.
 *
 * Uncomment exactly ONE board line.  Everything else (pin assignments,
 * I2C buses, CAN SPI pins) is derived automatically from this choice.
 *
 *  LCC_BOARD_NODE_V30   →  v3.0 board  (CAN gp0-4, I2C1 gp6/7, Blue/Gold buttons on gp5/gp28)
 *  LCC_BOARD_NODE_V295  →  v2.95 board (CAN gp0-4, I2C1 gp6/7, Blue/Gold buttons on gp21/gp22,
 *                          IO2 pin 10 on gp26)
 *
 * This node needs a v3.0 or v2.95 board (logic_node_spec.md §2, signal_node_spec.md 2).
 */

// #define LCC_BOARD_NODE_V30  // v3.0 board (current generic NODE board)
#define LCC_BOARD_NODE_V295  // v2.95 board
