/*
 * logic_node.h -- what the Signal node does around its engines (logic_engine.h, signal_engine.h):
 * loads the settings, lists the events the node consumes and produces, starts up, saves the states
 * through a power cut and fills the live status page. Section numbers refer to
 * LCC_RPiPico_Common/logic_node_spec.md; the Signal node's additions, marked "Signal:", to
 * signal_node_spec.md. The names stay the Logic node's, so the two are easy to compare.
 *
 * Plain C with no Arduino or LCC includes, so it runs in the PC tests (test/run_tests.py).
 * callbacks.cpp connects it to the LCC library and the .ino calls it. Everything runs on Core 0,
 * from loop() and the library's callbacks, and nothing here waits.
 *
 * Order of calls: LogicNode_init() in setup(), LogicNode_online() when the node has logged in, and
 * LogicNode_clock() and LogicNode_run() from every loop().
 */
#ifndef LOGIC_NODE_H
#define LOGIC_NODE_H

#include "logic_engine.h"
#include "logic_settings.h"
#include "signal_engine.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LOGIC_NODE_EVENTS 255           /* of each kind; the library's list counter is 8 bits (9) */

#define LOGIC_SETTLE_MS 3000            /* settings take effect this long after the last write (7.5) */
#define LOGIC_MESSAGE_GAP_MS 10         /* between questions at startup, and between announcements */
#define LOGIC_SAVE_AFTER_MS 3000        /* states are saved this long after the last change (8.3), */
#define LOGIC_SAVE_LATEST_MS 10000      /* but at most this long after the first */

#define LOGIC_NODE_LINES 16
#define LOGIC_LINE_UNIT_MS 10           /* a line's Time is in these units (5.2) */
#define LOGIC_LINE_DEBOUNCE_MS 30       /* an input's debounce when its Time is 0 */

/* A line's Function (5.2). Signal: 5 and 6 drive a pixel string (signal_node_spec.md 5.2). */
enum {
    LOGIC_LINE_UNUSED, LOGIC_LINE_INPUT_LOW, LOGIC_LINE_INPUT_HIGH, LOGIC_LINE_OUTPUT_HIGH, LOGIC_LINE_OUTPUT_LOW,
    LOGIC_LINE_PIXELS_RGB, LOGIC_LINE_PIXELS_GRB
};

typedef enum {
    LOGIC_REPORT_EVENT,                 /* the event itself */
    LOGIC_ASK_PRODUCER,                 /* Identify Producer */
    LOGIC_SAY_CONSUMER,                 /* Consumer Identified */
    LOGIC_SAY_CONSUMER_OF_8,            /* Consumer Range Identified: this event and the seven after it */
    LOGIC_SAY_PRODUCER                  /* Producer Identified */
} LogicMessage;

typedef struct LogicNode LogicNode;

typedef struct {
    /* Puts a message on the bus. state is for the two Identified messages: LOGIC_TRUE is Valid,
       LOGIC_FALSE is Invalid, LOGIC_NONE is Unknown. False when there is no room; it is tried again. */
    bool (*send)(LogicMessage message, uint64_t event, uint8_t state);
    /* The event lists or their states changed. */
    void (*publish)(const LogicNode *node);
    /* Writes one page of the saved records. offset counts from LOGIC_RECORDS_ADDRESS. */
    bool (*save)(uint16_t offset, const uint8_t bytes[LOGIC_PAGE_BYTES]);
    /* Line 0 to 15: sets its pin up for its Function, reads an input (true is high), sets an output. */
    void (*setupLine)(uint8_t line, uint8_t function);
    bool (*readLine)(uint8_t line);
    void (*writeLine)(uint8_t line, bool high);
    /* Signal: sends a pixel string's bytes, three for each pixel in the order they go down the wire. */
    void (*showPixels)(uint8_t line, const uint8_t *bytes, uint16_t count);
} LogicNodeHooks;

/* The events the node consumes or produces, each once. */
typedef struct {
    uint8_t count;
    uint64_t event[LOGIC_NODE_EVENTS];
    uint8_t state[LOGIC_NODE_EVENTS];   /* as for LogicNodeHooks.send */
    bool isNew[LOGIC_NODE_EVENTS];      /* still to be announced */
} LogicEventList;

/* One of the board's lines, with its settings as they were when they took effect. */
typedef struct {
    uint8_t function;                   /* as its pin is set up; 0xFF before the first time */
    bool on;                            /* what the line says now */
    bool known;                         /* an input: read since startup, or since its Function changed */
    bool reading;                       /* an input: on or off as last read, before the debounce */
    bool pulsing;
    uint8_t unsent;                     /* an input: its event still to go out, 0 none, 1 Off, 2 On */
    uint32_t since;                     /* when the reading last changed, or the pulse started */
    uint32_t timeMs;                    /* debounce or pulse */
    uint64_t onEvent, offEvent;
    bool tooMany;                       /* Signal: a pixel string past the first four, not driven */
} LogicLine;

