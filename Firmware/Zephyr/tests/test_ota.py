"""Exercise the real Zephyr images in Bench's offline C receiver (Developer PowerShell)."""
import hashlib
import hmac
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from package_fcu import (CORE, SLOTS, boot_block, installation_hex, sign_image,
                         slot_image, tls_dir, wired_slot)
from fcu import require

MOCK = bytes(32)  # Matches test_ota.c, never used by the firmware build.


def proof(base, action, version):
    command = struct.pack("<BBI", 0xf6, action, version)
    message = b"FCUGATE1" + bytes(range(1, 9)) + struct.pack("<I", base) + command
    return command + hmac.digest(MOCK, message, "sha256")[:14]


def main():
    images = {slot: slot_image(slot) for slot in SLOTS}
    tls = tls_dir()
    with tempfile.TemporaryDirectory(prefix="fcu1-test-") as directory:
        tmp = Path(directory)
        for slot, target in (("A", "B"), ("B", "A")):
            base = SLOTS[slot]
            exe = tmp / f"test_{slot}.exe"
            subprocess.run(["cl", "/nologo", "/std:c11", "/O2", "/DOTA_TEST",
                            f"/DAPP_SLOT={base:#x}u", "/I" + str(tls / "include"),
                            CORE / "test/test_ota.c", CORE / "ota.c", CORE / "ota_auth.c",
                            tls / "library/sha256.c", tls / "library/platform_util.c",
                            "/Fe" + str(exe)], cwd=tmp, check=True)
            installed = wired_slot(sign_image(images[slot], base, 1, MOCK))
            candidate = sign_image(images[target], SLOTS[target], 2, MOCK)
            stream = (installed.ljust(65536, b"\xff") + proof(base, 1, 2) + proof(base, 2, 1)
                      + struct.pack("<I", len(candidate)) + candidate)
            subprocess.run([exe], input=stream, cwd=tmp, check=True)
            # Test the JavaScript validator with a key unrelated to the EVAL.
            blob = tmp / f"{target}.fcu"
            blob.write_bytes(candidate)
            subprocess.run(["node", "-e", """
                const {checked} = require('./update.cjs');
                const payload = require('node:fs').readFileSync(process.argv[1]);
                const test = () => checked(payload, process.argv[2], Buffer.alloc(32));
                if (test() !== 2) throw Error('version');
                payload[300] ^= 1;
                require('node:assert').throws(test);
            """, blob, target], cwd=CORE.parents[1] / "FCU-Panel", check=True)
        control = hashlib.sha256(b"control mock").digest()
        loader = boot_block(control + MOCK)
        sparse = installation_hex(loader, wired_slot(sign_image(images["A"], SLOTS["A"], 1, MOCK)))
        require(sparse.startswith(b":020000040800F2"), "Incorrect SWD address")
        require(b":020000040801F1" in sparse and b":020000040802F0" not in sparse,
                "Initial installation must write slot A only")
    print("PASS Zephyr A/B, FCU-Panel, trial, fallback, tamper and sparse SWD image")


if __name__ == "__main__":
    main()
