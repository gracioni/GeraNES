"""Compare held inputs on local iNES games through the GeraNES stdio server."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile


def probe(binary, rom, warmup, frames, left, right):
    # The desktop host resolves SRAM relative to argv[0]. Use temporary
    # content and ROM directories to keep the player's saves out of the run.
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        image = root / "probe.nes"
        shutil.copyfile(rom, image)
        with subprocess.Popen([str(root / binary.name), "--mcp", str(image)], executable=str(binary),
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as proc:
            def call(name, **args):
                request = dict(jsonrpc="2.0", id=1, method="tools/call",
                               params=dict(name=name, arguments=args))
                print(json.dumps(request), file=proc.stdin, flush=True)
                reply = json.loads(proc.stdout.readline())
                if "error" in reply or reply["result"].get("isError"):
                    raise RuntimeError(f"{name} failed for {rom.name}: {reply}")
                return json.loads(reply["result"]["content"][0]["text"])

            try:
                media = call("get_media_info")
                if not call("get_mapper_status")["supported"]:
                    raise ValueError(f"{rom.name}: physical mapping unavailable")
                if warmup:
                    start = call("debug_step_frame", frames=warmup)
                    if start["framesAdvanced"] != warmup:
                        raise RuntimeError(f"Warmup stopped early: {start}")
                call("save_state_file", filename="before.gnstate")
                control = call("compare_input_paths", left=left, right=left, frames=frames)
                if (any(control[k] is not None for k in ("firstCpu", "firstRam", "firstFlow"))
                        or any(control[k]["count"] for k in ("ram", "ppu", "oam"))
                        or control["left"] != control["right"]):
                    raise AssertionError(f"Identical inputs diverged: {control}")
                diff = call("compare_input_paths", left=left, right=right, frames=frames)
                call("save_state_file", filename="after.gnstate")
                if (root / "before.gnstate").read_bytes() != (root / "after.gnstate").read_bytes():
                    raise AssertionError("Comparison modified the original state")
                return dict(rom=rom.name, media=media, warmup=warmup, masks=[left, right],
                            identicalInputCheck=True, statePreserved=True, comparison=diff)
            finally:
                proc.stdin.close()
                proc.wait(timeout=10)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("roms", type=Path, nargs="+")
    parser.add_argument("--warmup", type=int, default=120)
    parser.add_argument("--frames", type=int, default=60)
    parser.add_argument("--left", type=int, default=0)
    parser.add_argument("--right", type=int, default=1)
    args = parser.parse_args()
    for rom in args.roms:
        result = probe(args.binary.resolve(), rom, args.warmup, args.frames, args.left, args.right)
        print(json.dumps(result), flush=True)
