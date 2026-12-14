/*
 * test_logic_node.c -- tests of logic_node.c with the engine, on a PC. Run them with run_tests.py.
 * The bus, the clock and the settings chip are simulated here. What the LCC library and the board do
 * is not covered: that is what the bench steps in the README are for.
 *
 * Event IDs are short names packed into 64 bits, as in the engine's tests. play() takes a script of
 * "input:output" pairs. An input is an event from the bus, or a time in milliseconds to wait until;
 * the output is what must go out on the bus because of it, with commas in between. What goes out
 * while waiting is written with its time, "GRN@2500". A question to the layout (Identify Producer)
 * is written "?Bocc"; announcements are "+Bocc" for consumed and "*RED" for produced events.
 */
#include "../logic_node.h"

#include <string.h>

int putchar(int c);

#define NODE_ID 0x050101019422u

static LogicSettings settings;
static LogicNode node;
static uint8_t chip[LOGIC_RECORDS * LOGIC_RECORD_BYTES];
#define PAGES (LOGIC_RECORD_BYTES / LOGIC_PAGE_BYTES)  /* written for one record */
static int pagesUntilPowerCut;          /* writes after this many are lost; -1 is never */
static bool chipWorks;
static int pageWrites, publishes;
static bool busHasRoom;
static uint32_t now;
static int used;                        /* conditionals added */

static char sent[8000];
static unsigned sentLength;
static bool showTimes;
static const char *testName;
static int checks, failures;

/* -------------------------------------------------------------- results */

static void print(const char *text)
{
    while (*text) putchar(*text++);
}

static void printNumber(unsigned long number)
{
    if (number > 9) printNumber(number / 10);
    putchar((int)('0' + number % 10));
}

static void append(char c)
{
    if (sentLength < sizeof sent - 1) sent[sentLength++] = c;
    sent[sentLength] = 0;
}

static void appendNumber(uint32_t number)
{
    if (number > 9) appendNumber(number / 10);
    append((char)('0' + number % 10));
}

static void check(const char *what, const char *expected)
{
    checks++;
    if (strcmp(sent, expected) != 0) {
        failures++;
        print("FAILED  "); print(testName); print("\n    at "); print(what);
        print("\n    expected  "); print(*expected ? expected : "nothing");
        print("\n    got       "); print(*sent ? sent : "nothing"); putchar('\n');
    }
    sentLength = 0;
    sent[0] = 0;
}

static void checkNumber(const char *what, unsigned long got, unsigned long expected)
{
    checks++;
    if (got == expected) return;
    failures++;
    print("FAILED  "); print(testName); print("\n    "); print(what);
    print(": expected "); printNumber(expected); print(", got "); printNumber(got); putchar('\n');
}

/* ------------------------------------------------------- bus and chip */

static uint64_t eventId(const char *name)
{
    uint64_t event = 0;
    int shift = 56;
    for (; name && *name && *name != '+' && *name != ':'; name++, shift -= 8) event |= (uint64_t)(uint8_t)*name << shift;
    if (name && *name == '+') event += (uint64_t)(name[1] - '0');
    return event;
}

static bool sendToBus(LogicMessage message, uint64_t event, uint8_t state)
{
    if (!busHasRoom) return false;
    if (sentLength) append(',');
    if (message == LOGIC_ASK_PRODUCER) append('?');
    if (message == LOGIC_SAY_CONSUMER || message == LOGIC_SAY_CONSUMER_OF_8) append('+');
    if (message == LOGIC_SAY_PRODUCER) append('*');
    for (int shift = 56; shift >= 0; shift -= 8) {
        const uint8_t c = (uint8_t)(event >> shift);
        if (c >= ' ') append((char)c);
        else if (c) { append('+'); append((char)('0' + c)); }
    }
    if (message == LOGIC_SAY_CONSUMER_OF_8) { append('/'); append('8'); }
    if (message >= LOGIC_SAY_CONSUMER && state != LOGIC_NONE) append(state == LOGIC_TRUE ? '!' : '-');
    if (showTimes) { append('@'); appendNumber(now); }
    return true;
}

static void countPublish(const LogicNode *which)
{
    if (which == &node) publishes++;
}

static bool savePage(uint16_t offset, const uint8_t bytes[LOGIC_PAGE_BYTES])
{
    if (!chipWorks) return false;
    pageWrites++;
    if (pagesUntilPowerCut == 0) return true;
    if (pagesUntilPowerCut > 0) pagesUntilPowerCut--;
    memcpy(chip + offset, bytes, LOGIC_PAGE_BYTES);
    return true;
}

/* The board's lines: what each pin is set up as, the level on an input, the level of an output. */
static uint8_t pinFunction[LOGIC_NODE_LINES];
static bool pinLevel[LOGIC_NODE_LINES];

static void setupPin(uint8_t line, uint8_t function)
{
    pinFunction[line] = function;
}

static bool readPin(uint8_t line)
{
    return pinLevel[line];
}

static void writePin(uint8_t line, bool high)
{
    pinLevel[line] = high;
}

/* Signal: the pixel strings, as last sent, and how many times each was. */
static uint8_t shown[LOGIC_NODE_LINES][SIGNAL_FRAME_BYTES];
static int shows[LOGIC_NODE_LINES];

static void showPixels(uint8_t line, const uint8_t *bytes, uint16_t count)
{
    memcpy(shown[line], bytes, count);
    shows[line]++;
}

static const LogicNodeHooks hooks = { sendToBus, countPublish, savePage, setupPin, readPin, writePin, showPixels };

/* ------------------------------------------------------------ settings */

typedef struct { const char *yes, *no; int trigger, source, speed, number; } Variable;
typedef struct { int send; const char *event; } Action;
typedef struct {
    int group, function, whenTrue, whenFalse, delay, units, retrigger;
    Variable v1, v2;
    Action actions[4];
} Settings;

static void putEvent(uint8_t *bytes, uint64_t event)
{
    for (int i = 0; i < 8; i++) bytes[i] = (uint8_t)(event >> (56 - 8 * i));
}

static void putVariable(LogicStoredVariable *stored, const Variable *variable)
{
    stored->trigger = (uint8_t)variable->trigger;
    stored->source = (uint8_t)variable->source;
    stored->speed = (uint8_t)variable->speed;
    stored->number = (uint8_t)variable->number;
    putEvent(stored->trueEvent, eventId(variable->yes));
    putEvent(stored->falseEvent, eventId(variable->no));
}

static void store(int index, const Settings *s)
{
    LogicStoredConditional *stored = &settings.conditional[index];
    stored->group = (uint8_t)s->group;
    stored->function = (uint8_t)s->function;
    putVariable(&stored->variable1, &s->v1);
    putVariable(&stored->variable2, &s->v2);
    stored->whenTrue = (uint8_t)s->whenTrue;
    stored->whenFalse = (uint8_t)s->whenFalse;
    stored->delay[0] = (uint8_t)(s->delay >> 8);
    stored->delay[1] = (uint8_t)s->delay;
    stored->delayUnits = (uint8_t)s->units;
    stored->retriggerable = (uint8_t)s->retrigger;
    for (int a = 0; a < 4; a++) {
        stored->action[a].send = (uint8_t)s->actions[a].send;
        putEvent(stored->action[a].event, eventId(s->actions[a].event));
    }
}

