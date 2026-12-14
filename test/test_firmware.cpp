/*
 * test_firmware.cpp -- tests of the whole firmware on a PC: the sketch, the callbacks, the settings
 * code, the storage driver and the LCC library as they are in the node, with a simulated CAN bus,
 * settings chip and clock. This program plays JMRI and the rest of the layout, one CAN frame at a time.
 * Run it with run_tests.py. Left out: the CAN chip's driver, the watchdog and firmware upgrades.
 *
 * What the node sends is written down as text, one word for each message:
 *   Bocc          the event Bocc (event IDs are short names in 64 bits), #1004 is the node's own
 *                 event ID ending in 1004
 *   ?Bocc         Identify Producer
 *   +Bocc *RED    Consumer Identified and Producer Identified. A state follows: ! Valid, - Invalid
 *   +[RX+7]       Consumer Range Identified, as the event ID that stands for the range
 *   INIT          Initialization Complete
 */
#include "../LCC_RPiPico_Signal.ino"

#include "../logic_node.h"
#include "../src/drivers/canbus/can_rx_statemachine.h"

extern "C" int putchar(int c);

/* ------------------------------------------- what survives a power cut */

/* The chip the build is for: a 24LC256, or a 24LC512 for a 64 KB build. */
#define CHIP_PAGE (I2C_DEVICESIZE == 65536 ? 128 : 64)

static struct {
    uint8_t chip[I2C_DEVICESIZE], chipBefore[I2C_DEVICESIZE];
    uint32_t chipSize;
    bool chipThere;
    int cycles;                         /* write cycles of the chip */
    int cyclesUntilPowerCut;            /* after this many, nothing is written; -1 is never */
    bool buttonsHeld;
    bool pinDrivenLow[32];              /* what drives the board's inputs from outside */
    const char *testName;
    int checks, failures;
} kept;

/* ------------------------------------------------------ the fake board */

static uint64_t timeUs;
static uint64_t chipBusyUntil;
static bool rebooted;
static const char *typed = "";
static char console[20000];
static unsigned consoleLength;
static repeating_timer_callback_t timerCallback;

Console Serial;
Board rp2040;
TwoWire Wire, Wire1;

uint32_t millis(void) { return (uint32_t)(timeUs / 1000); }
uint32_t micros(void) { return (uint32_t)++timeUs; }
void delay(uint32_t ms) { timeUs += ms * 1000; }
static int pinModeOf[32];
static bool pinHigh[32];                /* an output's level */

void pinMode(int pin, int mode) { pinModeOf[pin] = mode; }
void digitalWrite(int pin, int level) { pinHigh[pin] = level == HIGH; }
int digitalRead(int pin)
{
    if (kept.buttonsHeld && (pin == BLUE_BUTTON_PIN || pin == GOLD_BUTTON_PIN)) return LOW;
    if (pinModeOf[pin] == OUTPUT) return pinHigh[pin] ? HIGH : LOW;
    return kept.pinDrivenLow[pin] ? LOW : HIGH;
}
void Board::reboot() { rebooted = true; }

/* Signal: the pixel strings (signal_pixels.cpp on the board), as last sent. */
static uint8_t stringPin[LOGIC_NODE_LINES];     /* 0: not a string */
static uint8_t stringBytes[LOGIC_NODE_LINES][SIGNAL_FRAME_BYTES];
static int stringShows[LOGIC_NODE_LINES];

void SignalPixels_setup(uint8_t line, uint8_t pin, bool on)
{
    stringPin[line] = on ? pin : 0;
    memset(stringBytes[line], 0, sizeof stringBytes[line]);
}

void SignalPixels_show(uint8_t line, const uint8_t *bytes, uint16_t count)
{
    if (!stringPin[line]) return;
    memcpy(stringBytes[line], bytes, count);
    stringShows[line]++;
}

void Console::print(const char *text)
{
    while (*text && consoleLength < sizeof console - 1) console[consoleLength++] = *text++;
    console[consoleLength] = 0;
}
int Console::available() { return *typed != 0; }
int Console::read() { return *typed ? *typed++ : -1; }
size_t Console::readBytesUntil(char end, char *to, size_t most)
{
    size_t n = 0;
    while (n < most && *typed && *typed != end) to[n++] = *typed++;
    if (*typed == end) typed++;
    return n;
}

bool add_repeating_timer_ms(int32_t, repeating_timer_callback_t callback, void *, struct repeating_timer *)
{
    timerCallback = callback;
    return true;
}

static uint8_t wire[300];
static int wireCount, wireAddress, wireRead;
static uint32_t chipAddress;

static bool chipAnswers() { return kept.chipThere && wireAddress == 0x50 && timeUs >= chipBusyUntil; }

void TwoWire::beginTransmission(int address) { wireAddress = address; wireCount = 0; }
size_t TwoWire::write(uint8_t value) { wire[wireCount++] = value; return 1; }
size_t TwoWire::write(const uint8_t *bytes, size_t count)
{
    for (size_t i = 0; i < count; i++) write(bytes[i]);
    return count;
}
int TwoWire::endTransmission(bool)
{
    timeUs += 25 * (wireCount + 1);
    if (this != &Wire1 || !chipAnswers()) {
        timeUs += 400;                  /* more than it takes, to have fewer polls to simulate */
        return 2;
    }
    if (wireCount < 2) return 0;
    chipAddress = (wire[0] << 8 | wire[1]) % kept.chipSize;
    if (wireCount == 2) return 0;
    const uint32_t page = chipAddress / CHIP_PAGE * CHIP_PAGE;
    if (kept.cyclesUntilPowerCut != 0)
        for (int i = 2; i < wireCount; i++) kept.chip[page + (chipAddress - page + i - 2) % CHIP_PAGE] = wire[i];
    if (kept.cyclesUntilPowerCut > 0) kept.cyclesUntilPowerCut--;
    kept.cycles++;
    chipBusyUntil = timeUs + 3500;
    return 0;
}
size_t TwoWire::requestFrom(int address, int count)
{
    wireAddress = address;
    if (this != &Wire1 || !chipAnswers()) return 0;
    for (int i = 0; i < count; i++) wire[i] = kept.chip[chipAddress++ % kept.chipSize];
    wireRead = 0;
    timeUs += 25 * (count + 1);
    return count;
}
int TwoWire::read() { return wire[wireRead++]; }

