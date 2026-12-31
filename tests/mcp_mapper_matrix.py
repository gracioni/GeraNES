"""Run with python3 tests/mcp_mapper_matrix.py build-linux/GeraNESMcp."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


STUBS = {84, 98, 100, 102, 124, 127, 128, 129, 130, 176, 186, 239, 247}


def check(binary, mapper, small=False):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / "board.nes"
        # Distinguish both page and in-page offset. Use CHR RAM on RAM boards.
        ram = mapper in (2, 6, 7, 8, 13, 15, 28, 29, 30, 71, 93, 94, 96, 97, 111, 125, 169, 180, 245)
        # Reset banks on these boards require larger media, notably $FC-$FF on 117.
        prg_count = {117: 16 if small else 128, 121: 32, 164: 32}.get(mapper, 16)
        chr_count = 0 if ram else 32 if mapper == 121 else 16
        header = bytes([prg_count, chr_count, (mapper & 15) << 4, mapper & 240])
        prg = b"".join(bytes((i ^ j for j in range(256))) * 32 for i in range(prg_count * 2))
        chr_rom = b"" if ram else b"".join(bytes((i ^ j for j in range(256))) * 4 for i in range(chr_count * 8))
        path.write_bytes(b"NES\x1a" + header + bytes(8) + prg + chr_rom)
        with subprocess.Popen([binary, "--mcp", str(path)], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, text=True) as process:
            def call(name, **args):
                msg = dict(jsonrpc="2.0", id=1, method="tools/call", params=dict(name=name, arguments=args))
                print(json.dumps(msg), file=process.stdin, flush=True)
                reply = json.loads(process.stdout.readline())["result"]
                assert not reply.get("isError"), (name, reply)
                return json.loads(reply["content"][0]["text"])

            def snapshot():
                file = path.with_suffix(".gnstate")
                call("save_state_file", filename=file.name)
                data = file.read_bytes()
                file.unlink()
                return data

            before = snapshot()
            state = call("get_mapper_status")
            assert state["mapper"] == mapper, state
            if mapper in STUBS:
                assert not state["supported"], state
                return False
            assert state["supported"], state
            assert snapshot() == before, "status changed state"
            if mapper == 117:
                assert state["prg8k"] == list(range(prg_count * 2 - 4, prg_count * 2))
            if mapper == 101:  # Only CHR is implemented in the core.
                assert state["prg8k"] == [None] * 4 and state["chr1k"] == list(range(8))
            else:
                assert any(bank is not None for bank in state["prg8k"]), state
            if mapper != 93:  # CHR chip is initially disabled on 93.
                assert any(bank is not None for bank in state["chr1k"]), state
            if mapper not in (0, 55, 143):
                assert state["registers"], state

            def verify_pages(state):
                for bus, base, stride, pages in [("cpu", 32768, 8192, state["prg8k"]),
                                                 ("ppu", 0, 1024, state["chr1k"])]:
                    for i, bank in enumerate(pages):
                        if bank is None:
                            continue
                        address = base + i * stride + 37
                        result = call("translate_mapper_address", bus=bus, address=address)
                        assert result["offset"] == bank * stride + 37, (result, state)
                        value, = call("read_memory", area=bus, address=address, length=1)
                        if result["region"] == "chrRam":
                            expected, = call("read_cartridge", region="chrRam", offset=result["offset"], length=1)
                        else:
                            expected = bank ^ 37
                        assert value == expected, (value, result, state)

            verify_pages(state)
            assert snapshot() == before, "inspection changed state"
            call("save_state")
            call("set_cdl", enabled=True)
            # Exercise a cartridge write without fetching code from the selected bank.
            call("write_memory", address=512, data=[0xA9, 1, 0x8D, 0, 0x80])
            call("write_cpu_register", register="pc", value=512)
            call("debug_step_into", count=2)
            if mapper == 117:
                # Select the last 1 KiB page with all address lines high.
                call("write_memory", address=512, data=[0xA9, 255, 0x8D, 0, 0xA0])
                call("write_cpu_register", register="pc", value=512)
                call("debug_step_into", count=2)
            after = call("get_mapper_status")
            if mapper == 117:
                assert after["prg8k"][0] == 1 and after["chr1k"][0] == 127
            verify_pages(after)
            # Record a real LDA from the first mapped slot and check its physical CDL byte.
            for slot, bank in enumerate(after["prg8k"]):
                if bank is None:
                    continue
                call("write_memory", address=512, data=[0xAD, 37, 0x80 + slot * 32])
                call("write_cpu_register", register="pc", value=512)
                call("debug_step_into", count=1)
                mask, = call("read_cdl", offset=bank * 8192 + 37, length=1)
                assert mask & 4, (mask, after)
                break
            call("load_state")
            assert call("get_mapper_status") == state, (state, call("get_mapper_status"))
            process.stdin.close()
            assert process.wait(timeout=10) == 0
            return bool(state["registers"])


if __name__ == "__main__":
    # FDS is a disk system. IDs 183 and 202 have no Cartridge dispatch.
    ids = list(map(int, sys.argv[2:])) or sorted(set(range(256)) - {20, 183, 202})
    failures = []
    registers = 0
    for mapper in ids:
        try:
            if mapper == 117:
                check(sys.argv[1], mapper, small=True)
            registers += check(sys.argv[1], mapper)
        except Exception as error:
            print(mapper, repr(error)[:700], flush=True)
            failures.append(mapper)
    print(f"{len(ids)-len(failures)}/{len(ids)} passed, {registers} with register fields", failures)
    sys.exit(bool(failures))