#define SETTINGS(...) (&(Settings){ .group = LOGIC_GROUP_LAST, .function = LOGIC_V1_ONLY, .whenFalse = LOGIC_EVALUATE, __VA_ARGS__ })
#define ADD(...) store(used++, SETTINGS(__VA_ARGS__))
#define GROUP .group = LOGIC_GROUP_GROUP
#define SEND(...) .actions = { __VA_ARGS__ }
#define NOW(name) { LOGIC_IMMEDIATELY, name }
#define LATER(name) { LOGIC_AFTER_DELAY, name }

static void addMast(void)
{
    ADD(GROUP, .v1 = { "Bocc", "Bclr" }, SEND(NOW("RED")));
    ADD(GROUP, .v1 = { "Cocc", "Cclr" }, SEND(NOW("YEL")));
    ADD(.function = LOGIC_NULL, SEND(NOW("GRN")));
}

/* ------------------------------------------------------------- the node */

#define STEP_MS 5                       /* how often loop() runs, in these tests. What starts in one run
                                           is evaluated in the next, 5 ms later. */

static void newTest(const char *name)
{
    testName = name;
    LogicNode_loadDefaults(&settings, NODE_ID);
    settings.atStartup = 0;             /* most tests need no startup questions */
    memset(chip, 0xFF, sizeof chip);
    chipWorks = busHasRoom = true;
    pagesUntilPowerCut = -1;
    used = 0;
    now = 1000;
    memset(pinFunction, 0xFF, sizeof pinFunction);
    memset(pinLevel, 1, sizeof pinLevel);          /* inputs on when low are off */
    showTimes = false;
    sentLength = 0;
    sent[0] = 0;
}

static void boot(void)
{
    LogicNode_init(&node, &settings, chip, I2C_DEVICESIZE / 1024, &hooks);
    LogicNode_online(&node, now);
    LogicNode_run(&node, now);
}

static void wait(uint32_t until)
{
    while (now < until) {
        now += STEP_MS;
        LogicNode_run(&node, now);
    }
}

/* The power comes back, and everything in memory is gone. The clock starts again at 1000. */
static void powerCut(void)
{
    pagesUntilPowerCut = -1;
    now = 1000;
    boot();
}

static void play(const char *script)
{
    char expected[600];
    while (*script) {
        const char *input = script;
        unsigned n = 0;
        uint32_t until = 0;
        while (*script != ':') {
            until = until * 10 + (uint32_t)(*script - '0');
            script++;
        }
        for (script++; *script && *script != ' '; script++) expected[n++] = *script;
        expected[n] = 0;
        while (*script == ' ') script++;

        showTimes = *input >= '0' && *input <= '9';
        if (showTimes) {
            wait(until);
        } else {
            LogicNode_event(&node, eventId(input));
            LogicNode_run(&node, now);
        }
        check(input, expected);
    }
}

static unsigned long statusNumber(uint32_t offset, int count);

static uint8_t stateOf(const LogicEventList *list, const char *name)
{
    for (int i = 0; i < list->count; i++)
        if (list->event[i] == eventId(name)) return list->state[i];
    return 99;
}

/* ---------------------------------------------------------------- tests */

static uint64_t eventAt(uint32_t address)
{
    uint64_t event = 0;
    for (int i = 0; i < 8; i++) event = event << 8 | ((const uint8_t *)&settings)[address + (uint32_t)i];
    return event;
}

static void testDefaults(void)
{
    newTest("Defaults");
    LogicNode_loadDefaults(&settings, NODE_ID);
    const uint64_t base = (uint64_t)NODE_ID << 16;
    checkNumber("line 1 On", eventAt(1168 + 24) == base + 0x0100, 1);
    checkNumber("line 16 Off", eventAt(1168 + 15 * 40 + 32) == base + 0x011F, 1);
    checkNumber("circuit 8 Clear", eventAt(336 + 7 * 80 + 16 + 56) == base + 0x023F, 1);
    checkNumber("circuit 1 Link is blank", eventAt(offsetof(LogicSettings, circuitReceived) + 16) == 0, 1);
    checkNumber("conditional 1, V1 true", eventAt(2048 + 37) == base + 0x1000, 1);
    checkNumber("conditional 1, V2 false", eventAt(2048 + 66) == base + 0x1003, 1);
    checkNumber("conditional 64, action 4", eventAt(2048 + 63 * 116 + 108) == base + 0x1000 + 63 * 8 + 7, 1);
    checkNumber("At Startup", settings.atStartup, 1);
    checkNumber("wait", settings.waitSeconds, 3);
    checkNumber("Action when False", settings.conditional[63].whenFalse, LOGIC_EVALUATE);
#if I2C_DEVICESIZE == 65536
    checkNumber("conditional 128, action 4", eventAt(2048 + 127 * 116 + 108) == base + 0x1000 + 127 * 8 + 7, 1);
    checkNumber("track circuits received after the conditionals", offsetof(LogicSettings, circuitReceived), 16896);
    checkNumber("circuit 64 Link is blank", eventAt(16896 + 63 * 24 + 16) == 0, 1);
    checkNumber("where 32 KB has them, nothing", eventAt(144 + 16) == 0, 1);
#endif

    boot();
    checkNumber("consumed", node.consumed.count, 0);
    checkNumber("produced", node.produced.count, 0);
    showTimes = true;
    wait(6000);
    check("nothing to say", "");
    checkNumber("running after the wait", node.engine.phase, LOGIC_RUNNING);
}

static void testMast(void)
{
    newTest("Mast");
    addMast();
    boot();
    checkNumber("consumed", node.consumed.count, 4);
    checkNumber("produced", node.produced.count, 3);
    checkNumber("Bocc before", stateOf(&node.consumed, "Bocc"), LOGIC_NONE);
    play("Bclr:GRN Cocc:YEL Bocc:RED Cclr: other: Bclr:GRN Cocc:YEL");
    checkNumber("Bocc", stateOf(&node.consumed, "Bocc"), LOGIC_FALSE);
    checkNumber("Bclr", stateOf(&node.consumed, "Bclr"), LOGIC_TRUE);
    checkNumber("Cocc", stateOf(&node.consumed, "Cocc"), LOGIC_TRUE);
    checkNumber("RED", stateOf(&node.produced, "RED"), LOGIC_NONE);
    checkNumber("YEL", stateOf(&node.produced, "YEL"), LOGIC_TRUE);
    checkNumber("GRN", stateOf(&node.produced, "GRN"), LOGIC_NONE);
}

static void addGate(void)
{
    ADD(.v1 = { "APP", "CLR" }, .whenFalse = LOGIC_SEND_EXIT, .delay = 3000,
        SEND({ LOGIC_IMMEDIATE_IF_TRUE, "FLASH_ON" }, { LOGIC_DELAYED_IF_TRUE, "GATE_DN" },
             { LOGIC_IMMEDIATE_IF_FALSE, "GATE_UP" }));
    ADD(.v1 = { "APP", "CLR" }, .whenFalse = LOGIC_SEND_EXIT, .delay = 4, .units = LOGIC_SECONDS,
        SEND({ LOGIC_DELAYED_IF_FALSE, "FLASHOFF" }));
    ADD(.v1 = { "APP", "CLR", LOGIC_TRIGGER_MATCH }, .delay = 30, .units = LOGIC_SECONDS, .retrigger = 1,
        SEND({ LOGIC_DELAYED_IF_TRUE, "CLR" }));
}

