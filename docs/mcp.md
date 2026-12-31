# Debugging GeraNES over MCP

Building the desktop `GeraNES` target also builds `GeraNESMcp`. Keep both executables
in the same directory. `GeraNES --mcp` launches the helper, which contains the CPU
and PPU observers. You can also point the client directly at `GeraNESMcp` with
the same arguments, including `--mcp`.

The native desktop executable accepts `--mcp <rom_path>`. It opens one ROM paused
and serves [MCP 2025-06-18](https://modelcontextprotocol.io/specification/2025-06-18/basic/lifecycle)
over stdio. Each process owns a separate emulator. Closing stdin ends the session.
The default transport opens no network listener. Neither mode opens a window,
uses an audio device or waits for real time.

Example Codex configuration in `~/.codex/config.toml`

```toml
[mcp_servers.geranes]
command = "/absolute/path/to/GeraNES"
args = ["--mcp", "/absolute/path/to/game.nes"]
```

Use absolute paths on the host running the client. For file operations,
place a copy of the ROM in a dedicated writable folder with trusted files.
Normal cartridge persistence still applies. The ROM directory is the base
for all MCP file tools. They accept filenames without directory components,
reject symbolic links and require unused output names.

### Compact discovery

Append `"--mcp-router"` to the arguments for clients with a small tool budget.
Fourteen tools remain visible, including `search_tools` and `execute_tool`.
For example, call `search_tools` with `{"query":"ppu"}` and then
`execute_tool` with `{"name":"get_ppu_trace","arguments":{"count":8}}`.
The search matches a case-sensitive substring of the tool name or description.
Omit the flag for the complete tool list.

### Optional local HTTP

Start the executable separately to share one paused session between clients.

```sh
./GeraNES --mcp /absolute/path/to/game.nes --mcp-http 7777
```

Use the following Codex entry instead of the stdio entry.

```toml
[mcp_servers.geranes]
url = "http://127.0.0.1:7777/mcp"
```

The endpoint handles MCP JSON POST requests. Notifications receive HTTP 202.
Use the literal IPv4 loopback address. The server checks Host and rejects
foreign browser origins. There is no authentication. Any local process with
access to the port can control this session and use its file tools. Run on
a trusted machine and keep the port private. Requests run serially.
Stop the process with Ctrl+C. Close recordings before stopping.

## Execution

Calls are synchronous. The console stays paused between calls. Run in batches
with `debug_step_frame` or `debug_continue` (defaults 1 and 60 frames, maximum
3600). They use the frame loop with audio mixing disabled by default. A CPU trace,
execution breakpoint, or run-to-address requires instruction stepping.
Disable those when running long stretches. There is no asynchronous pause
or cancellation. Shorten batches for slower machines and client timeouts.

Check `reason` and `framesAdvanced` after running. A budget ends with `limit`.
Execution breakpoints are checked after advancing, before the next instruction.
Read/write and hardware breakpoints report the event timing in `hit` and stop
at the instruction boundary. Each exact bus event type has a single slot. A new address
replaces the previous one for that type. Multiple execution addresses are allowed.
Use `set_breakpoint_range` for additional inclusive execute, read or write
ranges. Remove each with the same arguments to `remove_breakpoint_range`.
Use `set_ppu_breakpoint` with `{"scanline":12,"dot":34}` to stop at a
particular PPU position. Disable with `{"enabled":false}`.
Step-out assumes a balanced stack and an RTS. It can stop early on stack
manipulation. Use run-to-cursor for known return addresses.

## Example investigation

Arguments use JSON integers in decimal. A client can discover names,
defaults and bounds via `tools/list`.

1. Call `debug_get_status` and `get_disassembly` with `{"count":12}`.
2. Advance to the title screen with `debug_step_frame` and inspect `get_screenshot`.
3. Call `save_state` with `{"slot":0}` and `memory_search_capture` with `{}`.
4. Call `set_controller` with `{"port":1,"mask":8}` to hold Start, advance
   two frames, then send mask 0. Input applies at the next frame latch.
   Bits 0–7 are A, B, Select, Start, Up, Down, Left, Right. Held masks and
   debugger configuration persist across state loads.
5. Call `memory_search` with `{"op":"ne"}` to find changed internal RAM bytes.
   The baseline stays fixed until the next capture. Add a candidate with
   `add_memory_watch` and sample it with `list_memory_watches`.
6. Restore slot 0, call `set_breakpoint` with `{"type":"write","address":42}`
   for a candidate at $002A, enable `set_trace_log` with `{"enabled":true}`,
   repeat the input and call `debug_continue`. Inspect `get_trace_log`
   for CPU states before the last instructions. The default buffer holds 4096 entries.
7. Use `set_ppu_trace` and `get_ppu_trace` to inspect current-frame PPU register
   accesses. For routine costs enable `set_profiler` and read `get_profiler_data`.

CPU reads use the emulator's debug view. $2000–$401F returns open bus.
Cartridge reads use mapper callbacks and may have mapper-specific side effects.
Symbols and execution breakpoints use mapped addresses, independent of bank.
Writes are limited to internal RAM and mirrors, PPU nametables and palette,
and primary OAM. Use `list_memory_areas` for ranges. Snapshots restore core
state. Advance a frame to refresh the displayed image after loading.

## Reverse engineering projects

### Compare two input paths

Pause before the action and call `compare_input_paths` with
`{"left":0,"right":1,"frames":60,"limit":32}` to compare waiting with
holding A. Both masks apply to player one at the next input latch. Optional
`leftP2` and `rightP2` default to the current second pad. The server loads
the current debug snapshot into two disposable emulators, applies the
session's cheats and runs without the live breakpoints. Their battery RAM
is never saved. The original console, traces, coverage and input stay in place.

Each path runs 1–120 frames (default 1) with a safety limit of 2,500,000
steps. The ROM must remain available and support physical mapping. Compare
the following results in order.

- `firstCpu` reports the first difference in CPU registers, cycle count or
  PPU timing after a step. `firstFlow` compares the fetched PC, mapped
  PRG offset and opcode. `firstRam` compares internal RAM bytes written
  during each pair of steps. A null result means no difference observed
  for that comparison. Steps are paired by ordinal, starting at 1, while
  both paths are running. After a branch the paths can have different timing.
- `left` and `right` list exclusive physical opcode offsets and JSR targets.
  Use `set_prg_breakpoint` on an offset, reproduce the input on the live
  console and inspect the matching instruction.
- `ram`, `oam` and `ppu` compare final internal RAM, primary OAM and
  visible logical PPU memory including mirrors. Each category returns full
  counts and examples capped by `limit` (1–256). Hidden banks can differ
  without a visible memory difference.

For a repeatable local check, run the following from the repository root.

```sh
python3 tests/mcp_game_probe.py build-linux/GeraNES "/path/to/game.nes" --warmup 120 --frames 60 --left 0 --right 8
```

The probe accepts multiple ROMs, runs an equal-input control, compares the
selected masks, checks serialized state preservation and prints one JSON
record per ROM. It uses a temporary content directory. Pick a warmup and
button that reach a meaningful action. A title screen can ignore some inputs.

### Compound breakpoints

Call `set_compound_condition` to replace the current post-step condition.

```json
{"mode":"all","every":3,"clauses":[
  {"field":"pc","value":32790},
  {"field":"ram","address":2,"mask":1,"value":1}
]}
```

This stops every third visit to $8016 with bit 0 set in RAM byte $02.
Use `any` for alternatives. Up to 16 clauses support `eq` (default), `ne`,
`lt`, `le`, `gt` and `ge`. Each compares the masked field to the supplied
value. Fields are `pc`, `offset` (physical PRG at the next PC), `scanline`,
`a`, `x`, `y`, `sp`, `status` and `ram` with an address. A matching
boundary counts once even if several clauses match. A condition held true
for consecutive steps counts each step. Inspect `list_breakpoints` for
progress or use `clear_condition` to remove it. Replacing a condition starts
a fresh count.

### Follow a graphics upload

Enable `set_analysis` before the upload. Use `get_background_tile` to find
a nametable or pattern address, then query `trace_graphics` with
`{"address":8194}` for PPU $2002 or `{"area":"oam","address":0}` for the
first sprite's Y byte. The result contains the last observed writer, the
written value and recorded dependencies. For OAM DMA the writer identifies
the $4014 trigger and `dmaAddress` identifies the CPU source byte. RAM
dependencies start at that byte's recorded producer. PRG data reads include
physical offsets when available. CHR ROM resolves directly to the current
physical mapping. CHR RAM history follows physical bytes across bank switches.

Other PPU history uses logical addresses, so a write through a different
mirror may be missing. This is observed history, not proof of a unique
source. Unobserved writes, history eviction and indirect decompression
can leave gaps. A state load, rewind, reset or analysis clear drops the history.

### Map routines and pointer tables

Use `get_control_flow` with
`{"offset":0,"address":32768,"length":8192,"entry":32768,"limit":256}`.
The graph follows reachable instructions in one contiguous physical PRG
window mapped at the specified CPU address. Edges include branches, calls,
fall-through and jumps. External destinations are marked `internal:false`.
Indirect JMP destinations are null. Returns, BRK and KIL terminate a path.
`partial` lists instructions cut off by the window. `truncated` indicates
that more nodes remain beyond the limit. The graph assumes a fixed mapping
and ordinary subroutine returns.

Use `find_pointer_tables` with
`{"offset":0,"length":8192,"first":32768,"last":49151,"minimum":4}`.
It tests both byte alignments for consecutive little-endian pointers in the
inclusive CPU range. A candidate must contain at least two distinct targets.
Each result includes the physical start, total pointer count and up to 16
examples. Confirm candidates with disassembly and observed references before
labeling them. This heuristic does not detect split high and low byte tables.

### Save discoveries

Call `set_annotation` with
`{"offset":26,"kind":"function","length":3,"text":"Handle jump"}`.
Supported kinds are `function`, `comment`, `table`, `code` and `data`.
Omit text to remove the annotation at that offset and kind. Use
`list_annotations` to review them.

`save_project` with `{"filename":"investigation.gnproject"}` creates a new
file beside the ROM. It stores ROM identity, annotations, CPU and PRG labels,
bookmarks, memory watches, breakpoint definitions, the condition and
accumulated CDL. The metadata limit is 8192 records and 4 MiB.
`load_project` validates the checksum, ROM and settings before replacing
those collections. Condition counts restart. CDL recording retains its live
enabled state. Projects exclude cheats, input, trace histories and machine
state. Use a separate save state to resume at the same instruction.

## Advanced debugger workflows

### Search words and text

`memory_search` compares internal RAM against a literal `value`, a captured
`slot` (default 0), or a `referenceAddress` in the current data. Specify
`currentSlot` to read that data from another snapshot. Operators are
`eq`, `ne`, `lt`, `le`, `gt` and `ge`. By default bytes are unsigned.

- `{"op":"le","bits":16,"signed":true,"value":-2}` finds signed words at
  or below −2. Words are little-endian and can overlap. The last start is $07FE.
- `{"op":"gt","bits":16,"referenceAddress":32,"refine":true}` keeps
  previous candidate addresses whose word exceeds the word at $0020.

For text, call `memory_find` with
`{"area":"prg","text":"SCORE","caseSensitive":false}`. It compares UTF-8
bytes with optional ASCII case folding. Games with custom character tables
can use a `data` byte array instead. Areas are `cpu` (default), `ppu`, `oam`,
`prg`, `chr` and `chrRam`. The first 256 matching starts are returned,
including overlaps. For more, set `offset` to the last start plus one.

### Trace CPU execution

Use `set_trace_log` with
`{"enabled":true,"clear":true,"capacity":100000,"first":32768,"last":49151}`.
Each enable replaces the filters. Optional `bank8k` selects a physical PRG
page. The `kind` filter accepts `all`, `instructions` or `exceptions`
(reset and interrupt steps without an opcode fetch). Each row records the
pre-step registers, PC mapping, frame, scanline, dot and sequence number.
Capacity is 1–1,000,000 rows. Clearing the trace preserves the sequence
counter within the current ROM session.

Use `get_trace_status` to check retained bounds. With no cursor,
`get_trace_log` returns the most recent entries in chronological order.
Use `{"after":0,"count":100}` to page forward, then supply the last sequence
as `after`. If the oldest retained sequence exceeds your cursor plus one,
earlier entries have been cleared or evicted. Call `export_trace` with
`{"filename":"routine.jsonl"}` to save the retained rows to a new file
beside the ROM. Export cannot recover evicted entries.

### Stream a trace to disk

Enable `set_trace_log`, then call `start_trace_file` with
`{"filename":"session.jsonl","maxBytes":67108864}`. Future rows passing the
active trace filters go to both the memory buffer and a new file beside
the ROM. Existing rows stay in memory. Each line is one JSON object in the
same format as `get_trace_log`. The file is flushed after each advance.
Memory eviction, clearing the buffer and changing filters leave the file
open. After a reset or rewind the sequence keeps increasing even if the
emulated frame or cycle counter goes backwards.

Use `get_trace_status` to inspect `file.state`, `rows`, `bytes` and `maxBytes`.
The default limit is 64 MiB, configurable from 1 byte to 1 GiB. If the next
complete line would exceed the budget, disk capture ends with state `limit`.
An I/O failure sets `error`. Both leave emulation and memory tracing active.
Call `stop_trace_file` to close the file explicitly. Disabling tracing,
switching ROMs or closing the server also closes the file. Use a fresh
filename to start another recording.

### Inspect the APU and measure output

`get_apu_status` includes a `hardware` object with both pulses, triangle,
noise, DMC and frame sequencer. It works while audio capture is disabled.
The pulse and triangle `timerHz` fields describe the nominal timer pitch,
even if a channel is muted. Check length, volume and envelope or linear
counter state separately. The DMC snapshot includes configured address and
length, current address, remaining bytes, DAC level and IRQ state. Inspecting
the sequencer does not acknowledge the frame IRQ.

Enable `set_audio_capture`, advance and call `get_audio_stats` with
`{"duration_ms":250}` for the recent mono mix. Peak and RMS use signed
16-bit PCM units. `clipped` counts samples at either full-scale endpoint.
For successive windows, pass the previous `lastSample` as `afterSample`
instead of a duration. Reads do not drain the buffer. Check `samples` before
interpreting silence. A changed `generation` indicates a buffer reset and
`truncated` means the cursor predates the oldest retained sample. Restart
the cursor when loading a different ROM.

### Observe PPU memory transfers

Call `set_ppu_access_breakpoint` with
`{"enabled":true,"clear":true,"first":16128,"last":16159,"write":true}`
to stop on palette writes. Logical PPU addresses range from $0000 to $3FFF.
Omit `write` for both directions. Use `value` and optional `mask` to
match data bits. The first matching transfer appears in `ppuAccess` with
its frame, scanline, dot, PC and value. Execution stops at the CPU step
boundary with `reason` set to `ppu_access` unless a hardware breakpoint
takes priority. Deferred reads can complete during a later instruction.

Use `stop:false` to log without stopping and `get_ppu_access_history`
to inspect up to 4096 retained matches. `{"enabled":false}` disables
the observer. It covers rendering fetches, deferred PPUDATA reads and
PPUDATA writes, including CPU palette access. Pixel color lookups and
debugger peeks do not generate events. State loads, reset and reverse
execution clear transfer history.

### Profile routines by bank

Start with `set_profiler` and `{"enabled":true,"clear":true}`. After
advancing, request `get_profiler_data` with
`{"summary":true,"sort":"max","count":20}`. Omit `summary` for the
original array format. Sort by `exclusive` (default), `inclusive`, `calls`,
`average`, `min` or `max`. Optional `bank8k` filters by the physical
PRG page at routine entry. Symbols prefer physical labels.

Inclusive cycles include nested calls. Exclusive cycles charge only the
active routine. Percentages use all measured cycles. Min, max and average
use completed calls only and are null until a return. The profiler follows
JSR, interrupt and BRK entries and RTS/RTI returns. Tail jumps and manual
stack manipulation can affect attribution. Disabling, loading a state or
rewinding discards the active stack while preserving totals. Clear before
measuring a new path. Collection stops with `truncated:true` at a stack
overflow beyond 256 levels or more than 65,536 distinct routines.

## Mapper debugging

Call `get_mapper_status` to inspect mapper ID, submapper, mirroring, ROM and
CHR RAM sizes, IRQ line, decoded registers and active banks. The server reads
the emulator's mapper state directly. PRG slots are always expressed as four
8 KiB pages starting at $8000. CHR slots are eight 1 KiB pages starting at
$0000. Page numbers start at zero, even on boards switching larger blocks.

The debugger follows the core's bank selection for 240 cartridge IDs.
It uses dedicated offset functions on 29 boards and probes the board decoder
on the others. Probes stop at the ROM or CHR RAM access and bypass CPU/PPU
bus hooks. Use `translate_mapper_address` for an individual byte. The page
lists summarize the mapping at the start of each slot.

- IDs 84, 98, 100, 102, 124, 127, 128, 129, 130, 176, 186, 239 and 247 are
  legacy placeholders in the core. They report `supported: false`.
- Mapper 101 only implements CHR selection. Its PRG slots are null.
- FDS (20) and NSF use separate memory layouts. IDs 183 and 202 have no
  active cartridge dispatch.
- The `registers` object contains decoded fields where available. Other
  boards expose named scalar fields and selected small byte arrays from
  the mapper's save-state implementation. These raw values can include
  internal counters and masks. An empty object means no fields are exposed.
  Check `mappingNote` for board-specific limitations.

Run `python3 tests/mcp_mapper_matrix.py build-linux/GeraNESMcp` to test the
cartridge IDs with generated media. Append numeric IDs to select boards.
The fixtures include 256 KiB and 2 MiB PRG media for mapper 117. They do not cover every
submapper, ROM size, register sequence or hardware revision.

Raw register details vary by board. A null PRG page means the slot has no
resolved ROM offset, for example an MMC5 RAM window. For mixed graphics
memory, check `chrRegions` per slot. The MMC5 CHR view reflects the current
fetch context. CDL resolves each MMC5 graphics fetch separately and skips
RAM. CPU translations cover $8000–$FFFF. Other boards report
`supported: false` with general cartridge information. Register writes and
mapper IRQ edges can still be monitored without a detailed map.

### Find the code that switches a bank

1. Enable `set_mapper_trace` with `{"enabled":true,"clear":true}`. Advance a
   few frames or run an input macro. This mode steps instructions and costs
   more than normal frame runs.
2. Read `get_mapper_trace` with `{"count":16,"changesOnly":true}`. Each
   entry includes the instruction PC, its physical PRG offset if known,
   the CPU writes with timing, and the maps before and after the instruction.
   For MMC1 serial writes or MMC3 register selection, omit `changesOnly` to
   see writes that leave the page map unchanged. The trace retains 1024
   instructions with matching writes and clears on reset, restore or rewind.
   It tracks CPU writes, so PPU-triggered latch changes alone produce no entry.
3. Disable tracing with `{"enabled":false}`. The default range is $8000–$FFFF.
   Specify `first` and `last` to include lower registers down to $4020.
   These are raw CPU writes and may include RAM. Use `set_breakpoint_range`
   with `{"type":"write","first":32768,"last":32769}` to stop on MMC3
   bank selection or data writes. Use `set_breakpoint` with type `mapper_irq`
   or `mapper_irq_end` for the mapper line's rising or falling edge.
4. Call `translate_mapper_address` with `{"bus":"cpu","address":32768}`
   or `{"bus":"ppu","address":4096}`. The returned `offset` is relative
   to the indicated region. `fileOffset` includes the header and trainer in
   the loaded iNES image and is null for RAM or an unknown layout.
5. For example, if $8000 maps to PRG page 4, use `set_prg_breakpoint`
   with `{"offset":32768}` to stop when that physical byte is about to
   execute in any CPU slot. A different page mapped to $8000 will not stop
   there. Only one physical breakpoint is active at a time. Disable it with
   `{"enabled":false}`.

To find the instruction that switches a bank, call `run_until_bank_change`
with `{"address":32768,"frames":10}`. Watch CPU $8000–$FFFF for PRG or
PPU $0000–$1FFF for CHR. The default budget is 60 frames. The watch expires
when the call returns and works with tracing off. A change returns
`reason: bank_change`, the last executed instruction's `previousPc`, the next
`pc`, and the physical mappings `before` and `after`. A pending PPUDATA
read can change a latch during the following instruction, so `previousPc`
may differ from the instruction that requested the read. A null mapping means
no known physical offset. A switch between CHR ROM and RAM counts even if
the bank number stays the same. Redundant writes and changes that revert
within one instruction do not trigger a stop. Existing hardware breakpoints
can stop execution earlier. Use `reverse_step` with history enabled to
inspect the state before the switch.

With mapper tracing enabled, call `get_mapper_irq_trace` with `{"count":32}`
to see recent IRQ transitions in chronological order. Filter with
`{"asserted":true}` for assertions or `{"asserted":false}` for releases.
Each entry gives the instruction PC, next PC, frame, CPU cycle, scanline
and dot at the end of the step. This records the mapper line even if CPU
interrupts are masked. Changes that cancel within one step are invisible.
The CPU write range does not filter IRQs. The server keeps 1024 transitions
and returns up to 256 per call. Disabling tracing retains both histories.
Clearing the mapper trace or restoring a state clears both.

### Find code or graphics across banks

1. Call `search_cartridge` with `{"region":"prg","pattern":[169,-1,133,1]}`
   to find `LDA #imm` followed by `STA $01`. Each -1 matches one byte. A
   pattern accepts 1–128 entries and needs at least one literal byte. Matches
   can overlap or cross physical bank boundaries. Check the logical mapping
   before interpreting a match as executable code.
2. Read `offsets` relative to the selected region (`prg`, `chr` or `chrRam`).
   Each request checks up to 65,536 starting positions and returns at most
   `count` hits (default 32, maximum 256). Repeat with the same pattern and
   `offset` set to `nextOffset` until it is null, even after an empty page.
3. Call `find_mapped_addresses` with `{"region":"prg","offset":2}`. For a
   mirrored 16 KiB NROM image this returns CPU addresses 32770 and 49154.
   The lookup covers CPU $8000–$FFFF or PPU $0000–$1FFF and requires a
   supported mapper. An empty list means the byte is currently unmapped.
   Use `set_prg_breakpoint` on a PRG hit to catch future execution regardless
   of which bank is currently selected.

### Find static references to a CPU address

Use `find_prg_references` with `{"address":32778,"kind":"call"}` to
locate candidate `JSR $800A` instructions across physical PRG banks, including
unmapped banks. Each entry includes the physical opcode offset, 8 KiB bank,
bytes, disassembly and `opcodeObserved` from the current CDL. Resume with
`offset` set to `nextOffset` until null. Each page examines up to 65,536
candidate offsets and returns up to `count` matches (default 32, maximum 256).

| Kind | Encoded operand |
| --- | --- |
| `call` | JSR target |
| `jump` | Direct JMP target |
| `pointer` | Indirect JMP pointer or zero-page indirect operand |
| `data` | Direct zero-page or absolute operand |
| `indexed` | Zero-page or absolute base before adding X or Y |
| `all` | All of the above (default) |

The scan considers every byte as a possible opcode. It skips immediate values
and relative branches. Data, overlapping instructions and physical bank
boundaries can produce false positives. Use `executedOnly:true` after
collecting or loading CDL to require an observed opcode at that offset.
This does not verify the operand bytes or the bank mapped at the destination.
Use `get_xrefs` during analysis to check observed accesses and calls.

Inspect a bank without mapping it using `read_cartridge` with
`{"region":"prg","offset":32768,"length":32}`. Regions are `prg`, `chr`
and `chrRam`. ROM reads require a matching iNES or NES 2.0 layout.
`disassemble_prg` accepts `{"offset":32768,"address":32768,"count":12}`.
It decodes contiguous physical bytes at the supplied logical address.
Choose the address where the code normally executes for relative branches.
Physical reads bypass cheats and bus hooks. MCP pattern-table inspection
on MMC2 and MMC4 preserves both CHR latches.

## Code Data Logger

CDL records which physical ROM bytes the emulator actually used. Enable it
before advancing. It starts disabled. It supports the same mapper IDs as
[mapper debugging](#mapper-debugging), including bank changes within a frame.
The CPU and PPU observers use the live bus and run during both frame and
instruction stepping. CDL alone does not enable instruction tracing.

| Tool | Example arguments | Result |
|---|---|---|
| `set_cdl` | `{"enabled":true,"clear":true}` | Start fresh. Omit clear to resume or use enabled=false to pause. |
| `run_until_new_code` | `{"frames":60,"first":8192,"last":16383}` | Stop before the first unseen opcode in physical PRG bank 1. |
| `get_cdl_status` | `{}` | Unique byte counts per region and category. |
| `get_cdl_banks` | `{"region":"prg","first":0,"count":16}` | Coverage per 8 KiB PRG or 1 KiB CHR page. |
| `get_cdl_ranges` | `{"kind":"unknown","offset":0,"limit":20}` | Contiguous matches. Pass nextOffset as offset until it is null. |
| `read_cdl` | `{"region":"prg","offset":0,"length":32}` | One mask per physical byte, up to 4096 bytes. |
| `save_cdl` | `{"filename":"level1.gncdl"}` | Save a new coverage file in the ROM folder. |
| `compare_cdl` | `{"filename":"level1.gncdl","change":"added","mask":1}` | Find newly observed opcodes without merging coverage. |
| `load_cdl` | `{"filename":"level1.gncdl"}` | Combine flags with current coverage. Use merge=false to replace. |

Offsets are relative to `prg` (default) or `chr`, excluding headers and trainers.
Only ROM is tracked. CHR RAM, work RAM and I/O have no coverage map.
Instruction fetches from RAM can still produce logged ROM data reads.
Memory inspection, disassembly and dummy CPU cycles do not add coverage.
The map accumulates across reset, state loads and rewind. Loading another
ROM starts a new empty map. Export before switching cartridges.

| Mask | Range kind | Meaning |
|---|---|---|
| 0 | unknown | No use observed during logging |
| 1 | opcode | Instruction start |
| 2 | operand | Instruction operand, including immediate and relative bytes |
| 4 | data | CPU data read |
| 8 | dma | OAM or DMC DMA source |
| 16 | vector | Reset, IRQ/BRK or NMI vector read |
| 32 | pattern | PPU CHR ROM read |

### Stop before new code executes

Enable CDL and run the familiar path first. Restore a state or change the
controller input, then call `run_until_new_code`. The default budget is 60
frames across all PRG banks. Optional `first` and `last` are inclusive
physical byte offsets. Other banks still accumulate coverage.

A `new_code` stop reports the logical PC, `prgOffset`, `bank8k`, the previous
`cdlMask` and `instructionsAdvanced`. Only the opcode bit counts. Data or
operands being executed for the first time qualify. Mirrored addresses
share coverage. RAM execution and pending interrupt or reset sequences
do not qualify. The current PC can match immediately. Inspect the state,
then use `debug_step_into` once to record the opcode before continuing.
Existing breakpoints and the frame limit can stop execution earlier.

### Compare coverage

To isolate code reached by an action, enable logging, run up to the action
and save a baseline with `save_cdl`. Perform the action and call `compare_cdl`
as shown above. Use the resulting physical offsets with `set_prg_breakpoint`.
For newly fetched graphics, use `{"filename":"level1.gncdl","region":"chr","change":"new"}`.

The saved file is the baseline and the current map is the comparison.
`change` accepts `any` (default), `added`, `removed` or `new`. The last one
requires an entirely unseen baseline byte. A byte first executed as code
after being read as data matches `added` with mask 1 and does not match
`new`. Combine mask bits to match any of them. Each range reports the full
before, after, added and removed masks. Resume with `offset` set to
`nextOffset` until null. Pause logging while paging for stable results.

Masks accumulate with bitwise OR. For example, 5 marks an opcode also read
as data. Range filters also accept `code` (opcode or operand), `mixed`
(code plus data, DMA or vector), and `covered` (any flag). Counts overlap.
Use covered divided by bytes to calculate the fraction observed in a region
with nonzero size. Unknown ranges may include unused padding or paths you
have yet to exercise. They do not prove that bytes can be safely overwritten.

To investigate a routine, capture a state just before the action, clear and
enable CDL, perform the action and inspect `opcode` ranges. Pass an opcode
offset to `set_prg_breakpoint`, reload the state and repeat the action.
The physical breakpoint identifies the CPU address for `disassemble_prg`.
Repeat with alternate inputs to explore additional branches.

The GeraNES-specific binary `.gncdl` format begins with an ASCII line containing
`GeraNES-CDL-1`, PRG/CHR CRC32, mapper, submapper, PRG length and tracked CHR
length separated by spaces, followed by LF. Raw mask bytes follow in PRG then
CHR order. Import validates the header, length and allowed flags before merging.

## Instruction analysis

The tools below are optional. Analysis, conditional stops and reverse steps
switch execution to instruction stepping. Disable them for long fast runs.

### Find the instruction that updates a RAM byte

1. Capture internal RAM with `memory_search_capture` and `{"slot":1}`.
   Perform the action and capture again in slot 2. The eight slots (0–7)
   are independent of save states and survive restores within this session.
2. Call `memory_search` with `{"slot":1,"currentSlot":2,"op":"lt"}` to find
   bytes that decreased. Omit currentSlot to use live RAM. After repeating
   the action, use `{"slot":2,"op":"lt","refine":true}` to narrow the previous
   result. A search without refine starts a new candidate set.
3. For a candidate at $002A, restore the initial state, then enable
   `set_analysis` with `{"enabled":true,"clear":true}`. Use `set_condition`
   with `{"field":"ram","address":42,"op":"eq","value":2}` and repeat the input.
   A match returns `reason: condition`. Call `clear_condition` to remove it.
4. Call `get_write_history` with `{"address":42,"count":8}` for recent writers
   in reverse chronological order. Inspect PC, physical PRG offset, decoded
   instruction, bus cycles, old and new bytes. A read-modify-write instruction
   can issue two writes. Mirrored addresses match the same internal RAM byte.
5. Use `trace_value` with `{"address":42}` for the observed chain of RAM
   writers, loads, stores and register transfers. `get_xrefs` with the same
   address lists observed CPU reads, writes and calls targeting it.
   `get_call_graph` aggregates JSR call sites and destinations, with physical
   PRG offsets when available. Interrupts and jumps are outside this graph.
6. Pause collection with `set_analysis` and `{"enabled":false}`. The collected
   evidence stays available. Resuming begins a fresh dependency chain.
   Reset, rewind and state loads clear the analysis history.

Only one simple or compound condition is active at a time. For `set_condition` the fields are ram, a, x, y,
sp and status. Operators are eq, ne, lt, le, gt and ge. An optional pc
requires the specified next instruction address. Conditions are evaluated
after each instruction, so an already matching byte can stop immediately.
For an exact bus write use a write breakpoint instead.

History retains 4096 RAM-writing instructions, 8192 recent instructions for
value tracing and up to 65536 distinct reference entries. Use
`trace_register` with `{"register":"a","limit":32}` to follow the last
recorded writer of a, x, y, sp or carry. Both tracing tools return the
newest instruction first. Dependencies include arithmetic, shifts, transfers,
pointer reads and index registers. These are instruction-level dependencies.
They can include inputs used only for addressing and do not explain branches
or track individual bits. `unknownInput` marks an input without an observed
writer. `truncated` means more dependencies remain beyond the response limit
or retained history.

### Follow a bus access back to its instruction

1. Enable `set_analysis` with `{"enabled":true,"clear":true}` and
   `set_reverse_steps` with `{"capacity":8192}` before advancing.
2. Call `run_until_access` with
   `{"first":16406,"last":16406,"write":true,"value":1,"mask":1}`.
   This stops after a CPU instruction writes a value with bit 0 set to
   controller port $4016. A match returns `reason: bus_access` and the
   recorded instruction, including its ID. The default budget is 60 frames.
   Existing hardware breakpoints take priority.
3. Use `get_bus_history` with the same filters to inspect earlier matches.
   The range is inclusive and uses raw CPU addresses. Omit `write` for both
   directions. The value comparison uses the mask on both sides, default
   255. Results are newest first. Previous values are available for internal
   RAM writes. These tools cover instruction data reads and writes, including
   I/O. They exclude operand fetches, DMA, dummy reads and interrupt sequences
   without an opcode.
4. Use `get_execution_history` with `{"beforeId":120,"count":8}` to see the
   instructions preceding ID 120, newest first. Optional `pc` and `offset`
   filters select a CPU address or physical PRG offset.
5. Call `reverse_to_instruction` with the ID from the hit, for example
   `{"id":120}`. It restores the boundary immediately before that instruction.
   Alternatively `{"pc":32768,"occurrence":2}` finds the second most recent
   boundary at $8000 across all banks, even with analysis disabled. An ID
   requires analysis and reverse recording at the time of execution.
   A missing match leaves state unchanged. A successful reverse clears
   analysis, so copy any evidence you need first.

`get_execution_hotspots` ranks PC and PRG offset pairs by frequency within
the retained 8192 instructions. `get_prg_xrefs` with `{"offset":10}` finds
observed data reads and JSR destinations at physical offset 10 across CPU
aliases. Writes to mapper registers do not identify physical ROM targets.

### Reverse a short sequence

Call `set_reverse_steps` with `{"capacity":8192}`, advance execution and use
`get_reverse_status` to check the available instruction count, checkpoint
count and serialized bytes. The 64 MiB checkpoint budget can reduce the
available history. Set capacity to zero to release it.

Call `reverse_step` with `{"count":1}` to undo one instruction. The server
restores a checkpoint and held controller masks, then replays at most 127
instructions with breakpoints suspended. It checks CPU registers and timing
at each boundary and restores the original state if replay diverges.
A successful reverse discards future history and clears frame rewind,
analysis and traces. Accumulated CDL stays intact. Use frame rewind for
longer periods.

### Inspect graphics and compare memory

- `get_cpu_vectors` resolves NMI, reset and IRQ/BRK vectors in the current
  mapping, with logical targets and physical offsets when available.
- `get_ppu_palettes` returns four background and four sprite palettes in
  NES color indices. Transparent sprite pixels use null.
- `get_pattern_table_image` with `{"table":1,"palette":2}` renders 256 tiles
  as a 128×128 PNG. Tables are 0 or 1. Palettes 0–3 are background and
  4–7 sprite. Pixel zero uses the backdrop color in the preview.
- `get_nametable_image` with `{"table":0}` renders one of four logical
  nametables as a 256×240 PNG. `get_background_tile` with
  `{"table":0,"x":12,"y":5}` resolves the tile, attribute, palette,
  pattern address and physical CHR offset. Coordinates are in tiles.
  These views use the current mapping and standard NES attributes. They
  exclude scroll, sprites, mid-frame changes and mapper-specific per-fetch
  effects. Use `get_screenshot` for the rendered frame.

Call `capture_memory_range` with
`{"area":"ppu","address":8192,"length":960,"slot":0}`. Advance, then use
`compare_memory_range` with `{"slot":0,"limit":32}` to locate changed tiles.
Each entry gives the logical address, old and new values and changed bits
(XOR). Filter with `mask`, or specify `currentSlot` to compare two matching
captures. Pass `nextAddress` as `address` until null. The eight comparison
slots are independent of save states and RAM searches. Areas are `ram`
(2 KiB), `ppu` (16 KiB including mirrors) and `oam` (256 bytes).
Bank changes can change visible PPU bytes without a memory write.

### Labels and assembly listings

`set_prg_symbol` with `{"offset":32768,"name":"UpdateLives"}` labels a
physical PRG byte. Omit name to remove it. `list_prg_symbols` lists the
session's labels. Physical labels take precedence over CPU address labels
in mapped disassembly. Use `export_disassembly` with arguments such as

```json
{"filename":"routine.asm","offset":32768,"address":32768,"length":256}
```

The listing uses the requested logical origin and annotates each line with
the physical offset and CDL mask. Bytes without a complete observed instruction,
including ambiguous overlaps and embedded labels, use `.byte`. The output is
an inspection listing. It may need assembler-specific edits before rebuilding.
Use a fresh filename in the ROM directory.

## Additional workflows

- **CPU**. Use `write_cpu_register` with `{"register":"pc","value":32768}`.
  Register names are lowercase. `get_call_stack` looks for candidate JSR return
  addresses in the hardware stack using the current PRG mapping. Stack data,
  interrupts and mapper bank switches can produce missing or false entries.
- **Graphics and audio**. Inspect `get_ppu_registers`, `get_apu_status` and
  `list_sprites`. `get_sprite_image` takes an OAM index from 0 through 63 and
  returns the current tile image over the universal background color.
  Enable `set_audio_capture` with `{"enabled":true}`, advance, then call
  `get_audio_samples` with `{"duration_ms":250}`. It retains up to two seconds
  of 44.1 kHz mono audio and returns WAV. Toggle capture to clear its buffer.
- **Recording**. Call `start_video_recording` with `{"filename":"run.y4m"}`,
  advance, then call `stop_video_recording`. The silent uncompressed 256×240
  YUV444 stream uses about 11 MiB/s at 60 fps and closes after 1800 frames.
- **Input**. `controller_macro` accepts an ordered array. A tap lasts two frames
  by default. A breakpoint stops the macro. Example arguments follow.

```json
{"commands":[{"action":"press","button":"right","player":1},
             {"action":"wait","frames":30},
             {"action":"tap","button":"a","frames":3},
             {"action":"release","button":"right"}]}
```

For a repeatable two-player sequence, use `masks` to set both pads in one
command. Each mask uses bits 0–7 for A, B, Select, Start, Up, Down, Left and
Right. Both masks are required and stay held after the step. The default
duration for `masks` and `wait` is one frame. Press and release are immediate.
The macro accepts up to 256 commands and 3600 frames in total.

```json
{"commands":[{"action":"masks","p1":129,"p2":0,"frames":12},
             {"action":"masks","p1":0,"p2":0,"frames":2}],
 "sampleRam":[42,43]}
```

The result includes `completed`, the zero-based `commandIndex` of the last
command attempted and `totalFramesAdvanced`. The optional `sampleRam` list
accepts up to 32 internal RAM addresses ($0000–$07FF). Each entry in
`samples` gives the frame, PC and values in request order after a command,
including a command interrupted by a breakpoint. Set `stopOnNewCode` to
true with CDL enabled to stop before an unseen PRG opcode during timed
commands. For repeatable comparisons, restore both the initial save state
and the same CDL baseline, and specify both masks in the first command.

For frame-level changes, combine `sampleRam` with `trackRamChanges:true`.
The result includes `initialValues` and a chronological `changes` list with
frame, command index, PC and values in request order. Only frames whose
values differ from the preceding sample appear. The first 256 changed
frames are retained. `changedFrames` counts all and `changesTruncated`
indicates omissions. `stopOnRamChange:true` enables tracking and stops on
the first changed frame with reason `ram_change`. Changes that revert
within a frame require instruction analysis or a write breakpoint.

- **States**. Ten slots (0 through 9) live in memory. Use `save_state_file`
  and `load_state_file` with a `filename` ending in `.gnstate` for persistence.
  This format includes a checksum. Import only trusted files produced by the
  same build for the same ROM. `set_rewind` with `{"frames":120}` retains
  up to 120 snapshots. `rewind_seek` with `{"frames":30}` goes back 30
  snapshots and discards future history. Set capacity to zero to disable.
- **Symbols and media**. `load_symbols` accepts a `.sym` file with one
  hexadecimal address and label per line, e.g. `8000 Reset`. Use
  `load_media` with `{"filename":"second.nes"}` to start a new session in
  the same folder. This clears slots, symbols, tracing, patches and input.
- **Cheats**. `add_cheat` accepts `{"code":"0001:0C"}`, six or eight NES Game
  Genie letters, or `{"address":1,"value":12,"compare":42}`. The comparison
  is optional. Each override affects CPU reads at one mapped RAM or PRG
  address. Debug memory reads show the underlying byte. Use `remove_cheat`
  with the address. The debugger does not model cartridge hardware conflicts.
- **Speed**. `set_fast_forward_speed` controls the number of frames per
  `debug_continue` call. `toggle_fast_forward` selects 1 or 60 frames.
  Neither changes the CPU clock or throttles the host.

The [Gearsystem tools](https://github.com/drhelius/Gearsystem/blob/master/MCP_README.md)
inspired these workflows. The CPU, PPU, APU and controller tools target NES
hardware. The MCP process runs independently of any GUI instance.

Run `python3 tests/mcp_smoke.py build-linux/GeraNES` from the repository root
to test both transports and measure throughput on a synthetic NROM program.
The suite also compares fresh boots with and without tracing, profiling and
PPU monitoring and analysis at frames 1, 8 and 32 of the included OAM stress,
sprite/DMC DMA, MMC3 scanline timing,
NMI timing and CPU dummy-write PPU memory fixtures.
The HTTP test binds an ephemeral loopback port.
