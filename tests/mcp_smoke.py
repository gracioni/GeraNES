"""End-to-end stdio test. Run with python3 tests/mcp_smoke.py build-linux/GeraNES."""
import base64
import json
import math
import struct
import http.client
import socket
import subprocess
import sys
import tempfile
import zlib
import time
from pathlib import Path


def test_session(process, rom):
    def send(**message):
        print(json.dumps(dict(jsonrpc="2.0", **message)), file=process.stdin, flush=True)

    def request(method, **params):
        send(id=1, method=method, params=params)
        reply = json.loads(process.stdout.readline())
        assert reply["id"] == 1, reply
        return reply["result"]

    exercised = set()

    def tool(tool_name, error=False, **arguments):
        result = request("tools/call", name=tool_name, arguments=arguments)
        assert result.get("isError", False) == error, (tool_name, result)
        if not error:
            exercised.add(tool_name)
            item = result["content"][0]
            if tool_name in ("get_screenshot","get_sprite_image","get_nametable_image","get_pattern_table_image"):
                assert item["type"] == "image" and item["mimeType"] == "image/png"
            return json.loads(item["text"]) if item["type"] == "text" else item

    request("initialize", protocolVersion="2025-06-18", capabilities={},
            clientInfo={"name": "smoke", "version": "1"})
    send(method="notifications/initialized")
    tools = request("tools/list")["tools"]
    print(len(tools), "tools")
    assert request("ping") == {}
    tool("debug_step_frame", error=True, frames=-1)
    tool("debug_step_frame", error=True, frames=2**64-1)
    assert tool("list_memory_areas")["ppu"]["size"] == 16384
    assert len(tool("list_sprites")) == 64
    assert 0x8000 in tool("memory_find", data=[169, 42, 133, 1])
    tool("write_memory", area="oam", address=0, data=[23])
    assert tool("read_memory", area="oam", address=0, length=1) == [23]
    tool("write_memory", area="ppu", address=8192, data=[123])
    assert tool("read_memory", area="ppu", address=8192, length=1) == [123]
    assert tool("get_media_info")["mapper"] == 0
    assert tool("get_ppu_status")["dot"] >= 0
    assert tool("debug_get_status")["pc"] == 0x8000
    tool("add_symbol", address=0x8000, name="reset")
    assert tool("get_disassembly", count=1)[0]["label"] == "reset"
    assert tool("list_symbols") == [[32768, "reset"]]
    tool("remove_symbol", address=32768)
    tool("set_trace_log", enabled=True)
    assert tool("debug_step_into")["a"] == 42
    assert tool("debug_step_into")["pc"] == 0x8004
    assert tool("debug_step_over")["pc"] == 0x8007
    assert tool("read_memory", address=1, length=1) == [43]
    assert len(tool("get_trace_log")) == 5
    tool("set_trace_log", enabled=False)
    tool("set_breakpoint", type="write", address=1)
    assert tool("debug_continue")["hit"]["address"] == 1
    tool("remove_breakpoint", type="write")
    tool("set_breakpoint", type="execute", address=0x8004)
    assert tool("debug_continue")["reason"] == "breakpoint"
    assert tool("list_breakpoints")["execute"] == [0x8004]
    tool("remove_breakpoint", type="execute", address=0x8004)
    tool("add_memory_watch", address=1)
    assert tool("list_memory_watches") == [{"address": 1, "value": 44}]
    tool("remove_memory_watch", address=1)
    tool("memory_search_capture")
    tool("write_memory", address=1, data=[55])
    tool("write_memory", error=True, address=1, data=[33, 256])
    assert tool("memory_search", op="ne") == [{"address": 1, "value": 55, "reference": 44}]
    tool("save_state")
    fast = tool("debug_step_frame", frames=3)
    tool("load_state")
    tool("set_trace_log", enabled=True)
    slow = tool("debug_step_frame", frames=3)
    assert slow == fast, (slow, fast)
    tool("set_trace_log", enabled=False)
    assert base64.b64decode(tool("get_screenshot")["data"], validate=True).startswith(b"\x89PNG")
    tool("set_breakpoint", type="vblank")
    assert tool("debug_continue", frames=2)["reason"] == "event"
    tool("remove_breakpoint", type="vblank")
    tool("set_controller", mask=1)
    tool("set_ppu_trace", enabled=True)
    tool("debug_step_frame", frames=3)
    assert tool("read_memory", address=2, length=1) == [1]
    assert tool("get_ppu_trace", count=1)[0]["address"] == 0x2001
    tool("set_ppu_trace", enabled=False)
    tool("set_controller", mask=0)
    tool("debug_step_frame", frames=3)
    assert tool("read_memory", address=2, length=1) == [0]
    tool("save_state", slot=9)
    start = time.perf_counter()
    run = tool("debug_step_frame", frames=600)
    assert run["framesAdvanced"] == 600
    print(round(600 / (time.perf_counter() - start)), "frames/s")
    tool("load_state", slot=9)
    tool("set_cdl", enabled=True)
    start = time.perf_counter()
    assert tool("debug_step_frame", frames=600) == run
    print(round(600 / (time.perf_counter() - start)), "frames/s with CDL")
    tool("set_cdl", enabled=False)
    tool("debug_reset")
    tool("set_profiler", enabled=True, clear=True)
    assert tool("debug_run_to_cursor", address=0x800A)["reason"] == "target"
    assert tool("get_call_stack")[0]["call"] == 0x8004
    assert tool("debug_step_out")["pc"] == 0x8007
    tool("debug_step_frame")
    assert tool("get_profiler_data")
    tool("set_profiler", enabled=False)

    assert tool("debug_pause")["paused"]
    assert tool("write_cpu_register", register="x", value=123)["x"] == 123
    assert tool("get_cpu_status")["x"] == 123
    assert tool("get_ppu_registers")["spriteHeight"] == 8
    assert "activeMask" in tool("get_apu_status")
    assert tool("get_sprite_image", index=0)["mimeType"] == "image/png"
    for kind in ["memory", "disassembler"]:
        tool(f"add_{kind}_bookmark", address=2, name="pad")
        assert tool(f"list_{kind}_bookmarks") == [[2, "pad"]]
        tool(f"remove_{kind}_bookmark", address=2)
    tool("select_memory_range", address=16, length=2)
    tool("set_memory_selection_value", value=42)
    assert tool("get_memory_selection")["data"] == [42, 42]
    tool("set_breakpoint_range", type="write", first=1, last=2)
    assert tool("debug_continue")["hit"]["address"] in (1, 2)
    tool("remove_breakpoint_range", type="write", first=1, last=2)
    tool("set_breakpoint_range", type="execute", first=32778, last=32779)
    assert tool("debug_continue")["pc"] == 32778
    tool("remove_breakpoint_range", type="execute", first=32778, last=32779)
    tool("toggle_irq_breakpoints", enabled=False)
    tool("add_cheat", address=1, value=12)
    assert tool("list_cheats") == [{"address":1,"value":12,"compare":-1}]
    tool("debug_step_into")
    assert tool("read_memory", address=1, length=1) == [13]
    tool("remove_cheat", address=1)
    assert tool("add_cheat", code="SXIOPO") == [{"address":0x91D9,"value":0xAD,"compare":-1}]
    tool("remove_cheat", address=0x91D9)
    tool("set_ppu_breakpoint", scanline=12, dot=34)
    hit = tool("debug_continue", frames=2)["hit"]
    assert (hit["scanline"],hit["dot"]) == (12,34), hit
    tool("set_ppu_breakpoint", enabled=False)
    tool("controller_button", action="press", button="a")
    assert tool("get_input_state") == [1, 0]
    tool("controller_macro", commands=[{"action":"release","button":"a"},
                                      {"action":"tap","button":"start"}])
    assert tool("get_input_state") == [0, 0]
    tool("toggle_fast_forward", enabled=False)
    assert tool("debug_continue")["framesAdvanced"] == 1
    tool("set_fast_forward_speed", frames=3)
    tool("set_rewind", frames=3)
    frame = tool("debug_continue")["frame"]
    assert tool("get_rewind_status")["available"] == 3
    assert tool("rewind_seek", frames=2)["frame"] == frame-2
    tool("select_save_state_slot", slot=5)
    tool("save_state")
    assert 5 in tool("list_save_state_slots")["occupied"]
    tool("save_state_file", filename="../bad.gnstate", error=True)
    tool("save_state_file", filename="test.gnstate")
    tool("save_state_file", filename="test.gnstate", error=True)
    tool("debug_step_frame")
    assert tool("load_state_file", filename="test.gnstate")["frame"] == frame-2
    rom.with_suffix(".sym").write_text("8000 Reset\n")
    assert tool("load_symbols", filename="test.sym") == 1
    assert tool("lookup_symbol_by_name", name="Reset") == [32768]
    assert tool("lookup_symbol_at_address", address=32768) == "Reset"
    tool("start_video_recording", filename="test.y4m")
    tool("set_audio_capture", enabled=True)
    tool("debug_step_frame", frames=3)
    assert tool("stop_video_recording") == 3
    assert rom.with_suffix(".y4m").read_bytes().startswith(b"YUV4MPEG2")
    wav = base64.b64decode(tool("get_audio_samples")["data"], validate=True)
    assert wav[:4] == b"RIFF" and len(wav)>3000
    assert tool("load_media", filename=rom.name)["frame"] == 0
    assert tool("list_recent_media")[0] == rom.name
    test_investigation(tool, rom)
    test_graphics_history(tool, rom)
    test_stream_and_apu(tool, rom)
    test_debug_depth(tool, rom)
    test_ppu_bus(tool, rom)
    test_observer_roms(tool, rom)
    test_inspection(tool, rom)
    test_macro(tool, rom)
    test_cdl(tool, rom)
    test_analysis(tool, rom)
    test_provenance(tool, rom)
    test_reverse(tool, rom)
    test_mappers(tool, rom)
    advertised = {entry["name"] for entry in tools}
    assert len(advertised) == len(tools)
    assert exercised == advertised, advertised.symmetric_difference(exercised)