static void testGate(void)
{
    newTest("Crossing gate, normal");
    addGate();
    boot();
    checkNumber("APP and CLR once each", node.consumed.count, 2);
    play("APP:FLASH_ON");
    checkNumber("GATE_DN, still to come", stateOf(&node.produced, "GATE_DN"), LOGIC_NONE);
    play("11000:GATE_DN@4000");
    checkNumber("GATE_DN, sent", stateOf(&node.produced, "GATE_DN"), LOGIC_TRUE);
    play("CLR:GATE_UP 60000:FLASHOFF@15000");

    newTest("Crossing gate, the train backs out");
    addGate();
    boot();
    play("APP:FLASH_ON 60000:GATE_DN@4000,CLR@31000,GATE_UP@31000,FLASHOFF@35000");
}

static void testSettings(void)
{
    newTest("Settings take effect after a while");
    boot();
    addMast();
    LogicNode_settingsWritten(&node, now);
    wait(2500);
    LogicNode_settingsWritten(&node, now);
    play("5495:");
    checkNumber("not yet", node.consumed.count, 0);
    play("6000:+Bclr@5500,+Bocc@5510,+Cclr@5520,+Cocc@5530,*RED@5540,*YEL@5550,*GRN@5560");
    play("Bocc:RED");

    newTest("Settings take effect at once when JMRI is done");
    boot();
    addMast();
    LogicNode_settingsWritten(&node, now);
    LogicNode_settingsDone(&node);
    play("Bocc:RED 1100:+Bclr-@1010,+Bocc!@1020,+Cclr@1030,+Cocc@1040,*RED!@1050,*YEL@1060,*GRN@1070");

    newTest("Only new events are announced, and only edited conditionals lose their states");
    addMast();
    ADD(.v1 = { "A", "a" }, .delay = 2000, SEND(LATER("X")));
    boot();
    play("Bclr:GRN A:");
    putEvent(settings.conditional[1].variable1.trueEvent, eventId("Docc"));
    LogicNode_settingsWritten(&node, now);
    LogicNode_settingsDone(&node);
    play("5000:+Docc@1010,X@3000");
    checkNumber("Bclr is still known", stateOf(&node.consumed, "Bclr"), LOGIC_TRUE);
    play("Cocc: Docc:YEL");
    LogicNode_settingsDone(&node);
    play("6000:");

    newTest("An edit before the last one was announced");
    boot();
    addMast();
    LogicNode_settingsWritten(&node, now);
    LogicNode_settingsDone(&node);
    play("1020:+Bclr@1010,+Bocc@1020");
    ADD(.v1 = { "A", 0 }, SEND(NOW("X")));
    LogicNode_settingsWritten(&node, now);
    LogicNode_settingsDone(&node);
    play("2000:+Cclr@1030,+Cocc@1040,+A@1050,*RED@1060,*YEL@1070,*GRN@1080,*X@1090");

    newTest("A busy bus");
    addMast();
    boot();
    busHasRoom = false;
    play("Bocc:");
    busHasRoom = true;
    play("1005:RED@1005");

    newTest("What is not in use is not listed");
    ADD(.group = LOGIC_GROUP_BLOCKED, .v1 = { "A", "a" }, SEND(NOW("X")));
    ADD(.v1 = { "B", "b" }, .v2 = { "C", "c" }, SEND(NOW("Y"), { LOGIC_DONT_SEND, "Z" }));
    ADD(.v1 = { "D", "d", .source = LOGIC_SOURCE_CONDITIONAL, .number = 2 }, SEND(NOW("Y")));
    boot();
    checkNumber("consumed", node.consumed.count, 2);
    checkNumber("produced", node.produced.count, 1);
}

static void testCircuits(void)
{
    newTest("Track circuits");
    putEvent(settings.circuitReceived[0].link, eventId("RX"));
    putEvent(settings.circuitReceived[1].link, eventId("RX"));
    putEvent(settings.circuitReceived[2].link, eventId("TX+3"));
    ADD(.v1 = { .source = LOGIC_SOURCE_CIRCUIT_1, .speed = 5 }, SEND(NOW("APPR")));
    settings.atStartup = 1;
    boot();
    checkNumber("one range", node.circuitCount, 1);
    checkNumber("and eight events", node.consumed.count, 8);
    play("1200:?RX@1010,?RX+1@1020,?RX+2@1030,?RX+3@1040,?RX+4@1050,?RX+5@1060,?RX+6@1070,?RX+7@1080,"
         "?TX+3@1090,?TX+4@1100,?TX+5@1110,?TX+6@1120,?TX+7@1130,?TX+8@1140,?TX+9@1150,?TX+:@1160");
    LogicNode_answer(&node, eventId("RX+5"));
    LogicNode_answer(&node, eventId("TX+4"));
    play("5000:APPR@4165");
    checkNumber("TX+4", stateOf(&node.consumed, "TX+4"), LOGIC_TRUE);
    checkNumber("TX+3", stateOf(&node.consumed, "TX+3"), LOGIC_FALSE);
    play("RX+5: RX+7: RX+5:APPR");

    newTest("The last track circuit, by Number");
    putEvent(settings.circuitReceived[LOGIC_NODE_CIRCUITS - 1].link, eventId("RZ"));
    ADD(.v1 = { .source = LOGIC_SOURCE_CIRCUIT, .number = LOGIC_NODE_CIRCUITS, .speed = 2 }, SEND(NOW("SLOW")));
    ADD(.v1 = { .source = LOGIC_SOURCE_CIRCUIT, .number = LOGIC_NODE_CIRCUITS + 1 }, SEND(NOW("NEVER")));
    boot();
    checkNumber("one range", node.circuitCount, 1);
    play("RZ+2:SLOW RZ+0: RZ+2:SLOW");
    wait(now + 5000);
    powerCut();
    checkNumber("its speed is remembered", node.engine.speed[LOGIC_NODE_CIRCUITS - 1], 2);
    checkNumber("and V1 with it", LogicEngine_status(&node.engine, 0).variable1, LOGIC_TRUE);
    play("RZ+2: RZ+3: RZ+2:SLOW");

    newTest("A new Link is announced");
    boot();
    putEvent(settings.circuitReceived[7].link, eventId("RX"));
    LogicNode_settingsWritten(&node, now);
    LogicNode_settingsDone(&node);
    play("2000:+RX/8@1010");
    LogicNode_settingsWritten(&node, now);
    LogicNode_settingsDone(&node);
    play("3000:");
}

/* Test 19 of the spec: the mast, power lost with yellow standing. */
static void mastWithYellow(int atStartup)
{
    newTest("Startup");
    addMast();
    boot();
    play("Bclr:GRN Cocc:YEL");
    wait(5000);
    settings.atStartup = (uint8_t)atStartup;
    powerCut();
}

#define QUESTIONS "?Bclr@1010,?Bocc@1020,?Cclr@1030,?Cocc@1040"