/* Not tested here. */
void NodeWatchdog_print_boot_report(void) {}
void NodeWatchdog_core0_tick(void) {}
void NodeWatchdog_core1_tick(void) {}
void NodeWatchdog_feed(void) {}
void NodeWatchdog_print_status(void) {}
void NodeWatchdog_hang(uint8_t) {}
const node_parameters_t *NodeFirmware_node_parameters(const node_parameters_t *full) { return full; }
void NodeFirmware_freeze(openlcb_statemachine_info_t *, config_mem_operations_request_info_t *) {}
void NodeFirmware_unfreeze(openlcb_statemachine_info_t *, config_mem_operations_request_info_t *) {}
void NodeFirmware_write(openlcb_statemachine_info_t *, config_mem_write_request_info_t *, write_result_t) {}
void NodeFirmware_run(void) {}
void NodeFirmware_print_status(void) {}

/* ------------------------------------------------------------- results */

static char sent[20000];
static unsigned sentLength;

static void print(const char *text)
{
    while (*text) putchar(*text++);
}

static void printNumber(unsigned long number)
{
    if (number > 9) printNumber(number / 10);
    putchar('0' + number % 10);
}

static void append(char c)
{
    if (sentLength < sizeof sent - 1) sent[sentLength++] = c;
    sent[sentLength] = 0;
}

static void forget(void)
{
    sentLength = 0;
    sent[0] = 0;
}

static void check(const char *what, const char *expected)
{
    kept.checks++;
    if (strcmp(sent, expected) != 0) {
        kept.failures++;
        print("FAILED  "); print(kept.testName); print("\n    at "); print(what);
        print("\n    expected  "); print(*expected ? expected : "nothing");
        print("\n    got       "); print(*sent ? sent : "nothing"); putchar('\n');
    }
    forget();
}

static void checkNumber(const char *what, unsigned long got, unsigned long expected)
{
    kept.checks++;
    if (got == expected) return;
    kept.failures++;
    print("FAILED  "); print(kept.testName); print("\n    "); print(what);
    print(": expected "); printNumber(expected); print(", got "); printNumber(got); putchar('\n');
}

/* The C library functions that rv32_start.c does not have. */
extern "C" {
void __assert_func(const char *file, int line, const char *, const char *what)
{
    print("assert failed: "); print(what); print(" in "); print(file); print(", line "); printNumber(line); putchar('\n');
    __builtin_trap();
}
int sprintf(char *to, const char *, ...) { *to = 0; return 0; }     /* only for the log of CAN frames */
size_t strlen(const char *text)
{
    size_t n = 0;
    while (text[n]) n++;
    return n;
}
char *strcat(char *to, const char *from)
{
    char *end = to + strlen(to);
    while ((*end++ = *from++)) {}
    return to;
}
char *strstr(const char *text, const char *part)
{
    for (; *text; text++)
        if (memcmp(text, part, strlen(part)) == 0) return (char *)text;
    return NULL;
}
unsigned long long strtoull(const char *text, char **, int)         /* only in base 16 */
{
    unsigned long long number = 0;
    for (; (*text >= '0' && *text <= '9') || (*text >= 'A' && *text <= 'F'); text++) number = number << 4 | ((*text & 15) + (*text > '9' ? 9 : 0));
    return number;
}
}

static void checkConsole(const char *text)
{
    checkNumber(text, strstr(console, text) != NULL, 1);
    consoleLength = 0;
    console[0] = 0;
}

/* ------------------------------------------------------------- the bus */

#define NODE 0x050101019422u
#define JMRI 0x777                      /* this program's CAN alias */

static can_msg_t toNode[200];
static int toNodeFirst, toNodeLast;
static unsigned nodeAlias;
static uint8_t datagram[80];            /* the last one from the node */
static int datagramLength;
static bool datagramComplete, accepted, rejected;
static int framesSent;

static uint64_t eventId(const char *name)
{
    uint64_t event = 0;
    int shift = 56;
    if (*name == '#') return ((uint64_t)NODE << 16) + strtoull(name + 1, NULL, 16);
    for (; *name && *name != '+'; name++, shift -= 8) event |= (uint64_t)(uint8_t)*name << shift;
    if (*name == '+') event += name[1] - '0';
    return event;
}

static void appendEvent(const uint8_t *bytes)
{
    uint64_t event = 0;
    for (int i = 0; i < 8; i++) event = event << 8 | bytes[i];
    if (event >> 16 == 0x010100000100u) {                       /* the default fast clock's */
        append('C'); append('L'); append('K');
        for (int shift = 12; shift >= 0; shift -= 4) append("0123456789ABCDEF"[event >> shift & 15]);
        return;
    }
    if (event >> 16 == NODE) {
        append('#');
        for (int shift = 12; shift >= 0; shift -= 4) append("0123456789ABCDEF"[event >> shift & 15]);
        return;
    }
    for (int i = 0; i < 8; i++) {
        if (bytes[i] >= ' ') append((char)bytes[i]);
        else if (bytes[i]) { append('+'); append((char)('0' + bytes[i])); }
    }
}