def test_investigation(tool, rom):
    # Read A, skip the subroutine when clear, then loop at $8016.
    fixture = rom.with_name("paths.nes")
    data = bytearray(rom.read_bytes())
    code = bytes.fromhex("A9 01 8D 16 40 A9 00 8D 16 40 AD 16 40 29 01 85 02 F0 03 20 1A 80 4C 16 80 EA E6 03 60")
    data[16:16+len(code)] = code
    data[49:57] = bytes.fromhex("00 80 0A 80 16 80 1A 80")
    data[60:65] = bytes.fromhex("D0 FE 6C 10 00")
    fixture.write_bytes(data)
    tool("load_media", filename=fixture.name)
    graph = tool("get_control_flow", offset=0, address=32768, length=len(code))
    edges = {(e["from"],e["to"],e["kind"]) for e in graph["edges"]}
    assert (0x8011,0x8016,"branch") in edges and (0x8013,0x801A,"call") in edges
    assert (0x8016,0x8016,"jump") in edges and not graph["truncated"]
    assert 0x8019 not in [n["address"] for n in graph["nodes"]]
    loop = tool("get_control_flow", offset=44, address=0xFFFB, length=5)
    assert loop["edges"][0]["to"] == 0xFFFB and loop["edges"][-1]["to"] is None
    assert tool("get_control_flow", offset=0, address=32768, length=1)["partial"] == [32768]
    assert tool("get_control_flow", offset=0, address=32768, length=15, limit=2)["truncated"]
    tool("get_control_flow", offset=0, address=65535, length=2, error=True)
    table, = tool("find_pointer_tables", offset=32, length=10, first=32768, last=32800)["entries"]
    assert table == {"offset":33, "count":4, "targets":[32768,32778,32790,32794]}, table
    assert not tool("find_pointer_tables", offset=128, length=128)["entries"]
    tool("set_cdl", enabled=True)
    tool("set_analysis", enabled=True)
    tool("set_reverse_steps", capacity=128)
    tool("save_state_file", filename="before-diff.gnstate")
    identical = tool("compare_input_paths", left=1, right=1, frames=2)
    assert all(identical[k] is None for k in ("firstCpu","firstRam","firstFlow"))
    assert not any(identical[k]["count"] for k in ("ram","oam","ppu"))
    diff = tool("compare_input_paths", left=0, right=1, frames=2)
    assert diff["firstCpu"]["step"] == 5 and diff["firstCpu"]["left"]["pc"] == 0x800A, diff
    assert diff["firstRam"]["step"] == 7 and diff["firstRam"]["address"] == 2
    assert diff["firstFlow"]["step"] == 9 and diff["firstFlow"]["right"]["pc"] == 0x8013
    assert diff["right"]["uniqueCalls"] == [{"pc":0x801A,"offset":26}]
    assert diff["right"]["uniqueOpcodes"] == [19,26,28]
    assert {row["address"] for row in diff["ram"]["entries"]} >= {2,3}
    assert not tool("get_execution_history") and not tool("get_reverse_status")["available"]
    assert not tool("get_cdl_status")["prg"]["covered"]
    tool("save_state_file", filename="after-diff.gnstate")
    assert rom.with_name("before-diff.gnstate").read_bytes() == rom.with_name("after-diff.gnstate").read_bytes()

    tool("set_controller", mask=1)
    clauses = [{"field":"pc","value":0x8016},{"field":"ram","address":2,"value":1,"mask":1}]
    tool("set_compound_condition", clauses=clauses, every=3)
    tool("set_compound_condition", clauses=[{"field":"ram","value":0}], error=True)
    tool("debug_step_into", count=11)
    assert tool("list_breakpoints")["matches"] == 1
    assert tool("debug_step_into")["reason"] == "limit"
    assert tool("debug_step_into")["reason"] == "condition"
    tool("set_compound_condition", clauses=[{"field":"a","value":255},{"field":"offset","value":22}], mode="any")
    assert tool("debug_step_into")["reason"] == "condition"
    tool("add_symbol", address=32768, name="Boot")
    tool("set_prg_symbol", offset=26, name="Jump")
    tool("set_annotation", kind="function", offset=26, length=3, text="Jump")
    tool("set_annotation", kind="comment", offset=26, text="A pressed")
    tool("set_annotation", kind="table", offset=33, length=8, text="Targets")
    tool("add_memory_bookmark", address=2, name="Button")
    tool("add_memory_watch", address=2)
    tool("set_breakpoint_range", type="write", first=1,last=4)
    tool("set_breakpoint", type="execute", address=0x801A)
    tool("set_ppu_access_breakpoint", enabled=True, first=3,last=4)
    tool("set_prg_breakpoint", offset=26)
    stops = tool("list_breakpoints")
    coverage = tool("get_cdl_status")["prg"]
    count = tool("save_project", filename="paths.gnproject")
    tool("save_project", filename="paths.gnproject", error=True)
    tool("load_media", filename=fixture.name)
    original = tool("debug_get_status")
    assert tool("load_project", filename="paths.gnproject") == count
    assert tool("debug_get_status") == original
    assert tool("list_breakpoints") == stops
    assert tool("get_cdl_status")["prg"] == coverage
    assert tool("list_prg_symbols") == [[26,"Jump"]]
    assert tool("list_symbols") == [[32768,"Boot"]]
    assert tool("list_annotations", kind="table")[0]["offset"] == 33
    assert len(tool("list_annotations")) == 3
    assert tool("list_memory_bookmarks") == [[2,"Button"]]
    assert tool("list_memory_watches")[0]["address"] == 2
    corrupt = bytearray(rom.with_name("paths.gnproject").read_bytes())
    corrupt[-5] ^= 1
    rom.with_name("bad.gnproject").write_bytes(corrupt)
    tool("load_project", filename="bad.gnproject", error=True)
    assert tool("list_breakpoints") == stops
    # Even a valid checksum cannot authorize a project to invoke execution tools.
    raw = rom.with_name("paths.gnproject").read_bytes()
    header, payload = raw[:-4].split(b"\n",1)
    obj = json.loads(header)
    obj["records"].append({"kind":"debug_step_frame","args":{"frames":1}})
    altered = json.dumps(obj).encode()+b"\n"+payload
    rom.with_name("unsafe.gnproject").write_bytes(altered+struct.pack("<I",zlib.crc32(altered)))
    tool("load_project", filename="unsafe.gnproject", error=True)
    assert tool("debug_get_status") == original and tool("list_breakpoints") == stops
    tool("load_media", filename=rom.name)
    tool("load_project", filename="paths.gnproject", error=True)
    assert not tool("list_annotations")
    print("Control flow, tables, differential execution, compound stops and project checks OK")


def test_graphics_history(tool, rom):
    def run(code, count):
        tool("write_memory", address=512, data=list(bytes.fromhex(code)))
        tool("write_cpu_register", register="pc", value=512)
        tool("debug_step_into", count=count)
    tool("set_analysis", enabled=True)
    tool("set_ppu_access_breakpoint", enabled=True, stop=False, write=True)
    run("A9 20 8D 06 20 A9 02 8D 06 20 AD 01 80 8D 07 20", 6)
    history = tool("trace_graphics", address=0x2002)
    assert history["writer"]["value"] == 42 and history["writer"]["pc"] == 525, history
    assert history["dependencies"]["instructions"][1]["accesses"][0]["prgOffset"] == 1
    assert tool("get_ppu_access_history")[-1]["address"] == 0x2002
    assert tool("trace_graphics", address=16)["mapping"]["region"] == "chr"
    tool("set_ppu_access_breakpoint", enabled=False)
    run("A9 00 8D 03 20 A9 21 8D 04 20", 4)
    assert tool("trace_graphics", area="oam", address=0)["writer"]["value"] == 33
    run("A9 00 8D 03 20 A9 2A 8D 00 03 A9 03 8D 14 40 EA EA", 8)
    sprite = tool("trace_graphics", area="oam", address=0)
    assert sprite["writer"]["dmaAddress"] == 0x300 and sprite["writer"]["value"] == 42, sprite
    assert sprite["dependencies"]["instructions"][0]["pc"] == 519
    tool("set_analysis", enabled=False)
    assert tool("trace_graphics", address=0x2002) == history
    tool("load_media", filename=rom.name)
    # Track a physical CHR RAM upload and invalidate provenance on restore.
    image = bytearray(rom.read_bytes()[:-8192])
    image[5] = 0
    ram = rom.with_name("graphics-ram.nes")
    ram.write_bytes(image)
    tool("load_media", filename=ram.name)
    tool("set_analysis", enabled=True)
    run("A9 00 8D 06 20 A9 10 8D 06 20 A9 81 8D 07 20", 6)
    tile = tool("trace_graphics", address=16)
    assert tile["mapping"]["region"] == "chrRam" and tile["writer"]["value"] == 129, tile
    assert tool("read_memory", area="ppu", address=16, length=1) == [129]
    tool("save_state")
    tool("load_state")
    assert tool("trace_graphics", address=16)["writer"] is None
    tool("load_media", filename=rom.name)
    print("PPU and OAM write provenance OK")


