# Signal node specification

**Version 0.4, 2026-12-14.** Phase L4 of [`logic_node_spec.md`](../LCC_RPiPico_Common/logic_node_spec.md):
"Masts on NeoPixel strings, as a Signal LCC-32H drives them, so its masts can move here too."

The Signal node is the Logic node with signal masts added. Everything in `logic_node_spec.md` holds here
unchanged (the conditionals, track circuits, lines, clock times, startup, saved states, status page, limits),
except where this document says otherwise. Section numbers in the code's comments that say
"signal_node_spec.md" are this document's; the others are `logic_node_spec.md`'s.

As in that specification, each behavior is marked by where it comes from:
- **32H**: as the RR-CirKits Signal LCC-32H does it, from its manual (rev c) and the CDI inside its firmware
  (rev-C1c). Names of settings and the numbers of their choices are the 32H's, so that JMRI restores a 32H's
  masts here by name (9).
- **Ours**: the 32H's documents don't say, or this node does it differently. Each one is listed in 12.

---

## 1. What it is

An LCC node on the Node board with:
- everything the Logic node has: 64 conditionals (128 on a 64 KB chip), track circuits, 16 lines, clock times;
- **32 signal heads** set up as on a Signal LCC-32H ("Rule to Aspect"): masts of one or more heads, 16 rules per
  mast, three lamps per head;
- **32 lamp heads** of three lamps each, turned on and off by events of their own ("Individual Lamp Control");
- **pixel strings** that light them: up to four of the 16 lines each drive a string of up to 64 WS2811 driver
  boards or WS2812 pixels.

SNIP model "Signal Controller", manufacturer "Gamble". A Signal node's firmware image is not a Logic node's: an
update over LCC refuses the other's image (Node Standard §10.1).

## 2. Hardware

The Logic node's (`logic_node_spec.md` 2): a v3.0 Node board, or a v2.95 one, with a 24LC256 or 24LC512.

**Pixel strings** (ours). A line whose Function is a pixel string (5.2) drives a string's data input from its
3.3 V pin, through the RP2350's PIO 1 and a DMA channel, at 800 kHz. Use a 5 V level shifter (such as a 74AHCT125)
between the pin and the string, and power the string from its own 5 V supply with its ground tied to the board's.
A string has up to 64 pixels, and every frame sends all 64: about 2 ms.

On a v2.95 board, lines 14 and 15 are the Blue and Gold buttons' pins, and line 16 on a v3.0 board the Blue
button's: don't make them pixel strings.

## 3. Signals

### 3.1 Masts and heads

Each of the 32 heads has a **Signal Processing** (32H):
- **Enabled** starts a mast. The mast's rules, Link Address and track speeds are this head's.
- **Linked to Previous** adds the head to the mast above it: the closest Enabled head before it, with only
  Linked heads in between. Only its rules' Appearance is used: for each of the mast's rules, the head lights its
  own lamps.
- **Disabled**: the head is in no mast and stays dark. A Linked head with no Enabled head before it is in no mast
  either (ours).

A mast is one Enabled head and the Linked heads right after it. It shows one rule at a time, or none (dark) until
the first Set Aspect.

A rule is used only if its **Rule Name** is not Disabled (ours: the 32H's manual doesn't say). The name is a
label: it changes nothing else.

New settings take effect as for the Logic node (3 s after the last write, or at Update Complete). A mast keeps
the rule it shows if its Enabled head is still Enabled and that rule is still used; otherwise it goes dark until
the next Set Aspect (ours).

### 3.2 Set Aspect

When an event matches a used rule's **Set Aspect** (32H):
1. If the mast already shows that rule, nothing happens and nothing is sent (ours).
2. Otherwise the mast shows that rule and sends, in this order: the rule shown before's **Aspect Cleared**, the
   new rule's **Aspect is Set**, and, if the **Link Address** is not blank, the Link Address plus the rule's
   **Track Speed** (0 Stop to 7 Clear/Proceed). Blank events are not sent.

If several used rules of one mast have the event, the first one counts (ours). Several masts can share an event.

The events come from the bus, from this node's conditionals, inputs and masts (ours: the 32H's conditionals set
its masts too). What a mast sends is handled here as if it came from the bus: the conditionals, the outputs, the
lamps and the other masts see it.

**Chain limit** (ours). Masts can set each other: A's Aspect is Set can be B's Set Aspect. Each event a mast sends
counts how many masts' events led to it. At `SIGNAL_CHAIN_LIMIT` (16) the mast still changes, but sends nothing;
the status page counts it and names the mast (7.4). Loops through conditionals are held back by the conditionals'
own rate limit (`logic_node_spec.md` 4.9).