static void frameToNode(uint32_t identifier, const uint8_t *bytes, int count)
{
    can_msg_t *frame = &toNode[toNodeLast++ % 200];
    memset(frame, 0, sizeof *frame);
    frame->identifier = identifier | JMRI;
    frame->payload_count = (uint8_t)count;
    for (int i = 0; i < count; i++) frame->payload[i] = bytes[i];
}

static void eventToNode(uint32_t mti, const char *name)
{
    uint8_t bytes[8];
    const uint64_t event = eventId(name);
    for (int i = 0; i < 8; i++) bytes[i] = (uint8_t)(event >> (56 - 8 * i));
    frameToNode(0x19000000 | mti << 12, bytes, 8);
}

bool RPiPicoCanDriver_transmit_raw_can_frame(can_msg_t *frame)
{
    const uint32_t id = frame->identifier;
    const uint8_t *bytes = (const uint8_t *)frame->payload;
    const char *before = NULL, *after = "";
    const unsigned type = id >> 24, field = id >> 12 & 0xFFF;

    framesSent++;
    nodeAlias = id & 0xFFF;
    if (type >= 0x1A && type <= 0x1D && field == JMRI) {
        if (type <= 0x1B) datagramLength = 0;
        for (int i = 0; i < frame->payload_count && datagramLength < 80; i++) datagram[datagramLength++] = bytes[i];
        if (type == 0x1A || type == 0x1D) {
            const uint8_t ok[3] = { (uint8_t)(nodeAlias >> 8), (uint8_t)nodeAlias, 0 };
            frameToNode(0x19A28000, ok, 3);
            datagramComplete = true;
        }
        return true;
    }
    if (type != 0x19) return true;
    switch (field) {
    case 0xA28: accepted = true; return true;
    case 0xA48: rejected = true; return true;
    case 0x100: before = "INIT"; break;
    case 0x5B4: before = ""; break;
    case 0x914: before = "?"; break;
    case 0x4C7: before = "+"; break;
    case 0x4C4: before = "+"; after = "!"; break;
    case 0x4C5: before = "+"; after = "-"; break;
    case 0x4A4: before = "+["; after = "]"; break;
    case 0x524: before = "*["; after = "]"; break;
    case 0x547: before = "*"; break;
    case 0x544: before = "*"; after = "!"; break;
    case 0x545: before = "*"; after = "-"; break;
    default: before = "unexpected"; break;
    }
    if (sentLength) append(' ');
    while (*before) append(*before++);
    if (field != 0x100) appendEvent(bytes);
    while (*after) append(*after++);
    return true;
}

bool RPiPicoCanDriver_is_can_tx_buffer_clear(void) { return true; }
void RPiPicoCanDriver_setup(void) {}
void RPiPicoCanDriver_pause_can_rx(void) {}
void RPiPicoCanDriver_resume_can_rx(void) {}
void RPiPicoCanDriver_process_receive(void)
{
    if (toNodeFirst == toNodeLast) return;
    can_msg_t frame = toNode[toNodeFirst++ % 200];
    CanRxStatemachine_incoming_can_driver_callback(&frame);
}

/* ------------------------------------------------------------ the node */

static void once(void)
{
    const uint64_t before = timeUs;
    loop();
    timeUs += 1000;
    if (timeUs / 100000 != before / 100000) timerCallback(NULL);
}

static void wait(uint32_t ms)
{
    const uint64_t until = timeUs + (uint64_t)ms * 1000;
    while (timeUs < until && !rebooted) once();
}

/* Everything in memory, as it was before setup(), is kept above the program. */
extern "C" char __DATA_BEGIN__[], _end[];
#define MEMORY_COPY ((char *)0x280000)

static void powerCut(void)
{
    memcpy(MEMORY_COPY - sizeof kept, &kept, sizeof kept);
    memcpy(__DATA_BEGIN__, MEMORY_COPY, (size_t)(_end - __DATA_BEGIN__));
    memcpy(&kept, MEMORY_COPY - sizeof kept, sizeof kept);
    kept.cyclesUntilPowerCut = -1;
    timeUs = 1000000;
    setup();
}

static void newTest(const char *name, uint8_t chipFill)
{
    kept.testName = name;
    kept.chipSize = I2C_DEVICESIZE;
    kept.chipThere = true;
    kept.buttonsHeld = false;
    memset(kept.pinDrivenLow, 0, sizeof kept.pinDrivenLow);
    memset(kept.chip, chipFill, sizeof kept.chip);
    powerCut();
    typed = "N050101019422\nY";
    wait(10);
    checkNumber("a node ID from the console reboots", rebooted, 1);
    powerCut();
}

/* ------------------------------------------------------------ JMRI */

static void sendDatagram(const uint8_t *bytes, int count)
{
    accepted = rejected = datagramComplete = false;
    for (int at = 0; at < count; at += 8) {
        const int n = count - at < 8 ? count - at : 8;
        const uint32_t type = count <= 8 ? 0x1A : at == 0 ? 0x1B : at + 8 >= count ? 0x1D : 0x1C;
        frameToNode(type << 24 | nodeAlias << 12, bytes + at, n);
    }
    for (int i = 0; i < 400 && !accepted && !rejected; i++) once();
}

static bool waitForReply(void)
{
    for (int i = 0; i < 2000 && !datagramComplete; i++) once();
    return datagramComplete;
}

static int header(uint8_t *bytes, uint8_t command, uint32_t address)
{
    bytes[0] = 0x20;
    bytes[1] = command;
    for (int i = 0; i < 4; i++) bytes[2 + i] = (uint8_t)(address >> (24 - 8 * i));
    return 6;
}