def test_stream_and_apu(tool, rom):
    tool("start_trace_file", filename="stream.jsonl", error=True)
    tool("set_trace_log", enabled=True, capacity=2)
    tool("start_trace_file", filename="../bad.jsonl", error=True)
    tool("start_trace_file", filename="stream.jsonl")
    tool("start_trace_file", filename="other.jsonl", error=True)
    tool("debug_step_into", count=5)
    path = rom.with_name("stream.jsonl")
    rows = [json.loads(line) for line in path.read_text().splitlines()]
    assert [row["pc"] for row in rows] == [0x8000,0x8002,0x8004,0x800A,0x800C]
    assert tool("get_trace_log") == rows[-2:]
    tool("set_trace_log", enabled=True, first=0x8007, last=0x8007, clear=True)
    tool("debug_step_into", count=3)
    status = tool("stop_trace_file")
    assert status["rows"] == 6 and status["bytes"] == path.stat().st_size
    assert status["state"] == "stopped" and tool("get_trace_status")["enabled"]
    assert json.loads(path.read_text().splitlines()[-1])["pc"] == 0x8007
    tool("start_trace_file", filename="stream.jsonl", error=True)
    tool("set_trace_log", enabled=True)
    tool("start_trace_file", filename="bounded.jsonl", maxBytes=300)
    tool("debug_step_into", count=4)
    status = tool("get_trace_status")["file"]
    assert status["state"] == "limit" and status["rows"] == 1, status
    bounded = rom.with_name("bounded.jsonl").read_bytes()
    assert len(bounded) == status["bytes"] <= 300 and json.loads(bounded)["sequence"] == 7
    tool("start_trace_file", filename="close.jsonl")
    tool("set_trace_log", enabled=False)
    assert tool("get_trace_status")["file"]["state"] == "stopped"
    tool("load_media", filename=rom.name)

    # Configure all five channels via actual CPU writes, leaving the DMC idle.
    writes = [(0x4017,0),(0x4015,15),(0x4000,0x9F),(0x4002,0x34),(0x4003,1),
              (0x4004,0x5A),(0x4006,0x80),(0x4007,0),
              (0x4008,0xA5),(0x400A,0x45),(0x400B,2),
              (0x400C,0x19),(0x400E,0x83),(0x400F,0),
              (0x4010,0xCF),(0x4011,42),(0x4012,3),(0x4013,5)]
    code = []
    for addr, value in writes:
        code.extend([0xA9,value,0x8D,addr&255,addr>>8])
    loop = 512+len(code)
    tool("write_memory", address=512, data=code+[0x4C,loop&255,loop>>8])
    tool("write_cpu_register", register="pc", value=512)
    tool("set_audio_capture", enabled=True)
    tool("debug_step_into", count=2*len(writes)+1)
    apu = tool("get_apu_status")["hardware"]
    assert apu["pulse1"]["period"] == 0x134 and apu["pulse1"]["duty"] == 2, apu
    assert apu["pulse2"]["period"] == 0x80 and apu["pulse2"]["duty"] == 1
    assert apu["triangle"]["linearLoad"] == 37 and apu["triangle"]["period"] == 0x245
    assert apu["noise"]["shortMode"] and apu["noise"]["period"] == 32
    dmc = apu["dmc"]
    assert dmc["sampleAddress"] == 0xC0C0 and dmc["sampleLength"] == 81
    assert dmc["dac"] == 42 and dmc["loop"] and dmc["irqEnabled"] and dmc["period"] == 54
    tool("debug_step_frame", frames=4)
    tool("save_state_file", filename="before-apu.gnstate")
    live = tool("get_apu_status")
    assert live["hardware"]["sequencer"]["irq"] and live["irq"], live
    assert live == tool("get_apu_status")
    stats = tool("get_audio_stats")
    assert stats == tool("get_audio_stats")
    wav = base64.b64decode(tool("get_audio_samples")["data"])
    samples = [s[0] for s in struct.iter_unpack("<h", wav[44:])]
    assert len(samples) == stats["samples"] and stats["peak"] == max(map(abs,samples)) > 0
    assert stats["clipped"] == sum(s in (-32768,32767) for s in samples)
    assert math.isclose(stats["rms"], math.sqrt(sum(s*s for s in samples)/len(samples)))
    tool("save_state_file", filename="after-apu.gnstate")
    assert rom.with_name("before-apu.gnstate").read_bytes() == rom.with_name("after-apu.gnstate").read_bytes()
    cursor = stats["lastSample"]
    assert tool("get_audio_stats", afterSample=cursor)["samples"] == 0
    tool("get_audio_stats", afterSample=cursor+1, error=True)
    tool("get_audio_stats", afterSample=cursor, duration_ms=1, error=True)
    tool("debug_step_frame", frames=1)
    delta = tool("get_audio_stats", afterSample=cursor)
    assert delta["samples"] == delta["lastSample"]-cursor > 0 and not delta["truncated"]
    tool("debug_step_frame", frames=130)
    full = tool("get_audio_stats", afterSample=cursor)
    assert full["truncated"] and full["samples"] == 88200
    tool("set_audio_capture", enabled=False)
    assert tool("get_audio_stats")["generation"] > full["generation"]
    tool("load_media", filename=rom.name)
    print("Streaming trace, APU and PCM statistics OK")


def test_debug_depth(tool, rom):
    # Signed comparisons, overlapping little-endian words, and the last legal start.
    tool("write_memory", address=2043, data=[0xFE,0xFF,0,0,0x80])
    tool("memory_search_capture", slot=4)
    def addresses(**args):
        return {r["address"]:r["value"] for r in tool("memory_search", **args)}
    assert addresses(op="le", value=-2, signed=True, bits=16)[2043] == -2
    assert addresses(op="ge", value=32768, bits=16, refine=True)[2046] == 32768
    assert addresses(op="eq", signed=True, value=-1)[2044] == -1
    tool("write_memory", address=2046, data=[1,0x80])
    assert addresses(op="gt", bits=16, slot=4) == {2045:256,2046:32769}
    assert addresses(op="eq", bits=16, currentSlot=4, referenceAddress=2046)[2046] == 32768
    for args in (dict(bits=16,referenceAddress=2047),dict(bits=12,value=1),dict(value=-1),
                 dict(signed=True,value=128),dict(signed=True,bits=16,value=32768)):
        tool("memory_search", op="eq", error=True, **args)
    tool("write_memory", address=0x500, data=list(b"AbAbA"))
    assert tool("memory_find", text="aba", caseSensitive=False)[:2] == [0x500,0x502]
    assert not tool("memory_find", text="aba")
    tool("memory_find", text="", error=True)
    tool("memory_find", text="Ab", data=[1], error=True)
    tool("load_media", filename=rom.name)

    # LDA immediate (2), STA zp (3), JSR (6), INC zp (5), RTS (6).
    tool("set_prg_symbol", offset=10, name="Increment")
    tool("set_profiler", enabled=True, clear=True)
    tool("set_trace_log", enabled=True, capacity=3, clear=True)
    tool("debug_step_into", count=5)
    profile = tool("get_profiler_data", summary=True)
    assert profile["totalCycles"] == 22 and profile["functionCount"] == 2, profile
    sub, root = tool("get_profiler_data", sort="max")
    assert sub["symbol"] == "Increment" and sub["prgOffset"] == 10
    assert sub["min"] == sub["max"] == sub["average"] == sub["exclusive"] == 11
    assert sub["exclusivePercent"] == 50 and root["inclusive"] == 22 and root["min"] is None
    assert tool("get_profiler_data", sort="inclusive", count=1) == [root]
    tool("set_profiler", enabled=False)
    assert tool("get_profiler_data", summary=True)["collecting"] is False
    status = tool("get_trace_status")
    assert (status["oldest"], status["newest"], status["retained"]) == (3,5,3), status
    page = tool("get_trace_log", after=0, count=2)
    assert [r["pc"] for r in page] == [0x8004,0x800A]
    assert [r["sequence"] for r in tool("get_trace_log", after=4)] == [5]
    assert tool("export_trace", filename="test.jsonl") == 3
    rows = [json.loads(line) for line in rom.with_name("test.jsonl").read_text().splitlines()]
    assert rows == tool("get_trace_log")
    tool("export_trace", filename="test.jsonl", error=True)
    tool("set_trace_log", enabled=True, clear=True, first=0x8007, last=0x8007, bank8k=0)
    tool("debug_step_into", count=3)
    row, = tool("get_trace_log")
    assert row["sequence"] == 6 and row["prgOffset"] == 7
    tool("set_trace_log", enabled=False)
    tool("load_media", filename=rom.name)

    # Two distinct routines at $8010 on UxROM. Each executes from the selected bank.
    path = rom.with_name("bank-profile.nes")
    prg = bytearray([0xEA]*65536)
    prg[:4] = b"ABCx"
    prg[0x4000:0x4004] = b"aBcx"
    assert len(prg) == 65536
    prg[0x10] = 0x60
    prg[0x4010:0x4012] = bytes([0xEA,0x60])
    path.write_bytes(b"NES\x1a" + bytes([4,0,32]) + bytes(9) + prg)
    tool("load_media", filename=path.name)
    assert tool("memory_find", area="prg", text="abcX", caseSensitive=False) == [0,0x4000]
    assert tool("memory_find", area="prg", text="ABCx") == [0]
    tool("write_memory", address=512, data=list(bytes.fromhex("20 10 80 A9 01 8D 00 80 20 10 80")))
    tool("write_cpu_register", register="pc", value=512)
    tool("set_profiler", enabled=True)
    tool("debug_step_into", count=7)
    first, = tool("get_profiler_data", bank8k=0)
    second, = tool("get_profiler_data", bank8k=2)
    assert first["address"] == second["address"] == 0x8010
    assert (first["max"],second["max"]) == (6,8), (first,second)
    tool("load_media", filename=rom.name)
    print("Search, trace and profiler checks OK")