static void testStartup(void)
{
    mastWithYellow(0);
    play("9000:");
    play("Cclr:GRN");

    mastWithYellow(1);
    play("2000:" QUESTIONS);
    checkNumber("asking", node.engine.phase, LOGIC_ASKING);
    LogicNode_answer(&node, eventId("Bclr"));
    LogicNode_answer(&node, eventId("Cocc"));
    play("9000:");
    checkNumber("running", node.engine.phase, LOGIC_RUNNING);
    checkNumber("YEL still stands", stateOf(&node.produced, "YEL"), LOGIC_TRUE);

    mastWithYellow(1);
    play("2000:" QUESTIONS);
    LogicNode_answer(&node, eventId("Bocc"));
    LogicNode_answer(&node, eventId("Cclr"));
    play("9000:RED@4045");
    LogicNode_answer(&node, eventId("Bclr"));       /* too late to count */
    play("9500: Bclr:GRN");

    mastWithYellow(2);
    play("9000:" QUESTIONS ",YEL@4045");

    mastWithYellow(1);
    settings.waitSeconds = 1;
    busHasRoom = false;                             /* the questions wait for room on the bus */
    play("3000:");
    busHasRoom = true;
    play("4000:?Bclr@3005,?Bocc@3015,?Cclr@3025,?Cocc@3035");
    LogicNode_answer(&node, eventId("Bocc"));
    play("9000:RED@4040");

    newTest("A new node asks and finds out");
    addMast();
    settings.atStartup = 1;
    boot();
    play("2000:" QUESTIONS);
    LogicNode_answer(&node, eventId("Bocc"));
    play("9000:RED@4045");
}

static void testSaving(void)
{
    newTest("When states are saved");
    ADD(.v1 = { "A", "a" }, SEND(NOW("X")));
    boot();
    pageWrites = 0;
    wait(20000);
    checkNumber("nothing changed", (unsigned long)pageWrites, 0);
    play("A:X 22995:");
    checkNumber("5 ms early", (unsigned long)pageWrites, 0);
    wait(23005 + 5 * PAGES);
    checkNumber("one record", (unsigned long)pageWrites, PAGES);
    wait(40000);
    checkNumber("and no more", (unsigned long)pageWrites, PAGES);

    pageWrites = 0;
    for (int i = 0; i < 20; i++) {                  /* a change every second, for 20 seconds */
        LogicNode_event(&node, eventId(i % 2 ? "A" : "a"));
        wait(now + 1000);
        if (i == 9) checkNumber("within 10 seconds", (unsigned long)pageWrites, 0);
        if (i == 10) checkNumber("after 10 seconds", (unsigned long)pageWrites, PAGES);
    }
    wait(now + 5000);
    checkNumber("twice in 20 seconds", (unsigned long)pageWrites, 2 * PAGES);

    newTest("A power cut while saving");
    ADD(.v1 = { "A", "a" }, SEND(NOW("X")));
    ADD(.v1 = { "B", "b" }, SEND(NOW("Y")));
    boot();
    const char *const event[] = { "A", "B", "a", "b" };
    for (int round = 0; round < 10; round++) {      /* all four places in turn, more than twice */
        LogicNode_event(&node, eventId(event[round % 4]));
        wait(now + 5000);
        const bool a = round % 4 < 2, b = round % 4 == 1 || round % 4 == 2;
        LogicNode_event(&node, eventId(a ? "a" : "A"));
        pagesUntilPowerCut = round % 2;             /* the next record is lost, or half written */
        wait(now + 5000);
        powerCut();
        checkNumber("A as it was before", stateOf(&node.consumed, "A"), a ? LOGIC_TRUE : round < 2 ? 99 : LOGIC_FALSE);
        checkNumber("B as it was before", stateOf(&node.consumed, "B"), b ? LOGIC_TRUE : round == 0 ? LOGIC_NONE : LOGIC_FALSE);
    }

    newTest("Sequence numbers wrap around");
    ADD(.v1 = { "A", "a" }, SEND(NOW("X")));
    boot();
    node.sequence = 0xFFFFFFFD;
    for (int round = 0; round < 7; round++) {
        LogicNode_event(&node, eventId(round % 2 ? "a" : "A"));
        wait(now + 5000);
        powerCut();
        checkNumber("the newest", stateOf(&node.consumed, "A"), round % 2 ? LOGIC_FALSE : LOGIC_TRUE);
    }

    newTest("A chip that does not write");
    ADD(.v1 = { "A", "a" }, SEND(NOW("X")));
    boot();
    chipWorks = false;
    play("A:X");
    wait(8000);
    checkNumber("failed twice", node.failedSaves, 2);
    chipWorks = true;
    wait(12000);
    powerCut();
    checkNumber("saved in the end", stateOf(&node.consumed, "A"), LOGIC_TRUE);
    checkNumber("counted since power-up", node.failedSaves, 0);

    newTest("A power cut before startup is done");
    addMast();
    boot();
    play("Bclr:GRN");
    wait(5000);
    settings.atStartup = 1;
    settings.waitSeconds = 20;
    powerCut();
    wait(2000);
    LogicNode_answer(&node, eventId("Bocc"));
    wait(15000);
    sentLength = 0;                     /* the questions */
    settings.waitSeconds = 3;
    powerCut();
    play("2000:" QUESTIONS);
    LogicNode_answer(&node, eventId("Bocc"));       /* so this must still count as a change */
    play("9000:RED@4045");
}

static unsigned long statusNumber(uint32_t offset, int count)
{
    uint8_t bytes[8];
    unsigned long number = 0;
    LogicNode_readStatus(&node, offset, bytes, (uint16_t)count);
    for (int i = 0; i < count; i++) number = number << 8 | bytes[i];
    return number;
}

static void testStatus(void)
{
    newTest("Status page");
    settings.atStartup = 1;
    ADD(.v1 = { "A", "a" }, .function = LOGIC_AND, .v2 = { "B", "b" }, .delay = 70, .units = LOGIC_SECONDS, SEND(LATER("X")));
    ADD(.v1 = { "P", "Q" }, SEND(NOW("Q")));
    ADD(.v1 = { "Q", "P" }, SEND(NOW("P")));
    LogicNode_init(&node, &settings, chip, 32, &hooks);
    checkNumber("starting", statusNumber(0, 1), 0);
    LogicNode_online(&node, now);
    LogicNode_run(&node, now);
    checkNumber("asking", statusNumber(0, 1), 1);
    wait(6000);
    checkNumber("running", statusNumber(0, 1), 2);
    checkNumber("in use", statusNumber(1, 1), 3);
    checkNumber("consumed", statusNumber(2, 2), 6);
    checkNumber("produced", statusNumber(4, 2), 3);
    checkNumber("not listed", statusNumber(6, 2), 0);
    checkNumber("clock hour", statusNumber(12, 1), 255);
    checkNumber("chip", statusNumber(15, 1), 32);
    checkNumber("V1, V2, value, outcome", statusNumber(64, 4), 0x02020002);
    LogicNode_event(&node, eventId("A"));
    LogicNode_event(&node, eventId("B"));
    LogicNode_run(&node, now);
    checkNumber("V1, V2, value, outcome", statusNumber(64, 4), 0x01010101);
    checkNumber("the last event", statusNumber(16, 4), 0x42000000);
    wait(now + 4000);
    checkNumber("delay left", statusNumber(68, 4), 66000);
    LogicNode_event(&node, eventId("P"));
    wait(now + 1000);
    checkNumber("the loop is named", statusNumber(10, 1) == 2 || statusNumber(10, 1) == 3, 1);
    checkNumber("the last conditional", statusNumber(SIGNAL_STATUS_AT - 8, 4), 0x02020202);

    newTest("Settings that can't be used");
    addMast();
    LogicNode_init(&node, &settings, 0, 32, &hooks);
    LogicNode_online(&node, now);
    LogicNode_settingsWritten(&node, now);
    play("Bocc: 9000:");
    checkNumber("stopped", statusNumber(0, 1), 3);
    checkNumber("in use", statusNumber(1, 1), 0);
}