### 3.3 Pixels

Each head is one pixel: **Line** says which line's string (ours: the 32H has one string), **Position** which
pixel on it, 1 to 64 (32H: 1 to 32). Position 0 leaves the head dark; its mast still works.

A head's three lamps are the pixel's three outputs, in the order the bytes go down the wire (32H: a head is one
three-output driver board). On a string of WS2811 driver boards ("RGB order"), lamp 1 is output 1. On a string of
WS2812 pixels ("GRB order"), lamp 1 is red, lamp 2 green and lamp 3 blue (ours).

When two signal heads have the same line and position, the first head's lamps are shown (ours). A lamp under
individual control (3.5) on the same line, position and lamp lights over a head's lamp (ours).

A head whose line is not a pixel string is not shown. Lights on a pixel that no head or lamp uses stay off.

### 3.4 How the lamps light

All ours, unless marked: the 32H's manual gives no times.

The lamps are worked out every `SIGNAL_FRAME_MS` (10 ms). A string is sent when one of its bytes changed, and
every second anyway, to put right a pixel that missed a frame.

**Lamp Phase (A-B) - Flash Rate** (names and numbers 32H):

| Phase | Lit |
|---|---|
| Not Used | never |
| Steady | always |
| A-Slow, A-Medium, A-Fast | the first half of each flash |
| B-Slow, B-Medium, B-Fast | the second half: A and B take turns |

Slow is a 2 s flash (30 a minute), Medium 1 s (60) and Fast 0.5 s (120). Every flash counts from the same clock,
so lamps flashing at the same rate stay together, on one string or several.

**Effect** (names and numbers 32H):
- **Strobe**: the lamp lights for 40 ms where it would come on; with Steady, once a second.
- **Transition down** and **H2 Red Flash**: when the mast comes to this rule from another, each head first lights
  only the lamps that have one of these effects in the new rule and were Not Used in the rule before: for 0.5 s
  (Transition down) or 0.25 s (H2 Red Flash), the longest of the head's. Then the rule's appearance. Not when the
  mast had no rule before, as after startup. Typical use, on a searchlight head: yellow with Transition down in
  the Stop rule (green to red passes yellow); red with H2 Red Flash in the Approach rule (green to yellow flashes
  red).

**Lamp Fade** Incandescent: a lamp takes 150 ms to come on fully and 250 ms to go off, on a square-law curve, as
a bulb's filament does. None: at once.

**Lamp Intensity** (0-255): the byte sent for a lamp fully on (32H). The manual's advice for fading lamps holds:
below 8 there are too few steps to fade smoothly.

### 3.5 Individual Lamp Control

The 32 lamp heads each have a **Line** (ours) and **Position**, and three lamps. A lamp whose **Lamp Assignment**
is **Individual Control** is turned on by **Lamp On** and off by **Lamp Off** (32H); when both are the same event, On
wins (ours). While on, it lights as its **Lamp Phase** says, with its own fade and intensity. A lamp left at "In
Use by Signal Head" is not used, and its events are not listed.

A lamp head's lamps default to Steady, so that one set to Individual Control works as it is (ours).

## 5. Lines

### 5.2 Functions 5 and 6 (ours)

| Function | |
|---|---|
| 5 | Pixel string, RGB order (WS2811) |
| 6 | Pixel string, GRB order (WS2812) |

A pixel string's On and Off events and Time are not used. At most four lines are pixel strings
(`SIGNAL_STRINGS`): the PIO has four state machines. Counting from line 1, a fifth is left unused, and the
status page says so (7.4). A line that stops being a pixel string gives its state machine back and becomes an
input with no pull, like any unused line.

## 6. Startup and other nodes

As `logic_node_spec.md` 6, with these additions (ours unless marked).

**After a power cut** each mast shows the rule it showed, and each lamp is as it was (8), from the first frame
and without sending anything.

**Asking the layout.** The Set Aspect events of used rules and the Lamp On and Off events of lamps under
individual control are consumed events, so the node asks about them at startup as about its variables'. A
Producer Identified Valid for one of them while asking sets the mast or the lamp as the event would, and the
mast sends what 3.2 says. After startup, answers are ignored, as for variables.

**Lists.** The Logic node's events come first in the lists, then the masts', then the lamps'; what does not fit in
255 is counted as "not listed" and still works (`logic_node_spec.md` 9).
- Consumed: each used rule's Set Aspect; each individual lamp's Lamp On and Lamp Off.
- Produced: each mast's track speeds, then each used rule's Aspect is Set, then each used rule's Aspect
  Cleared. Track circuits on other nodes ask for the speeds at startup, and Aspect Cleared is the event other
  nodes use least, so an Aspect Cleared is what doesn't fit first.

