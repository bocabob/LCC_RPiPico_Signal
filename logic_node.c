/* logic_node.c -- see logic_node.h. */
#include "logic_node.h"

#include <string.h>

#define NOT_LISTED 0xFF                 /* LOGIC_NODE_EVENTS is one less than a byte can count */
#define EVENTS_PER_RUN 8                /* so that loop() gets back to the bus soon */
#define DEFAULT_WAIT_SECONDS 3

/* Values of At Startup (6). */
enum { REMEMBER_ONLY, ASK, ASK_THEN_REPEAT };

/* State on the status page (7.4). */
enum { STATUS_STARTING, STATUS_ASKING, STATUS_RUNNING, STATUS_STOPPED };

/* -------------------------------------------------------- stored numbers */

static uint64_t getNumber(const uint8_t *bytes, int count)
{
    uint64_t number = 0;
    while (count--) number = number << 8 | *bytes++;
    return number;
}

static void putNumber(uint8_t *bytes, int count, uint64_t number)
{
    while (count--) {
        bytes[count] = (uint8_t)number;
        number >>= 8;
    }
}

/* ------------------------------------------------------------- defaults */

void LogicNode_loadDefaults(LogicSettings *settings, uint64_t nodeId)
{
    const uint64_t base = nodeId << 16;

    memset(settings, 0, sizeof *settings);
    memcpy(settings->name, "Southern Piedmont", 17);
    memcpy(settings->description, "Signal Node", 11);
    settings->resetControl = 238;       /* Normal Operation */
    settings->atStartup = ASK;
    settings->waitSeconds = DEFAULT_WAIT_SECONDS;

    /* The fixed numbers of 7.3. A received circuit's Link stays blank. */
    for (int i = 0; i < 16; i++) {
        putNumber(settings->line[i].onEvent, 8, base + 0x0100 + i * 2);
        putNumber(settings->line[i].offEvent, 8, base + 0x0100 + i * 2 + 1);
    }
    for (int c = 0; c < 8; c++)
        for (int speed = 0; speed < 8; speed++)
            putNumber(settings->circuitSent[c].event[speed], 8, base + 0x0200 + c * 8 + speed);
    for (int i = 0; i < LOGIC_NODE_CONDITIONALS; i++) {
        LogicStoredConditional *conditional = &settings->conditional[i];
        const uint64_t first = base + 0x1000 + i * 8;
        putNumber(conditional->variable1.trueEvent, 8, first);
        putNumber(conditional->variable1.falseEvent, 8, first + 1);
        putNumber(conditional->variable2.trueEvent, 8, first + 2);
        putNumber(conditional->variable2.falseEvent, 8, first + 3);
        for (int a = 0; a < 4; a++) putNumber(conditional->action[a].event, 8, first + 4 + a);
        conditional->whenFalse = LOGIC_EVALUATE;
    }

    /* Signal: the heads and lamp heads (signal_node_spec.md 7.3). Every head is ready to be used,
       with its own pixel, but Disabled and with no rules. */
    for (int h = 0; h < SIGNAL_HEADS; h++) {
        SignalStoredHead *head = &settings->signal.head[h];
        const uint64_t first = base + 0x2000 + h * 64;
        head->position = (uint8_t)(h + 1);
        head->line = 1;
        memset(head->intensity, 128, sizeof head->intensity);
        putNumber(head->link, 8, first + 48);
        for (int r = 0; r < SIGNAL_RULES; r++) {
            putNumber(head->rule[r].setAspect, 8, first + r * 3);
            putNumber(head->rule[r].aspectSet, 8, first + r * 3 + 1);
            putNumber(head->rule[r].aspectCleared, 8, first + r * 3 + 2);
        }
    }
    for (int n = 0; n < SIGNAL_LAMP_HEADS; n++) {
        SignalStoredLampHead *lampHead = &settings->signal.lampHead[n];
        lampHead->line = 1;
        for (int i = 0; i < SIGNAL_LAMPS; i++) {
            SignalStoredLamp *lamp = &lampHead->lamp[i];
            putNumber(lamp->on, 8, base + 0x2800 + n * 8 + i * 2);
            putNumber(lamp->off, 8, base + 0x2800 + n * 8 + i * 2 + 1);
            lamp->phase = SIGNAL_STEADY;
            lamp->intensity = 128;
        }
    }
}

/* -------------------------------------------------------- the event lists */

static uint8_t find(const LogicEventList *list, uint64_t event)
{
    for (uint8_t i = 0; i < list->count; i++)
        if (list->event[i] == event) return i;
    return NOT_LISTED;
}

/* Lists an event, once however many settings use it, and returns where it is. */
static uint8_t listEvent(LogicNode *node, LogicEventList *list, uint64_t event)
{
    if (event == 0) return NOT_LISTED;
    uint8_t at = find(list, event);
    if (at != NOT_LISTED) return at;
    if (list->count == LOGIC_NODE_EVENTS) {
        node->notListed++;
        return NOT_LISTED;
    }
    at = list->count++;
    list->event[at] = event;
    list->state[at] = LOGIC_NONE;
    return at;
}