/* ---------------------------------------------- lines and clock times */

static void setLine(int number, int function, int time, const char *on, const char *off)
{
    settings.line[number - 1].function = (uint8_t)function;
    settings.line[number - 1].time[0] = (uint8_t)(time >> 8);
    settings.line[number - 1].time[1] = (uint8_t)time;
    putEvent(settings.line[number - 1].onEvent, eventId(on));
    putEvent(settings.line[number - 1].offEvent, eventId(off));
}

/* The whole saved record: every track circuit's speed and an output that holds, through a power cut. */
static void testWholeRecord(void)
{
    newTest("Every track circuit and an output, through a power cut");
    char name[LOGIC_NODE_CIRCUITS][6];
    for (int c = 0; c < LOGIC_NODE_CIRCUITS; c++) {
        memcpy(name[c], (char[]){ 'R', (char)('A' + c / 8), (char)('0' + c % 8), '+', (char)('0' + (c + 3) % 8), 0 }, 6);
        putEvent(settings.circuitReceived[c].link, eventId(name[c]) - (uint64_t)((c + 3) % 8));
    }
    setLine(16, LOGIC_LINE_OUTPUT_HIGH, 0, "Out16", "out16");
    boot();
    checkNumber("a range each", node.circuitCount, LOGIC_NODE_CIRCUITS);
    checkNumber("events consumed", statusNumber(2, 2), 8 * LOGIC_NODE_CIRCUITS + 2);
    for (int c = 0; c < LOGIC_NODE_CIRCUITS; c++) {
        LogicNode_event(&node, eventId(name[c]));
        wait(now + STEP_MS);
    }
    LogicNode_event(&node, eventId("Out16"));
    wait(now + 15000);
    checkNumber("line 16 on", pinLevel[15], 1);
    powerCut();
    int right = 0;
    for (int c = 0; c < LOGIC_NODE_CIRCUITS; c++) right += node.engine.speed[c] == (c + 3) % 8;
    checkNumber("every speed is remembered", right, LOGIC_NODE_CIRCUITS);
    checkNumber("line 16 still on", pinLevel[15], 1);
}

#define LINE(n) .v1 = { .source = LOGIC_SOURCE_LINE, .number = (n) }
#define CLOCK_TIME(n) .v1 = { .source = LOGIC_SOURCE_CLOCK_TIME, .number = (n) }
#define IF_TRUE(name) { LOGIC_IMMEDIATE_IF_TRUE, name }
#define IF_FALSE(name) { LOGIC_IMMEDIATE_IF_FALSE, name }

static void addLines(void)
{
    setLine(1, LOGIC_LINE_INPUT_LOW, 0, "In1", "in1");
    setLine(2, LOGIC_LINE_INPUT_HIGH, 5, "In2", "in2");
    setLine(3, LOGIC_LINE_OUTPUT_HIGH, 0, "Out3", "out3");
    setLine(4, LOGIC_LINE_OUTPUT_LOW, 20, "P4", "p4");
    ADD(.v1 = { "In1", "in1" }, SEND(NOW("Out3")));
    ADD(LINE(2), SEND(NOW("X")));
    ADD(LINE(3), .whenFalse = LOGIC_SEND_EXIT, SEND(IF_TRUE("ON3"), IF_FALSE("OFF3")));
    pinLevel[1] = false;                                /* line 2, on when high, is off */
}

static void testLines(void)
{
    newTest("22. Lines with debounce and pulse");
    addLines();
    boot();
    checkNumber("line 1 has its pull-up", pinFunction[0], LOGIC_LINE_INPUT_LOW);
    checkNumber("line 2 is an input", pinFunction[1], LOGIC_LINE_INPUT_HIGH);
    checkNumber("line 3 is an output", pinFunction[2], LOGIC_LINE_OUTPUT_HIGH);
    checkNumber("line 5 is not used", pinFunction[4], LOGIC_LINE_UNUSED);
    checkNumber("line 3 starts off: low", pinLevel[2], 0);
    checkNumber("line 4 starts off: high", pinLevel[3], 1);
    play("1100:");
    checkNumber("the first reading sends nothing", node.line[0].known, 1);

    pinLevel[0] = false;                                /* line 1 on, from the next run at 1105 */
    play("1130: 1140:In1@1135,Out3@1135,ON3@1135");
    checkNumber("line 3 follows the node's own event", pinLevel[2], 1);
    checkNumber("In1 is Valid when asked", stateOf(&node.produced, "In1"), LOGIC_TRUE);
    checkNumber("in1 is Invalid", stateOf(&node.produced, "in1"), LOGIC_FALSE);
    checkNumber("Out3 is Valid", stateOf(&node.consumed, "Out3"), LOGIC_TRUE);

    pinLevel[0] = true;                                 /* a bounce shorter than 30 ms */
    play("1160:");
    pinLevel[0] = false;
    play("1300:");

    pinLevel[1] = true;                                 /* line 2: 50 ms */
    play("1350: 1360:In2@1355,X@1355");

    play("out3:OFF3");
    checkNumber("line 3 follows the bus", pinLevel[2], 0);
    play("p4:");
    play("P4:");
    checkNumber("line 4 on: low", pinLevel[3], 0);
    play("1500:");
    checkNumber("still on at 135 ms", pinLevel[3], 0);
    play("P4:");                                        /* starts the pulse again */
    play("1690:");
    checkNumber("on 190 ms after the second", pinLevel[3], 0);
    play("1710:");
    checkNumber("off after 200 ms", pinLevel[3], 1);
    play("P4: p4:");
    checkNumber("Off ends a pulse", pinLevel[3], 1);
    checkNumber("status: line 1 on", statusNumber(24, 4), 0x01010000);
    checkNumber("status: line 5 not used", statusNumber(28, 1), 2);

    newTest("Outputs that hold are saved");
    addLines();
    boot();
    play("Out3:ON3 P4:");
    play("20000:");
    powerCut();
    checkNumber("line 3 is on at once", pinLevel[2], 1);
    checkNumber("line 4, a pulse, is not", pinLevel[3], 1);
    checkNumber("a variable on line 3 knows", LogicEngine_status(&node.engine, 2).variable1, LOGIC_TRUE);
    play("1500:");

    newTest("Asking about lines at startup");
    addLines();
    settings.atStartup = 1;
    pinLevel[0] = false;                                /* line 1 is on at power-up */
    boot();
    play("1100:?in1@1010,?In1@1020,?out3@1030,?Out3@1040,?p4@1050,?P4@1060");
    LogicNode_answer(&node, eventId("Out3"));
    checkNumber("an answer sets line 3", pinLevel[2], 1);
    LogicNode_answer(&node, eventId("P4"));
    checkNumber("but doesn't start a pulse", pinLevel[3], 1);
    play("5000:Out3@4065,ON3@4065");

    newTest("A line's Function changes");
    addLines();
    boot();
    play("Out3:ON3");
    setLine(3, LOGIC_LINE_UNUSED, 0, "Out3", "out3");
    LogicNode_settingsWritten(&node, now);
    play("5000:OFF3@4000");
    checkNumber("line 3 is not used", pinFunction[2], LOGIC_LINE_UNUSED);
    checkNumber("Out3 is not listed", stateOf(&node.consumed, "Out3"), 99);
    play("Out3:");
}