/* Returns the number of bytes read, or -1 if the node says it failed. They are in datagram[6]. */
static int readSpace253(uint32_t address, uint8_t count)
{
    uint8_t bytes[8];
    const int n = header(bytes, 0x41, address);
    bytes[n] = count;
    sendDatagram(bytes, n + 1);
    if (!waitForReply() || datagram[1] != 0x51) return -1;
    return datagramLength - 6;
}

static bool writeSpace253(uint32_t address, const void *data, int count)
{
    uint8_t bytes[72];
    const int n = header(bytes, 0x01, address);
    memcpy(bytes + n, data, (size_t)count);
    sendDatagram(bytes, n + count);
    return waitForReply() && datagram[1] == 0x11;
}

static void command(uint8_t which, bool withNodeId)
{
    uint8_t bytes[8] = { 0x20, which };
    for (int i = 0; i < 6; i++) bytes[2 + i] = (uint8_t)((uint64_t)NODE >> (40 - 8 * i));
    sendDatagram(bytes, withNodeId ? 8 : 2);
}

#define UPDATE_COMPLETE 0xA8
#define FACTORY_RESET 0xAA

#define AT(member) ((uint32_t)offsetof(LogicSettings, member))

static void writeByte(uint32_t address, uint8_t value)
{
    checkNumber("the write is accepted", writeSpace253(address, &value, 1), 1);
}

static void writeEvent(uint32_t address, const char *name)
{
    uint8_t bytes[8];
    const uint64_t event = eventId(name);
    for (int i = 0; i < 8; i++) bytes[i] = (uint8_t)(event >> (56 - 8 * i));
    checkNumber("the write is accepted", writeSpace253(address, bytes, 8), 1);
}

/* The mast as a user sets it up in JMRI, one setting at a time. */
static void writeMast(void)
{
    static const char *const on[] = { "Bocc", "Cocc" }, *const off[] = { "Bclr", "Cclr" };
    static const char *const aspect[] = { "RED", "YEL", "GRN" };
    for (int i = 0; i < 3; i++) {
        const uint32_t at = AT(conditional) + i * sizeof(LogicStoredConditional);
        writeByte(at + offsetof(LogicStoredConditional, group), i < 2 ? LOGIC_GROUP_GROUP : LOGIC_GROUP_LAST);
        writeByte(at + offsetof(LogicStoredConditional, function), i < 2 ? LOGIC_V1_ONLY : LOGIC_NULL);
        if (i < 2) {
            writeEvent(at + offsetof(LogicStoredConditional, variable1.trueEvent), on[i]);
            writeEvent(at + offsetof(LogicStoredConditional, variable1.falseEvent), off[i]);
        }
        writeByte(at + offsetof(LogicStoredConditional, action[0].send), LOGIC_IMMEDIATELY);
        writeEvent(at + offsetof(LogicStoredConditional, action[0].event), aspect[i]);
    }
}

static void report(const char *event, const char *expected)
{
    eventToNode(0x5B4, event);
    wait(20);
    check(event, expected);
}

static uint8_t status(uint32_t offset)
{
    checkNumber("the status can be read", (unsigned long)readSpace253(LOGIC_STATUS_ADDRESS + offset, 8), 8);
    return datagram[6];
}

/* ---------------------------------------------------------------- tests */

static void testNewNode(void)
{
    newTest("A new node", 0xFF);
    checkNumber("marker", NodeIdentity_read_eeprom_version(), EEPROM_VERSION);
    checkNumber("the last byte is as it was", kept.chip[I2C_DEVICESIZE - 1], 0xFF);
    wait(2000);
    check("login", "INIT");
    checkNumber("starts by asking", status(0), 1);
    wait(2000);
    checkNumber("running", status(0), 2);
    checkNumber("chip", status(15), I2C_DEVICESIZE / 1024);
    check("nothing on the bus", "");

    checkNumber("name", (unsigned long)readSpace253(0, 64), 64);
    checkNumber("name", memcmp(datagram + 6, "Southern Piedmont", 18), 0);
    checkNumber("the end of the settings", (unsigned long)readSpace253(sizeof(LogicSettings) - 8, 8), 8);
    checkNumber("the last action", (unsigned long)readSpace253(AT(conditional[LOGIC_NODE_CONDITIONALS - 1].action[3].event), 8), 8);
    appendEvent(datagram + 6);
    check("the last action's event", LOGIC_NODE_CONDITIONALS == 128 ? "#13FF" : "#11FF");

    checkNumber("past the settings", readSpace253(sizeof(LogicSettings) - 4, 8) == -1, 1);
    checkNumber("the saved states", readSpace253(LOGIC_RECORDS_ADDRESS, 8) == -1, 1);
    checkNumber("the node ID", readSpace253(CONFIG_MEM_SIZE, 8) == -1, 1);
    checkNumber("the end of the status", (unsigned long)readSpace253(LOGIC_STATUS_ADDRESS + LOGIC_STATUS_BYTES - 8, 8), 8);
    checkNumber("past the status, the library reads less", (unsigned long)readSpace253(LOGIC_STATUS_ADDRESS + LOGIC_STATUS_BYTES - 4, 8), 4);

    const uint8_t zeros[8] = { 0 };
    memcpy(kept.chipBefore, kept.chip, sizeof kept.chip);
    checkNumber("writing past the settings", writeSpace253(sizeof(LogicSettings) - 4, zeros, 8), 0);
    checkNumber("writing the node ID", writeSpace253(CONFIG_MEM_SIZE, zeros, 8), 0);
    checkNumber("writing the status", writeSpace253(LOGIC_STATUS_ADDRESS, zeros, 8), 0);
    checkNumber("the chip is as it was", memcmp(kept.chipBefore, kept.chip, sizeof kept.chip), 0);
}