**States** that other nodes get when they ask:

| Event | Valid | Invalid | Unknown |
|---|---|---|---|
| Set Aspect, Aspect is Set | the rule the mast shows | its other rules | the mast shows none |
| Aspect Cleared | the mast's other rules | the rule it shows | the mast shows none |
| Lamp On / Lamp Off | the lamp is on / off | the other | |
| Link Address + speed | the speed sent now | the other seven, if listed one by one | before the first rule |

**Track speeds.** A Link Address that is a multiple of eight, as a 32H's and this node's own are, is one producer
range of eight events, and the speed sent now is listed on its own, Valid, so a track circuit that asks at
startup learns it. The library answers the other seven Unknown, from the range. Any other Link Address lists its
eight events one by one. The library has room for 34 producer ranges: 32 masts and the fast clock's two.

## 7. The settings

### 7.1 The map

The Logic node's settings stay where `logic_node_spec.md` 7.1 puts them, with 32 track circuits received after the
conditionals on a 32 KB chip, or 64 on a 64 KB chip. The signal settings follow them, in the space that the Logic
node keeps for EventScript:

| Space 253 | 32 KB chip | 64 KB chip |
|---|---|---|
| Logic node settings, conditionals | 0–9471 | 0–16895 |
| Track circuits received: 24 bytes each | 9472–10239 (32) | 16896–18431 (64) |
| Rule to Aspect: 32 heads of 560 bytes | 10240–28159 | 18432–36351 |
| Individual Lamp Control: 32 lamp heads of 110 bytes | 28160–31679 | 36352–39871 |
| Free | none | 39872–64255 |
| Saved states, 4 records of 256 bytes (8) | 31680–32703 | 64256–65279 |
| Protected region (Node Standard §7.1) | 32704– | 65472– |
| Live status (7.4) | 0x100000– | 0x100000– |

The 32 KB chip is full. More than 32 track circuits would need room taken from the masts' settings. On a 64 KB chip the space kept for EventScript is
39872–64255.

Every setting keeps its name, so JMRI restores a Logic node's backup, or the other build's, by name. The track
circuits watched with Sources 1 to 8 are 1 to 8, as on a Tower LCC; the others are watched with "The track circuit
in Number".

### 7.2 A head and a lamp head

A head, 560 bytes (32H's names; its own layout has a 1-byte gap where Line is here):

| Offset | Size | Setting |
|---|---|---|
| 0 | 1 | Signal Processing: 0 Disabled, 1 Enabled, 2 Linked to Previous |
| 1 | 1 | Position, 0–64 |
| 2 | 1 | Line, 1–16 (ours) |
| 3 | 32 | Signal Description |
| 35 | 8 | Link Address |
| 43 | 1 | Lamp Fade: 0 None, 1 Incandescent |
| 44 | 3 | Lamp 1, 2, 3 Intensity (0-255) |
| 47 | 1 | spare |
| 48 | 16 × 32 | Rule 1–16: Rule Name (1: 0 Disabled, 1–32 as the 32H), Track Speed (1: 0–7), Set Aspect (8), Aspect is Set (8), Aspect Cleared (8), then for lamps 1–3: Lamp Phase (A-B) - Flash Rate (1: 0–7) and Effect (1: 0 Not Used, 1 Transition down, 2 H2 Red Flash, 3 Strobe) |

A lamp head, 110 bytes: Position (1), Line (1, ours), then for lamps 1–3, 36 bytes each: Lamp Description (16;
the 32H's is 32), Lamp On (8), Lamp Off (8), Lamp Fade (1), Lamp Assignment (1: 0 In Use by Signal Head,
1 Individual Control), Lamp Phase (A-B) - Flash Rate (1), Lamp Intensity (0-255) (1).

### 7.3 Defaults

As `logic_node_spec.md` 7.3: every event setting gets an event ID of the node's own, the node ID and two bytes.

| Setting | Event ID's last two bytes |
|---|---|
| Head h (0–31), rule r (0–15): Set Aspect, Aspect is Set, Aspect Cleared | `0x2000 + h × 64 + r × 3` + 0, 1, 2 |
| Head h: Link Address | `0x2000 + h × 64 + 48` (a multiple of eight) |
| Lamp head n (0–31), lamp i (0–2): Lamp On, Lamp Off | `0x2800 + n × 8 + i × 2` + 0, 1 |

Heads start Disabled, on line 1 at position h + 1, with intensities 128 and every rule Disabled. Lamp heads start
on line 1 at position 0, each lamp In Use by Signal Head, Steady, intensity 128.

### 7.4 The live status page

`logic_node_spec.md` 7.4, with these additions:

| Offset | Size | |
|---|---|---|
| 24–39 | 1 each | A line's state may also be 3, a pixel string, or 4, a pixel string not driven because four already are |
| 48 | 1 | Masts in use |
| 49 | 1 | Lamps under individual control |
| 50 | 1 | Pixel strings driven |
| 51 | 2 | Signal events lost: the outgoing queue (64) was full, or the chain limit was reached |
| 53 | 1 | Stopped by the chain limit: the last mast, as its Enabled head's number, 0 none |
| 64 + 8 × conditionals | 32 | Each head's rule shown, 1–16 (a linked head: its mast's), 0 none |
| then | 96 | Each lamp head's three lamps: 0 off, 1 on, 2 not under individual control |