/* Marks what was not in the list before, or was but has not been announced yet. */
static void markNew(LogicNode *node, LogicEventList *list)
{
    for (uint8_t i = 0; i < list->count; i++) {
        const uint8_t before = find(&node->previous, list->event[i]);
        list->isNew[i] = before == NOT_LISTED || node->previous.isNew[before];
        node->announcing |= list->isNew[i];
    }
}

/* A track circuit the library can list as one range, which must start at a multiple of eight. */
static void listCircuit(LogicNode *node, uint64_t link)
{
    if (link % 8) {
        for (int speed = 0; speed < 8; speed++) listEvent(node, &node->consumed, link + speed);
        return;
    }
    for (uint8_t c = 0; c < node->circuitCount; c++)
        if (node->circuit[c] == link) return;
    node->circuit[node->circuitCount++] = link;
}

/* ------------------------------------------------------------ lines (5.2) */

static bool isInput(uint8_t function)
{
    return function == LOGIC_LINE_INPUT_LOW || function == LOGIC_LINE_INPUT_HIGH;
}

static bool isOutput(uint8_t function)
{
    return function == LOGIC_LINE_OUTPUT_HIGH || function == LOGIC_LINE_OUTPUT_LOW;
}

static bool isPixels(uint8_t function)
{
    return function == LOGIC_LINE_PIXELS_RGB || function == LOGIC_LINE_PIXELS_GRB;
}

static void setOutput(LogicNode *node, uint8_t i, bool on, bool pulse)
{
    LogicLine *line = &node->line[i];
    line->pulsing = on && pulse && line->timeMs > 0;
    line->since = node->now;
    if (line->on == on) return;
    line->on = on;
    node->hooks->writeLine(i, on == (line->function == LOGIC_LINE_OUTPUT_HIGH));
    LogicEngine_input(&node->engine, LOGIC_SOURCE_LINE, (uint8_t)(i + 1), on);
    node->linesChanged = true;
    if (line->timeMs == 0) node->outputsChanged = true;
}

/* Every event that happens: from the bus, from this node's conditionals and from its inputs, and
   Signal: from its masts. chain counts the masts' events that led to it (signal_node_spec.md 3.2). */
static void followChain(LogicNode *node, uint64_t event, uint8_t chain)
{
    if (event == 0) return;
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) {
        const LogicLine *line = &node->line[i];
        if (!isOutput(line->function)) continue;
        if (event == line->onEvent) setOutput(node, i, true, true);
        else if (event == line->offEvent) setOutput(node, i, false, false);
    }
    SignalEngine_event(&node->signal, event, chain);
}

static void followEvent(LogicNode *node, uint64_t event)
{
    followChain(node, event, 0);
}

/* An answer at startup sets an output that holds, as it sets a variable. A pulse is not repeated.
   Signal: it sets a mast or a lamp as the event would. */
static void followAnswer(LogicNode *node, uint64_t event)
{
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) {
        const LogicLine *line = &node->line[i];
        if (!isOutput(line->function) || line->timeMs > 0 || event == 0) continue;
        if (event == line->onEvent) setOutput(node, i, true, false);
        else if (event == line->offEvent) setOutput(node, i, false, false);
    }
    SignalEngine_event(&node->signal, event, 0);
}

/* New settings. A line whose Function changed starts again, off and not yet read. Signal: the
   first four pixel strings are driven, and a fifth is left unused (signal_node_spec.md 5.2). */
static void applyLines(LogicNode *node)
{
    uint8_t strings = 0;
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) {
        LogicLine *line = &node->line[i];
        uint8_t function = node->settings->line[i].function;
        line->onEvent = getNumber(node->settings->line[i].onEvent, 8);
        line->offEvent = getNumber(node->settings->line[i].offEvent, 8);
        line->timeMs = (uint32_t)getNumber(node->settings->line[i].time, 2) * LOGIC_LINE_UNIT_MS;
        line->tooMany = isPixels(function) && strings == SIGNAL_STRINGS;
        if (function > LOGIC_LINE_PIXELS_GRB || line->tooMany) function = LOGIC_LINE_UNUSED;
        if (isPixels(function)) strings++;
        if (function == line->function) continue;

        if (line->on) LogicEngine_input(&node->engine, LOGIC_SOURCE_LINE, (uint8_t)(i + 1), false);
        line->function = function;
        line->on = line->known = line->pulsing = false;
        line->unsent = 0;
        node->hooks->setupLine(i, line->function);
        if (isOutput(line->function)) node->hooks->writeLine(i, line->function == LOGIC_LINE_OUTPUT_LOW);
        SignalEngine_setLine(&node->signal, i, function == LOGIC_LINE_PIXELS_RGB ? SIGNAL_RGB
                                               : function == LOGIC_LINE_PIXELS_GRB ? SIGNAL_GRB : SIGNAL_NOT_PIXELS);
        node->linesChanged = node->outputsChanged = true;
    }
}