def test_ppu_bus(tool, rom):
    def install(code):
        tool("write_memory", address=512, data=list(bytes.fromhex(code)))
        tool("write_cpu_register", register="pc", value=512)
    for address in [0x2002,0x3F05]:
        install(f"A9 {address>>8:02X} 8D 06 20 A9 {address&255:02X} 8D 06 20 A9 23 8D 07 20 EA")
        tool("set_ppu_access_breakpoint", enabled=True, clear=True, first=address, last=address,
             write=True, value=3, mask=15)
        assert tool("list_breakpoints")["ppuAccess"]["first"] == address
        result = tool("debug_step_into", count=7)
        assert result["reason"] == "ppu_access", result
        hit = result["ppuAccess"]
        assert hit["value"] == 0x23 and hit["pc"] == 524 and hit["address"] == address, hit
        assert tool("get_ppu_access_history") == [hit]
        assert tool("read_memory", area="ppu", address=address, length=1) == [0x23]
    tool("set_ppu_access_breakpoint", enabled=True, first=4, last=3, error=True)
    tool("set_ppu_access_breakpoint", enabled=True, clear=True, first=0, last=0, write=False)
    tool("get_pattern_table_image")
    tool("read_memory", area="ppu", address=0, length=16)
    assert not tool("get_ppu_access_history")
    install("A9 00 8D 06 20 8D 06 20 AD 07 20 EA EA")
    hit = tool("debug_step_into", count=6)
    assert hit["reason"] == "ppu_access" and hit["ppuAccess"]["address"] == 0, hit
    tool("load_media", filename=rom.name)
    # Compare a rendering-enabled loop with and without observers.
    install("A9 1E 8D 01 20 4C 05 02")
    tool("save_state")
    def run():
        return (tool("debug_step_frame", frames=3), tool("get_screenshot")["data"],
                tool("read_memory", address=0, length=2048), tool("get_mapper_status"))
    baseline = run()
    tool("load_state")
    tool("set_ppu_access_breakpoint", enabled=True, clear=True, stop=False, write=False)
    tool("set_profiler", enabled=True)
    tool("set_trace_log", enabled=True, capacity=10000)
    assert run() == baseline
    assert len(tool("get_ppu_access_history", count=4096)) == 4096
    assert tool("get_profiler_data", summary=True)["frames"] == 3
    assert tool("get_trace_status")["retained"] == 10000
    tool("set_ppu_access_breakpoint", enabled=False)
    assert tool("list_breakpoints")["ppuAccess"] is None
    tool("load_media", filename=rom.name)
    print("PPU transfers and observer equivalence OK")


def test_observer_roms(tool, rom):
    # Run the same ROM from clean boot twice to isolate debugger effects from
    # restoration. Keep fixtures and any generated files in the temp directory.
    for name in ("oam_stress/oam_stress.nes",
                 "sprdma_and_dmc_dma/sprdma_and_dmc_dma.nes",
                 "mmc3_irq_tests/4.Scanline_timing.nes",
                 "ppu_vbl_nmi/rom_singles/05-nmi_timing.nes",
                 "cpu_dummy_writes/cpu_dummy_writes_ppumem.nes"):
        fixture = Path(__file__).resolve().parent / "roms" / name
        path = rom.with_name(fixture.name)
        path.write_bytes(fixture.read_bytes())

        def run(monitored):
            tool("load_media", filename=path.name)
            if monitored:
                tool("set_analysis", enabled=True)
                tool("set_ppu_access_breakpoint", enabled=True, stop=False)
                tool("set_profiler", enabled=True)
                tool("set_trace_log", enabled=True, capacity=4096)
            snapshots = []
            for frames in (1, 7, 24):
                state = tool("debug_step_frame", frames=frames)
                assert state["framesAdvanced"] == frames, (name, state)
                snapshots.append(dict(cpu=state, ppu=tool("get_ppu_status"),
                                      registers=tool("get_ppu_registers"), mapper=tool("get_mapper_status"),
                                      ram=tool("read_memory", address=0, length=2048),
                                      oam=tool("read_memory", area="oam", address=0, length=256),
                                      nametables=tool("read_memory", area="ppu", address=8192, length=4096),
                                      palette=tool("get_ppu_palettes"), image=tool("get_screenshot")["data"]))
            if monitored:
                assert tool("get_trace_status")["retained"] == 4096
                profile = tool("get_profiler_data", summary=True, count=1024)
                assert not profile["truncated"] and profile["frames"] == 32
                assert sum(row["exclusive"] for row in profile["entries"]) == profile["totalCycles"]
            return snapshots

        baseline = run(False)
        monitored = run(True)
        for expected, actual in zip(baseline, monitored):
            for key in expected:
                assert expected[key] == actual[key], (name, key, expected["cpu"]["frame"])
        before = tool("debug_get_status")
        comparison = tool("compare_input_paths", left=0, right=0, frames=2)
        assert all(comparison[key] is None for key in ("firstCpu","firstFlow","firstRam")), name
        assert tool("debug_get_status") == before
        print(f"{name}: identical at frames 1, 8, 32 and equal-input paths")
    tool("load_media", filename=rom.name)


def test_inspection(tool, rom):
    start = tool("debug_get_status")
    vectors = tool("get_cpu_vectors")
    assert vectors["reset"] == dict(address=0xFFFC, prgOffset=16380, target=0x8000, targetPrgOffset=0)
    assert vectors["irq"]["target"] == vectors["nmi"]["target"] == 0x8000
    tool("compare_memory_range", error=True)
    tool("capture_memory_range", area="ppu", address=16383, length=2, error=True)
    tool("write_memory", area="ppu", address=0x2000, data=[0,0,0])
    assert tool("capture_memory_range", area="ppu", address=0x2000, length=3) == 3
    tool("write_memory", area="ppu", address=0x2000, data=[3,0,4])
    tool("capture_memory_range", area="ppu", address=0x2000, length=3, slot=1)
    delta = tool("compare_memory_range", limit=1)
    assert delta["changes"] == [dict(address=0x2000, before=0, after=3, xor=3)]
    assert tool("compare_memory_range", address=delta["nextAddress"])["changes"][0]["address"] == 0x2002
    tool("write_memory", area="ppu", address=0x2002, data=[0])
    assert tool("compare_memory_range", mask=4)["changes"] == []
    assert tool("compare_memory_range", currentSlot=1, mask=4)["changes"][0]["after"] == 4
    for area in ["ram","oam"]:
        tool("capture_memory_range", slot=2, area=area)
        assert tool("compare_memory_range", slot=2)["changes"] == []
        tool("compare_memory_range", currentSlot=2, error=True)
    tool("write_memory", area="ppu", address=0x23C0, data=[0xE4])
    for y in (0,2):
        for x in (0,2):
            tile = tool("get_background_tile", x=x, y=y)
            assert tile["palette"] == y+x//2 and tile["attributeAddress"] == 0x23C0, tile
    tile = tool("get_background_tile", x=0, y=0)
    assert tile["tile"] == 3 and tile["offset"] == 48 and tile["region"] == "chr"
    tool("write_memory", area="ppu", address=0x3F00, data=[15,1,2,3])
    palettes = tool("get_ppu_palettes")
    assert palettes["background"][0] == [15,1,2,3]
    assert palettes["sprites"][0][0] is None
    for name, w, h in [("get_nametable_image",256,240),("get_pattern_table_image",128,128)]:
        png = base64.b64decode(tool(name)["data"])
        assert png[16:24] == w.to_bytes(4,"big") + h.to_bytes(4,"big")
    assert tool("debug_get_status") == start
    tool("load_media", filename=rom.name)
    print("Inspection checks OK")