The conditionals stay at 64. The page is 704 bytes on a 32 KB chip and 1216 on a 64 KB one.

### 7.5 Versions

`EEPROM_VERSION` 0xB2 (the Logic node's are 0xA1 on): a chip written by a Logic node, or any other, gets this
node's defaults at the first start. 0xB1 had 8 track circuits received on a 32 KB chip. SNIP software version 35.1. The fallback node ID, before one is given with the
console's `N`, is `05.01.01.01.94.FD` (the Logic node's is `FE`).

## 8. Saved states

As `logic_node_spec.md` 8.3, but each record is 256 bytes on both chips: sequence (4), the engine's states, the
outputs (2), then the masts and lamps (44 bytes, `SIGNAL_STATES_BYTES`), spare bytes and the CRC (4). The signal
bytes are, for each head, the rule its mast shows (0–15) if it is an Enabled head, else 0xFF; then one bit per lamp
head lamp, lamp head 1's lamp 1 first. A change of a mast or a lamp is a change to save, as a conditional's is. A
32 KB record is four pages of the 24LC256.

## 9. Moving a Signal LCC-32H here

The segments "Rule to Aspect" and "Individual Lamp Control", and every group and setting in them, have the 32H's
names. A JMRI backup of a 32H therefore restores its masts onto this node with JMRI's **Restore...** in the
node's configuration window: JMRI matches each line by its name. Checked against two 32H rev-C1c backups (6592
signal settings each): every one has its place here, in both builds. Only Line (64 settings) is new; it stays 1.
Lamp Description is 16 characters here: a longer one is cut.

What the 32H backup's other segments hold does not restore by name here: its conditionals ("Conditionals.Logic")
and track circuits ("Track Circuits.Circuit") go through `tools/gather_conditionals.py` as for the Logic node, and
its Port I/O and Node Power Monitor have no place here. After the restore, set the string's line to a pixel
string (5.2).

**The converter** (ours). `tools/gather_conditionals.py --masts` writes a 32H's masts with the conditionals into one
restore file, and `--masts-only` writes only the masts, for a Signal node beside the node that holds the
conditionals. `--masts-of` writes the masts of the 32Hs it names with only the conditionals that set them: a group,
whole, whose actions send a Set Aspect, Lamp On or Lamp Off of the moved masts and lamps, and none of another 32H's
in the backups. The other groups stay where they are, unblocked, and the report lists them. Each way:
- It takes each 32H's heads that are in a mast (an Enabled head and the Linked heads right after it) and its lamp
  heads with a lamp under individual control, in their order, numbered from 1 again, with every setting. A Linked
  head with no Enabled head above it is left out.
- Each 32H's heads and lamp heads go on a line of their own, line 1 for the first 32H, then 2 to 4; the restore file
  makes those lines Function 5 and names them after the 32H. More than four 32Hs, 32 heads or 32 lamp heads stop it.
- Values are checked against this node's CDI, whose numbers are the 32H's; a text longer than this node's is cut.
- The restore file writes every head and lamp head: those not used are Disabled and In Use by Signal Head.
- The 32H's block file sets the moved heads Disabled and the moved lamps In Use by Signal Head.
- The report counts the events the node will list from the file's settings, in the firmware's order (6), and names
  those past 255.
- `--blank-unused cleared`, `set` or both leaves blank the masts' Aspect Cleared or Aspect is Set events that no
  setting in the backups uses, nor a conditional, mast or lamp here; the node neither sends nor lists a blank event.
  Those used are kept, with a note.

A 32H's heads are each one three-output driver board in one chain; Position is the board's place in the chain, as
here. The 32H's driver boards (WS2811) need Function 5, RGB order.