/*
 * Inputs, from when the node is online. The first reading sends nothing: at startup it counts as an
 * answer (6). After that a change that lasts the debounce time sends the line's event, which this
 * node's conditionals and outputs see too.
 */
static void readInputs(LogicNode *node, uint32_t now)
{
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) {
        LogicLine *line = &node->line[i];
        if (!isInput(line->function)) continue;
        const bool level = node->hooks->readLine(i);
        const bool on = line->function == LOGIC_LINE_INPUT_LOW ? !level : level;

        if (!line->known) {
            line->known = true;
            line->on = line->reading = on;
            line->since = now;
            LogicEngine_input(&node->engine, LOGIC_SOURCE_LINE, (uint8_t)(i + 1), on);
            LogicEngine_answer(&node->engine, on ? line->onEvent : line->offEvent);
            node->linesChanged = true;
            continue;
        }
        if (on != line->reading) {
            line->reading = on;
            line->since = now;
        }
        const uint32_t debounce = line->timeMs ? line->timeMs : LOGIC_LINE_DEBOUNCE_MS;
        if (line->reading != line->on && now - line->since >= debounce) {
            line->on = line->reading;
            line->unsent = line->on ? 2 : 1;
            LogicEngine_input(&node->engine, LOGIC_SOURCE_LINE, (uint8_t)(i + 1), line->on);
            node->linesChanged = true;
        }
        if (line->unsent) {
            const uint64_t event = line->unsent == 2 ? line->onEvent : line->offEvent;
            if (event && !node->hooks->send(LOGIC_REPORT_EVENT, event, LOGIC_NONE)) continue;
            line->unsent = 0;
            LogicEngine_event(&node->engine, event);
            followEvent(node, event);
        }
    }
}

static void endPulses(LogicNode *node, uint32_t now)
{
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) {
        const LogicLine *line = &node->line[i];
        if (line->pulsing && now - line->since >= line->timeMs) setOutput(node, i, false, false);
    }
}

/* ------------------------------------------------------- clock times (5.1) */

#define NO_TIME 0xFFFF

static void applyClockTimes(LogicNode *node)
{
    for (uint8_t i = 0; i < LOGIC_CLOCK_TIMES; i++) {
        const uint8_t *t = &node->settings->clockTime[i].fromHour;
        const bool usable = t[0] < 24 && t[1] < 60 && t[2] < 24 && t[3] < 60 && (t[0] != t[2] || t[1] != t[3]);
        node->clockFrom[i] = usable ? (uint16_t)(t[0] * 60 + t[1]) : NO_TIME;
        node->clockUntil[i] = usable ? (uint16_t)(t[2] * 60 + t[3]) : NO_TIME;
    }
}

void LogicNode_clock(LogicNode *node, bool known, uint8_t hour, uint8_t minute)
{
    node->clockKnown = known && hour < 24 && minute < 60;
    node->clockHour = hour;
    node->clockMinute = minute;
}

/* From when the node is online, and the clock is known. A clock time that is not used, with the same
   from and until or a time that doesn't exist, is never on. */
static void readClock(LogicNode *node)
{
    if (!node->clockKnown) return;
    const uint16_t minutes = (uint16_t)(node->clockHour * 60 + node->clockMinute);
    for (uint8_t i = 0; i < LOGIC_CLOCK_TIMES; i++) {
        const uint16_t from = node->clockFrom[i], until = node->clockUntil[i];
        bool on = false;
        if (from != NO_TIME && from < until) on = minutes >= from && minutes < until;
        if (from != NO_TIME && from > until) on = minutes >= from || minutes < until;

        const uint8_t bit = (uint8_t)(1u << i);
        if ((node->clockTimesKnown & bit) && ((node->clockTimesOn & bit) != 0) == on) continue;
        node->clockTimesKnown |= bit;
        node->clockTimesOn = (uint8_t)(on ? node->clockTimesOn | bit : node->clockTimesOn & ~bit);
        LogicEngine_input(&node->engine, LOGIC_SOURCE_CLOCK_TIME, (uint8_t)(i + 1), on);
    }
}

/* ------------------------------------------------------------ the lists */

