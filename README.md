# LCC_RPiPico_Signal

An OpenLCB (LCC) node that drives signal masts on pixel strings and holds the layout's logic around them. It is
the [Logic node](../LCC_RPiPico_Logic) with signals added: its conditionals, track circuits, lines and clock
times, plus 32 signal heads and 32 lamp heads set up as on an RR-CirKits Signal LCC-32H, lit by WS2811 driver
boards or WS2812 pixels on up to four of the board's lines. A 32H's masts restore here from its JMRI backup.

**Status (2026-12-16):** the whole [Bench test](#bench-test) has passed, on a v3.0 board with the 32 KB build:
the Logic node's parts A to G, and part H, a two-head mast and a lamp head on a string of WS2811 boards and a
32H's backup restored. The firmware (phase S1) builds for the Pico 2 (32 KB and 64 KB chips) and passes its PC
tests, which run the whole firmware on a simulated board and bus. Still to come: a string of WS2812 pixels and
the 64 KB build on a board, then a 32H's masts and conditionals on the layout (phase S4).

What it does exactly is in [`signal_node_spec.md`](signal_node_spec.md) for the signals, and
[`logic_node_spec.md`](../LCC_RPiPico_Common/logic_node_spec.md) in `LCC_RPiPico_Common`, the folder that must
sit next to this one, for everything else. The conventions shared with the other nodes are in
[`LCC_NODE_STANDARD.md`](../LCC_RPiPico_Common/LCC_NODE_STANDARD.md) there.

**Authors:** Jim Kueneman, Bob Gamble
**Credit:** the conditional model, the Rule to Aspect model and the names of their settings come from the
Tower LCC and Signal LCC-32H manuals by RR-CirKits, Inc. This is an independent implementation written from
those manuals.
**Node ID range:** `05.01.01.01.94.xx`, assigned to Bob Gamble / Southern Piedmont

---

## Safety

This is a hobby project, not a certified product. It has had no FCC or other compliance testing,
it is not a toy, and it comes with no warranty ([LICENSE](LICENSE)). Build and run it at your own
risk.

- **Not for safety interlocks.** A lost event or a power cut can make any event-driven logic wrong.
  Turntable limits, booster shutdown and similar protection belong in the node that does the work.
- **Power:** use listed (UL or ETL) supplies, and fuse each supply's output for the wiring it feeds.
- **LCC bus power:** if the node feeds the bus, follow the bus power rules in the
  [Node Standard](https://github.com/bocabob/LCC_RPiPico_Common/blob/master/LCC_NODE_STANDARD.md): inject
  only from a 9–15 V supply that powers nothing else, never from a track, motor or LED supply.
- **USB is for the bench:** flashing and the serial console. A USB cable to a mains-powered PC ties
  the PC's ground to the node's, and through the LCC bus to the layout's, which can create a ground
  loop. On the layout, configure the node over the LCC bus.

---

## What it does

- **Signal masts, as on a Signal LCC-32H.** 32 heads of three lamps; a mast is one head or several, with 16
  rules, each with a Set Aspect event, the events it sends and the track speed it gives the signal behind it.
  Lamps flash, strobe, fade like bulbs and can show a searchlight's passing colors.
- **Lamps of their own:** 96 more lamps, each turned on and off by two events.
- **Pixel strings:** up to four lines each drive a string of 64 WS2811 driver boards or WS2812 pixels.
- **A 32H's masts move here** with the converter, which also checks them, or with JMRI's Restore alone: every
  setting has the 32H's name ([below](#moving-a-signal-lcc-32h-here)).
- **64 conditionals, or 128** with a 64 KB settings chip ([below](#a-64-kb-settings-chip)). Each has two variables
  set by events, a function that combines them, a delay and four actions that send events. Consecutive
  conditionals can form a group, such as a signal mast.
- **Track circuits** that work with Signal LCC nodes: 32 received, or 64 with a 64 KB chip, and eight sent.
- **16 lines** on the board's IO1 and IO2 connectors, each an input or an output with its own On and Off
  events. Inputs are debounced; outputs can hold or pulse.
- **Clock times:** spans of time on an LCC fast clock, such as 22:00 until 06:00.
- **A variable can also watch** a line, a clock time, another conditional, or the end of startup.
- **Conditionals from Tower LCC and Signal LCC-32H nodes** can be moved here from JMRI backups, with a tool that
  translates them ([below](#moving-conditionals-from-tower-lcc-and-signal-lcc-32h-nodes)).
- **States survive a power cut,** and at startup the node asks the layout what changed meanwhile.
- **Live status in JMRI:** every variable, result and running delay.
- **Event loops are stopped** instead of flooding the bus, and the status page names the conditional.

**Not yet:** a run on a board with real strings (phase S2).

---

## Hardware

A v3.0 Node board with a Pico 2, or a v2.95 one. No breakout board. [`ProjectConfig.h`](ProjectConfig.h) picks
the board: the two differ only in pin 10 of IO2 and in the buttons.

| Part | Details |
|---|---|
| CAN controller | MCP2517/2518FD on SPI0 (gp0–4) |
| Settings chip | 24LC256 (32 KB), or 24LC512 (64 KB) for 128 conditionals and 64 received track circuits; on I2C1 (gp6/7), address `0x50`, at 400 kHz |
| Lines 1–8 | IO1 pins 1–4 and 7–10 (gp8–15). Pin 5 is ground, pin 6 the jumper-selected 3.3 V or 5 V |
| Lines 9–16 | IO2 pins 1–4 and 7–10: gp16–22, then gp5 on v3.0 or gp26 on v2.95 (also IO3 pin 1) |
| Blue and Gold buttons, v3.0 | gp5 and gp28: factory reset, held together at power-up. Line 16 shares the Blue button's pin |
| Blue and Gold buttons, v2.95 | gp21 and gp22, the pins of lines 14 and 15. No factory reset there: two inputs on those lines that read low at power-up, such as two occupied blocks, would wipe the settings. Use the console's `erase` |

A button's line also lights the button's LED when it is a high output. Don't press the button of a line that
is an output: that shorts the output to ground.

The lines are 3.3 V Pico pins good for a few milliamps: an LED with a 1 kΩ resistor is fine, but relays,
lamps and motors need a driver board. Don't put 5 V on an input. An input set to "on when high" has no
pull-down, so whatever drives it must drive it both ways.

**Pixel strings.** A line set to a pixel string drives the string's data input from its 3.3 V pin. Put a 5 V
level shifter, such as a 74AHCT125, between the pin and the string, and a 330 Ω resistor in the data line near
the first pixel. Power the string from its own 5 V supply, fused, with its ground tied to the board's, not from
the board. A WS2811 driver board's three outputs are one head's three lamps; check the lamps' current against
the board's rating. Don't make lines 14 and 15 of a v2.95 board, or line 16 of a v3.0 board, pixel strings:
those are button pins.

The node checks the settings chip at every start. If it doesn't answer or is smaller than the build expects,
the logic stays stopped, and the console and the status page say so.

### A 64 KB settings chip

A 24LC512 holds 128 conditionals and 64 received track circuits. Order the narrow package, Microchip's `/SN`.
To change a node over:

1. In JMRI, open the node's configuration and press **Backup...**.
2. Fit the 24LC512 in IC5.
3. In [`BoardSettings.h`](BoardSettings.h), put `//` in front of `#define I2C_DEVICESIZE 32768` and take it off
   `#define I2C_DEVICESIZE 65536`. On a v2.95 board, also swap the two board lines in
   [`ProjectConfig.h`](ProjectConfig.h). Build and upload over USB: an update over LCC refuses an image built
   for the other chip size.
4. Give the node its ID again with the `N` and `Y` serial commands: a new chip has none.
5. **Clear JMRI's CDI cache,** or JMRI shows the 32 KB layout and writes the track circuits to the wrong place.
6. Open the configuration, press **Restore...** and choose the file from step 1, then **Save Changes**. Every
   setting has the same name in both builds, so all of them are found. The event IDs stay the same.

The track circuits received are 1 to 8 with Sources 1 to 8, as on a Tower LCC. Any of them, up to 32 on a 32 KB chip
and 64 on a 64 KB one, can be watched with Source "The track circuit in Number" and its number in **Number**.

---

## Setting it up in JMRI

Open the node's configuration window. After a firmware update, clear JMRI's CDI cache first, or it may show
the old layout.

| Segment | Settings |
|---|---|
| Node | Name and description |
| Reset Control | "Clear everything back to factory defaults" does that at the next restart |
| Logic Settings | At Startup, Wait for Answers, and Clock: which LCC fast clock the clock times follow. Clock takes effect at the next restart |
| Track Circuits Received | For each one, the sending circuit's Stop event |
| Track Circuits Sent | Eight events for each circuit, to copy into actions |
| Clock Times | Eight spans of time, such as 22:00 until 06:00. Until is not included |
| Lines | For each of the 16: Function, Time (debounce or pulse, in 10 ms units), On and Off events. Functions 5 and 6 make it a pixel string |
| Conditionals | 64, below |
| Rule to Aspect | The 32 signal heads, [below](#signal-masts) |
| Individual Lamp Control | The 32 lamp heads |
| Live Status | Read-only. Read it again to see changes |

Changes take effect 3 seconds after the last write, or at once with JMRI's "Update Complete". Conditionals
you didn't change keep their states and delays.

Every event setting starts with its own event ID, so you can use them as they are or paste others
over them. Only events in use are announced on the bus.

### A conditional

| Setting | Meaning |
|---|---|
| Group Function | Blocked: not used. Group, Group, ... Last: one group. Last (Single): on its own |
| Variable 1 and 2 | True after one event, false after another. Or, with Source: a track circuit's speed, a line, another conditional, a clock time, or the end of startup. Trigger says whether a change, every event or nothing about this variable makes the conditional look again |
| Logic Function | How the two combine. `V1 only` needs just the first; `null => true` is always true |
| Action when True / False | Whether to send this conditional's actions, and whether to go on with the next one in the group |
| Delay | For the actions sent after a delay. Retriggerable starts it over |
| Actions 1–4 | When to send, and which event |

Two things to know:
- **Nothing is sent when nothing changed.** A mast that shows red stays quiet until another aspect applies.
- **`Action when False` starts as "Evaluate Next",** which sends nothing. Choose a "Send" there when you want
  events for false too.

### Example: a three-aspect mast

Block B is right behind the signal, block C is the next one. One group of three:

| | Group Function | Variable 1 | Logic Function | Action 1, Immediately |
|---|---|---|---|---|
| Conditional 1 | Group | B occupied / B clear | V1 only | Red |
| Conditional 2 | Group | C occupied / C clear | V1 only | Yellow |
| Conditional 3 | Last (Single) | | null => true | Green |

### Signal masts

1. Set a line's **Function** to a pixel string: `RGB order (WS2811)` for driver boards, `GRB order (WS2812)` for
   pixels. On a WS2812 pixel lamp 1 is red, 2 green and 3 blue.
2. In **Rule to Aspect**, give the mast's top head **Signal Processing** `Enabled`, and each other head of the
   mast, right below it, `Linked to Previous`. Each head is one pixel: its **Line** and its **Position** on that
   string, 1 to 64. Heads start at positions 1 to 32 on line 1.
3. On the Enabled head, for each aspect: a **Rule** with a **Rule Name**, the **Track Speed** the signal behind
   should get, and the **Set Aspect** event. Aspect is Set and Aspect Cleared are sent when the mast changes.
4. On every head of the mast, the same rule's **Appearance**: for each lamp, Steady, a flash, or Not Used, and an
   Effect if wanted. A linked head uses only these; its own rule names and events are ignored.
5. Copy the Enabled head's **Link Address** into the track circuit of the node that controls the signal behind
   (Track Circuits Received on a Logic, Signal or Tower node, Track Circuits on a 32H).

Live Status shows each head's rule and each individual lamp. The console's `s` lists the masts.

**Example: a two-head searchlight mast** on WS2811 boards, lamps green, yellow, red. Head 1 `Enabled`, head 2
`Linked to Previous`:

| Rule | Rule Name | Track Speed | Head 1 lamps 1, 2, 3 | Head 2 lamps 1, 2, 3 |
|---|---|---|---|---|
| 1 | 1-Stop | Stop | Not Used, Not Used **(Effect: Transition down)**, Steady | Not Used, Not Used, Steady |
| 2 | 22-Approach | Approach | Not Used, Steady, Not Used | Not Used, Not Used, Steady |
| 3 | 30-Clear | Clear/Proceed | Steady, Not Used, Not Used | Not Used, Not Used, Steady |

Conditionals, here or on any node, send the rules' Set Aspect events, as they would to a 32H. From Clear to Stop
the top head passes yellow for half a second.

---

## Moving a Signal LCC-32H here

The masts' settings have the 32H's names. The converter, [below](#moving-conditionals-from-tower-lcc-and-signal-lcc-32h-nodes),
carries them with `--masts-of`, `--masts` or `--masts-only`, and checks them on the way:
- It takes the heads that are in a mast, and the lamp heads with a lamp under individual control, with every
  setting, and numbers them from 1 again. Each 32H's are on a pixel string of their own: line 1 for the first 32H,
  then 2, 3 and 4. The restore file makes those lines pixel strings of WS2811 boards (RGB order), as a 32H drives.
- It checks every value, and stops for one this node doesn't take, or for more than 32 heads, 32 lamp heads or
  four 32Hs. A Linked head with no Enabled head above it is left out, and a description longer than this node's is
  cut. The report says each time.
- `report.md` counts the events the node will list, of 255 of each kind, and names those that don't fit. It lists
  the Set Aspect events that no node in the backups sends, and the masts whose track speeds no node watches.
- The 32H's block file also sets its moved heads Disabled, so that the 32H and this node don't both drive them.
- `--blank-unused cleared` leaves blank the masts' Aspect Cleared events that nothing in the backups or on this
  node uses, so that the node neither sends nor lists them; `--blank-unused set` does the same for Aspect is Set,
  and `--blank-unused cleared set` both. Those that something uses are kept, and the report names them. Something
  not in the backups, such as a JMRI Logix, may still want them: blank only events you know are unused.

**One Signal node for each 32H, with the conditionals that set its masts.** Give every node's backup, and name
the 32H with `--masts-of`:
```
py -3 tools/gather_conditionals.py layout_configs/config.*.txt --masts-of layout_configs/config.02.01.57.11.00.14-*.txt --chip 64 -o layout_configs/north
```
It takes the 32H's masts, and from every node's conditionals the groups whose actions set those masts or their
lamps. A group that also sets another 32H's masts, or none of these, stays where it is and isn't blocked; the
report lists them under **Conditionals left out**. Run it once for each 32H, each into a folder of its own, and
restore each folder's files: `signal_node_restore.txt` onto that 32H's Signal node, and the block files onto the
old nodes. On one layout, a 32H of 29 masts took 87 conditionals and 28 track circuits from four nodes, which needs a 64 KB
chip, and one of 13 masts took 33 and 11, which fit a 32 KB one. The first node produces 376 events, 121 more than it
can list; with `--blank-unused cleared` it produces 260.

**One Signal node for each 32H, and the conditionals on another node.** This keeps each 32H's events in one node's
lists. Make the conditionals' node as in the next section, from every node's backups. Then for each 32H:
```
py -3 tools/gather_conditionals.py layout_configs/config.02.01.57.11.00.14-*.txt --masts-only --also layout_configs/config.*.txt -o layout_configs/north
```
Restore `signal_node_restore.txt` from that folder onto the 32H's Signal node, then its block file onto the 32H.
`--masts-only` leaves the Signal node's conditionals and track circuits as they are. A 32H with 29 masts of four
rules has 6 produced events too many even then: Aspect Cleared events, which the report names.

**A 32H's masts and conditionals on one Signal node:** give the 32H's backup, and any other node's whose
conditionals go there too, with `--masts`. The restore file holds both, and replaces every conditional, received
track circuit, signal head and individual lamp on the node.

Then wire each 32H's string of driver boards to its line, in the same order: Position is a board's place in the
chain, as on the 32H.

**Without the converter,** JMRI's **Restore...** with the 32H's own backup also fills in Rule to Aspect and
Individual Lamp Control, by name, with nothing checked. Then set line 1's Function to `Pixel string, RGB order
(WS2811)`. Every signal setting in two 32H rev-C1c backups was checked to have its place here.

---

## Moving conditionals from Tower LCC and Signal LCC-32H nodes

[`tools/gather_conditionals.py`](tools/gather_conditionals.py) gathers the conditionals of RR-CirKits nodes into one
file to restore onto this node, or onto a Logic node, whose settings this node has too. It reads Tower LCC (software
rev-C7e1) and Signal LCC-32H (rev-C1c). A 32H that keeps driving its masts gets from the conditionals here the same
events its own conditionals sent; masts moved to a Signal node ([above](#moving-a-signal-lcc-32h-here)) get them
just the same. Without `--masts` or `--masts-only` it moves only conditionals and track circuits.

1. In JMRI, open each node's configuration and press **Backup...**. Put the files in one folder, such as
   `layout_configs` here, which git ignores. Back up the other nodes too: the tool uses them to check events.
2. Choose which nodes' conditionals to move, and run:
   ```
   py -3 tools/gather_conditionals.py layout_configs/config.02.01.57.00.03.07-*.txt --also layout_configs/config.*.txt
   ```
   The first files are converted, and those after `--also` are only read. It writes to `layout_configs/converted`.
   For a node with a [64 KB chip](#a-64-kb-settings-chip), add `--chip 64`. When things don't fit 32 KB but would
   fit 64 KB, the tool says so.
3. Read `report.md`: what went where, **Event lists**, which says whether the node can list all their events, and
   **Events to check**, which lists events that the moved conditionals send or watch and no other node in the
   backups uses. That can be JMRI, or a mistake that was already there.
4. Open this node's configuration, press **Restore...**, choose `logic_node_restore.txt`, then **Save Changes**. It
   replaces **every** conditional and every received track circuit on this node.
5. Right away, do the same on each old node with its `block.<node ID>.<name>.txt`. It blocks the conditionals that
   moved, so that two nodes don't both act. To undo, restore that node's own backup.

Settings are translated by what they mean: the three kinds of node number some choices differently, such as "V1
Only" and "Last (Single)". The tool stops, and writes no restore file, for anything this node can't do the same
way: "AND with Next" or "OR with Next", an action that sends a track speed, a value it doesn't know, or more than
this node's 64 conditionals and 32 received track circuits (128 and 64 with `--chip 64`).

A few things are changed on the way, and the report says each time:
- Blocked conditionals are left out; groups stay together.
- A node's last group without a Last (Single) becomes Last here, so that the next node's group doesn't join it.
- A variable that its Logic Operation ignores, and that watches a track circuit, gets no events, so that it takes
  no track circuit.
- Track circuits that several nodes watch with the same Link become one.

---

## Bench test

Parts A to H passed on 2026-12-16, on a v3.0 board with the 32 KB build. Parts A to G are the
[Logic node's](../LCC_RPiPico_Logic/README.md#bench-test), which passed there too; here they check that nothing
of the Logic node broke. Part H is the signals'.

Use a bench bus with no layout on it: node, JMRI's adapter, and power. Event numbers below are the last
two bytes of the node's own event IDs, so `10.04` on node `05.01.01.01.94.22` means
`05.01.01.01.94.22.10.04`. They are the IDs each setting starts with.

In JMRI, send events with "Send Event Produced" in the window *Send CAN Frames and OpenLCB Messages*, and
watch them in the OpenLCB Monitor.

**A. First start**
1. Flash it over USB. At the first start it writes its defaults, also on a board that was another node
   before: **that board's settings are lost**, so save them from JMRI first if you need them.
2. Give it its node ID: `N` and its 12 hex digits on the console, as `N05.01.01.01.94.22` or `N050101019422`.
   Check the ID in the reply, then type `Y`. Use one that no other node has. A
   board that already had an ID keeps it. Giving it another one sets everything back to the defaults.
3. Type `v`. It must say `0 of 31680 bytes differ`, or `0 of 39872` with a 64 KB chip. Type it ten
   times. If it ever differs, set `I2C_CLOCK_HZ` to `100000` in [`BoardSettings.h`](BoardSettings.h) and
   note it: the pull-ups are then too weak for 400 kHz.
4. Open the node's configuration in JMRI. Check that Live Status can be read, says `Running`, and can't
   be changed.

**B. The mast.** Leave all events as they are and set:
- Conditional 1: Group Function `Group`, Logic Function `V1 only`, Action 1 Send `Immediately`
- Conditional 2: the same
- Conditional 3: Group Function `Last (Single)`, Logic Function `null => true`, Action 1 Send `Immediately`

| Send | Meaning | The node sends |
|---|---|---|
| `10.01` | B clear | `10.14` green |
| `10.08` | C occupied | `10.0C` yellow |
| `10.00` | B occupied | `10.04` red |
| `10.09` | C clear | nothing |
| `10.01` | B clear | `10.14` green |

**C. The crossing gate.** Conditionals 4, 5 and 6 are all `Last (Single)` with `V1 only`. All three use
conditional 4's events: copy `10.18` (approach) and `10.19` (clear) into Variable 1 of 5 and 6.

| | Trigger | Action when True | Action when False | Delay | Actions |
|---|---|---|---|---|---|
| 4 | On Variable Change | Send then Exit Group | **Send then Exit Group** | 3 Seconds | 1: Immediate if True (lights on, `10.1C`). 2: Delayed if True (gate down, `10.1D`). 3: Immediate if False (gate up, `10.1E`) |
| 5 | On Variable Change | Send then Exit Group | **Send then Exit Group** | 4 Seconds | 1: Delayed if False (lights off, `10.24`) |
| 6 | On Matching Event | as it is | as it is (Evaluate Next) | 30 Seconds, Retriggerable `Yes` | 1: Delayed if True, with event `10.19` |

Action when False starts as "Evaluate Next", which sends nothing. If `10.1E` and `10.24` never come, it is
still that on conditional 4 or 5.

| Do | The node sends |
|---|---|
| `10.18`, then `10.19` after 10 s | `10.1C` at 0 s, `10.1D` at 3 s, `10.1E` at 10 s, `10.24` at 14 s |
| `10.18` and nothing more | `10.1C` at 0 s, `10.1D` at 3 s, `10.19` and `10.1E` at 30 s, `10.24` at 34 s |

**D. Power cut.** With the mast at yellow (send `10.01`, then `10.08`), wait 5 seconds and cut the power. At the next
start the node asks for its variables' events ("Identify Producers" in the monitor), and 3 seconds later
sends nothing, because nothing changed.

**E. The rest**
1. On a v3.0 board, hold Blue and Gold for 2 seconds at power-up: the defaults are back, and the node ID stays.
2. `W0`, then `W1`: the board resets within 3 seconds each time, and says which loop stopped.
3. Load the `.bin` over LCC with JMRI's Firmware Downloader.

**F. Lines.** Wire a push button from IO1 pin 1 to pin 5 (ground), and an LED with a 1 kΩ resistor from
each of IO1 pins 3 and 4 to pin 5. Clear JMRI's CDI cache first: this firmware adds the Lines segment. Set:
- Line 1: Function `Input, on when low (pull-up)`. Its events are `01.00` (on) and `01.01` (off)
- Line 3: Function `Output, high when on`. Events `01.04` and `01.05`
- Line 4: Function `Output, high when on`, Time `50` (half a second). Events `01.06` and `01.07`
- Conditional 7: Group Function `Last (Single)`, Variable 1 Source `A line is on`, Number `1`, Logic Function
  `V1 only`, Action when False `Send then Exit Group`, Action 1 `Immediate if True` with event `01.04`,
  Action 2 `Immediate if False` with event `01.05`

| Do | The node sends | The LEDs |
|---|---|---|
| Press the button | `01.00` and `01.04` | Line 3 on |
| Release it | `01.01` and `01.05` | Line 3 off |
| Send `01.06` | nothing | Line 4 on for half a second |
| Send `01.04`, wait 10 s, cut the power, power up | only its questions, as in part D | Line 3 on again as soon as the node starts |

Live Status shows each line's state.

**G. A fast clock.** Clock events are ordinary event reports, so JMRI's Send Event Produced can play the
clock: `01.01.00.00.01.00.HH.MM` reports the time HH:MM on the default fast clock, in hexadecimal. Set:
- Logic Settings, Clock: `Default fast clock`. Then restart the node
- Clock Times, Time 1: from 22 h 0 min until 6 h 0 min
- Conditional 8: Group Function `Last (Single)`, Variable 1 Source `A clock time`, Number `1`, Logic Function
  `V1 only`, Action when False `Send then Exit Group`, Action 1 `Immediate if True` (`10.3C`), Action 2
  `Immediate if False` (`10.3D`)

| Do | The node sends |
|---|---|
| Restart it | among its startup messages, `01.01.00.00.01.00.F0.00`: it asks the clock for the time |
| Wait 10 s, then send `01.01.00.00.01.00.17.00` (23:00) | `10.3C` |
| Send `01.01.00.00.01.00.06.00` (06:00) | `10.3D` |
| Send `01.01.00.00.01.00.05.3B` (05:59) | `10.3C`: the clock went back into the span |

Live Status shows the fast clock's hour and minute, and that clock time 1 is on or off. If you have a real
LCC fast clock, such as JMRI's, its time shows there too.

**H. Signals.** Wire a string of at least two WS2811 driver boards, with LEDs on their outputs (green, yellow,
red), to IO1 pin 1 through a level shifter (Hardware, above). Set:
- Line 1: Function `Pixel string, RGB order (WS2811)`
- Rule to Aspect, head 1: `Enabled`, Line 1, Position 1, Link Address as it is (`20.30`). Rule 1: `1-Stop`, Track
  Speed `Stop`, lamp 3 `Steady`, lamp 2 Effect `Transition down`. Rule 2: `22-Approach`, `Approach`, lamp 2
  `A-Medium`. Rule 3: `30-Clear`, `Clear/Proceed`, lamp 1 `Steady`
- Head 2: `Linked to Previous`, Position 2. Rules 1 to 3: lamp 3 `Steady`. Set Lamp Fade `Incandescent`

| Send | The node sends | The lamps |
|---|---|---|
| `20.00` (rule 1's Set Aspect) | `20.01`, `20.30` | red over red; the lower red comes on slowly, like a bulb |
| `20.03` (rule 2) | `20.02`, `20.04`, `20.35` | yellow flashing once a second over red |
| `20.06` (rule 3) | `20.05`, `20.07`, `20.37` | green over red |
| `20.00` | `20.08`, `20.01`, `20.30` | yellow for half a second, then red; over red |
| `20.00` again | nothing | |

Then:
1. Wait 5 s, cut the power, power up: red over red at once, and nothing sent but the startup questions.
2. Lamp head 1: Line 1, Position 3; lamp 1 `Individual Control`, `B-Fast`. Send `28.00`: the third board's output 1
   flashes. Send `28.01`: off.
3. Make lines 2 to 5 pixel strings too: Live Status says line 5 is not driven, and `s` says `pixels-NOT-DRIVEN`.
4. Restore a 32H's backup (Moving a Signal LCC-32H here, above) and check a few masts against the 32H.

---

## Building

Open the folder in the Arduino IDE with the
[arduino-pico](https://github.com/earlephilhower/arduino-pico) board package, not the Mbed one. Under **Tools**:
- Board: Raspberry Pi Pico 2
- Flash Size: **4MB (Sketch: 2MB, FS: 2MB)**. Firmware upgrade over LCC needs it, and the build stops
  without it.
- Optimize: Small

arduino-cli takes these from [`sketch.yaml`](sketch.yaml). New to all this? See
[`GETTING_STARTED.md`](../LCC_RPiPico_Common/GETTING_STARTED.md).

| Library | For |
|---|---|
| `ACAN2517` by Pierre Molinaro | CAN controller |
| `I2C_EEPROM` by Rob Tillaart | Settings chip |
| `NeoPixelBus` by Makuna, 2.8 or later | Pixel strings |

OpenLcbCLib is included in `src/openlcb/` and `src/drivers/canbus/`, upstream `76957356`. Don't change it here
(Node Standard §10).

**Versions:** the SNIP software version is `"<standard revision>.<patch>"`, now **35.1**
(`NODE_SOFTWARE_VERSION_STR` in `openlcb_user_config.h`). `CDI.xml` must say the same.

### Tests on a PC

```
py -3 test/run_tests.py
```

It takes about four minutes and needs no board. It checks that copied and generated files are up to date, then
runs three sets of tests. The first two run twice, built for a 32 KB and for a 64 KB chip:
- [`test_logic_node.c`](test/test_logic_node.c): the logic and the signals around the engine, such as masts,
  lamps, flashing, effects, fading, startup, saved states and power cuts in the middle of a save.
- [`test_firmware.cpp`](test/test_firmware.cpp): the whole firmware with the LCC library, on a simulated CAN bus,
  settings chip, clock, pins and pixel strings. It logs in, is set up as JMRI would do it, runs parts B to D of
  the bench test, tries lines and a fast clock, and runs a two-head mast.
- [`test_gather_conditionals.py`](test/test_gather_conditionals.py): the converter, on small backups of each kind.

The engine's own tests are in `LCC_RPiPico_Common/logic_engine/test`. The pixel strings' driver,
[`signal_pixels.cpp`](signal_pixels.cpp), needs the Pico and is not in the PC tests: part H of the bench test is.

---

## Firmware upgrade

The node takes a new image over LCC with JMRI's Firmware Downloader (Node Standard §10.1). Use the `.bin`, not
the `.uf2`. In the Arduino IDE, Sketch > Export Compiled Binary writes it to `build/`. The node refuses an image
for another product, board or chip, or one with a hole in it, and says why on the console. Settings, node
ID and saved states stay. The logic keeps running until the restart at the end.

---

## Serial console

115200 baud over USB, on the bench.

| Key | Action |
|---|---|
| `h` | Help |
| `s` | Status of the logic, the fast clock, the lines, every conditional in use, the masts and the individual lamps |
| `v` | Compare the settings on the chip with the ones in memory |
| `i` | All settings back to the defaults |
| `erase` | Everything on the chip to `0xFF`, then a restart that writes the defaults. Confirm with `Y` within 15 s |
| `clear` | Everything to `0x00`, then a restart. Confirm with `Y` |
| `p` | Log LCC messages, on or off |
| `m` | Log settings reads and writes, on or off |
| `f` | Firmware: this image's identity and CRC-32, and the upgrade's state |
| `w` | Watchdog: its state, and each loop's longest turn |
| `W0` / `W1` | Stop `loop()` / `loop1()` to test the watchdog |
| `N` | Give the node its ID: `N` and 12 hex digits, with or without dots, then `Y` |

None of these touches the node ID except `N`. The ID, the settings and the states are all on the settings chip.

---

## License

- **This project's own files** are under the BSD 2-Clause License, in [LICENSE](LICENSE).
- **Third-party code:** [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) lists every library in the
  firmware with its license. NeoPixelBus is LGPL-3.0: a released image comes with an offer of its source. It and [licenses/](licenses/) go with every firmware image.
- The OpenLCB stack is Jim Kueneman's [OpenLcbCLib](https://github.com/JimKueneman/OpenLcbCLib),
  BSD-2-Clause.