/* The node ID as JMRI shows it, with dots: once, 'N' read 12 characters, "05.01.01.01.", and wrote 0x05. */
static void testNodeIdForms(void)
{
    newTest("The node ID typed with dots", 0xFF);
    wait(2000);
    consoleLength = 0;
    console[0] = 0;

    typed = "N05.01.01.01.94\r\n";
    wait(10);
    checkConsole("Usage: N<12 hex digits>");
    typed = "Y";
    wait(10);
    checkConsole("Nothing is waiting for 'Y'");

    typed = "N05.01.01.01.94.1Ai\r\n";
    wait(10);
    checkNumber("the rest of the line isn't run", strstr(console, "Resetting NVM") == NULL, 1);
    checkConsole("Usage: N<12 hex digits>");

    typed = "N000000000000000000000000000000000000000000000000000000000000i\nY";   /* past the 48 read */
    wait(10);
    checkNumber("a long line: none of it is run", strstr(console, "Resetting NVM") == NULL, 1);
    checkConsole("Nothing is waiting for 'Y'");
    checkNumber("no reboot yet", rebooted, 0);

    typed = "N05.01.01.01.94.1A\r\n";
    wait(10);
    checkConsole("Confirm with 'Y'");
    checkNumber("not without Y", rebooted, 0);
    typed = "Y";
    wait(10);
    checkNumber("Y reboots", rebooted, 1);
    powerCut();
    checkNumber("the ID with dots", NodeIdentity_read() == 0x05010101941AULL, 1);

    typed = "N 05:01:01:01:94:22\nY";
    wait(10);
    checkNumber("with colons, Y reboots", rebooted, 1);
    powerCut();
    checkNumber("the ID with colons", NodeIdentity_read() == NODE, 1);
}

static void testMast(void)
{
    newTest("The mast, from JMRI", 0xFF);
    wait(6000);
    check("login", "INIT");
    writeMast();
    check("nothing yet", "");
    command(UPDATE_COMPLETE, false);
    wait(200);
    check("announced", "+Bclr +Bocc +Cclr +Cocc *RED *YEL *GRN");
    report("Bclr", "GRN");
    report("Cocc", "YEL");
    report("Bocc", "RED");
    report("Cclr", "");
    report("other", "");
    report("Bclr", "GRN");
    report("Cocc", "YEL");
    checkNumber("conditional 2", status(LOGIC_STATUS_HEADER + 8), LOGIC_TRUE);
    checkNumber("its outcome", datagram[6 + 3], LOGIC_TRUE);

    frameToNode(0x19970000, NULL, 0);
    wait(200);
    check("Identify Events", "*RED *YEL! *GRN +Bclr! +Bocc- +Cclr- +Cocc!");
    eventToNode(0x914, "YEL");
    eventToNode(0x8F4, "Bocc");
    eventToNode(0x914, "other");
    wait(50);
    check("Identify one event", "*YEL! +Bocc-");
    eventToNode(0x544, "Bocc");
    wait(50);
    check("an answer, when nothing was asked", "");

    /* Test 19 of the spec, with B occupied while the power is off. */
    const int cycles = kept.cycles;
    wait(5000);
    checkNumber("one record is its pages", (unsigned long)(kept.cycles - cycles), LOGIC_RECORD_BYTES / CHIP_PAGE);
    powerCut();
    wait(1000);
    check("asking", "INIT *RED *YEL! *GRN +Bclr! +Bocc- +Cclr- +Cocc! ?Bclr ?Bocc ?Cclr ?Cocc");
    eventToNode(0x544, "Bocc");
    eventToNode(0x544, "Cocc");
    wait(5000);
    check("found out", "RED");

    powerCut();
    wait(1000);
    forget();
    wait(5000);
    check("nothing changed, nobody answers", "");

    consoleLength = 0;
    typed = "s";
    wait(10);
    checkConsole("Stands  Delay ms");
    typed = "v";
    wait(10);
    checkConsole("bytes differ");
    checkNumber("the chip and the memory agree", (unsigned long)ConfigMemHelper_verify(), 0);
}

static void testCircuit(void)
{
    newTest("A track circuit and a delay", 0xFF);
    wait(6000);
    writeEvent(AT(circuitReceived[0].link), "RX");
    writeByte(AT(conditional[4].variable1.source), 1);
    writeByte(AT(conditional[4].variable1.speed), 5);
    writeByte(AT(conditional[4].function), LOGIC_V1_ONLY);
    const uint8_t delay[2] = { 0x01, 0xF4 };
    checkNumber("500 ms", writeSpace253(AT(conditional[4].delay), delay, 2), 1);
    writeByte(AT(conditional[4].action[3].send), LOGIC_AFTER_DELAY);
    writeByte(AT(conditional[4].group), LOGIC_GROUP_LAST);
    check("login", "INIT");
    wait(2900);
    check("not yet", "");
    wait(300);
    check("3 seconds after the last write", "+[RX+7] *#1027");
    report("RX+5", "");
    wait(470);
    check("480 ms", "");
    wait(30);
    check("500 ms", "#1027");
    report("RX+4", "");
    wait(1000);
    check("false sends nothing", "");
}