static void listConsumed(LogicNode *node)
{
    uint64_t circuitBefore[LOGIC_NODE_CIRCUITS];
    bool wasNew[LOGIC_NODE_CIRCUITS];
    const uint8_t countBefore = node->circuitCount;

    memcpy(circuitBefore, node->circuit, sizeof circuitBefore);
    memcpy(wasNew, node->circuitIsNew, sizeof wasNew);
    node->previous = node->consumed;
    node->consumed.count = 0;
    node->circuitCount = 0;

    for (int c = 0; c < LOGIC_NODE_CIRCUITS; c++)
        if (node->engine.link[c]) listCircuit(node, node->engine.link[c]);
    for (int i = 0; i < LOGIC_NODE_CONDITIONALS; i++) {
        const LogicConditional *conditional = &node->engine.conditional[i];
        for (int v = 0; v < 2; v++) {
            const LogicVariable *variable = &conditional->variable[v];
            const bool used = conditional->group != LOGIC_GROUP_BLOCKED
                              && LogicEngine_usesVariable(conditional, v) && variable->source == LOGIC_SOURCE_EVENTS;
            node->variableAt[i][v][0] = used ? listEvent(node, &node->consumed, variable->falseEvent) : NOT_LISTED;
            node->variableAt[i][v][1] = used ? listEvent(node, &node->consumed, variable->trueEvent) : NOT_LISTED;
        }
    }
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) {
        const LogicLine *line = &node->line[i];
        const bool output = isOutput(line->function);
        node->lineAt[i][0] = output ? listEvent(node, &node->consumed, line->offEvent) : NOT_LISTED;
        node->lineAt[i][1] = output ? listEvent(node, &node->consumed, line->onEvent) : NOT_LISTED;
    }
    for (uint8_t m = 0; m < SIGNAL_HEADS; m++) {
        const SignalHead *head = &node->signal.head[m];
        for (uint8_t r = 0; r < SIGNAL_RULES; r++) {
            const bool used = head->mast == m && head->rule[r].name != 0;
            node->ruleAt[m][r][0] = used ? listEvent(node, &node->consumed, head->rule[r].setAspect) : NOT_LISTED;
        }
    }
    for (uint8_t n = 0; n < SIGNAL_LAMP_HEADS; n++)
        for (uint8_t i = 0; i < SIGNAL_LAMPS; i++) {
            const SignalLamp *lamp = &node->signal.lampHead[n].lamp[i];
            node->lampAt[n][i][0] = lamp->individual ? listEvent(node, &node->consumed, lamp->off) : NOT_LISTED;
            node->lampAt[n][i][1] = lamp->individual ? listEvent(node, &node->consumed, lamp->on) : NOT_LISTED;
        }

    markNew(node, &node->consumed);
    for (uint8_t c = 0; c < node->circuitCount; c++) {
        node->circuitIsNew[c] = true;
        for (uint8_t b = 0; b < countBefore; b++)
            if (circuitBefore[b] == node->circuit[c]) node->circuitIsNew[c] = wasNew[b];
        node->announcing |= node->circuitIsNew[c];
    }
}

static void listProduced(LogicNode *node)
{
    node->previous = node->produced;
    node->produced.count = 0;
    for (int i = 0; i < LOGIC_NODE_CONDITIONALS; i++) {
        const LogicConditional *conditional = &node->engine.conditional[i];
        for (int a = 0; a < 4; a++) {
            const LogicAction *action = &conditional->action[a];
            const bool used = conditional->group != LOGIC_GROUP_BLOCKED && action->send != LOGIC_DONT_SEND;
            node->actionAt[i][a] = used ? listEvent(node, &node->produced, action->event) : NOT_LISTED;
        }
    }
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) {
        const LogicLine *line = &node->line[i];
        if (!isInput(line->function)) continue;
        node->lineAt[i][0] = listEvent(node, &node->produced, line->offEvent);
        node->lineAt[i][1] = listEvent(node, &node->produced, line->onEvent);
    }
    /* Signal: the masts' track speeds first, as other nodes' track circuits ask for them at startup,
       then every Aspect is Set, then every Aspect Cleared: what doesn't fit is an Aspect Cleared
       (signal_node_spec.md 6). */
    for (uint8_t m = 0; m < SIGNAL_HEADS; m++) {
        const SignalHead *head = &node->signal.head[m];
        node->linkAt[m] = NOT_LISTED;
        if (head->mast != m || head->link == 0) continue;
        if (head->link % 8 == 0) {
            /* The range answers Unknown; this one place is the speed sent now, Valid. */
            const uint8_t r = head->current;
            node->linkAt[m] = listEvent(node, &node->produced, head->link + (r == SIGNAL_NO_RULE ? 0 : head->rule[r].speed));
        } else {
            for (int speed = 0; speed < 8; speed++) listEvent(node, &node->produced, head->link + speed);
        }
    }
    for (int kind = 1; kind <= 2; kind++)
        for (uint8_t m = 0; m < SIGNAL_HEADS; m++) {
            const SignalHead *head = &node->signal.head[m];
            for (uint8_t r = 0; r < SIGNAL_RULES; r++) {
                const bool used = head->mast == m && head->rule[r].name != 0;
                const uint64_t event = kind == 1 ? head->rule[r].aspectSet : head->rule[r].aspectCleared;
                node->ruleAt[m][r][kind] = used ? listEvent(node, &node->produced, event) : NOT_LISTED;
            }
        }
    markNew(node, &node->produced);
}

uint64_t LogicNode_mastRange(const LogicNode *node, uint8_t head)
{
    const SignalHead *it = &node->signal.head[head];
    return it->mast == head && it->link % 8 == 0 ? it->link : 0;
}

