/* signal_engine.c -- see signal_engine.h. */
#include "signal_engine.h"

#include <string.h>

#define NONE SIGNAL_NO_RULE

static uint64_t getNumber(const uint8_t *bytes, int count)
{
    uint64_t number = 0;
    while (count--) number = number << 8 | *bytes++;
    return number;
}

void SignalEngine_init(SignalEngine *engine)
{
    memset(engine, 0, sizeof *engine);
    for (uint8_t h = 0; h < SIGNAL_HEADS; h++) {
        SignalHead *head = &engine->head[h];
        head->mast = head->current = head->previous = NONE;
    }
}

/* ------------------------------------------------------------ settings */

static uint8_t usable(uint8_t value, uint8_t most)
{
    return value <= most ? value : 0;
}

static void loadHead(SignalEngine *engine, uint8_t h, const SignalStoredHead *stored, uint8_t mast)
{
    SignalHead *head = &engine->head[h];
    head->processing = stored->processing;
    head->mast = mast;
    head->line = usable(stored->line, SIGNAL_LINES);
    head->position = usable(stored->position, SIGNAL_POSITIONS);
    head->fade = stored->fade;
    memcpy(head->intensity, stored->intensity, sizeof head->intensity);
    head->link = getNumber(stored->link, 8);
    for (uint8_t r = 0; r < SIGNAL_RULES; r++) {
        const SignalStoredRule *from = &stored->rule[r];
        SignalRule *rule = &head->rule[r];
        rule->name = usable(from->name, 32);
        rule->speed = usable(from->speed, 7);
        rule->setAspect = getNumber(from->setAspect, 8);
        rule->aspectSet = getNumber(from->aspectSet, 8);
        rule->aspectCleared = getNumber(from->aspectCleared, 8);
        for (uint8_t i = 0; i < SIGNAL_LAMPS; i++) {
            head->phase[r][i] = usable(from->appearance[i].phase, SIGNAL_B_FAST);
            head->effect[r][i] = usable(from->appearance[i].effect, SIGNAL_STROBE);
        }
    }

    /* A mast keeps what it shows while that rule is still in use (3.1). */
    const bool first = mast == h;
    if (!first || head->current == NONE || head->rule[head->current].name == 0) {
        head->current = head->previous = NONE;
        head->startEffect = false;
    }
    if (!first) head->effectLamps = 0;
}

void SignalEngine_load(SignalEngine *engine, const SignalSettings *settings)
{
    uint8_t mast = NONE;
    engine->masts = 0;
    for (uint8_t h = 0; h < SIGNAL_HEADS; h++) {
        const uint8_t processing = settings->head[h].processing;
        if (processing == SIGNAL_ENABLED) {
            mast = h;
            engine->masts++;
        } else if (processing != SIGNAL_LINKED) {
            mast = NONE;                            /* Disabled, or a Linked head with no mast before it */
        }
        loadHead(engine, h, &settings->head[h], mast);
    }

    engine->individualLamps = 0;
    for (uint8_t n = 0; n < SIGNAL_LAMP_HEADS; n++) {
        const SignalStoredLampHead *stored = &settings->lampHead[n];
        SignalLampHead *lampHead = &engine->lampHead[n];
        lampHead->line = usable(stored->line, SIGNAL_LINES);
        lampHead->position = usable(stored->position, SIGNAL_POSITIONS);
        for (uint8_t i = 0; i < SIGNAL_LAMPS; i++) {
            const SignalStoredLamp *from = &stored->lamp[i];
            SignalLamp *lamp = &lampHead->lamp[i];
            lamp->on = getNumber(from->on, 8);
            lamp->off = getNumber(from->off, 8);
            lamp->fade = from->fade;
            lamp->phase = usable(from->phase, SIGNAL_B_FAST);
            lamp->intensity = from->intensity;
            lamp->individual = from->assignment == SIGNAL_INDIVIDUAL;
            if (lamp->individual) engine->individualLamps++;
            else lamp->lit = false;
        }
    }
    engine->changed = true;
}

void SignalEngine_setLine(SignalEngine *engine, uint8_t line, uint8_t order)
{
    if (line >= SIGNAL_LINES) return;
    engine->order[line] = order;
    memset(engine->frame[line], 0, SIGNAL_FRAME_BYTES);
    engine->unsent[line] = order != SIGNAL_NOT_PIXELS;
}

/* ------------------------------------------------------------- events */

