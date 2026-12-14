/*
 * signal_engine.h -- the Signal node's signal heads and lamps: masts that show a rule's aspect, lamps
 * that are turned on and off one by one, and the pixel strings that light them. The settings are those
 * of an RR-CirKits Signal LCC-32H ("Rule to Aspect" and "Individual Lamp Control"), so its masts can
 * move here. Section numbers refer to signal_node_spec.md.
 *
 * Plain C with no Arduino or LCC includes, so it runs in the PC tests (test/run_tests.py). logic_node.c
 * connects it to the logic engine, the lines and the bus. Nothing here waits.
 */
#ifndef SIGNAL_ENGINE_H
#define SIGNAL_ENGINE_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SIGNAL_HEADS 32
#define SIGNAL_RULES 16                 /* of a mast */
#define SIGNAL_LAMPS 3                  /* of a head: one pixel's three channels */
#define SIGNAL_LAMP_HEADS 32
#define SIGNAL_LINES 16                 /* the board's lines; up to SIGNAL_STRINGS drive pixel strings */
#define SIGNAL_STRINGS 4                /* the RP2350's PIO can run four at once */
#define SIGNAL_POSITIONS 64             /* pixels on one string */
#define SIGNAL_FRAME_BYTES (SIGNAL_POSITIONS * 3)
#define SIGNAL_FRAME_MS 10              /* how often the lamps are worked out again (3.4) */
#define SIGNAL_REFRESH_MS 1000          /* a string is sent again this often, changed or not */
#define SIGNAL_OUTGOING_SIZE 64         /* events waiting for room on the bus */
#define SIGNAL_CHAIN_LIMIT 16           /* events one starting event leads to through the masts (3.2) */
#define SIGNAL_NO_RULE 0xFF

/* Flash rates and effects (3.4), ours: the 32H's manual gives no times. */
#define SIGNAL_SLOW_MS 2000             /* a whole flash, on and off */
#define SIGNAL_MEDIUM_MS 1000
#define SIGNAL_FAST_MS 500
#define SIGNAL_STROBE_MS 40
#define SIGNAL_TRANSITION_MS 500        /* Transition down */
#define SIGNAL_RED_FLASH_MS 250         /* H2 Red Flash */
#define SIGNAL_FADE_UP_MS 150           /* Incandescent */
#define SIGNAL_FADE_DOWN_MS 250

/* Signal Processing. */
enum { SIGNAL_DISABLED, SIGNAL_ENABLED, SIGNAL_LINKED };
/* Lamp Fade. */
enum { SIGNAL_FADE_NONE, SIGNAL_FADE_INCANDESCENT };
/* Lamp Phase (A-B) - Flash Rate. */
enum {
    SIGNAL_PHASE_NOT_USED, SIGNAL_A_SLOW, SIGNAL_A_MEDIUM, SIGNAL_A_FAST, SIGNAL_STEADY,
    SIGNAL_B_SLOW, SIGNAL_B_MEDIUM, SIGNAL_B_FAST
};
/* Effect. */
enum { SIGNAL_EFFECT_NONE, SIGNAL_TRANSITION_DOWN, SIGNAL_RED_FLASH, SIGNAL_STROBE };
/* Lamp Assignment. */
enum { SIGNAL_BY_HEAD, SIGNAL_INDIVIDUAL };
/* How a line's pixels take their bytes (5.2's Functions 5 and 6). */
enum { SIGNAL_NOT_PIXELS, SIGNAL_RGB, SIGNAL_GRB };

/* ------------------------------------------------- the settings as stored (7) */

typedef struct {
    uint8_t phase, effect;
} SignalStoredAppearance;

typedef struct {
    uint8_t name;                       /* 0 Disabled, 1 to 32 the rule's name */
    uint8_t speed;                      /* sent to the track circuit, 0 Stop to 7 Clear */
    uint8_t setAspect[8], aspectSet[8], aspectCleared[8];
    SignalStoredAppearance appearance[SIGNAL_LAMPS];
} SignalStoredRule;

typedef struct {
    uint8_t processing, position, line;     /* line 1 to 16 */
    char description[32];
    uint8_t link[8];
    uint8_t fade, intensity[SIGNAL_LAMPS], spare;
    SignalStoredRule rule[SIGNAL_RULES];
} SignalStoredHead;

typedef struct {
    char description[16];
    uint8_t on[8], off[8];
    uint8_t fade, assignment, phase, intensity;
} SignalStoredLamp;

typedef struct {
    uint8_t position, line;
    SignalStoredLamp lamp[SIGNAL_LAMPS];
} SignalStoredLampHead;

typedef struct {
    SignalStoredHead head[SIGNAL_HEADS];
    SignalStoredLampHead lampHead[SIGNAL_LAMP_HEADS];
} SignalSettings;

static_assert(sizeof(SignalStoredRule) == 32, "one rule");
static_assert(offsetof(SignalStoredHead, rule) == 48, "a head's rules");
static_assert(sizeof(SignalStoredHead) == 560, "one signal head");
static_assert(sizeof(SignalStoredLamp) == 36, "one lamp");
static_assert(sizeof(SignalStoredLampHead) == 110, "one lamp head");
static_assert(sizeof(SignalSettings) == 21440, "the signal settings");