/* What one setting says about its event. Where several share it, Valid wins, then Invalid. */
static void addState(LogicEventList *list, uint8_t at, uint8_t state)
{
    if (at == NOT_LISTED || state == LOGIC_NONE || list->state[at] == LOGIC_TRUE) return;
    list->state[at] = state;
}

/* Signal: what the masts and lamps say (signal_node_spec.md 6). A mast's Set Aspect and Aspect is
   Set are Valid for the rule it shows and Invalid for its others; Aspect Cleared the other way round. */
static void updateSignalStates(LogicNode *node)
{
    for (uint8_t m = 0; m < SIGNAL_HEADS; m++) {
        const SignalHead *head = &node->signal.head[m];
        if (head->mast != m) continue;
        const uint8_t current = head->current;
        for (uint8_t r = 0; r < SIGNAL_RULES && current != SIGNAL_NO_RULE; r++) {
            addState(&node->consumed, node->ruleAt[m][r][0], current == r);
            addState(&node->produced, node->ruleAt[m][r][1], current == r);
            addState(&node->produced, node->ruleAt[m][r][2], current != r);
        }
        if (head->link == 0 || current == SIGNAL_NO_RULE) continue;
        const uint8_t speed = head->rule[current].speed;
        if (node->linkAt[m] != NOT_LISTED) {
            node->produced.event[node->linkAt[m]] = head->link + speed;
            addState(&node->produced, node->linkAt[m], LOGIC_TRUE);
        } else if (head->link % 8) {
            for (uint8_t s = 0; s < 8; s++) addState(&node->produced, find(&node->produced, head->link + s), s == speed);
        }
    }
    for (uint8_t n = 0; n < SIGNAL_LAMP_HEADS; n++)
        for (uint8_t i = 0; i < SIGNAL_LAMPS; i++) {
            const SignalLamp *lamp = &node->signal.lampHead[n].lamp[i];
            if (!lamp->individual) continue;
            addState(&node->consumed, node->lampAt[n][i][0], !lamp->lit);
            addState(&node->consumed, node->lampAt[n][i][1], lamp->lit);
        }
}

/* The states other nodes get when they ask (6): of a variable, and of an outcome that stands. */
static void updateStates(LogicNode *node)
{
    memset(node->consumed.state, LOGIC_NONE, sizeof node->consumed.state);
    memset(node->produced.state, LOGIC_NONE, sizeof node->produced.state);

    for (int c = 0; c < LOGIC_NODE_CIRCUITS; c++) {
        const uint64_t link = node->engine.link[c];
        if (link % 8 == 0 || node->engine.speed[c] >= 8) continue;
        for (int speed = 0; speed < 8; speed++)
            addState(&node->consumed, find(&node->consumed, link + speed), node->engine.speed[c] == speed);
    }
    for (uint8_t i = 0; i < LOGIC_NODE_CONDITIONALS; i++) {
        if (node->engine.conditional[i].group == LOGIC_GROUP_BLOCKED) continue;
        const LogicStatus status = LogicEngine_status(&node->engine, i);
        const uint8_t variable[2] = { status.variable1, status.variable2 };
        for (int v = 0; v < 2; v++) {
            if (variable[v] == LOGIC_NONE) continue;
            addState(&node->consumed, node->variableAt[i][v][0], variable[v] == LOGIC_FALSE);
            addState(&node->consumed, node->variableAt[i][v][1], variable[v] == LOGIC_TRUE);
        }
        for (uint8_t a = 0; a < 4; a++)
            if (LogicEngine_actionStands(&node->engine, i, a)) addState(&node->produced, node->actionAt[i][a], LOGIC_TRUE);
    }
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) {
        const LogicLine *line = &node->line[i];
        LogicEventList *list = isOutput(line->function) ? &node->consumed : &node->produced;
        if (!isOutput(line->function) && !(isInput(line->function) && line->known)) continue;
        addState(list, node->lineAt[i][0], !line->on);
        addState(list, node->lineAt[i][1], line->on);
    }
    updateSignalStates(node);
}

/* ------------------------------------------------------------- settings */

static void applySettings(LogicNode *node)
{
    for (uint8_t c = 0; c < LOGIC_NODE_CIRCUITS; c++)
        LogicEngine_setTrackCircuit(&node->engine, c, getNumber(node->settings->circuitReceived[c].link, 8));
    for (uint8_t i = 0; i < LOGIC_NODE_CONDITIONALS; i++)
        LogicEngine_loadConditional(&node->engine, i, (const uint8_t *)&node->settings->conditional[i]);
    SignalEngine_load(&node->signal, &node->settings->signal);
    applyLines(node);
    applyClockTimes(node);
    node->notListed = 0;
    listConsumed(node);
    listProduced(node);
    node->settingsWaiting = node->settingsDone = false;
}

void LogicNode_settingsWritten(LogicNode *node, uint32_t now)
{
    node->settingsWaiting = true;
    node->settingsWrittenAt = now;
}