/* The far end of the settings: the last conditional, watching the last track circuit received. */
static void testLastOnes(void)
{
    newTest("The last conditional and track circuit", 0xFF);
    wait(6000);
    check("login", "INIT");
    const int last = LOGIC_NODE_CONDITIONALS - 1;
    writeEvent(AT(circuitReceived[LOGIC_NODE_CIRCUITS - 1].link), "RZ");
    writeByte(AT(conditional[last].variable1.source), LOGIC_SOURCE_CIRCUIT);
    writeByte(AT(conditional[last].variable1.number), LOGIC_NODE_CIRCUITS);
    writeByte(AT(conditional[last].variable1.speed), 6);
    writeByte(AT(conditional[last].function), LOGIC_V1_ONLY);
    writeByte(AT(conditional[last].action[0].send), LOGIC_IMMEDIATELY);
    writeByte(AT(conditional[last].group), LOGIC_GROUP_LAST);
    wait(3200);
    check("3 seconds after the last write", LOGIC_NODE_CONDITIONALS == 128 ? "+[RZ+7] *#13FC" : "+[RZ+7] *#11FC");
    report("RZ+6", LOGIC_NODE_CONDITIONALS == 128 ? "#13FC" : "#11FC");
    checkNumber("its status", status(LOGIC_STATUS_HEADER + last * 8), LOGIC_TRUE);
    wait(15000);
    powerCut();
    wait(5000);
    checkNumber("after a power cut", status(LOGIC_STATUS_HEADER + last * 8), LOGIC_TRUE);
}

/* Parts B, C and D of the README's bench test, setting for setting. Change both together. */
#define CONDITIONAL(n, member) AT(conditional[(n) - 1].member)

static void writeNumber(uint32_t address, uint16_t value)
{
    const uint8_t bytes[2] = { (uint8_t)(value >> 8), (uint8_t)value };
    checkNumber("the write is accepted", writeSpace253(address, bytes, 2), 1);
}

static void testBench(void)
{
    newTest("The bench test in the README", 0xFF);
    wait(6000);
    check("login", "INIT");

    for (int n = 1; n <= 3; n++) {
        writeByte(CONDITIONAL(n, group), n < 3 ? LOGIC_GROUP_GROUP : LOGIC_GROUP_LAST);
        writeByte(CONDITIONAL(n, function), n < 3 ? LOGIC_V1_ONLY : LOGIC_NULL);
        writeByte(CONDITIONAL(n, action[0].send), LOGIC_IMMEDIATELY);
    }
    for (int n = 4; n <= 6; n++) {
        writeByte(CONDITIONAL(n, group), LOGIC_GROUP_LAST);
        writeByte(CONDITIONAL(n, function), LOGIC_V1_ONLY);
        writeByte(CONDITIONAL(n, delayUnits), LOGIC_SECONDS);
        if (n == 4) continue;
        writeEvent(CONDITIONAL(n, variable1.trueEvent), "#1018");
        writeEvent(CONDITIONAL(n, variable1.falseEvent), "#1019");
    }
    for (int n = 4; n <= 5; n++) {
        writeByte(CONDITIONAL(n, whenTrue), LOGIC_SEND_EXIT);
        writeByte(CONDITIONAL(n, whenFalse), LOGIC_SEND_EXIT);
    }
    writeNumber(CONDITIONAL(4, delay), 3);
    writeByte(CONDITIONAL(4, action[0].send), LOGIC_IMMEDIATE_IF_TRUE);
    writeByte(CONDITIONAL(4, action[1].send), LOGIC_DELAYED_IF_TRUE);
    writeByte(CONDITIONAL(4, action[2].send), LOGIC_IMMEDIATE_IF_FALSE);
    writeNumber(CONDITIONAL(5, delay), 4);
    writeByte(CONDITIONAL(5, action[0].send), LOGIC_DELAYED_IF_FALSE);
    writeByte(CONDITIONAL(6, variable1.trigger), LOGIC_TRIGGER_MATCH);
    writeNumber(CONDITIONAL(6, delay), 30);
    writeByte(CONDITIONAL(6, retriggerable), 1);
    writeByte(CONDITIONAL(6, action[0].send), LOGIC_DELAYED_IF_TRUE);
    writeEvent(CONDITIONAL(6, action[0].event), "#1019");
    wait(4000);
    forget();

    report("#1001", "#1014");
    report("#1008", "#100C");
    report("#1000", "#1004");
    report("#1009", "");
    report("#1001", "#1014");

    report("#1018", "#101C");
    wait(2900);
    check("2.9 s", "");
    wait(200);
    check("the gate goes down at 3 s", "#101D");
    wait(6900);
    report("#1019", "#101E");
    wait(3900);
    check("3.9 s after the train", "");
    wait(200);
    check("the lights go off 4 s after the train", "#1024");

    report("#1018", "#101C");
    wait(29900);
    check("the gate goes down", "#101D");
    wait(200);
    check("30 s without a train", "#1019 #101E");
    wait(4000);
    check("and the lights", "#1024");

    report("#1008", "#100C");
    wait(5000);
    powerCut();
    wait(1000);
    check("asking after a power cut", "INIT *#1004 *#100C! *#1014 *#101C *#101D *#101E! *#1024! *#1019 "
          "+#1001! +#1000- +#1009- +#1008! +#1019! +#1018- ?#1001 ?#1000 ?#1009 ?#1008 ?#1019 ?#1018");
    wait(5000);
    check("nothing changed", "");
}

/* Lines and clock times, through the library and the board's pins (logic_node_spec.md 5.1, 5.2). */
static void clockSays(int hour, int minute)
{
    const uint8_t bytes[8] = { 1, 1, 0, 0, 1, 0, (uint8_t)hour, (uint8_t)minute };
    frameToNode(0x19000000 | 0x5B4 << 12, bytes, 8);
    wait(20);
}

