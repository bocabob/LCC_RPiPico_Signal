# CLAUDE.md

This file provides guidance to Claude Code when working with code in this repository. See
[LCC_NODE_STANDARD.md](../LCC_RPiPico_Common/LCC_NODE_STANDARD.md) for cross-project conventions
(toolchain, board versioning, dual-core contract, CDI/EEPROM handling, naming),
[logic_node_spec.md](../LCC_RPiPico_Common/logic_node_spec.md) for the logic this node shares with the Logic node,
and [signal_node_spec.md](signal_node_spec.md) for the signals. Section numbers in comments are
`logic_node_spec.md`'s unless they name `signal_node_spec.md`. This file documents only what is specific to this node.

This node is a copy of `LCC_RPiPico_Logic` with signals added. The Logic files keep their names (`logic_node.c`,
`LogicNode_*`), and every signal addition in them is marked `Signal:`, so the two nodes are easy to compare and a
fix in one can be carried to the other.

## Build Environment
- **Board family/revision**: v3.0 Node board (`LCC_BOARD_NODE_V30` in `ProjectConfig.h`) or v2.95
  (`LCC_BOARD_NODE_V295`), Pico 2. Set up now for v2.95 with a 64 KB chip, as the Logic node's working copy was.
  On v2.95 line 16 moves to gp26, Blue and Gold are lines 14 and 15, and the Blue+Gold reset is left out
  (`LOGIC_HAS_RESET_BUTTONS` in `BoardSettings.h`). The PC tests build the board `ProjectConfig.h` picks; the
  Blue+Gold test runs only on v3.0
- **Node Standard revision**: 35 (`StandardVersion.h`); SNIP software version 35.1, mirrored in `CDI.xml`
- Libraries: `ACAN2517`, `I2C_EEPROM` and `NeoPixelBus` (LGPL-3.0; `THIRD_PARTY_NOTICES.md`). No `LibPrintf`: its
  `printf` macro breaks `Serial.printf`, which this node uses
- **After any change run** `py -3 test/run_tests.py` (about five minutes, no board needed). Then compile for the
  Pico, for 32 KB and for 64 KB (below)

## Architecture

An OpenLCB (LCC) node that runs 64 conditionals (128 on a 64 KB chip) with 16 I/O lines and clock times, and 32
signal heads and 32 lamp heads set up as on a Signal LCC-32H, lit on up to four pixel strings. The logic and the
signals are plain C without Arduino or LCC includes, so that they run in PC tests.

### Key Module Responsibilities

| File | Role |
|---|---|
| [logic_engine.c](logic_engine.c) | The conditionals. **A copy:** change it in `LCC_RPiPico_Common/logic_engine`, run its tests, and copy it here |
| [logic_node.c](logic_node.c) | Around the engines: event lists, startup questions, saved states, status page, lines; feeds every event to the masts and sends theirs |
| [signal_engine.c](signal_engine.c) | Masts, rules, individual lamps, flashing, effects, fading, and the pixel frames. Plain C |
| [signal_pixels.cpp](signal_pixels.cpp) | The pixel strings through NeoPixelBus (PIO 1, DMA). The only file the PC tests leave out; `test_firmware.cpp` stands in for it |
| [logic_settings.h](logic_settings.h) | The settings as stored, with the map of §7.1 and the signal settings after it (`SignalSettings` in `signal_engine.h`): one layout for 32 KB, one for 64 KB |
| [callbacks.cpp](callbacks.cpp) | The only place where the LCC library and the logic meet |
| [config_mem_helper.cpp](config_mem_helper.cpp) | Settings on the chip and in memory; `static_assert`s them against `cdi_layout.h` or `cdi_layout_64kb.h` |
| [CDI.xml](CDI.xml) | The 32 KB CDI, the one to edit. `CDI_64KB.xml` is made from it |
| [tools/make_from_cdi.py](tools/make_from_cdi.py) | Makes everything that comes from `CDI.xml`: `CDI_64KB.xml`, both layout headers, both `_cdi_data[]` arrays |
| [LCC_RPiPico_Signal.ino](LCC_RPiPico_Signal.ino) | Boot, console, `loop()` |
| [src/pico/rpi_pico_drivers.cpp](src/pico/rpi_pico_drivers.cpp) | As on the other nodes, plus whole-page writes and the chip size check |
| [test/test_firmware.cpp](test/test_firmware.cpp) | Includes the `.ino` and runs `setup()` and `loop()` on a simulated board, bus and pins |
| [tools/gather_conditionals.py](tools/gather_conditionals.py) | Gathers Tower LCC and Signal LCC-32H conditionals from JMRI backups into one file to restore here; with `--masts`, `--masts-only` or `--masts-of`, the 32Hs' masts too (signal_node_spec.md 9). Tests: `test/test_gather_conditionals.py` |