void LogicNode_settingsDone(LogicNode *node)
{
    node->settingsDone = node->settingsWaiting;
}

/* --------------------------------------------------- saved states (8.3) */

/* A record is a sequence number, the engine's states, the outputs that hold and are on (one bit each),
   Signal: the masts' rules and the lamps (signal_node_spec.md 8), spare bytes and a CRC of all of it. */
#define STATES_AT 4
#define OUTPUTS_AT (STATES_AT + LOGIC_STATES_BYTES(LOGIC_NODE_CIRCUITS))
#define SIGNAL_AT (OUTPUTS_AT + 2)
#define CRC_AT (LOGIC_RECORD_BYTES - 4)
static_assert(SIGNAL_AT + SIGNAL_STATES_BYTES <= CRC_AT, "a record holds the states");

static uint32_t crc32(const uint8_t *bytes, int count)
{
    uint32_t crc = 0xFFFFFFFF;
    while (count--) {
        crc ^= *bytes++;
        for (int bit = 0; bit < 8; bit++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320 : 0);
    }
    return ~crc;
}

/* Finds the newest good record. The next one goes in the place after it, which holds the oldest. */
static void restoreStates(LogicNode *node, const uint8_t *records)
{
    const uint8_t *newest = NULL;
    for (uint8_t r = 0; r < LOGIC_RECORDS; r++) {
        const uint8_t *record = records + r * LOGIC_RECORD_BYTES;
        if (getNumber(record + CRC_AT, 4) != crc32(record, CRC_AT)) continue;
        const uint32_t sequence = (uint32_t)getNumber(record, 4);
        if (newest && (int32_t)(sequence - node->sequence) <= 0) continue;
        newest = record;
        node->sequence = sequence;
        node->slot = (r + 1) % LOGIC_RECORDS;
    }
    if (newest) {
        LogicEngine_restoreStates(&node->engine, newest + STATES_AT);
        const uint16_t outputs = (uint16_t)getNumber(newest + OUTPUTS_AT, 2);
        for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++)
            if (isOutput(node->line[i].function) && node->line[i].timeMs == 0 && (outputs >> i & 1))
                setOutput(node, i, true, false);
        SignalEngine_restoreStates(&node->signal, newest + SIGNAL_AT);
    }
    node->engine.statesChanged = node->outputsChanged = node->signal.statesChanged = false;
}

static void startRecord(LogicNode *node)
{
    memset(node->record, 0, sizeof node->record);
    putNumber(node->record, 4, node->sequence + 1);
    LogicEngine_saveStates(&node->engine, node->record + STATES_AT);
    uint16_t outputs = 0;
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) {
        const LogicLine *line = &node->line[i];
        if (isOutput(line->function) && line->timeMs == 0 && line->on) outputs |= (uint16_t)(1u << i);
    }
    putNumber(node->record + OUTPUTS_AT, 2, outputs);
    SignalEngine_saveStates(&node->signal, node->record + SIGNAL_AT);
    putNumber(node->record + CRC_AT, 4, crc32(node->record, CRC_AT));
    node->saving = true;
    node->unsaved = false;
    node->page = 0;
}

/*
 * Saves the states a while after they change, one page per call because the chip is slow. Not
 * before startup is done: variables the answers had changed would be saved before anything was
 * evaluated, and after a power cut then, the same answers would no longer be a change.
 */
static void saveStates(LogicNode *node, uint32_t now)
{
    if (node->engine.phase != LOGIC_RUNNING) return;
    if (node->engine.statesChanged || node->outputsChanged || node->signal.statesChanged) {
        node->engine.statesChanged = node->outputsChanged = node->signal.statesChanged = false;
        if (!node->unsaved) node->firstChangeAt = now;
        node->unsaved = true;
        node->lastChangeAt = now;
    }

    if (node->saving) {
        const uint16_t at = node->page * LOGIC_PAGE_BYTES;
        if (!node->hooks->save((uint16_t)(node->slot * LOGIC_RECORD_BYTES + at), node->record + at)) {
            if (node->failedSaves < UINT8_MAX) node->failedSaves++;
            node->saving = false;
            node->unsaved = true;                                   /* again, after the usual wait */
            node->firstChangeAt = node->lastChangeAt = now;
        } else if (++node->page == LOGIC_RECORD_BYTES / LOGIC_PAGE_BYTES) {
            node->saving = false;
            node->sequence++;
            node->slot = (node->slot + 1) % LOGIC_RECORDS;
        }
        return;
    }

    if (!node->unsaved || !LogicEngine_idle(&node->engine)) return;
    if (now - node->lastChangeAt >= LOGIC_SAVE_AFTER_MS || now - node->firstChangeAt >= LOGIC_SAVE_LATEST_MS)
        startRecord(node);
}

/* ------------------------------------------------- startup and the bus */