/* The masts' rules and the lamps' states, for the saved records (8). */
#define SIGNAL_STATES_BYTES (SIGNAL_HEADS + (SIGNAL_LAMP_HEADS * SIGNAL_LAMPS + 7) / 8)

/* ------------------------------------------------------------ the engine */

typedef struct {
    uint64_t setAspect, aspectSet, aspectCleared;
    uint8_t name, speed;
} SignalRule;

typedef struct {
    /* From the settings. */
    uint8_t processing;
    uint8_t mast;                       /* the mast's first head, or SIGNAL_NO_RULE when it is in none */
    uint8_t line, position;             /* 1 to 16 and 1 to 64; 0: not shown */
    uint8_t fade, intensity[SIGNAL_LAMPS];
    uint8_t phase[SIGNAL_RULES][SIGNAL_LAMPS], effect[SIGNAL_RULES][SIGNAL_LAMPS];
    uint64_t link;                      /* a mast's first head: its track circuit's Stop event */
    SignalRule rule[SIGNAL_RULES];      /* a mast's first head: the mast's rules */

    /* A mast's first head: what it shows. */
    uint8_t current, previous;          /* rules, SIGNAL_NO_RULE for none */
    bool startEffect;

    /* Every head. */
    uint8_t effectLamps;                /* one bit for each lamp that lights alone after a change */
    uint32_t effectFrom, effectMs;
    uint16_t level[SIGNAL_LAMPS];       /* 0 to SIGNAL_FULL: how far a fading lamp has come on */
} SignalHead;

typedef struct {
    uint64_t on, off;
    uint8_t fade, phase, intensity;
    bool individual;                    /* Lamp Assignment is Individual Control */
    bool lit;                           /* turned on by its events */
    uint16_t level;
} SignalLamp;

typedef struct {
    uint8_t line, position;
    SignalLamp lamp[SIGNAL_LAMPS];
} SignalLampHead;

typedef struct {
    uint64_t event;
    uint8_t chain;
} SignalOutgoing;

#define SIGNAL_FULL 1024

typedef struct {
    /* For the node to read. */
    bool changed;                       /* a mast or a lamp changed: the lists' states, to publish */
    bool statesChanged;                 /* something to save; the node sets it false again */
    uint16_t eventsLost;                /* the outgoing queue was full, or the chain limit was reached */
    uint8_t chainStopped;               /* the last mast (its first head, 1-32) stopped by the chain limit */
    uint8_t masts, individualLamps;     /* in use */

    /* The engine's own. */
    SignalHead head[SIGNAL_HEADS];
    SignalLampHead lampHead[SIGNAL_LAMP_HEADS];
    uint8_t order[SIGNAL_LINES];        /* SIGNAL_NOT_PIXELS, SIGNAL_RGB or SIGNAL_GRB */
    uint8_t frame[SIGNAL_LINES][SIGNAL_FRAME_BYTES];
    uint32_t sentAt[SIGNAL_LINES];
    bool unsent[SIGNAL_LINES];
    uint32_t now;                       /* of the last frame */
    bool rendered;
    SignalOutgoing outgoing[SIGNAL_OUTGOING_SIZE];
    uint8_t outgoingFirst, outgoingCount;
} SignalEngine;

void SignalEngine_init(SignalEngine *engine);

/*
 * Takes the settings. Safe at any time: a mast keeps its aspect if its first head and that rule are
 * still in use, and a lamp its state if it is still under individual control.
 */
void SignalEngine_load(SignalEngine *engine, const SignalSettings *settings);

/* A line drives a pixel string, with its bytes in this order, or none (SIGNAL_NOT_PIXELS). */
void SignalEngine_setLine(SignalEngine *engine, uint8_t line, uint8_t order);

/*
 * An event that happened: from the bus, from this node's conditionals or inputs, or one of the
 * engine's own after it was sent. chain is how many of the engine's own events led to it; 0 for any
 * other. Returns whether a mast or a lamp changed.
 */
bool SignalEngine_event(SignalEngine *engine, uint64_t event, uint8_t chain);

/* The events to send, first to last: Aspect Cleared, Aspect is Set and the track speed. */
bool SignalEngine_nextEvent(const SignalEngine *engine, uint64_t *event, uint8_t *chain);
void SignalEngine_eventSent(SignalEngine *engine);

/*
 * Works the lamps out for time now and fills the frames. Call it every SIGNAL_FRAME_MS or so.
 * Returns the lines whose frame is to be sent (one bit each): changed, or not sent for SIGNAL_REFRESH_MS.
 */
uint16_t SignalEngine_render(SignalEngine *engine, uint32_t now);
const uint8_t *SignalEngine_frame(const SignalEngine *engine, uint8_t line);

/* SIGNAL_STATES_BYTES, for the saved records. Restoring sends nothing and starts no effect. */
void SignalEngine_saveStates(const SignalEngine *engine, uint8_t *bytes);
void SignalEngine_restoreStates(SignalEngine *engine, const uint8_t *bytes);

/* For the lists and the status page. The rule a head shows, as its mast does: 0 to 15, or SIGNAL_NO_RULE. */
uint8_t SignalEngine_rule(const SignalEngine *engine, uint8_t head);
/* A lamp of a lamp head: 0 off, 1 on, 2 not under individual control. */
uint8_t SignalEngine_lamp(const SignalEngine *engine, uint8_t lampHead, uint8_t lamp);

#ifdef __cplusplus
}
#endif

#endif