### Key Data Flow
1. Event on the bus → `Callbacks_on_pc_event_report()` → the engine's queue → `LogicNode_run()` from `loop()` →
   `_send()` in `callbacks.cpp`
2. JMRI writes a setting → chip and memory → 3 s later, or at Update Complete, `LogicNode_run()` loads the changed
   conditionals and `_publish()` fills the library's event lists
3. A state changes → 3 to 10 s later one of four records on the chip, a page per `loop()`
4. Every event (bus, conditionals, inputs, masts) → `followChain()` in `logic_node.c` → `SignalEngine_event()`. A mast
   that changes queues its events; `sendSignalEvents()` sends them and feeds them back in, with a chain count
5. Every 10 ms `showLamps()` renders the frames and calls the `showPixels` hook for the strings that changed

### Important Implementation Notes

- **Core 0 does everything,** the pixel strings too: their bytes go out by DMA, and `Show()` waits only if the last
  frame (2 ms) is still going. Core 1 only ticks the watchdog. Nothing in `logic_node.c` or `signal_engine.c` may wait.
- **The 32H's names are the contract.** "Rule to Aspect", "Individual Lamp Control" and every group and setting
  name in them must stay the 32H's, so that a 32H backup restores here (signal_node_spec.md 9). Check a change
  against a 32H backup with `tools/gather_conditionals.py`'s `setting_names()`.
- **At most four pixel strings** (`SIGNAL_STRINGS`): NeoPixelBus's RP2040x4 method panics if a fifth asks for a
  PIO state machine, so `applyLines()` leaves a fifth unused. A string is deleted and made again when its line's
  Function changes.
- **The library shows only the first match** to its consumed-event callbacks, so this node uses
  `on_pc_event_report`, which sees every event.
- **A node never gets its own events back** from the library; the engine returns them itself.
- **At most 255 events of each kind:** the library's list counter is 8 bits (§9). The masts' events come after
  the Logic node's: track speeds, then Aspect is Set, then Aspect Cleared, so what doesn't fit is an Aspect
  Cleared. A 32H of 29 masts of four rules is 6 over on its own. What doesn't fit still works.
- **`_publish` clears the producer ranges too** and registers the clock's two again, then one per mast whose Link
  Address is a multiple of eight (`LogicNode_mastRange()`). The speed sent now is a list entry of its own, patched
  in `updateSignalStates()`.
- **The live status is in space 253 at 0x100000,** so the CDI's end is not the settings' end. Reads and writes are
  checked in `config_mem_helper.cpp`, not by the library.
- **States are saved only while the logic runs,** never during startup (§8.3).
- **Writing the defaults ends with the first page,** so a power cut halfway is noticed at the next boot.
- **Two builds,** chosen by `I2C_DEVICESIZE` in `BoardSettings.h`: 32768 (64 conditionals, 32 received track
  circuits; the Logic node has 8) or 65536 (128 and 64). Both put the track circuits received after the
  conditionals, and 144–335 is unused; the 32 KB chip has no byte to spare. Both have all 32 heads and 32 lamp heads; saved records are 256 bytes in both. The line is inside `#ifndef`, so the PC tests build both with `-D`. To compile
  the other one without editing the file, give arduino-cli `--build-property compiler.c.extra_flags=-DI2C_DEVICESIZE=32768`
  and the same for `compiler.cpp.extra_flags`, with a build path of its own.
- **After `CDI.xml` changes** run `py -3 tools/make_from_cdi.py`. The PC tests check that everything it makes is up
  to date. Its CHANGES list moves the signal segments for 64 KB. Bump `EEPROM_VERSION` (0xB2 now; the Logic node
  uses 0xA1 on) only if something stored moves.
- **Lines** are read and written through hooks in `callbacks.cpp`, so `logic_node.c` stays free of Arduino. The
  **fast clock** is the library's broadcast time consumer; the Clock setting takes effect at the next start, because
  the library can't give back a clock it has set up. `_publish` registers the clock's ranges again after clearing.
- **`layout_configs/`** holds users' JMRI backups and is ignored by git: never commit it.
- **The converter's value tables** come from the CDI inside RR-CirKits' firmware files (Tower LCC rev-C7e1,
  Signal LCC-32H rev-C1c). Their numbers differ from this node's and from each other's. Don't commit those CDIs.
- Don't copy code from `ESP32MRNSketches`: its `Logic.h`/`Logic.cpp` are GPL.