def test_macro(tool, rom):
    tool("save_state")
    start = tool("debug_get_status")
    press = {"action":"masks", "p1":1, "p2":128, "frames":2}
    release = {"action":"masks", "p1":0, "p2":0, "frames":2}
    for invalid in ({"action":"masks", "p1":0}, {"action":"tap"},
                    {"action":"wait", "frames":3600}, {"action":"masks", "p1":256, "p2":0}):
        tool("controller_macro", commands=[press, invalid], error=True)
    tool("controller_macro", commands=[press], stopOnNewCode=True, error=True)
    assert tool("debug_get_status") == start
    commands = [press, release, press]
    result = tool("controller_macro", commands=commands, sampleRam=[2,1])
    assert result["completed"] and result["commandIndex"] == 2
    assert result["totalFramesAdvanced"] == 6 and result["pads"] == [1,128]
    assert [s["values"][0] for s in result["samples"]] == [1,0,1], result
    tool("load_state")
    assert tool("controller_macro", commands=commands, sampleRam=[2,1]) == result
    tool("load_state")
    tool("controller_macro", commands=commands, trackRamChanges=True, error=True)
    tracked = tool("controller_macro", commands=commands, sampleRam=[2,1], trackRamChanges=True)
    assert tracked["samples"] == result["samples"]
    assert not tracked["changesTruncated"] and len(tracked["changes"]) == tracked["changedFrames"]
    assert [c["commandIndex"] for c in tracked["changes"]] == [0,0,1,1,2,2], tracked
    tool("load_state")
    interrupted = tool("controller_macro", commands=commands, sampleRam=[2,1], stopOnRamChange=True)
    assert interrupted["reason"] == "ram_change" and not interrupted["completed"]
    assert interrupted["changes"] == tracked["changes"][:1]
    tool("load_state")
    long_run = tool("controller_macro", commands=[{"action":"wait","frames":270}],
                    trackRamChanges=True, sampleRam=[1])
    assert long_run["changedFrames"] > 256 and long_run["changesTruncated"]
    assert len(long_run["changes"]) == 256
    tool("load_state")
    tool("set_breakpoint", type="execute", address=0x800A)
    stopped = tool("controller_macro", commands=[{"action":"press","button":"a"}, press, release],
                   sampleRam=[1])
    assert not stopped["completed"] and stopped["reason"] == "breakpoint", stopped
    assert stopped["commandIndex"] == 1 and len(stopped["samples"]) == 2
    assert stopped["pads"] == [1,128] and stopped["totalFramesAdvanced"] == 0
    tool("remove_breakpoint", type="execute", address=0x800A)
    tool("load_state")
    tool("set_cdl", enabled=True)
    tool("debug_step_into", count=2)
    tool("load_state")
    novel = tool("controller_macro", commands=commands, stopOnNewCode=True, sampleRam=[1])
    assert not novel["completed"] and novel["reason"] == "new_code", novel
    assert novel["commandIndex"] == 0 and novel["prgOffset"] == 4
    assert novel["samples"][0]["values"] == [42]
    tool("load_media", filename=rom.name)
    print("Controller macro checks OK")


def test_cdl(tool, rom):
    tool("run_until_new_code", error=True)
    tool("save_state")
    tool("set_cdl", enabled=True)
    tool("read_memory", address=32768, length=32)
    tool("get_disassembly")
    tool("read_memory", area="ppu", address=0, length=32)
    before = tool("get_cdl_status")
    assert before["prg"]["covered"] == before["chr"]["covered"] == 0
    tool("run_until_new_code", first=8, last=7, error=True)
    tool("run_until_new_code", last=16384, error=True)
    start = tool("run_until_new_code")
    assert start["reason"] == "new_code" and start["instructionsAdvanced"] == 0, start
    assert start["prgOffset"] == start["bank8k"] == start["cdlMask"] == 0
    assert tool("get_cdl_status") == before
    target = tool("run_until_new_code", first=10, last=10, frames=1)
    assert target["pc"] == 0x800A and target["instructionsAdvanced"] == 3, target
    assert tool("read_cdl", offset=10, length=1) == [0]
    tool("debug_step_into", count=2)
    # LDA immediate, STA zp, JSR, skipped JMP, INC zp and RTS.
    assert tool("read_cdl", offset=0, length=13) == [1,2,1,2,1,2,2,0,0,0,1,2,1]
    calls = tool("find_prg_references", address=0x800A, kind="call", executedOnly=True)
    assert calls["nextOffset"] is None
    call, = calls["entries"]
    assert call["offset"] == 4 and call["opcodeObserved"] and call["bytes"] == "20 0A 80"
    assert tool("find_prg_references", address=0x800D, executedOnly=True)["entries"] == []
    jump, = tool("find_prg_references", address=0x800D, kind="jump")["entries"]
    assert jump["offset"] == 7 and not jump["opcodeObserved"]
    data = tool("find_prg_references", address=1, executedOnly=True, count=1)
    assert data["entries"][0]["offset"] == 2 and data["nextOffset"] == 3
    rest = tool("find_prg_references", address=1, executedOnly=True, offset=data["nextOffset"])
    assert [row["offset"] for row in rest["entries"]] == [10]
    assert tool("find_prg_references", address=42, executedOnly=True)["entries"] == []
    pages = tool("get_cdl_banks")
    assert pages[0]["opcode"] == 5 and pages[1]["unknown"] == 8192
    result = tool("get_cdl_ranges", kind="code", limit=1)
    assert result == {"ranges":[{"offset":0, "length":7}], "nextOffset":7}
    assert tool("get_cdl_ranges", kind="unknown", offset=7)["ranges"][0]["length"] == 3
    # Replay the covered prefix through the mirror. Stop at the first new PC.
    tool("load_state")
    tool("write_cpu_register", register="pc", value=0xC000)
    novel = tool("run_until_new_code", frames=1)
    assert novel["pc"] == 0xC007 and novel["prgOffset"] == 7, novel
    assert novel["instructionsAdvanced"] == 5
    tool("save_cdl", filename="first.gncdl")

    def compare(**options):
        return tool("compare_cdl", filename="first.gncdl", **options)

    assert compare() == {"ranges": [], "nextOffset": None}
    compare(mask=32, error=True)
    compare(region="chr", mask=1, error=True)
    compare(offset=16385, error=True)
    tool("set_cdl", enabled=True, clear=True)

    def run_ram(code, count):
        tool("write_memory", address=512, data=list(bytes.fromhex(code)))
        tool("write_cpu_register", register="pc", value=512)
        tool("debug_step_into", count=count)

    # LDA from the mirror of PRG offset zero. The same byte now has two uses.
    run_ram("AD 00 C0", 1)
    assert tool("read_cdl", offset=0, length=2) == [4,0]
    tool("write_cpu_register", register="pc", value=0x8000)
    data_hit = tool("run_until_new_code")
    assert data_hit["reason"] == "new_code" and data_hit["cdlMask"] == 4
    # Offset zero changed from opcode to data. It is not a newly seen byte.
    assert compare(change="new")["ranges"] == []
    assert compare(change="added")["ranges"] == [
        {"offset":0, "length":1, "before":1, "after":4, "added":4, "removed":1}]
    removed = compare(change="removed", mask=1, limit=1)
    assert removed["nextOffset"] == 1 and removed["ranges"][0]["offset"] == 0
    more = compare(change="removed", mask=1, offset=removed["nextOffset"])
    assert [r["offset"] for r in more["ranges"]] == [2,4,10,12]
    assert tool("read_cdl", offset=0, length=2) == [4,0]
    assert tool("load_cdl", filename="first.gncdl")["prg"]["mixed"] == 1
    assert compare(change="added", mask=4)["ranges"][0]["after"] == 5
    assert compare(change="removed")["ranges"] == []
    assert tool("read_cdl", offset=0, length=2) == [5,2]
    assert tool("load_cdl", filename="first.gncdl", merge=False)["prg"]["mixed"] == 0
    # DMA from $8100 and a PPUDATA read at $0000.
    run_ram("A9 81 8D 14 40 EA A9 00 8D 06 20 8D 06 20 AD 07 20 EA", 8)
    assert tool("read_cdl", offset=256, length=256) == [8]*256
    assert tool("read_cdl", region="chr", offset=0, length=1) == [32]
    paused = tool("set_cdl", enabled=False)
    assert compare(change="new", mask=8)["ranges"] == [
        {"offset":256, "length":256, "before":0, "after":8, "added":8, "removed":0}]
    assert compare(region="chr", change="new")["ranges"][0]["added"] == 32
    assert tool("get_cdl_status") == paused
    tool("load_state")
    reference = tool("debug_step_frame", frames=3)
    assert tool("get_cdl_status") == paused
    tool("load_state")
    tool("set_cdl", enabled=True)
    assert tool("debug_step_frame", frames=3) == reference
    assert tool("get_cdl_status")["prg"]["covered"] > paused["prg"]["covered"]
    assert tool("run_until_new_code", first=0, last=0, frames=1)["reason"] == "limit"
    tool("set_cdl", enabled=False)
    # DMA halt repeats the next fetch, BNE skips an unused byte, BRK reads IRQ vector.
    other = rom.with_name("cdl.nes")
    image = bytearray(rom.read_bytes())
    image[16:26] = bytes.fromhex("A9 81 8D 14 40 D0 01 EA 00 EA")
    other.write_bytes(image)
    tool("load_media", filename=other.name)
    tool("set_cdl", enabled=True)
    tool("debug_step_into", count=4)
    assert tool("read_cdl", offset=0, length=10) == [1,2,1,2,2,1,2,0,1,0]
    assert tool("read_cdl", offset=16382, length=2) == [16,16]
    assert tool("get_cdl_status")["prg"]["dma"] == 256
    compare(error=True)
    tool("load_cdl", filename="first.gncdl", error=True)
    tool("load_media", filename=rom.name)
    print("CDL checks OK")