static bool sendReport(void *context, uint64_t event)
{
    LogicNode *node = context;
    if (!node->online || !node->hooks->send(LOGIC_REPORT_EVENT, event, LOGIC_NONE)) return false;
    followEvent(node, event);
    return true;
}

void LogicNode_init(LogicNode *node, const LogicSettings *settings, const uint8_t *records, uint8_t chipKb,
                    const LogicNodeHooks *hooks)
{
    memset(node, 0, sizeof *node);
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) node->line[i].function = 0xFF;
    node->settings = settings;
    node->hooks = hooks;
    node->chipKb = chipKb;
    LogicEngine_init(&node->engine, LOGIC_NODE_CONDITIONALS, LOGIC_NODE_CIRCUITS, sendReport, node);
    SignalEngine_init(&node->signal);
    node->stopped = records == NULL;
    if (node->stopped) return;
    applySettings(node);
    restoreStates(node, records);
    updateStates(node);
    hooks->publish(node);
}

void LogicNode_online(LogicNode *node, uint32_t now)
{
    if (node->stopped || node->online) return;
    node->online = true;
    node->lastMessageAt = now;

    /* The library announced the lists while it logged in. */
    memset(node->consumed.isNew, 0, sizeof node->consumed.isNew);
    memset(node->produced.isNew, 0, sizeof node->produced.isNew);
    memset(node->circuitIsNew, 0, sizeof node->circuitIsNew);
    node->announcing = false;

    if (node->settings->atStartup == REMEMBER_ONLY) LogicEngine_start(&node->engine, false);
    else LogicEngine_ask(&node->engine);
}

void LogicNode_event(LogicNode *node, uint64_t event)
{
    if (node->stopped) return;
    LogicEngine_event(&node->engine, event);
    followEvent(node, event);
}

void LogicNode_answer(LogicNode *node, uint64_t event)
{
    if (node->stopped) return;
    LogicEngine_answer(&node->engine, event);
    if (node->engine.phase == LOGIC_ASKING) followAnswer(node, event);
}

/* The events to ask about, one by one: the track circuits' and then the variables'. 0 after the last. */
static uint64_t questionAt(const LogicNode *node, uint16_t n)
{
    if (n < node->circuitCount * 8) return node->circuit[n / 8] + n % 8;
    n -= node->circuitCount * 8;
    return n < node->consumed.count ? node->consumed.event[n] : 0;
}

static void askLayout(LogicNode *node, uint32_t now)
{
    if (node->engine.phase != LOGIC_ASKING || now - node->lastMessageAt < LOGIC_MESSAGE_GAP_MS) return;

    const uint64_t event = questionAt(node, node->question);
    if (event) {
        if (!node->hooks->send(LOGIC_ASK_PRODUCER, event, LOGIC_NONE)) return;
        node->question++;
        node->lastMessageAt = now;
        return;
    }
    const uint8_t seconds = node->settings->waitSeconds;
    const uint32_t wait = seconds >= 1 && seconds <= 60 ? seconds : DEFAULT_WAIT_SECONDS;
    if (now - node->lastMessageAt >= wait * 1000)
        LogicEngine_start(&node->engine, node->settings->atStartup == ASK_THEN_REPEAT);
}

static bool announceFrom(LogicNode *node, LogicEventList *list, LogicMessage message, uint32_t now)
{
    for (uint8_t i = 0; i < list->count; i++) {
        if (!list->isNew[i]) continue;
        if (node->hooks->send(message, list->event[i], list->state[i])) {
            list->isNew[i] = false;
            node->lastMessageAt = now;
        }
        return true;
    }
    return false;
}

/* Tells the other nodes about events that new settings brought, one per call. */
static void announce(LogicNode *node, uint32_t now)
{
    if (!node->announcing || now - node->lastMessageAt < LOGIC_MESSAGE_GAP_MS) return;
    for (uint8_t c = 0; c < node->circuitCount; c++) {
        if (!node->circuitIsNew[c]) continue;
        if (node->hooks->send(LOGIC_SAY_CONSUMER_OF_8, node->circuit[c], LOGIC_NONE)) {
            node->circuitIsNew[c] = false;
            node->lastMessageAt = now;
        }
        return;
    }
    node->announcing = announceFrom(node, &node->consumed, LOGIC_SAY_CONSUMER, now)
                       || announceFrom(node, &node->produced, LOGIC_SAY_PRODUCER, now);
}

/* Signal: the masts' events, each sent and then followed as one from the bus would be: by the
   conditionals, the outputs and the masts (signal_node_spec.md 3.2). */
static void sendSignalEvents(LogicNode *node)
{
    uint64_t event;
    uint8_t chain;
    for (int n = 0; n < EVENTS_PER_RUN && SignalEngine_nextEvent(&node->signal, &event, &chain); n++) {
        if (!node->hooks->send(LOGIC_REPORT_EVENT, event, LOGIC_NONE)) return;
        SignalEngine_eventSent(&node->signal);
        LogicEngine_event(&node->engine, event);
        followChain(node, event, chain);
    }
}