## 10. Limits

| | |
|---|---|
| Heads, masts | 32, so at most 32 masts |
| Rules | 16 a mast |
| Lamp heads | 32, 96 lamps |
| Pixel strings | 4 lines, 64 pixels each |
| Events waiting to be sent by masts | 64 (`SIGNAL_OUTGOING_SIZE`) |
| Producer ranges | 34 (`USER_DEFINED_PRODUCER_RANGE_COUNT`) |
| Events listed | 255 of each kind, shared with the Logic node's (`logic_node_spec.md` 9) |

A 32H with 29 masts of four rules produces 232 Aspect is Set and Aspect Cleared events and 29 track speeds,
261 in all, even with no conditionals here: its last six Aspect Cleared are not listed (6). They are still sent;
only the answers to Identify miss them. The status page counts them. Masts with more rules, or conditionals on
the same node, leave out more Aspect Cleared, then Aspect is Set; the track speeds are listed first. To keep a
layout's 32H masts listed whole, give them a Signal node of their own each and put the conditionals on another
node.

## 11. Tests

`py -3 test/run_tests.py`, for both chip sizes:
- `test/test_logic_node.c`: masts and linked heads, rule changes and what they send, a mast's events reaching
  conditionals and outputs, a conditional setting a mast, the chain limit, flashing, Transition down, fading, new
  settings keeping a mast's rule, lamps under individual control on a GRB string, a mast through a power cut,
  startup answers, a fifth pixel string, and the produced list of a 32H's 29 masts of four rules: every speed and
  Aspect is Set listed, six Aspect Cleared not.
- `test/test_firmware.cpp`: a two-head mast set up as JMRI writes it, run from the bus, with its pixels, status,
  the answers to Identify Events and Identify Producer (with the track speed's range), the console and a power cut.
- `test/test_gather_conditionals.py`: the converter's `--masts`, `--masts-only` and `--masts-of` on small 32H
  backups: heads and lamp heads carried and packed, lines, block files, notes, event lists and checks, when they
  don't fit, which groups `--masts-of` takes and leaves, and which events `--blank-unused` leaves blank.

On 2026-12-16 the README's whole bench test passed on a v3.0 board with the 32 KB build: the Logic node's
parts, and part H, a two-head mast and a lamp head on a string of WS2811 boards and a 32H's backup restored.

## 12. Decisions marked ours

1. A rule is used only when its Rule Name is not Disabled (3.1).
2. A Linked head with no Enabled head above it is in no mast (3.1).
3. A mast keeps its rule through new settings while that rule is still used (3.1).
4. The same Set Aspect again sends nothing (3.2).
5. The first used rule with the event counts (3.2).
6. The chain limit: 16, the mast changes but sends nothing (3.2).
7. Line, and four strings of 64 pixels, Position up to 64 (3.3, 5.2).
8. Lamp order in a pixel: wire order; for GRB pixels, lamp 1 red (3.3).
9. The first head wins a shared pixel; individual lamps light over heads (3.3).
10. Flash rates, the shared flash clock, Strobe, Transition down, H2 Red Flash and fade times (3.4).
11. Frames every 10 ms, sent on change and every second (3.4).
12. Lamp On wins over Lamp Off when they are the same event; lamp heads default to Steady (3.5).
13. Restored masts and lamps send nothing; answers at startup set them (6).
14. The states given to other nodes, the track speed's range with the current speed listed Valid, and the
    produced list's order: speeds, Aspect is Set, Aspect Cleared (6).
15. The layout of 7.1 and 7.2, the default events of 7.3, the status of 7.4, the records of 8.
16. Lamp Description of 16 characters (7.2).
17. The converter's way with masts: packed heads, a line for each 32H, block files that disable them, and
    `--masts-of` choosing groups by the masts their actions set (9).
18. 32 track circuits received on a 32 KB chip, after the conditionals (7.1), as on the Logic node since
    `logic_node_spec.md` v0.7.

## 13. Phases

| Phase | | State |
|---|---|---|
| S1 | This firmware: masts, lamps, pixel strings, CDI that restores a 32H's masts, PC tests | done, 2026-12-14 |
| S2 | Bench: a string of WS2811 boards and one of WS2812 pixels; flash, effects, fade by eye; a 32H backup restored | WS2811 boards and a 32H backup: passed, 2026-12-16 (README's bench part H). A WS2812 string: to do |
| S3 | `tools/gather_conditionals.py` to write the masts with the conditionals, or alone, and to say when a 32H's masts don't fit (9) | done, 2026-12-14 |
| S4 | On the layout: a 32H's masts and conditionals moved here | to do |
