/*
 * logic_settings.h -- the Signal node's settings as they are stored: configuration space 253 from
 * address 0, the same bytes in memory and on the settings chip. The layout is section 7 of
 * LCC_RPiPico_Common/logic_node_spec.md, the Logic node's, with the signal heads and lamp heads of
 * signal_node_spec.md 7 after it. CDI.xml shows it to JMRI, and config_mem_helper.cpp checks at
 * compile time that the two agree.
 *
 * Numbers of more than one byte are stored high byte first, as LCC does, so they are byte arrays
 * here. Plain C with no Arduino or LCC includes: logic_node.c and its PC tests use it too.
 *
 * There are two layouts, one for each chip size (8.1). BoardSettings.h's I2C_DEVICESIZE chooses:
 * 32768 for a 24LC256 or MB85RC256V, 65536 for a 24LC512 or MB85RC512T. CDI.xml is the 32 KB
 * layout and CDI_64KB.xml the 64 KB one.
 */
#ifndef LOGIC_SETTINGS_H
#define LOGIC_SETTINGS_H

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

#include "BoardSettings.h"              /* I2C_DEVICESIZE */
#include "signal_engine.h"              /* SignalSettings */

#if I2C_DEVICESIZE == 65536
#define LOGIC_NODE_CONDITIONALS 128
#define LOGIC_NODE_CIRCUITS 64          /* track circuits received */
#elif I2C_DEVICESIZE == 32768
#define LOGIC_NODE_CONDITIONALS 64
#define LOGIC_NODE_CIRCUITS 32          /* Signal: the Logic node has 8 (signal_node_spec.md 7.1) */
#else
#error "The Signal node needs a 32 KB or 64 KB settings chip: set I2C_DEVICESIZE in BoardSettings.h"
#endif

typedef struct {
    uint8_t trigger, source, speed, number;
    uint8_t trueEvent[8], falseEvent[8];
} LogicStoredVariable;

typedef struct {
    uint8_t send;
    uint8_t event[8];
} LogicStoredAction;

typedef struct {
    char description[32];
    uint8_t group;
    LogicStoredVariable variable1;
    uint8_t function;
    LogicStoredVariable variable2;
    uint8_t whenTrue, whenFalse;
    uint8_t delay[2], delayUnits, retriggerable;
    LogicStoredAction action[4];
} LogicStoredConditional;

typedef struct {
    char description[16];
    uint8_t link[8];                    /* the sending circuit's Stop event */
} LogicStoredCircuit;

typedef struct {
    char name[63], description[64];
    uint8_t resetControl;

    uint8_t atStartup, waitSeconds;
    uint8_t clock;                      /* 0 none, 1 default fast clock, 2 real time, 3 and 4 alternates */
    uint8_t spare1[13];

    uint8_t unused[192];                /* where the Logic node's 32 KB layout has its track circuits received */
    struct {
        char description[16];
        uint8_t event[8][8];            /* one for each speed */
    } circuitSent[8];

    struct {
        char description[16];
        uint8_t spare[4];
        uint8_t fromHour, fromMinute, untilHour, untilMinute;
    } clockTime[8];
    struct {
        char description[16];
        uint8_t function, time[2], spare[5];
        uint8_t onEvent[8], offEvent[8];
    } line[16];

    uint8_t spare2[240];
    LogicStoredConditional conditional[LOGIC_NODE_CONDITIONALS];
    LogicStoredCircuit circuitReceived[LOGIC_NODE_CIRCUITS];   /* Signal: after the conditionals on both chips */
    SignalSettings signal;              /* Signal: the 32H's Rule to Aspect and Individual Lamp Control */
} LogicSettings;

/* The map of 7.1. Nothing here may move once a node is in use. */
static_assert(offsetof(LogicSettings, resetControl) == 127, "Reset Control");
static_assert(offsetof(LogicSettings, atStartup) == 128, "logic settings");
static_assert(offsetof(LogicSettings, circuitSent) == 336, "track circuits sent");
static_assert(offsetof(LogicSettings, clockTime) == 976, "clock times");
static_assert(offsetof(LogicSettings, line) == 1168, "lines");
static_assert(offsetof(LogicSettings, conditional) == 2048, "conditionals");
static_assert(sizeof(LogicStoredConditional) == 116, "one conditional");
static_assert(sizeof(LogicStoredCircuit) == 24, "one track circuit received");
#if I2C_DEVICESIZE == 32768
static_assert(offsetof(LogicSettings, circuitReceived) == 9472, "track circuits received");
static_assert(offsetof(LogicSettings, signal) == 10240, "signal heads");
static_assert(sizeof(LogicSettings) == 31680, "the end of the settings");
#else
static_assert(offsetof(LogicSettings, circuitReceived) == 16896, "track circuits received");
static_assert(offsetof(LogicSettings, signal) == 18432, "signal heads");
static_assert(sizeof(LogicSettings) == 39872, "the end of the settings");
#endif

/*
 * The four saved state records (8.3), on the chip but not in the CDI. One is written a page at a
 * time: the chip's page, 64 bytes on a 24LC256 and 128 on a 24LC512. A record is a whole number of
 * pages and starts on one, so no page is shared by two records. Signal: a record is 256 bytes on
 * both chips, for the masts' rules and the lamps (signal_node_spec.md 8).
 */
#define LOGIC_RECORDS 4
#define LOGIC_RECORD_BYTES 256
#if I2C_DEVICESIZE == 32768
#define LOGIC_RECORDS_ADDRESS 31680     /* Signal: the last 1 KB below the protected bytes */
#define LOGIC_PAGE_BYTES 64
#else
#define LOGIC_RECORDS_ADDRESS 64256
#define LOGIC_PAGE_BYTES 128
#endif
static_assert(sizeof(LogicSettings) <= LOGIC_RECORDS_ADDRESS, "the records come after the settings");
static_assert(LOGIC_RECORDS_ADDRESS + LOGIC_RECORDS * LOGIC_RECORD_BYTES <= I2C_DEVICESIZE - 64,
              "the records come before the protected bytes");

/* The live status page (7.4): read-only, from memory, above any chip's addresses. Signal: after the
   conditionals, what each head shows and each lamp head's lamps (signal_node_spec.md 7.4). */
#define LOGIC_STATUS_ADDRESS 0x100000
#define LOGIC_STATUS_HEADER 64
#define SIGNAL_STATUS_AT (LOGIC_STATUS_HEADER + 8 * LOGIC_NODE_CONDITIONALS)
#define LOGIC_STATUS_BYTES (SIGNAL_STATUS_AT + SIGNAL_HEADS + SIGNAL_LAMP_HEADS * SIGNAL_LAMPS)

#endif