static void setClockTime(int number, int fromHour, int fromMinute, int untilHour, int untilMinute)
{
    settings.clockTime[number - 1].fromHour = (uint8_t)fromHour;
    settings.clockTime[number - 1].fromMinute = (uint8_t)fromMinute;
    settings.clockTime[number - 1].untilHour = (uint8_t)untilHour;
    settings.clockTime[number - 1].untilMinute = (uint8_t)untilMinute;
}

static void clockAt(int hour, int minute)
{
    LogicNode_clock(&node, true, (uint8_t)hour, (uint8_t)minute);
    showTimes = false;
    LogicNode_run(&node, now);
}

static void testClockTimes(void)
{
    newTest("21. A clock time across midnight and after the clock jumps");
    setClockTime(1, 22, 0, 6, 0);
    setClockTime(2, 8, 30, 9, 0);
    setClockTime(3, 10, 0, 10, 0);                      /* the same: never on */
    setClockTime(4, 25, 0, 6, 0);                       /* no such time */
    ADD(CLOCK_TIME(1), .whenFalse = LOGIC_SEND_EXIT, SEND(IF_TRUE("NIGHT"), IF_FALSE("DAY")));
    ADD(CLOCK_TIME(2), SEND(NOW("BRK")));
    ADD(CLOCK_TIME(3), .whenFalse = LOGIC_SEND_EXIT, SEND(NOW("TEN")));
    ADD(CLOCK_TIME(4), .whenFalse = LOGIC_SEND_EXIT, SEND(NOW("BAD")));
    boot();
    play("2000:");
    checkNumber("no clock yet", statusNumber(12, 2), 0xFFFF);
    checkNumber("clock times not known", statusNumber(40, 4), 0x02020202);
    clockAt(21, 59);
    check("the first reading is a change", "DAY,TEN,BAD");
    clockAt(22, 0);
    check("22:00", "NIGHT");
    clockAt(23, 59);
    clockAt(0, 0);
    clockAt(5, 59);
    check("through midnight", "");
    clockAt(6, 0);
    check("06:00 is not included", "DAY");
    clockAt(8, 45);
    check("the clock jumps into a time", "BRK");
    checkNumber("status: the clock", statusNumber(12, 2), 0x082D);
    checkNumber("status: clock times", statusNumber(40, 4), 0x00010202);
    clockAt(23, 0);
    check("and out of it, into another", "NIGHT");

    newTest("Clock times at startup");
    setClockTime(1, 22, 0, 6, 0);
    ADD(CLOCK_TIME(1), .whenFalse = LOGIC_SEND_EXIT, SEND(IF_TRUE("NIGHT"), IF_FALSE("DAY")));
    settings.atStartup = 1;
    boot();
    clockAt(23, 0);
    check("asking: only remembered", "");
    play("5000:NIGHT@4005");
    play("9000:");
    powerCut();
    clockAt(23, 30);
    play("5000:");
    check("still night after a power cut", "");
}

static void testLimits(void)
{
    newTest("More events than the library can list");
    static char name[64][8][5];
    for (int i = 0; i < 64; i++) {
        for (int e = 0; e < 8; e++) {
            name[i][e][0] = 'E';
            name[i][e][1] = (char)('0' + i / 8);
            name[i][e][2] = (char)('0' + i % 8);
            name[i][e][3] = (char)('0' + e);
        }
        ADD(.v1 = { name[i][0], name[i][1] }, .function = LOGIC_OR, .v2 = { name[i][2], name[i][3] },
            SEND(NOW(name[i][4]), NOW(name[i][5]), NOW(name[i][6]), NOW(name[i][7])));
    }
    boot();
    checkNumber("consumed", node.consumed.count, 255);
    checkNumber("produced", node.produced.count, 255);
    checkNumber("one of each did not fit", statusNumber(6, 2), 2);
    play("E772:E774,E775,E776,E777 E000:E004,E005,E006,E007");

    newTest("The last conditional");
    used = LOGIC_NODE_CONDITIONALS - 1;
    ADD(.v1 = { .source = LOGIC_SOURCE_CONDITIONAL, .number = LOGIC_NODE_CONDITIONALS - 1 }, SEND(NOW("LAST")));
    used = LOGIC_NODE_CONDITIONALS - 2;
    ADD(.v1 = { "A", "a" });
    boot();
    play("A:LAST a: A:LAST");
    checkNumber("in use", statusNumber(1, 1), 2);
    checkNumber("its status", statusNumber(SIGNAL_STATUS_AT - 8, 4), 0x01020101);
}

/* ------------------------------------------------------------- signals */

/* A signal head. Its rules and lamps are set with setRule() and setLamps(). */
static void setHead(int h, int processing, int line, int position)
{
    SignalStoredHead *head = &settings.signal.head[h];
    head->processing = (uint8_t)processing;
    head->line = (uint8_t)line;
    head->position = (uint8_t)position;
}

static void setRule(int h, int r, int name, int speed, const char *set, const char *isSet, const char *cleared)
{
    SignalStoredRule *rule = &settings.signal.head[h].rule[r];
    rule->name = (uint8_t)name;
    rule->speed = (uint8_t)speed;
    putEvent(rule->setAspect, eventId(set));
    putEvent(rule->aspectSet, eventId(isSet));
    putEvent(rule->aspectCleared, eventId(cleared));
}

/* The three lamps' Lamp Phase in one rule, and an Effect for one of them. */
static void setLamps(int h, int r, int phase1, int phase2, int phase3)
{
    SignalStoredAppearance *appearance = settings.signal.head[h].rule[r].appearance;
    appearance[0].phase = (uint8_t)phase1;
    appearance[1].phase = (uint8_t)phase2;
    appearance[2].phase = (uint8_t)phase3;
}

#define DARK SIGNAL_PHASE_NOT_USED
#define ON SIGNAL_STEADY

/*
 * A mast of two heads on line 1's string: the Enabled head at pixel 1, a Linked one at pixel 2.
 * Stop is red over red, Approach yellow over red and Clear green over red. Lamp 1 is green, 2
 * yellow and 3 red. The track circuit is TC, so its speeds are TC to TC+7.
 */
static void addSignal(void)
{
    settings.line[0].function = LOGIC_LINE_PIXELS_RGB;
    setHead(0, SIGNAL_ENABLED, 1, 1);
    setHead(1, SIGNAL_LINKED, 1, 2);
    putEvent(settings.signal.head[0].link, eventId("TC"));
    setRule(0, 0, 1, 0, "STOP", "STOP_IS", "STOP_CL");
    setRule(0, 1, 22, 5, "APP", "APP_IS", "APP_CL");
    setRule(0, 2, 30, 7, "CLR", "CLR_IS", "CLR_CL");
    setLamps(0, 0, DARK, DARK, ON);
    setLamps(0, 1, DARK, ON, DARK);
    setLamps(0, 2, ON, DARK, DARK);
    for (int r = 0; r < 3; r++) setLamps(1, r, DARK, DARK, ON);
    settings.signal.head[1].rule[5].name = 7;       /* a linked head's own rules are not used */
    putEvent(settings.signal.head[1].rule[5].setAspect, eventId("LINKED"));
}