static void queue(SignalEngine *engine, uint64_t event, uint8_t chain)
{
    if (event == 0) return;
    if (engine->outgoingCount == SIGNAL_OUTGOING_SIZE) {
        engine->eventsLost++;
        return;
    }
    SignalOutgoing *out = &engine->outgoing[(engine->outgoingFirst + engine->outgoingCount++) % SIGNAL_OUTGOING_SIZE];
    out->event = event;
    out->chain = chain;
}

/*
 * A mast's Set Aspect (3.2): the rule before is cleared, and the mast says so, says what it shows
 * now and sends the rule's track speed. The same rule again changes nothing and sends nothing. At the
 * chain limit the mast still changes, but sends nothing.
 */
static bool setRule(SignalEngine *engine, uint8_t m, uint8_t r, uint8_t chain)
{
    SignalHead *head = &engine->head[m];
    if (head->current == r) return false;
    const uint8_t old = head->current;
    head->previous = old;
    head->current = r;
    head->startEffect = true;

    if (chain >= SIGNAL_CHAIN_LIMIT) {
        engine->chainStopped = (uint8_t)(m + 1);
        engine->eventsLost++;
        return true;
    }
    if (old != NONE) queue(engine, head->rule[old].aspectCleared, (uint8_t)(chain + 1));
    queue(engine, head->rule[r].aspectSet, (uint8_t)(chain + 1));
    if (head->link) queue(engine, head->link + head->rule[r].speed, (uint8_t)(chain + 1));
    return true;
}

bool SignalEngine_event(SignalEngine *engine, uint64_t event, uint8_t chain)
{
    if (event == 0) return false;
    bool changed = false;

    for (uint8_t m = 0; m < SIGNAL_HEADS; m++) {
        const SignalHead *head = &engine->head[m];
        if (head->mast != m) continue;
        for (uint8_t r = 0; r < SIGNAL_RULES; r++) {
            const SignalRule *rule = &head->rule[r];
            if (rule->name == 0 || rule->setAspect != event) continue;
            changed |= setRule(engine, m, r, chain);
            break;                                  /* the first rule with the event */
        }
    }

    for (uint8_t n = 0; n < SIGNAL_LAMP_HEADS; n++) {
        for (uint8_t i = 0; i < SIGNAL_LAMPS; i++) {
            SignalLamp *lamp = &engine->lampHead[n].lamp[i];
            if (!lamp->individual) continue;
            const bool lit = event == lamp->on ? true : event == lamp->off ? false : lamp->lit;
            if (lit == lamp->lit) continue;
            lamp->lit = lit;
            changed = true;
        }
    }

    if (changed) engine->changed = engine->statesChanged = true;
    return changed;
}

bool SignalEngine_nextEvent(const SignalEngine *engine, uint64_t *event, uint8_t *chain)
{
    if (engine->outgoingCount == 0) return false;
    const SignalOutgoing *out = &engine->outgoing[engine->outgoingFirst];
    *event = out->event;
    *chain = out->chain;
    return true;
}

void SignalEngine_eventSent(SignalEngine *engine)
{
    if (engine->outgoingCount == 0) return;
    engine->outgoingFirst = (uint8_t)((engine->outgoingFirst + 1) % SIGNAL_OUTGOING_SIZE);
    engine->outgoingCount--;
}

/* ------------------------------------------------------------ the lamps */

/* A whole flash, on and off. Steady counts a second, for Strobe. 0: never lit. */
static uint32_t flashMs(uint8_t phase)
{
    switch (phase) {
    case SIGNAL_A_SLOW: case SIGNAL_B_SLOW: return SIGNAL_SLOW_MS;
    case SIGNAL_A_MEDIUM: case SIGNAL_B_MEDIUM: return SIGNAL_MEDIUM_MS;
    case SIGNAL_A_FAST: case SIGNAL_B_FAST: return SIGNAL_FAST_MS;
    case SIGNAL_STEADY: return 1000;
    default: return 0;
    }
}

/* Phase A is lit in the first half of each flash and B in the second, so A and B take turns. Every
   flash counts from the same clock, so lamps flashing together stay together. */
static bool phaseLit(uint8_t phase, uint32_t now)
{
    const uint32_t ms = flashMs(phase);
    if (phase == SIGNAL_STEADY || ms == 0) return ms != 0;
    const bool firstHalf = now % ms < ms / 2;
    return phase < SIGNAL_STEADY ? firstHalf : !firstHalf;
}