struct LogicNode {
    /* To read. */
    LogicEngine engine;
    SignalEngine signal;
    LogicEventList consumed, produced;
    uint64_t circuit[LOGIC_NODE_CIRCUITS];      /* consumed too, as ranges of eight events */
    uint8_t circuitCount;
    LogicLine line[LOGIC_NODE_LINES];
    bool clockKnown;                    /* the fast clock, from LogicNode_clock() */
    uint8_t clockHour, clockMinute;
    uint8_t clockTimesOn, clockTimesKnown;      /* one bit for each clock time */
    uint16_t notListed;                 /* uses of events that did not fit in the lists */
    uint8_t failedSaves;
    bool stopped;                       /* the settings can't be used, so nothing runs */
    bool online;

    /* This module's own. */
    const LogicSettings *settings;
    const LogicNodeHooks *hooks;
    uint8_t chipKb;
    LogicEventList previous;
    bool circuitIsNew[LOGIC_NODE_CIRCUITS];
    uint8_t variableAt[LOGIC_NODE_CONDITIONALS][2][2];  /* where each setting's event is in the lists */
    uint8_t actionAt[LOGIC_NODE_CONDITIONALS][4];
    uint8_t lineAt[LOGIC_NODE_LINES][2];        /* its Off and On events: consumed by an output, produced by an input */
    uint8_t ruleAt[SIGNAL_HEADS][SIGNAL_RULES][3];  /* Signal: a mast's Set Aspect, Aspect is Set and Aspect Cleared */
    uint8_t linkAt[SIGNAL_HEADS];       /* Signal: the track speed a mast sends now */
    uint8_t lampAt[SIGNAL_LAMP_HEADS][SIGNAL_LAMPS][2];     /* Signal: Lamp Off and Lamp On */
    uint32_t frameAt;                   /* Signal: when the lamps were last worked out */
    uint16_t clockFrom[LOGIC_CLOCK_TIMES], clockUntil[LOGIC_CLOCK_TIMES];  /* minutes after midnight */
    bool linesChanged, outputsChanged;  /* to publish, and to save */
    uint32_t now;                       /* of the last LogicNode_run() */
    bool settingsWaiting, settingsDone, announcing;
    uint32_t settingsWrittenAt, lastMessageAt;
    uint16_t question;
    bool unsaved, saving;
    uint32_t firstChangeAt, lastChangeAt, sequence;
    uint8_t slot, page;
    uint8_t record[LOGIC_RECORD_BYTES];
    uint8_t status[LOGIC_STATUS_BYTES];
};

/* The settings of a new node. Every event setting gets its own event ID from the node ID (7.3). */
void LogicNode_loadDefaults(LogicSettings *settings, uint64_t nodeId);

/*
 * settings stays in use, so it must stay where it is. records are the saved state records as read
 * from the chip. With records NULL the settings can't be trusted: the node is stopped, and only its
 * status page works.
 */
void LogicNode_init(LogicNode *node, const LogicSettings *settings, const uint8_t *records, uint8_t chipKb,
                    const LogicNodeHooks *hooks);

/* The node has logged in and announced the events in its lists. */
void LogicNode_online(LogicNode *node, uint32_t now);

/* The fast clock that the Clock setting chose, as the library keeps it. known is false until it has
   been heard from, and always for Clock "None". */
void LogicNode_clock(LogicNode *node, bool known, uint8_t hour, uint8_t minute);

/* From the bus: an event, and a Producer Identified Valid. */
void LogicNode_event(LogicNode *node, uint64_t event);
void LogicNode_answer(LogicNode *node, uint64_t event);

/* The settings changed in memory. They take effect after LOGIC_SETTLE_MS, or at once when done. */
void LogicNode_settingsWritten(LogicNode *node, uint32_t now);
void LogicNode_settingsDone(LogicNode *node);

void LogicNode_run(LogicNode *node, uint32_t now);

/* Signal: a mast's track circuit that can be one range of eight produced events; 0 when it can't. */
uint64_t LogicNode_mastRange(const LogicNode *node, uint8_t head);

/* Copies count bytes of the status page. offset + count is at most LOGIC_STATUS_BYTES. */
void LogicNode_readStatus(LogicNode *node, uint32_t offset, uint8_t *bytes, uint16_t count);

#ifdef __cplusplus
}
#endif

#endif
