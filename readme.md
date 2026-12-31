# GeraNES

GeraNES is a cycle-accurate NES emulator built with a strong focus on hardware-faithful timing, edge-case correctness, and real-world game compatibility.

The emulator currently passes the full set of blargg and AccuracyCoin test ROMs used by the project, covering demanding CPU, PPU, APU, DMA, interrupt, sprite, mapper, and stress-test scenarios.

If your goal is accuracy first, GeraNES is designed around that philosophy.

**Highlights**

- Cycle-accurate CPU, PPU, APU, DMA, and mapper timing
- [Headless MCP server](docs/mcp.md) for AI-assisted debugging and reverse engineering
- Full pass rate on the blargg and AccuracyCoin automated test suites
- Strong compatibility with tricky hardware behaviors and commercial games
- Player-friendly features including save states, rewind, speed boost, touch controls, palettes, and stackable shader passes with presets
- Netplay support with room-based multiplayer
- Visual mod loading from ZIP files or folders, with compatibility for supported Mesen-style HD packs built around `hires.txt`
- Supports NES, Famicom, NSF, and Famicom Disk System emulation (BIOS required for FDS)
- NSF player with support for expansion audio
- Loads ROMs from .zip archives and supports .ips, .ups, and .bps patch files with automatic same-name ROM patching
- Flexible input support with keyboard, gamepads, and touch-friendly layouts on supported builds
- Emulates NES/Famicom peripherals beyond standard controllers, including Zapper, Power Pad, mice, multitaps, and more
- Built with cross-platform libraries and CMake for Windows, Linux, macOS, web builds (Emscripten), and Android native builds
- Also available as a libretro core
- Web version available for quick testing and sharing

Try the web version [HERE](https://racionisoft.com/geranes/GeraNES.html?settings=ewogICJuZXRwbGF5IjogewogICAgInNpZ25hbGluZ1VybCI6ICJ3c3M6Ly9zaWduYWwucmFjaW9uaXNvZnQuY29tL3dzLyIKICB9Cn0=)!

## Headless MCP server

Building the desktop `GeraNES` target also builds `GeraNESMcp`. Keep both executables
in the same directory. `GeraNES --mcp` launches the helper, which contains the CPU
and PPU observers. You can also point the client directly at `GeraNESMcp` with
the same arguments, including `--mcp`.

Use an AI assistant to debug a ROM, inspect CPU and PPU state, trace
instructions, search RAM, set breakpoints, send controller input and capture
screenshots. Replay two-player input sequences, track RAM changes by frame
and stop on newly reached code. [Inspect graphics](docs/mcp.md#inspect-graphics-and-compare-memory)
with pattern tables, nametables and palettes. Compare RAM, PPU or OAM captures.
[Mapper tools](docs/mcp.md#mapper-debugging) trace bank switches and IRQ transitions,
stop on PRG or CHR bank changes, translate CPU and PPU addresses,
disassemble unmapped PRG and break on physical ROM offsets.
Physical mapping covers 240 cartridge IDs, including CHR-only support for
mapper 101. The debugger reports legacy placeholder boards as unsupported.
[Search across banks](docs/mcp.md#find-code-or-graphics-across-banks)
with wildcard bytes and resolve physical offsets to all current bus addresses.
[Find static references](docs/mcp.md#find-static-references-to-a-cpu-address)
to CPU addresses and filter by executed opcodes. The [Code/Data Logger](docs/mcp.md#code-data-logger)
tracks executed instructions, operands, data and graphics by physical ROM
offset. [Stop before new code executes](docs/mcp.md#stop-before-new-code-executes)
or compare coverage before and after an action to find newly executed
code or newly fetched graphics. Combine coverage from multiple playthroughs to locate
unexplored banks.

[Instruction analysis](docs/mcp.md#instruction-analysis) shows which instruction
wrote a RAM byte, where its value came from and which routines accessed it.
Trace A, X, Y, the stack pointer and carry through arithmetic and transfers.
[Follow a bus access](docs/mcp.md#follow-a-bus-access-back-to-its-instruction)
to its instruction, inspect frequently executed addresses and rewind to a recorded ID.
[Step backward](docs/mcp.md#reverse-a-short-sequence) up to 8192 instructions
within the checkpoint budget, set conditional breakpoints, compare RAM captures, label
physical PRG offsets and export a CDL-guided assembly listing.

The [advanced debugger](docs/mcp.md#advanced-debugger-workflows) supports
signed 8/16-bit RAM searches, text searches across banks, PPU memory
breakpoints, paginated CPU traces and per-bank profiling.
[Stream traces to disk](docs/mcp.md#stream-a-trace-to-disk) as JSONL or
[inspect APU channels](docs/mcp.md#inspect-the-apu-and-measure-output)
and measure peak, RMS and clipping in captured audio.

[Compare two input paths](docs/mcp.md#compare-two-input-paths) from the
same state to find the first divergent instruction, RAM changes and routines
unique to each path. Set compound breakpoints, trace graphics uploads,
map control flow and locate candidate pointer tables. Save annotations,
labels, bookmarks, breakpoints and coverage in a
[reverse engineering project](docs/mcp.md#save-discoveries).

The desktop executable starts paused and runs as fast as the
host allows during each command. No window or audio device is required.

For Codex, add this entry to `~/.codex/config.toml`. Replace both paths with
absolute paths on your machine, then restart the client.

```toml
[mcp_servers.geranes]
command = "/absolute/path/to/GeraNES"
args = ["--mcp", "/absolute/path/to/game.nes"]
```

For a client using JSON configuration, add the equivalent entry:

```json
{
  "mcpServers": {
    "geranes": {
      "command": "/absolute/path/to/GeraNES",
      "args": ["--mcp", "/absolute/path/to/game.nes"]
    }
  }
}
```

On Windows use the path to `GeraNES.exe`, e.g. `C:/Games/GeraNES.exe`.
The client launches the emulator over stdio. Try asking it to save the
initial state, advance 120 frames, capture a screenshot and show the next
ten instructions at the current PC.

See the [MCP guide](docs/mcp.md) for debugging workflows and transport options.

## Reports

Generated reports are available here:

- [Mapper coverage](https://gracioni.github.io/GeraNES/tools/generated/mapper_coverage.html)
- [Test report](https://gracioni.github.io/GeraNES/tools/generated/geranes_test_report.html)

You can refresh both reports with `tools/update_reports.sh`.