/* Strobe: a short flash where the lamp would come on. */
static bool strobeLit(uint8_t phase, uint32_t now)
{
    const uint32_t ms = flashMs(phase);
    if (ms == 0) return false;
    const uint32_t start = phase > SIGNAL_STEADY ? ms / 2 : 0;
    return (now % ms + ms - start) % ms < SIGNAL_STROBE_MS;
}

/* What a lamp gives its pixel channel. An incandescent lamp takes a while to come on and go off. */
static uint8_t output(uint16_t *level, bool lit, uint8_t fade, uint8_t intensity, uint32_t elapsed)
{
    if (fade != SIGNAL_FADE_INCANDESCENT) {
        *level = lit ? SIGNAL_FULL : 0;
        return lit ? intensity : 0;
    }
    if (lit) {
        const uint32_t step = elapsed * SIGNAL_FULL / SIGNAL_FADE_UP_MS;
        *level = (uint16_t)(*level + step >= SIGNAL_FULL ? SIGNAL_FULL : *level + step);
    } else {
        const uint32_t step = elapsed * SIGNAL_FULL / SIGNAL_FADE_DOWN_MS;
        *level = (uint16_t)(*level > step ? *level - step : 0);
    }
    return (uint8_t)((uint32_t)intensity * *level * *level / ((uint32_t)SIGNAL_FULL * SIGNAL_FULL));
}

/*
 * Transition down and H2 Red Flash (3.4): when a mast changes rule, each of its heads first lights
 * only the lamps that have one of them in the new rule and were not in use in the rule before, for the
 * longest of their times. Not after startup, when there is no rule before.
 */
static void startEffects(SignalEngine *engine, uint8_t m, uint32_t now)
{
    const uint8_t from = engine->head[m].previous, to = engine->head[m].current;
    engine->head[m].startEffect = false;
    for (uint8_t h = m; h < SIGNAL_HEADS && engine->head[h].mast == m; h++) {
        SignalHead *head = &engine->head[h];
        head->effectLamps = 0;
        head->effectMs = 0;
        head->effectFrom = now;
        if (from == NONE || to == NONE) continue;
        for (uint8_t i = 0; i < SIGNAL_LAMPS; i++) {
            const uint8_t effect = head->effect[to][i];
            if ((effect != SIGNAL_TRANSITION_DOWN && effect != SIGNAL_RED_FLASH)
                || head->phase[from][i] != SIGNAL_PHASE_NOT_USED)
                continue;
            const uint32_t ms = effect == SIGNAL_TRANSITION_DOWN ? SIGNAL_TRANSITION_MS : SIGNAL_RED_FLASH_MS;
            head->effectLamps |= (uint8_t)(1u << i);
            if (ms > head->effectMs) head->effectMs = ms;
        }
    }
}

static bool headLampLit(const SignalEngine *engine, const SignalHead *head, uint8_t i, uint32_t now)
{
    const uint8_t r = engine->head[head->mast].current;
    if (r == NONE) return false;
    if (head->effectLamps && now - head->effectFrom < head->effectMs) return head->effectLamps >> i & 1;
    const uint8_t phase = head->phase[r][i];
    return head->effect[r][i] == SIGNAL_STROBE ? strobeLit(phase, now) : phaseLit(phase, now);
}

/* Which byte of a pixel a lamp is. Lamp 1 is red, 2 green and 3 blue on an RGB pixel. */
static uint8_t byteOf(uint8_t order, uint8_t lamp)
{
    return order == SIGNAL_GRB && lamp < 2 ? (uint8_t)(1 - lamp) : lamp;
}

/* One string's pixels (3.3): the signal heads on it, the first where two share a position, and
   then the lamps under individual control, over any head's. */
static void renderLine(SignalEngine *engine, uint8_t line, uint8_t *bytes, uint32_t now, uint32_t elapsed)
{
    const uint8_t order = engine->order[line];
    uint8_t taken[SIGNAL_POSITIONS / 8] = { 0 };
    memset(bytes, 0, SIGNAL_FRAME_BYTES);

    for (uint8_t h = 0; h < SIGNAL_HEADS; h++) {
        SignalHead *head = &engine->head[h];
        if (head->mast == NONE || head->line != line + 1 || head->position == 0) continue;
        const uint8_t p = (uint8_t)(head->position - 1);
        const bool free = !(taken[p / 8] >> (p % 8) & 1);
        taken[p / 8] |= (uint8_t)(1u << (p % 8));
        for (uint8_t i = 0; i < SIGNAL_LAMPS; i++) {
            const uint8_t value = output(&head->level[i], headLampLit(engine, head, i, now), head->fade,
                                         head->intensity[i], elapsed);
            if (free) bytes[p * 3 + byteOf(order, i)] = value;
        }
    }

    for (uint8_t n = 0; n < SIGNAL_LAMP_HEADS; n++) {
        SignalLampHead *lampHead = &engine->lampHead[n];
        if (lampHead->line != line + 1 || lampHead->position == 0) continue;
        const uint8_t p = (uint8_t)(lampHead->position - 1);
        for (uint8_t i = 0; i < SIGNAL_LAMPS; i++) {
            SignalLamp *lamp = &lampHead->lamp[i];
            if (!lamp->individual) continue;
            const bool lit = lamp->lit && phaseLit(lamp->phase, now);
            bytes[p * 3 + byteOf(order, i)] = output(&lamp->level, lit, lamp->fade, lamp->intensity, elapsed);
        }
    }
}