/* Signal: the lamps, every SIGNAL_FRAME_MS (signal_node_spec.md 3.4). */
static void showLamps(LogicNode *node, uint32_t now)
{
    if (now - node->frameAt < SIGNAL_FRAME_MS) return;
    node->frameAt = now;
    const uint16_t lines = SignalEngine_render(&node->signal, now);
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++)
        if (lines >> i & 1) node->hooks->showPixels(i, SignalEngine_frame(&node->signal, i), SIGNAL_FRAME_BYTES);
}

void LogicNode_run(LogicNode *node, uint32_t now)
{
    if (node->stopped) return;
    node->now = now;

    bool changed = false;
    if (node->settingsDone || (node->settingsWaiting && now - node->settingsWrittenAt >= LOGIC_SETTLE_MS)) {
        applySettings(node);
        changed = true;
    }
    if (node->online) {
        readInputs(node, now);
        readClock(node);
    }
    endPulses(node, now);
    changed |= LogicEngine_run(&node->engine, now, EVENTS_PER_RUN);
    if (node->online) sendSignalEvents(node);
    changed |= node->linesChanged || node->signal.changed;
    node->linesChanged = node->signal.changed = false;
    if (changed) {
        updateStates(node);
        node->hooks->publish(node);
    }
    if (node->online) {
        askLayout(node, now);
        announce(node, now);
    }
    saveStates(node, now);
    showLamps(node, now);
}

/* --------------------------------------------------- the status page (7.4) */

static uint8_t statusState(const LogicNode *node)
{
    if (node->stopped) return STATUS_STOPPED;
    if (node->engine.phase == LOGIC_STARTING) return STATUS_STARTING;
    return node->engine.phase == LOGIC_RUNNING ? STATUS_RUNNING : STATUS_ASKING;
}

void LogicNode_readStatus(LogicNode *node, uint32_t offset, uint8_t *bytes, uint16_t count)
{
    uint8_t *page = node->status;
    uint8_t inUse = 0;

    for (uint8_t i = 0; i < LOGIC_NODE_CONDITIONALS; i++) {
        uint8_t *at = page + LOGIC_STATUS_HEADER + i * 8;
        const LogicStatus status = LogicEngine_status(&node->engine, i);
        if (node->engine.conditional[i].group != LOGIC_GROUP_BLOCKED) inUse++;
        at[0] = status.variable1;
        at[1] = status.variable2;
        at[2] = status.value;
        at[3] = status.outcome;
        putNumber(at + 4, 4, status.delayLeftMs);
    }
    page[0] = statusState(node);
    page[1] = inUse;
    putNumber(page + 2, 2, (uint16_t)(node->consumed.count + node->circuitCount * 8));
    putNumber(page + 4, 2, node->produced.count);
    putNumber(page + 6, 2, node->notListed);
    putNumber(page + 8, 2, node->engine.eventsLost);
    page[10] = node->engine.chainStopped;
    page[11] = node->engine.ratePaused;
    page[12] = node->clockKnown ? node->clockHour : 255;
    page[13] = node->clockKnown ? node->clockMinute : 255;
    page[14] = node->failedSaves;
    page[15] = node->chipKb;
    putNumber(page + 16, 8, node->engine.lastEvent);
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) {
        const LogicLine *line = &node->line[i];
        const bool known = isOutput(line->function) || (isInput(line->function) && line->known);
        page[24 + i] = known ? line->on : LOGIC_NONE;
        if (isPixels(line->function)) page[24 + i] = 3;
        if (line->tooMany) page[24 + i] = 4;
    }
    for (uint8_t i = 0; i < LOGIC_CLOCK_TIMES; i++) {
        const bool known = (node->clockTimesKnown >> i & 1) && node->clockFrom[i] != NO_TIME;
        page[40 + i] = known ? (node->clockTimesOn >> i & 1) : LOGIC_NONE;
    }

    /* Signal (signal_node_spec.md 7.4). */
    uint8_t strings = 0;
    for (uint8_t i = 0; i < LOGIC_NODE_LINES; i++) strings += isPixels(node->line[i].function);
    page[48] = node->signal.masts;
    page[49] = node->signal.individualLamps;
    page[50] = strings;
    putNumber(page + 51, 2, node->signal.eventsLost);
    page[53] = node->signal.chainStopped;
    for (uint8_t h = 0; h < SIGNAL_HEADS; h++) {
        const uint8_t r = SignalEngine_rule(&node->signal, h);
        page[SIGNAL_STATUS_AT + h] = r == SIGNAL_NO_RULE ? 0 : (uint8_t)(r + 1);
    }
    for (uint8_t n = 0; n < SIGNAL_LAMP_HEADS; n++)
        for (uint8_t i = 0; i < SIGNAL_LAMPS; i++)
            page[SIGNAL_STATUS_AT + SIGNAL_HEADS + n * SIGNAL_LAMPS + i] = SignalEngine_lamp(&node->signal, n, i);

    memcpy(bytes, page + offset, count);
}