static void testLinesAndClock(void)
{
    newTest("Lines and a fast clock", 0xFF);
    wait(6000);
    check("login", "INIT");
    writeByte(AT(line[0].function), LOGIC_LINE_INPUT_LOW);
    writeByte(AT(line[2].function), LOGIC_LINE_OUTPUT_HIGH);
    writeByte(AT(line[15].function), LOGIC_LINE_OUTPUT_LOW);
    writeByte(AT(clockTime[0].fromHour), 22);
    writeByte(AT(clockTime[0].untilHour), 6);
    writeByte(AT(clock), 1);
    writeByte(CONDITIONAL(1, group), LOGIC_GROUP_LAST);
    writeByte(CONDITIONAL(1, variable1.source), LOGIC_SOURCE_CLOCK_TIME);
    writeByte(CONDITIONAL(1, variable1.number), 1);
    writeByte(CONDITIONAL(1, function), LOGIC_V1_ONLY);
    writeByte(CONDITIONAL(1, action[0].send), LOGIC_IMMEDIATELY);
    writeByte(CONDITIONAL(2, group), LOGIC_GROUP_LAST);
    writeEvent(CONDITIONAL(2, variable1.trueEvent), "#0100");
    writeEvent(CONDITIONAL(2, variable1.falseEvent), "#0101");
    writeByte(CONDITIONAL(2, function), LOGIC_V1_ONLY);
    writeByte(CONDITIONAL(2, action[0].send), LOGIC_IMMEDIATELY);
    wait(4000);
    check("the new events", "+#0101 +#0100 +#0105! +#0104- +#011F! +#011E- *#1004 *#100C *#0101! *#0100-");
    checkNumber("line 1 has its pull-up", pinModeOf[IO1_PIN1], INPUT_PULLUP);
    checkNumber("line 3 is an output", pinModeOf[IO1_PIN3], OUTPUT);
    checkNumber("line 3 is off: low", pinHigh[IO1_PIN3], 0);
    checkNumber("line 16, the Blue button's pin, is off: high", pinHigh[IO2_PIN10], 1);

    kept.pinDrivenLow[IO1_PIN1] = true;
    wait(25);
    check("not before 30 ms", "");
    wait(20);
    check("line 1's event, and what it causes", "#0100 #100C");
    report("#0104", "");
    checkNumber("line 3 follows the bus", pinHigh[IO1_PIN3], 1);
    wait(12000);

    powerCut();
    wait(1000);
    check("the Clock setting takes effect at startup",
          "INIT *[CLK7FFF] *[CLK8000] *#1004 *#100C! *#0101 *#0100 +[CLK7FFF] +[CLK8000] +#0101- +#0100! +#0105- "
          "+#0104! +#011F! +#011E- CLKF000 ?#0101 ?#0100 ?#0105 ?#0104 ?#011F ?#011E");
    checkNumber("line 3 is on again", pinHigh[IO1_PIN3], 1);
    checkNumber("the clock is not known yet", status(12), 255);
    clockSays(23, 0);
    checkNumber("23:00", status(12), 23);
    checkNumber("clock time 1 is on", status(40), LOGIC_TRUE);
    checkNumber("line 1 is on", status(24), LOGIC_TRUE);
    checkNumber("line 2 is not used", status(25), LOGIC_NONE);
    wait(4000);
    check("after the questions, the clock time counts", "#1004");
    clockSays(6, 0);
    checkNumber("clock time 1 is off", status(40), LOGIC_FALSE);
    check("false sends nothing", "");
    typed = "s";
    wait(10);
    checkConsole("Clock: ");
}

/* A two-head mast on line 1's pixel string, as a user sets it up in JMRI: Stop is red over red, Clear
   green over red. Lamp 1 is green and lamp 3 red. */
static uint32_t headAt(int h)
{
    return AT(signal.head) + (uint32_t)h * sizeof(SignalStoredHead);
}

static uint32_t ruleAt(int h, int r)
{
    return headAt(h) + offsetof(SignalStoredHead, rule) + (uint32_t)r * sizeof(SignalStoredRule);
}

static void writeSignal(void)
{
    static const char *const set[] = { "STOP", "CLR" }, *const isSet[] = { "STOP_IS", "CLR_IS" },
                             *const cleared[] = { "STOP_CL", "CLR_CL" };
    writeByte(AT(line[0].function), LOGIC_LINE_PIXELS_RGB);
    writeByte(headAt(0) + offsetof(SignalStoredHead, processing), SIGNAL_ENABLED);
    writeByte(headAt(1) + offsetof(SignalStoredHead, processing), SIGNAL_LINKED);
    writeEvent(headAt(0) + offsetof(SignalStoredHead, link), "TC");
    for (int r = 0; r < 2; r++) {
        writeByte(ruleAt(0, r) + offsetof(SignalStoredRule, name), r ? 30 : 1);
        writeByte(ruleAt(0, r) + offsetof(SignalStoredRule, speed), r ? 7 : 0);
        writeEvent(ruleAt(0, r) + offsetof(SignalStoredRule, setAspect), set[r]);
        writeEvent(ruleAt(0, r) + offsetof(SignalStoredRule, aspectSet), isSet[r]);
        writeEvent(ruleAt(0, r) + offsetof(SignalStoredRule, aspectCleared), cleared[r]);
        writeByte(ruleAt(0, r) + offsetof(SignalStoredRule, appearance) + (r ? 0 : 2) * sizeof(SignalStoredAppearance), SIGNAL_STEADY);
        writeByte(ruleAt(1, r) + offsetof(SignalStoredRule, appearance) + 2 * sizeof(SignalStoredAppearance), SIGNAL_STEADY);
    }
}

