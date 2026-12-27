"""Downloads the pinned PanVK driver (dependencies-panvk.json) into build/panvk-runtime, for ports that ship one for
Arm Mali GPUs. Only such a port needs it: the build asks for it when port.json has a panvk mode with a "driver".
Idempotent: a driver with the pinned hash is kept.

usage: python tools/fetch_panvk.py
"""
import hashlib
import io
import json
from pathlib import Path
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fetch_sources import ROOT, download

PIN = json.loads((ROOT / "dependencies-panvk.json").read_text(encoding="utf-8"))
TARGET = ROOT / "build/panvk-runtime" / PIN["packaged_as"]


def library(package, pin):
    """The driver out of the downloaded package; SystemExit when it is not the pinned one."""
    with zipfile.ZipFile(io.BytesIO(package)) as archive:
        data = archive.read(pin["library"])
    if hashlib.sha256(data).hexdigest() != pin["library_sha256"]:
        raise SystemExit(f"SHA-256 mismatch for {pin['library']}")
    return data


def main():
    if TARGET.is_file() and hashlib.sha256(TARGET.read_bytes()).hexdigest() == PIN["library_sha256"]:
        print(f"{TARGET.name}: up to date")
        return
    data = library(download(PIN["url"], PIN["sha256"]), PIN)
    TARGET.parent.mkdir(parents=True, exist_ok=True)
    TARGET.write_bytes(data)
    print(f"{TARGET}: {PIN['name']} {PIN['version']}, {len(data)} bytes")


if __name__ == "__main__":
    main()