def test_analysis(tool, rom):
    tool("set_analysis", enabled=True)
    tool("set_cdl", enabled=True)
    tool("set_condition", field="ram", address=1, value=42, pc=0x8004)
    stop = tool("debug_continue", frames=1)
    assert stop["reason"] == "condition" and stop["pc"] == 0x8004
    tool("set_condition", field="a", value=42)
    assert tool("debug_step_into")["reason"] == "condition"
    tool("clear_condition")
    calls = tool("get_call_graph")["entries"]
    assert calls == [dict(pc=0x8004, prgOffset=4, target=0x800A, targetPrgOffset=10, type="call", count=1)]
    assert tool("get_xrefs", address=0x800A)["entries"] == calls
    assert tool("get_prg_xrefs", offset=10)["entries"] == calls
    history = tool("get_execution_history", count=2)
    assert [i["prgOffset"] for i in history] == [4,2]
    assert tool("get_execution_history", beforeId=history[-1]["id"])[0]["pc"] == 0x8000
    assert tool("get_execution_history", offset=4) == history[:1]
    assert tool("get_execution_hotspots")["instructions"] == 3
    writer = tool("get_write_history", address=0x801)[0]
    assert writer["prgOffset"] == 2 and writer["accesses"][0]["value"] == 42
    tool("set_prg_symbol", offset=2, name="Store")
    assert tool("list_prg_symbols") == [[2, "Store"]]
    assert tool("get_disassembly", address=0x8002, count=1)[0]["label"] == "Store"
    tool("export_disassembly", filename="code.asm", offset=0, address=32768, length=10)
    listing = rom.with_name("code.asm").read_text()
    assert "Store:" in listing and "STA" in listing and ".byte" in listing
    tool("set_reverse_steps", capacity=4)
    prior = tool("debug_get_status")
    after = tool("debug_step_into")
    assert tool("read_memory", address=1, length=1) == [43]
    assert tool("reverse_step") == prior
    assert tool("read_memory", address=1, length=1) == [42]
    assert tool("debug_step_into") == after
    tool("set_reverse_steps", capacity=0)
    tool("reverse_step", error=True)
    # LDA #$0A, STA $10, LDA $10, TAX, STX $11
    tool("write_memory", address=512, data=list(bytes.fromhex("A9 0A 85 10 A5 10 AA 86 11")))
    tool("write_cpu_register", register="pc", value=512)
    tool("memory_search_capture", slot=1)
    tool("debug_step_into", count=5)
    tool("memory_search_capture", slot=2)
    chain = tool("trace_value", address=17)
    assert [row["pc"] for row in chain["instructions"]] == [519,518,516,514,512], chain
    assert {r["type"] for r in tool("get_xrefs", address=16)["entries"]} == {"read","write"}
    assert len(tool("memory_search", slot=1, currentSlot=2, op="ne")) == 2
    tool("write_memory", address=17, data=[11])
    assert tool("memory_search", slot=2, refine=True, op="gt") == [dict(address=17, reference=10, value=11)]
    tool("write_memory", address=512, data=list(bytes.fromhex("A9 81 8D 16 40 AD 16 40 4C 00 02")))
    tool("write_cpu_register", register="pc", value=512)
    tool("debug_step_into", count=8)
    bus = tool("get_bus_history", first=0x4016, last=0x4016)
    assert [v["write"] for v in bus] == [False,True,False,True], bus
    assert tool("get_bus_history", write=True, first=0x4016, value=1, mask=1) == bus[1::2]
    assert tool("get_execution_hotspots", count=1)["entries"][0]["count"] >= 2
    tool("get_bus_history", first=9, last=1, error=True)
    tool("set_analysis", enabled=False)
    assert tool("get_write_history", address=16)[0]["pc"] == 514
    tool("set_analysis", enabled=True)
    tool("set_reverse_steps", capacity=256)
    match = dict(first=0x4016, last=0x4016, value=1, mask=1, write=True)
    stop = tool("run_until_access", **match)
    assert stop["reason"] == "bus_access" and stop["instructionsAdvanced"] == 2, stop
    event, = tool("get_bus_history", **match, count=1)
    assert event["id"] == stop["instruction"]["id"] and event["pc"] == 514
    tool("debug_step_into", count=160)
    tool("reverse_to_instruction", id=event["id"], pc=514, error=True)
    tool("reverse_to_instruction", pc=0xFFFF, error=True)
    restored = tool("reverse_to_instruction", id=event["id"])
    assert restored["stepsBack"] == 161 and restored["pc"] == 514, restored
    assert tool("run_until_access", **match)["instructionsAdvanced"] == 1
    tool("debug_step_into", count=7)
    restored = tool("reverse_to_instruction", pc=514, occurrence=2)
    assert restored["stepsBack"] == 8 and restored["pc"] == 514
    tool("reverse_to_instruction", id=event["id"], error=True)
    tool("set_reverse_steps", capacity=0)
    tool("set_analysis", enabled=False)
    tool("run_until_access", **match, error=True)
    # A successful reverse clears prior analysis.
    assert not tool("get_execution_history")
    tool("load_media", filename=rom.name)
    print("Analysis checks OK")


def test_provenance(tool, rom):
    def run(code, steps):
        tool("set_analysis", enabled=True, clear=True)
        tool("write_memory", address=512, data=list(bytes.fromhex(code)))
        tool("write_cpu_register", register="pc", value=512)
        return tool("debug_step_into", count=steps)

    # SEC and LDA are independent inputs to ADC. TAX, INX and STX preserve both.
    status = run("38 A9 03 69 04 AA E8 86 20", 6)
    assert status["x"] == 9
    inputs = tool("trace_value", address=32)
    rows = inputs["instructions"]
    assert [r["pc"] for r in rows] == [519, 518, 517, 515, 513, 512], rows
    assert not inputs["unknownInput"] and not inputs["truncated"]
    assert rows[3]["registerSources"] == {"a":rows[4]["id"], "carry":rows[5]["id"]}
    assert tool("trace_register", register="x")["instructions"] == rows[1:]
    assert tool("trace_register", register="carry")["instructions"] == rows[3:]
    assert tool("trace_register", register="x", limit=1)["truncated"]
    # SAX uses both registers. LAX reads the result back into both.
    status = run("A9 0F A2 07 87 20 A7 20", 4)
    assert status["a"] == status["x"] == 7
    rows = tool("trace_register", register="a")["instructions"]
    assert [r["pc"] for r in rows] == [518,516,514,512]
    assert set(rows[1]["registerSources"]) == {"a","x"}
    # SEC, LDA, unofficial SBC immediate, ROR A, STA $30.
    run("38 A9 09 EB 02 6A 85 30", 5)
    assert len(tool("trace_value", address=48)["instructions"]) == 5
    run("69 01", 1)
    assert tool("trace_register", register="a")["unknownInput"]
    tool("load_media", filename=rom.name)
    print("Register provenance OK")


def test_reverse(tool, rom):
    tool("set_controller", mask=1)
    tool("save_state")
    tool("save_state_file", filename="boot.gnstate")
    tool("debug_step_into", count=7003)
    expected = tool("debug_get_status")
    ram = tool("read_memory", address=0, length=2048)
    assert ram[2] == 1  # First controller poll must see A after boot.
    tool("load_state_file", filename="boot.gnstate")
    tool("debug_step_into", count=7003)
    assert tool("debug_get_status") == expected
    assert tool("read_memory", address=0, length=2048) == ram
    tool("load_state")
    tool("set_reverse_steps", capacity=8192)
    tool("set_analysis", enabled=True)
    tool("set_cdl", enabled=True)
    tool("debug_step_into", count=13000)
    final = tool("debug_get_status")
    assert final["frame"] > expected["frame"]
    info = tool("get_reverse_status")
    assert info["available"] == 8192 and info["checkpoints"] < 70, info
    tool("set_breakpoint", type="write", address=1)
    tool("set_controller", mask=0)
    coverage = tool("get_cdl_status")
    assert tool("reverse_step", count=5997) == expected
    assert tool("get_reverse_status")["available"] == 2195
    actual = tool("read_memory", address=0, length=2048)
    assert actual == ram, [(i,x,y) for i,(x,y) in enumerate(zip(ram,actual)) if x!=y][:16]
    assert tool("get_cdl_status") == coverage
    assert tool("debug_continue")["reason"] == "event"
    tool("remove_breakpoint", type="write")
    tool("set_reverse_steps", capacity=3)
    tool("debug_step_into", count=16)
    assert tool("get_reverse_status")["available"] == 3
    tool("reverse_step", count=3)
    tool("reverse_step", error=True)
    tool("load_media", filename=rom.name)
    print("Reverse replay OK")