uint16_t SignalEngine_render(SignalEngine *engine, uint32_t now)
{
    uint32_t elapsed = engine->rendered ? now - engine->now : 0;
    if (elapsed > 1000) elapsed = 1000;
    engine->now = now;
    engine->rendered = true;

    for (uint8_t m = 0; m < SIGNAL_HEADS; m++)
        if (engine->head[m].startEffect) startEffects(engine, m, now);

    uint16_t toSend = 0;
    for (uint8_t line = 0; line < SIGNAL_LINES; line++) {
        if (engine->order[line] == SIGNAL_NOT_PIXELS) continue;
        uint8_t bytes[SIGNAL_FRAME_BYTES];
        renderLine(engine, line, bytes, now, elapsed);
        const bool changed = memcmp(bytes, engine->frame[line], SIGNAL_FRAME_BYTES) != 0;
        if (!changed && !engine->unsent[line] && now - engine->sentAt[line] < SIGNAL_REFRESH_MS) continue;
        memcpy(engine->frame[line], bytes, SIGNAL_FRAME_BYTES);
        engine->sentAt[line] = now;
        engine->unsent[line] = false;
        toSend |= (uint16_t)(1u << line);
    }
    return toSend;
}

const uint8_t *SignalEngine_frame(const SignalEngine *engine, uint8_t line)
{
    return engine->frame[line];
}

/* ------------------------------------------------- saved states, status */

void SignalEngine_saveStates(const SignalEngine *engine, uint8_t *bytes)
{
    memset(bytes, 0, SIGNAL_STATES_BYTES);
    for (uint8_t h = 0; h < SIGNAL_HEADS; h++)
        bytes[h] = engine->head[h].mast == h ? engine->head[h].current : NONE;
    for (uint8_t n = 0; n < SIGNAL_LAMP_HEADS; n++)
        for (uint8_t i = 0; i < SIGNAL_LAMPS; i++) {
            const uint16_t bit = (uint16_t)(n * SIGNAL_LAMPS + i);
            if (engine->lampHead[n].lamp[i].lit) bytes[SIGNAL_HEADS + bit / 8] |= (uint8_t)(1u << (bit % 8));
        }
}

void SignalEngine_restoreStates(SignalEngine *engine, const uint8_t *bytes)
{
    for (uint8_t h = 0; h < SIGNAL_HEADS; h++) {
        SignalHead *head = &engine->head[h];
        const uint8_t r = bytes[h];
        const bool usable = head->mast == h && r < SIGNAL_RULES && head->rule[r].name != 0;
        head->current = usable ? r : NONE;
        head->previous = NONE;
        head->startEffect = false;
    }
    for (uint8_t n = 0; n < SIGNAL_LAMP_HEADS; n++)
        for (uint8_t i = 0; i < SIGNAL_LAMPS; i++) {
            SignalLamp *lamp = &engine->lampHead[n].lamp[i];
            const uint16_t bit = (uint16_t)(n * SIGNAL_LAMPS + i);
            lamp->lit = lamp->individual && (bytes[SIGNAL_HEADS + bit / 8] >> (bit % 8) & 1);
        }
    engine->changed = true;
    engine->statesChanged = false;
}

uint8_t SignalEngine_rule(const SignalEngine *engine, uint8_t head)
{
    const uint8_t m = engine->head[head].mast;
    return m == NONE ? NONE : engine->head[m].current;
}

uint8_t SignalEngine_lamp(const SignalEngine *engine, uint8_t lampHead, uint8_t lamp)
{
    const SignalLamp *it = &engine->lampHead[lampHead].lamp[lamp];
    return it->individual ? it->lit : 2;
}