static void testSignal(void)
{
    newTest("A signal mast, from JMRI", 0xFF);
    wait(6000);
    check("login", "INIT");
    writeSignal();
    command(UPDATE_COMPLETE, false);
    wait(200);
    check("announced", "+STOP +CLR *STOP_IS *STOP_CL *CLR_IS *CLR_CL *TC");
    checkNumber("line 1 drives pixels", stringPin[0], IO1_PIN1);
    report("CLR", "CLR_IS TC+7");
    checkNumber("green", stringBytes[0][0], 128);
    checkNumber("over red", stringBytes[0][5], 128);
    report("STOP", "CLR_CL STOP_IS TC");
    report("STOP", "");
    checkNumber("red", stringBytes[0][2], 128);
    checkNumber("rule 1", status(SIGNAL_STATUS_AT), 1);
    checkNumber("the linked head", datagram[6 + 1], 1);
    checkNumber("masts", status(48), 1);

    frameToNode(0x19970000, NULL, 0);
    wait(200);
    check("Identify Events", "*[TC+7] *STOP_IS! *STOP_CL- *CLR_IS- *CLR_CL! *TC! +STOP! +CLR-");
    eventToNode(0x914, "TC");
    eventToNode(0x914, "TC+3");
    eventToNode(0x8F4, "CLR");
    wait(50);
    check("Identify one event: the speed sent now, another from the range", "*TC! *TC+3 +CLR-");

    consoleLength = 0;
    typed = "s";
    wait(10);
    checkConsole("Signals: %u masts");             /* the console here prints printf's format */

    wait(5000);
    powerCut();
    wait(1000);
    check("after a power cut", "INIT *[TC+7] *STOP_IS! *STOP_CL- *CLR_IS- *CLR_CL! *TC! +STOP! +CLR- ?STOP ?CLR");
    memset(stringBytes[0], 0, sizeof stringBytes[0]);
    wait(5000);
    check("nobody answers", "");
    checkNumber("still red", stringBytes[0][2], 128);
}

static void testResets(void)
{
    newTest("Back to the defaults", 0xFF);
    wait(6000);
    writeMast();
    command(UPDATE_COMPLETE, false);
    wait(200);
    forget();
    command(FACTORY_RESET, true);
    wait(5000);
    check("nothing to say", "");
    report("Bocc", "");
    checkNumber("no conditionals", status(1), 0);
    powerCut();
    wait(5000);
    check("after a restart", "INIT");

    writeMast();
    writeByte(AT(resetControl), 255);
    powerCut();
    wait(1000);
    check("Reset Control", "INIT");
    checkNumber("Normal Operation again", (unsigned long)readSpace253(AT(resetControl), 1), 1);
    checkNumber("Normal Operation again", datagram[6], 238);

#if defined(LOGIC_HAS_RESET_BUTTONS)
    writeMast();
    kept.buttonsHeld = true;
    powerCut();
    kept.buttonsHeld = false;
    wait(1000);
    check("both buttons", "INIT");
#endif

    writeMast();
    typed = "i";
    wait(5000);
    check("the console's i", "");
    checkNumber("no conditionals", status(1), 0);

    writeMast();
    typed = "erase\n";
    wait(100);
    checkNumber("not without Y", rebooted, 0);
    typed = "Y";
    wait(5000);
    checkNumber("erase reboots", rebooted, 1);
    powerCut();
    forget();
    wait(1000);
    check("erase", "INIT");
    checkNumber("the node ID stays", NodeIdentity_read() == NODE, 1);

    /* The power fails while the defaults are written, at any time. */
    kept.testName = "A power cut during a reset";
    for (int cycles = 1; cycles < 700; cycles += 97) {
        writeMast();
        kept.cyclesUntilPowerCut = cycles;
        ConfigMemHelper_reset_config_mem();
        ConfigMemHelper_reset_and_write_default(NODE);
        powerCut();
        wait(1000);
        LogicSettings expected;
        LogicNode_loadDefaults(&expected, NODE);
        checkNumber("the defaults are there", memcmp(&expected, kept.chip, sizeof expected), 0);
    }
}

static void testChips(void)
{
    newTest("A chip from another node", 0x55);
    checkNumber("marker", NodeIdentity_read_eeprom_version(), EEPROM_VERSION);
    wait(1000);
    check("its settings are not used", "INIT");

    newTest("A chip with equal bytes", 0x00);
    wait(1000);
    checkNumber("asking", status(0), 1);
    checkNumber("the last byte is as it was", kept.chip[I2C_DEVICESIZE - 1], 0x00);

    kept.testName = "A chip half the size";
    kept.chipSize = I2C_DEVICESIZE / 2;
    memcpy(kept.chipBefore, kept.chip, sizeof kept.chip);
    powerCut();
    wait(5000);
    checkNumber("stopped", status(0), 3);
    checkNumber("no writes from JMRI", writeSpace253(0, "name", 4), 0);
    checkNumber("the chip is as it was", memcmp(kept.chipBefore, kept.chip, sizeof kept.chip), 0);
    checkConsole("The logic is stopped");

    kept.testName = "No chip";
    kept.chipThere = false;
    powerCut();
    wait(5000);
    checkNumber("stopped", status(0), 3);
    checkNumber("the name can be read", (unsigned long)readSpace253(0, 8), 8);
    typed = "isv";
    wait(5000);
    checkConsole("the chip can't be read");
}

extern "C" int main(void)
{
    extern void (*__init_array_start[])(void), (*__init_array_end[])(void);
    for (void (**construct)(void) = __init_array_start; construct != __init_array_end; construct++) (*construct)();
    memcpy(MEMORY_COPY, __DATA_BEGIN__, (size_t)(_end - __DATA_BEGIN__));

    testNewNode();
    testNodeIdForms();
    testMast();
    testCircuit();
    testLastOnes();
    testBench();
    testLinesAndClock();
    testSignal();
    testResets();
    testChips();

    printNumber((unsigned long)kept.checks);
    print(" checks, ");
    printNumber((unsigned long)kept.failures);
    print(" failed.\n");
    return kept.failures != 0;
}