/* How many messages went out. */
static int words(void)
{
    int n = sentLength > 0;
    for (unsigned i = 0; i < sentLength; i++) n += sent[i] == ',';
    return n;
}

/* A pixel's three bytes as one number, as last sent on a line. */
static unsigned long pixel(int line, int position)
{
    const uint8_t *at = shown[line - 1] + (position - 1) * 3;
    return (unsigned long)at[0] << 16 | (unsigned long)at[1] << 8 | at[2];
}

static void testSignalMast(void)
{
    newTest("A signal mast");
    addSignal();
    boot();
    checkNumber("pixel string", pinFunction[0], LOGIC_LINE_PIXELS_RGB);
    checkNumber("consumed: each rule's Set Aspect", node.consumed.count, 3);
    checkNumber("produced: Aspect is Set, Aspect Cleared and the speed", node.produced.count, 7);
    checkNumber("one range for the track circuit", LogicNode_mastRange(&node, 0) == eventId("TC"), 1);
    checkNumber("not for a linked head", LogicNode_mastRange(&node, 1), 0);
    checkNumber("masts", statusNumber(48, 1), 1);
    checkNumber("no rule yet", statusNumber(SIGNAL_STATUS_AT, 2), 0);
    checkNumber("Set Aspect before", stateOf(&node.consumed, "STOP"), LOGIC_NONE);
    wait(1100);
    checkNumber("dark", pixel(1, 1) | pixel(1, 2), 0);

    play("STOP:STOP_IS,TC APP:STOP_CL,APP_IS,TC+5 APP: CLR:APP_CL,CLR_IS,TC+7 LINKED: other:");
    wait(now + 10);
    checkNumber("green", pixel(1, 1), 0x800000);
    checkNumber("over red", pixel(1, 2), 0x000080);
    checkNumber("the mast's rule", statusNumber(SIGNAL_STATUS_AT, 2), 0x0303);
    checkNumber("CLR", stateOf(&node.consumed, "CLR"), LOGIC_TRUE);
    checkNumber("APP", stateOf(&node.consumed, "APP"), LOGIC_FALSE);
    checkNumber("CLR_IS", stateOf(&node.produced, "CLR_IS"), LOGIC_TRUE);
    checkNumber("APP_IS", stateOf(&node.produced, "APP_IS"), LOGIC_FALSE);
    checkNumber("APP_CL", stateOf(&node.produced, "APP_CL"), LOGIC_TRUE);
    checkNumber("CLR_CL", stateOf(&node.produced, "CLR_CL"), LOGIC_FALSE);
    checkNumber("the speed sent now", stateOf(&node.produced, "TC+7"), LOGIC_TRUE);
    checkNumber("not another", stateOf(&node.produced, "TC+5"), 99);

    play("APP:CLR_CL,APP_IS,TC+5");
    wait(now + 10);
    checkNumber("yellow", pixel(1, 1), 0x008000);
    checkNumber("the speed sent now, in the same place", stateOf(&node.produced, "TC+5"), LOGIC_TRUE);

    /* The mast's events go to this node's conditionals and outputs too, as if from the bus. */
    newTest("A mast's events, here");
    addSignal();
    settings.line[1].function = LOGIC_LINE_OUTPUT_HIGH;
    putEvent(settings.line[1].onEvent, eventId("CLR_IS"));
    putEvent(settings.line[1].offEvent, eventId("CLR_CL"));
    ADD(.v1 = { "STOP_IS", "STOP_CL" }, SEND({ LOGIC_IMMEDIATE_IF_TRUE, "BELL" }));
    ADD(.v1 = { "Bocc", "Bclr" }, .whenFalse = LOGIC_SEND_EXIT,
        SEND({ LOGIC_IMMEDIATE_IF_TRUE, "STOP" }, { LOGIC_IMMEDIATE_IF_FALSE, "CLR" }));
    boot();
    play("CLR:CLR_IS,TC+7");
    checkNumber("the output", pinLevel[1], 1);
    showTimes = true;
    LogicNode_event(&node, eventId("Bocc"));
    wait(now + 20);
    check("a conditional sets the mast", "STOP@1005,CLR_CL@1005,STOP_IS@1005,TC@1005,BELL@1010");
    checkNumber("the output again", pinLevel[1], 0);
    LogicNode_event(&node, eventId("Bclr"));
    wait(now + 20);
    check("and back", "CLR@1025,STOP_CL@1025,CLR_IS@1025,TC+7@1025");

    newTest("Masts that set each other");
    settings.line[0].function = LOGIC_LINE_PIXELS_RGB;
    setHead(0, SIGNAL_ENABLED, 1, 1);
    setHead(1, SIGNAL_ENABLED, 1, 2);
    setRule(0, 0, 1, 0, "A0", "B1", "");
    setRule(0, 1, 1, 0, "A1", "B0", "");
    setRule(1, 0, 1, 0, "B0", "A0", "");
    setRule(1, 1, 1, 0, "B1", "A1", "");
    boot();
    LogicNode_event(&node, eventId("A0"));
    wait(now + 100);
    checkNumber("stopped", statusNumber(53, 1) == 1 || statusNumber(53, 1) == 2, 1);
    checkNumber("lost", statusNumber(51, 2), 1);
    checkNumber("sent: the chain's 16, each with its speed to the default Link Address", (unsigned long)words(), 32);
    sentLength = 0;
    sent[0] = 0;

    newTest("Heads that are in no mast");
    addSignal();
    setHead(0, SIGNAL_DISABLED, 1, 1);
    boot();
    checkNumber("no masts", statusNumber(48, 1), 0);
    checkNumber("nothing consumed", node.consumed.count, 0);
    play("CLR: LINKED:");
}