def test_mappers(tool, rom):
    # Each 8 KiB PRG and 1 KiB CHR page contains its own page number.
    def load(mapper, prg_count=4):
        path = rom.with_name(f"mapper{mapper}.nes")
        chr_count = 0 if mapper in (2, 7, 71) else 4
        header = bytes([prg_count, chr_count, (mapper & 15) << 4, mapper & 240])
        prg = b"".join(bytes([i]) * 8192 for i in range(2 * prg_count))
        chr_data = b"".join(bytes([i]) * 1024 for i in range(8 * chr_count))
        if mapper == 72:
            # A write at $C000 must survive the board's bus conflict.
            prg = prg[:-16384] + b"\xff" + prg[-16383:]
        path.write_bytes(b"NES\x1a" + header + bytes(8) + prg + chr_data)
        assert tool("load_media", filename=path.name)["mapper"] == mapper

    def write(*pairs):
        # Execute real LDA / STA instructions in RAM, independent of bank changes.
        code = []
        for address, value in pairs:
            code.extend([0xA9, value, 0x8D, address & 255, address >> 8])
        tool("write_memory", address=512, data=code)
        tool("write_cpu_register", register="pc", value=512)
        tool("debug_step_into", count=2 * len(pairs))

    assert tool("get_mapper_status")["prg8k"] == [0, 1, 0, 1]
    assert tool("find_mapped_addresses", region="prg", offset=2) == {
        "bus": "cpu", "addresses": [0x8002, 0xC002]}
    assert tool("search_cartridge", region="prg", pattern=[0xA9, -1, 0x85])["offsets"][0] == 0
    assert tool("translate_mapper_address", bus="cpu", address=0xC002)["fileOffset"] == 18
    assert tool("disassemble_prg", offset=0, address=0x8000, count=1)[0]["bytes"] == "A9 2A"
    tool("translate_mapper_address", bus="ppu", address=8192, error=True)
    # Physical scan of code outside the current bank, including a page split
    # and a final two-byte instruction with no third byte available.
    ref_rom = rom.with_name("refs.nes")
    prg = bytearray([0xEA] * 131072)
    prg[65535:65544] = bytes.fromhex("20 34 12 6C 34 12 BD 34 12")
    prg[-2:] = bytes.fromhex("A5 34")
    ref_rom.write_bytes(b"NES\x1a" + bytes([8, 0, 32]) + bytes(9) + prg)
    tool("load_media", filename=ref_rom.name)
    tool("find_prg_references", address=0x1234, executedOnly=True, error=True)
    refs = tool("find_prg_references", address=0x1234)
    assert refs["entries"][0]["offset"] == 65535 and refs["nextOffset"] == 65536
    refs = tool("find_prg_references", address=0x1234, offset=refs["nextOffset"])
    assert [hit["kind"] for hit in refs["entries"]] == ["pointer", "indexed"]
    last, = tool("find_prg_references", address=0x34, offset=131070)["entries"]
    assert last["bytes"] == "A5 34"
    load(2, prg_count=8)
    # A pattern crossing the 64 KiB search page is owned by its start page.
    page = tool("search_cartridge", region="prg", pattern=[7, 8])
    assert page == {"offsets":[65535], "nextOffset":65536}, page
    assert tool("search_cartridge", region="prg", pattern=[7,8], offset=page["nextOffset"]) == {
        "offsets":[], "nextOffset":None}
    assert tool("search_cartridge", region="prg", pattern=[0,0], count=2) == {
        "offsets":[0,1], "nextOffset":2}
    assert tool("search_cartridge", region="prg", pattern=[15,15], offset=131070) == {
        "offsets":[131070], "nextOffset":None}
    tool("search_cartridge", region="prg", pattern=[-1], error=True)
    tool("search_cartridge", region="prg", pattern=[256], error=True)
    tool("find_mapped_addresses", region="prg", offset=131072, error=True)
    load(2)
    assert tool("find_mapped_addresses", region="prg", offset=32768)["addresses"] == []
    assert tool("get_cdl_status")["prg"]["covered"] == 0
    tool("load_cdl", filename="first.gncdl", error=True)
    tool("set_cdl", enabled=True)
    tool("save_state")
    tool("set_mapper_trace", enabled=True)
    write((0x8000, 2))
    hit = tool("get_mapper_trace", changesOnly=True)[0]
    assert hit["pc"] == 514 and hit["writes"][0]["value"] == 2
    assert hit["before"]["prg8k"] == [0, 1, 6, 7]
    assert hit["after"]["prg8k"] == [4, 5, 6, 7]
    assert tool("find_mapped_addresses", region="prg", offset=32768)["addresses"] == [0x8000]
    # Read both pages in one command to verify cache invalidation mid-run.
    code = bytes.fromhex("AD 00 80 A9 00 8D 00 80 AD 00 80")
    tool("write_memory", address=512, data=list(code))
    tool("write_cpu_register", register="pc", value=512)
    tool("debug_step_into", count=4)
    assert tool("read_cdl", offset=32768, length=1) == [4]
    assert tool("read_cdl", offset=0, length=1) == [4]
    tool("set_mapper_trace", enabled=False)
    write((0x8000, 2))
    assert tool("read_cartridge", region="prg", offset=8192, length=2) == [1, 1]
    tool("read_cartridge", region="prg", offset=65535, length=2, error=True)
    assert tool("translate_mapper_address", bus="ppu", address=4)["fileOffset"] is None
    tool("write_memory", address=512, data=[0x4C, 0, 128])
    tool("write_cpu_register", register="pc", value=512)
    tool("set_prg_breakpoint", offset=32768)
    assert tool("run_until_new_code")["reason"] == "prg_breakpoint"
    tool("write_cpu_register", register="pc", value=512)
    assert tool("debug_continue")["reason"] == "prg_breakpoint"
    tool("set_prg_breakpoint", enabled=False)
    tool("load_state")
    assert tool("get_mapper_status")["prg8k"][0] == 0
    assert tool("get_mapper_trace") == []
    # Switch the page and jump from RAM in a single call.
    code = bytes.fromhex("A9 02 8D 00 80 4C 00 80")
    tool("write_memory", address=512, data=list(code))
    tool("write_cpu_register", register="pc", value=512)
    novel = tool("run_until_new_code", first=32768, last=40959, frames=1)
    assert novel["reason"] == "new_code" and novel["instructionsAdvanced"] == 3, novel
    assert novel["bank8k"] == 4 and novel["prgOffset"] == 32768 and novel["cdlMask"] == 4
    tool("load_state")
    # A redundant select must not trigger the one-shot bank watch.
    tool("run_until_bank_change", address=0x2000, error=True)
    code = bytes.fromhex("A9 00 8D 00 80 A9 02 8D 00 80 4C 0A 02")
    tool("write_memory", address=512, data=list(code))
    tool("write_cpu_register", register="pc", value=512)
    changed = tool("run_until_bank_change", address=0x8123, frames=1)
    assert changed["reason"] == "bank_change" and changed["instructionsAdvanced"] == 4, changed
    assert changed["previousPc"] == 519 and changed["pc"] == 522
    assert changed["before"]["offset"] == 0x123 and changed["after"]["offset"] == 0x8123
    fixed = tool("run_until_bank_change", address=0xC123, frames=1)
    assert fixed["reason"] == "limit" and fixed["before"] == fixed["after"]
    tool("load_state")
    # Execute the same RAM JSR with two different banks at the target.
    tool("set_analysis", enabled=True)
    for bank in (0, 2):
        write((0x8000, bank))
        tool("write_memory", address=512, data=[0x20, 0, 128])
        tool("write_cpu_register", register="pc", value=512)
        tool("debug_step_into")
    edges = tool("get_call_graph")["entries"]
    assert {edge["targetPrgOffset"] for edge in edges} == {0, 32768}, edges
    tool("set_analysis", enabled=False)
    tool("load_state")
    # The same CPU address now points at physical offset 0, not 32768.
    tool("write_memory", address=512, data=[0x4C, 0, 128])
    tool("write_cpu_register", register="pc", value=512)
    tool("set_prg_breakpoint", offset=32768)
    result = tool("debug_step_into")
    assert result["pc"] == 32768 and result["reason"] == "limit"
    tool("set_prg_breakpoint", enabled=False)

    for mapper, sequence in [
        (1, [(0xE000, bit) for bit in [0, 1, 0, 0, 0]]),
        (3, [(0x8000, 2)]),
        (4, [(0x8000, 0xC6), (0x8001, 3), (0x8000, 0xC0), (0x8001, 6), (0xC000, 12)]),
        (7, [(0x8000, 17)]),
        (9, [(0xA000, 2), (0xB000, 3), (0xC000, 4)]),
        (10, [(0xA000, 2), (0xB000, 3), (0xC000, 4)]),
        (11, [(0x8000, 0x21)]),
        (66, [(0x8000, 0x12)]),
        (5, [(0x5100, 3), (0x5114, 0x83), (0x5120, 3)]),
        (16, [(0x8008, 1), (0x8000, 2)]),
        (19, [(0xE000, 2), (0x8000, 3)]),
        *[(m, [(0x8000, 2), (0xB000, 4)]) for m in (21,22,23,25)],
        *[(m, [(0x8000, 1), (0xD000, 2)]) for m in (24,26)],
        (34, [(0x7FFD, 1), (0x7FFE, 3)]),
        (38, [(0x6000, 9)]),
        (64, [(0x8000, 6), (0x8001, 3)]),
        (69, [(0x8000, 9), (0xA000, 3)]),
        (71, [(0xC000, 2)]),
        (79, [(0x4100, 10)]),
        (85, [(0x8000, 2)]),
        (87, [(0x6000, 1)]),
        *[(m, [(0x8000, 6), (0x8001, 3)]) for m in (118,119)],
    ]:
        load(mapper)
        # Save between command and data writes, including partial MMC1 shifts.
        if len(sequence) > 1:
            write(*sequence[:-1])
        before = tool("get_mapper_status")
        tool("save_state")
        write(sequence[-1])
        state = tool("get_mapper_status")
        tool("load_state")
        assert tool("get_mapper_status") == before, (mapper, before, tool("get_mapper_status"))
        write(sequence[-1])
        assert tool("get_mapper_status") == state, (mapper, state, tool("get_mapper_status"))
        assert state["supported"], mapper
        for i, bank in enumerate(state["prg8k"]):
            assert tool("read_memory", address=32768+8192*i, length=1) == [bank], (mapper, state)
        if mapper not in (7,71):
            for i, bank in enumerate(state["chr1k"]):
                assert tool("read_memory", area="ppu", address=1024*i, length=1) == [bank], (mapper, state)
        if mapper == 4:
            assert state["prg8k"] == [6, 0, 3, 7] and state["registers"]["irqLatch"] == 12
            assert state["chr1k"][4:6] == [6, 7]
        if mapper in (9, 10):
            tool("get_pattern_table_image")
            tool("get_nametable_image")
            tool("read_memory", area="ppu", address=0xFE8, length=1)
            assert tool("get_mapper_status") == state
            # Fetch $0FE8 from the old bank, then $0FE9 from the newly latched one.
            tool("set_cdl", enabled=True)
            code = bytes.fromhex("A9 0F 8D 06 20 A9 E8 8D 06 20 AD 07 20 EA AD 07 20 EA")
            tool("write_memory", address=512, data=list(code))
            tool("write_cpu_register", register="pc", value=512)
            # The pending PPUDATA fetch completes during the following NOP.
            latch = tool("run_until_bank_change", address=0xFE8, frames=1)
            assert latch["reason"] == "bank_change" and latch["instructionsAdvanced"] == 6, latch
            assert latch["before"]["offset"] == 3*4096+0xFE8
            assert latch["after"]["offset"] == 4*4096+0xFE8
            tool("debug_step_into", count=2)
            assert tool("read_cdl", region="chr", offset=3*4096+0xFE8, length=2) == [32,0]
            assert tool("read_cdl", region="chr", offset=4*4096+0xFE8, length=2) == [0,32]
        if mapper == 5:
            assert state["prg8k"][0] == 3
            write((0x5114, 0))
            assert tool("get_mapper_status")["prg8k"][0] is None
            tool("translate_mapper_address", bus="cpu", address=32768, error=True)
        if mapper == 119:
            write((0x8000, 0), (0x8001, 2))
            tool("write_memory", address=512, data=[0xA9, 0x42, 0x8D, 1, 0x80])
            tool("write_cpu_register", register="pc", value=512)
            mixed_hit = tool("run_until_bank_change", address=0, frames=1)
            assert mixed_hit["reason"] == "bank_change"
            assert mixed_hit["before"] == {"region":"chr", "bank":2, "offset":2048}
            assert mixed_hit["after"] == {"region":"chrRam", "bank":2, "offset":2048}
            mixed = tool("get_mapper_status")
            assert tool("find_mapped_addresses", region="chrRam", offset=2048)["addresses"] == [0]
            assert 0 not in tool("find_mapped_addresses", region="chr", offset=2048)["addresses"]
            assert mixed["chrRegion"] == "mixed" and mixed["chr1k"][0] == 2
            assert tool("translate_mapper_address", bus="ppu", address=0)["region"] == "chrRam"
            assert tool("translate_mapper_address", bus="ppu", address=4096)["region"] == "chr"
            # A read from the RAM window must not add coverage to CHR ROM.
            tool("set_cdl", enabled=True)
            code = bytes.fromhex("A9 00 8D 06 20 8D 06 20 AD 07 20 EA")
            tool("write_memory", address=512, data=list(code))
            tool("write_cpu_register", register="pc", value=512)
            tool("debug_step_into", count=5)
            assert tool("get_cdl_status")["chr"]["covered"] == 0
    # FME-7 counts CPU cycles. Restore during countdown and compare the
    # exact instruction at which the IRQ line becomes active.
    load(69)
    write((0x8000, 14), (0xA000, 64), (0x8000, 15), (0xA000, 0),
          (0x8000, 13), (0xA000, 0x81))
    tool("write_memory", address=512, data=[0xEA] * 64)
    tool("write_cpu_register", register="pc", value=512)
    tool("debug_step_into", count=8)
    tool("save_state")

    def irq_sequence():
        result = []
        for _ in range(32):
            tool("debug_step_into")
            result.append(tool("get_mapper_status")["irq"])
        return result

    # IRQ sampling is independent of the CPU write range.
    tool("set_mapper_trace", enabled=True, clear=True, first=0xC000)
    expected = irq_sequence()
    assert not expected[0] and expected[-1] and expected == sorted(expected), expected
    tool("load_state")
    assert tool("get_mapper_irq_trace") == []
    assert irq_sequence() == expected
    rising, = tool("get_mapper_irq_trace", asserted=True)
    assert rising["pc"] == 520 + expected.index(True)
    assert rising["nextPc"] == rising["pc"] + 1
    write((0x8000, 13), (0xA000, 0))
    falling, = tool("get_mapper_irq_trace", asserted=False)
    assert falling["pc"] == 519 and falling["cycle"] > rising["cycle"]
    assert tool("get_mapper_trace") == []
    tool("set_mapper_trace", enabled=False)
    assert tool("get_mapper_irq_trace") == [rising, falling]
    assert tool("get_mapper_irq_trace", count=1) == [falling]
    tool("load_state")
    assert tool("get_mapper_irq_trace") == []
    tool("set_reverse_steps", capacity=0)
    load(72)
    tool("save_state")
    tool("set_cdl", enabled=True)
    write((0xC000, 0xC2))
    selected = tool("get_mapper_status")
    assert selected["registers"]["prgBank"] == selected["registers"]["chrBank"] == 2
    assert selected["prg8k"] == [4, 5, 6, 7] and selected["chr1k"] == list(range(16, 24))
    assert tool("find_mapped_addresses", region="prg", offset=32769)["addresses"] == [0x8001]
    tool("write_memory", address=512, data=[0xAD, 1, 0x80])
    tool("write_cpu_register", register="pc", value=512)
    tool("debug_step_into", count=1)
    assert tool("read_cdl", offset=32769, length=1) == [4]
    tool("load_state")
    assert tool("get_mapper_status")["prg8k"] == [0, 1, 6, 7]
    load(234)
    write((0xFFE8, 0x10))
    before = tool("get_mapper_status")
    assert before["registers"]["reg1"] == 0x10
    tool("read_memory", address=0xFF80, length=1)
    tool("find_mapped_addresses", region="prg", offset=1)
    assert tool("get_mapper_status") == before
    load(84)  # Explicit legacy placeholder in the core.
    tool("find_mapped_addresses", region="prg", offset=0, error=True)
    tool("run_until_bank_change", address=0x8000, error=True)
    tool("set_cdl", enabled=True, error=True)
    assert not tool("get_mapper_status")["supported"]
    tool("translate_mapper_address", bus="cpu", address=32768, error=True)
    print("Mapper checks OK")


def test_http(rom):
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    args = [sys.argv[1], "--mcp", str(rom), "--mcp-router", "--mcp-http", str(port)]
    with subprocess.Popen(args, stderr=subprocess.PIPE, text=True) as server:
        try:
            line = server.stderr.readline()
            assert "listening" in line, line

            def post(method, expected=200, origin=None, **params):
                conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
                msg = dict(jsonrpc="2.0", method=method, params=params)
                if not method.startswith("notifications/"):
                    msg["id"] = 3
                headers = {"Content-Type": "application/json"}
                if origin:
                    headers["Origin"] = origin
                conn.request("POST", "/mcp", json.dumps(msg), headers)
                response = conn.getresponse()
                body = response.read()
                conn.close()
                assert response.status == expected, (response.status, body)
                if expected == 200:
                    return json.loads(body)["result"]

            post("initialize", protocolVersion="2025-06-18", capabilities={},
                 clientInfo={"name":"smoke","version":"1"})
            post("notifications/initialized", expected=202)
            post("ping", expected=403, origin="https://example.org")
            assert len(post("tools/list")["tools"]) == 14
            result = post("tools/call", name="search_tools", arguments={"query":"get_ppu_status"})
            assert json.loads(result["content"][0]["text"])[0]["direct"] is False
            result = post("tools/call", name="execute_tool", arguments={"name":"get_ppu_status"})
            assert "dot" in json.loads(result["content"][0]["text"])
            for name in ("get_pattern_table_image","get_nametable_image"):
                result = post("tools/call", name="execute_tool", arguments={"name":name})
                assert result["content"][0]["type"] == "image"
                assert result["content"][0]["mimeType"] == "image/png"
            print("HTTP router OK")
        finally:
            server.terminate()
            server.wait(timeout=5)


def test_battery_isolation(rom):
    fixture = rom.with_name("battery.nes")
    data = bytearray(rom.read_bytes())
    data[6] |= 2
    data[16:24] = bytes.fromhex("A9 42 8D 00 60 4C 05 80")
    fixture.write_bytes(data)
    # Use an isolated argv[0] directory as the desktop app's content root.
    binary = Path(sys.argv[1]).resolve()
    with subprocess.Popen([str(rom.parent / binary.name), "--mcp", str(fixture)],
                          executable=str(binary), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True) as process:
        def call(name, **args):
            msg = dict(jsonrpc="2.0", id=1, method="tools/call", params=dict(name=name, arguments=args))
            print(json.dumps(msg), file=process.stdin, flush=True)
            result = json.loads(process.stdout.readline())["result"]
            assert not result.get("isError"), result
            return json.loads(result["content"][0]["text"])
        try:
            call("compare_input_paths", left=0, right=1)
            call("save_project", filename="battery.gnproject")
            call("load_project", filename="battery.gnproject")
            assert not list((rom.parent / "sram").glob("*.sram"))
            assert call("read_memory", address=0x6000, length=1) == [0]
            call("debug_step_into", count=2)
            assert call("read_memory", address=0x6000, length=1) == [0x42]
        finally:
            process.stdin.close()
            process.wait(timeout=5)
    saved, = (rom.parent / "sram").glob("*.sram")
    assert saved.read_bytes()[0] == 0x42
    print("Speculative SRAM isolation and normal persistence OK")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        rom = Path(directory) / "test.nes"
        # LDA #42, STA $01, JSR $800A, JMP $800D, INC $01, RTS
        program = bytes.fromhex("A9 2A 85 01 20 0A 80 4C 0D 80 E6 01 60")
        # Strobe controller 1, store A in $02, write PPUMASK, loop.
        program += bytes.fromhex("A9 01 8D 16 40 A9 00 8D 16 40 AD 16 40 29 01 85 02 8D 01 20 4C 04 80")
        rom.write_bytes(b"NES\x1a\x01\x01" + bytes(10) + program.ljust(16378, b"\xea")
                        + b"\x00\x80" * 3 + bytes(8192))
        with subprocess.Popen([sys.argv[1], "--mcp", str(rom)], text=True,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as process:
            try:
                test_session(process, rom)
            finally:
                process.stdin.close()
                process.wait(timeout=5)
            assert process.returncode == 0
        test_battery_isolation(rom)
        test_http(rom)