static void testSignalLamps(void)
{
    newTest("Flashing, fading, effects");
    addSignal();
    setLamps(0, 1, DARK, SIGNAL_A_MEDIUM, SIGNAL_B_MEDIUM);     /* yellow and red in turn, once a second */
    settings.signal.head[1].fade = SIGNAL_FADE_INCANDESCENT;
    settings.signal.head[0].intensity[1] = 200;
    settings.signal.head[0].rule[0].appearance[1].effect = SIGNAL_TRANSITION_DOWN;
    boot();
    play("APP:APP_IS,TC+5");
    wait(2000);
    checkNumber("A in the first half second", pixel(1, 1), 0x00C800);
    wait(2500);
    checkNumber("B in the second", pixel(1, 1), 0x000080);
    checkNumber("the lower head, faded in", pixel(1, 2), 0x000080);

    play("CLR:APP_CL,CLR_IS,TC+7");
    wait(now + 10);
    checkNumber("green", pixel(1, 1), 0x800000);
    play("STOP:CLR_CL,STOP_IS,TC");
    wait(now + 10);
    checkNumber("yellow first: Transition down", pixel(1, 1), 0x00C800);
    checkNumber("the lower head has no effect", pixel(1, 2), 0x000080);
    wait(now + SIGNAL_TRANSITION_MS + 20);
    checkNumber("then red", pixel(1, 1), 0x000080);
    play("APP:STOP_CL,APP_IS,TC+5 STOP:APP_CL,STOP_IS,TC");
    wait(now + 10);
    checkNumber("no effect from a rule that used the lamp", pixel(1, 1), 0x000080);

    settings.signal.head[1].fade = SIGNAL_FADE_INCANDESCENT;
    play("CLR:STOP_CL,CLR_IS,TC+7");
    settings.signal.head[1].rule[2].appearance[2].phase = DARK;
    LogicNode_settingsWritten(&node, now);
    LogicNode_settingsDone(&node);
    wait(now + 10);
    wait(now + 20);
    const unsigned long fading = pixel(1, 2);
    checkNumber("an incandescent lamp goes off slowly", fading > 0 && fading < 0x80, 1);
    wait(now + SIGNAL_FADE_DOWN_MS);
    checkNumber("and is off", pixel(1, 2), 0);
    checkNumber("the mast keeps its rule through new settings", statusNumber(SIGNAL_STATUS_AT, 1), 3);

    newTest("Lamps under individual control");
    settings.line[2].function = LOGIC_LINE_PIXELS_GRB;
    SignalStoredLampHead *lampHead = &settings.signal.lampHead[4];
    lampHead->line = 3;
    lampHead->position = 64;
    lampHead->lamp[0].assignment = SIGNAL_INDIVIDUAL;
    putEvent(lampHead->lamp[0].on, eventId("L1ON"));
    putEvent(lampHead->lamp[0].off, eventId("L1OFF"));
    lampHead->lamp[0].intensity = 200;
    lampHead->lamp[2].assignment = SIGNAL_INDIVIDUAL;
    lampHead->lamp[2].phase = SIGNAL_A_FAST;
    putEvent(lampHead->lamp[2].on, eventId("L3ON"));
    putEvent(lampHead->lamp[2].off, eventId("L3OFF"));
    boot();
    checkNumber("consumed", node.consumed.count, 4);
    checkNumber("in use", statusNumber(49, 1), 2);
    checkNumber("a lamp not under individual control", statusNumber(SIGNAL_STATUS_AT + 32 + 13, 1), 2);
    play("L1ON: L3ON: L1ON:");
    wait(2000);
    checkNumber("lamp 1 is red: the second byte of a GRB pixel", pixel(3, 64), 0x00C880);
    wait(2250);
    checkNumber("lamp 3 flashes", pixel(3, 64), 0x00C800);
    checkNumber("on", statusNumber(SIGNAL_STATUS_AT + 32 + 12, 3), 0x010201);
    checkNumber("L1ON", stateOf(&node.consumed, "L1ON"), LOGIC_TRUE);
    checkNumber("L1OFF", stateOf(&node.consumed, "L1OFF"), LOGIC_FALSE);
    play("L1OFF:");
    wait(now + 10);
    checkNumber("off", statusNumber(SIGNAL_STATUS_AT + 32 + 12, 1), 0);
}

static void testSignalStartup(void)
{
    newTest("A mast through a power cut");
    addSignal();
    boot();
    play("APP:APP_IS,TC+5");
    wait(5000);
    showTimes = false;
    powerCut();
    wait(1100);
    check("nothing sent", "");
    checkNumber("the same rule", statusNumber(SIGNAL_STATUS_AT, 1), 2);
    checkNumber("yellow", pixel(1, 1), 0x008000);
    checkNumber("Valid for the rule shown", stateOf(&node.consumed, "APP"), LOGIC_TRUE);
    play("APP: STOP:APP_CL,STOP_IS,TC");

    newTest("A mast asks the layout");
    addSignal();
    settings.atStartup = 1;
    boot();
    play("2000:?STOP@1010,?APP@1020,?CLR@1030");
    showTimes = false;
    LogicNode_answer(&node, eventId("CLR"));
    LogicNode_run(&node, now);
    check("as the event", "CLR_IS,TC+7");
    play("9000:");
    showTimes = false;
    LogicNode_answer(&node, eventId("STOP"));
    LogicNode_run(&node, now);
    check("not after startup", "");

    newTest("Five pixel strings");
    for (int line = 0; line < 5; line++) settings.line[line].function = LOGIC_LINE_PIXELS_RGB;
    boot();
    checkNumber("the fourth", pinFunction[3], LOGIC_LINE_PIXELS_RGB);
    checkNumber("not the fifth", pinFunction[4], LOGIC_LINE_UNUSED);
    checkNumber("its status", statusNumber(24 + 3, 2), 0x0304);
    checkNumber("strings driven", statusNumber(50, 1), 4);
    settings.line[0].function = LOGIC_LINE_UNUSED;
    LogicNode_settingsWritten(&node, now);
    LogicNode_settingsDone(&node);
    LogicNode_run(&node, now);
    checkNumber("now the fifth is", pinFunction[4], LOGIC_LINE_PIXELS_RGB);
    checkNumber("and the first is not", pinFunction[0], LOGIC_LINE_UNUSED);
}

static uint64_t eventOf(const uint8_t *bytes)
{
    uint64_t event = 0;
    for (int i = 0; i < 8; i++) event = event << 8 | bytes[i];
    return event;
}

/* As a 32H with 29 masts of four rules: 6 events more than the produced list holds. */
static void testSignalList(void)
{
    newTest("A mast's track speed is listed before its other events");
    for (int h = 0; h < 29; h++) {
        setHead(h, SIGNAL_ENABLED, 1, h + 1);
        for (int r = 0; r < 4; r++) {
            settings.signal.head[h].rule[r].name = (uint8_t)(r + 1);
            settings.signal.head[h].rule[r].speed = (uint8_t)(r * 2);
        }
    }
    boot();
    checkNumber("produced", node.produced.count, LOGIC_NODE_EVENTS);
    checkNumber("six did not fit", statusNumber(6, 2), 6);
    int speeds = 0, isSet = 0, cleared = 0;
    for (int h = 0; h < 29; h++) {
        speeds += node.linkAt[h] < LOGIC_NODE_EVENTS;
        for (int r = 0; r < 4; r++) {
            isSet += node.ruleAt[h][r][1] < LOGIC_NODE_EVENTS;
            cleared += node.ruleAt[h][r][2] < LOGIC_NODE_EVENTS;
        }
    }
    checkNumber("every mast's speed", speeds, 29);
    checkNumber("every Aspect is Set", isSet, 116);
    checkNumber("Aspect Cleared but the last six", cleared, 110);
    checkNumber("mast 28's second", node.ruleAt[27][1][2] < LOGIC_NODE_EVENTS, 1);
    checkNumber("not its third", node.ruleAt[27][2][2] < LOGIC_NODE_EVENTS, 0);

    const uint64_t link = eventOf(settings.signal.head[28].link);
    LogicNode_event(&node, eventOf(settings.signal.head[28].rule[3].setAspect));
    wait(now + 100);
    checkNumber("the last mast's speed sent now", node.produced.event[node.linkAt[28]] == link + 6, 1);
    checkNumber("is Valid", node.produced.state[node.linkAt[28]], LOGIC_TRUE);
}

int main(void)
{
    testDefaults();
    testMast();
    testGate();
    testSettings();
    testCircuits();
    testStartup();
    testSaving();
    testStatus();
    testLines();
    testWholeRecord();
    testClockTimes();
    testLimits();
    testSignalMast();
    testSignalLamps();
    testSignalStartup();
    testSignalList();

    printNumber((unsigned long)checks);
    print(" checks, ");
    printNumber((unsigned long)failures);
    print(" failed. The node uses ");
    printNumber((unsigned long)(sizeof node + sizeof settings));
    print(" bytes of memory.\n");
    return failures != 0;
}
