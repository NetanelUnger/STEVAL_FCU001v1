"""Produce FCU1 packages for the existing two-sector loader and FCU-Panel."""
import hashlib
import hmac
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from fcu import ROOT, SLOTS, read_key, require, tool, verify

CORE = ROOT.parent / "Bench"
sys.path.insert(0, str(CORE))
from ota_build import package as sign_image
from build import CMSIS, CPU

LIMIT = 0xff00
RESET_SP = 0x20010000
MARKERS = struct.pack("<II", 0x1357a13b, 0x3c52b4c2)


def slot_image(profile):
    image = verify(profile)
    # FCU1 (loader, receiver and both panel signers) requires the initial MSP
    # at the top of SRAM. z_arm_reset installs z_main_stack before any calls.
    # Change only word zero, BEFORE signing. ELF addresses remain unchanged.
    return struct.pack("<I", RESET_SP) + image[4:]


def signed(profile, version, keys):
    base = SLOTS[profile]
    require(0 < version < 0xffffffff, "Version out of range")
    blob = sign_image(slot_image(profile), base, version, keys[1])
    require(all(key not in blob for key in keys), "Unexpected key in OTA payload")
    require(hmac.compare_digest(hmac.digest(keys[1], blob[:16] + blob[48:], "sha256"),
                                blob[16:48]), "Invalid FCU1 signature")
    return blob


def wired_slot(blob):
    return blob[48:].ljust(LIMIT, b"\xff") + blob[:48] + MARKERS


def installation_hex(boot, slot):
    """A sparse ST-LINK image with only sector 0 and the slot A window."""
    with tempfile.TemporaryDirectory(prefix="fcu1-swd-") as directory:
        tmp = Path(directory)
        (tmp / "loader.bin").write_bytes(boot)
        (tmp / "slot.bin").write_bytes(slot)
        objcopy = tool("A", "OBJCOPY")
        subprocess.run([objcopy, "-I", "binary", "-O", "ihex",
                        "--change-section-address", ".data=0x08000000",
                        "--add-section", ".slotA=slot.bin",
                        "--set-section-flags", ".slotA=alloc,load,readonly,data,contents",
                        "--change-section-address", ".slotA=0x08010000",
                        "loader.bin", "install.hex"], cwd=tmp, check=True)
        subprocess.run([objcopy, "-I", "ihex", "-O", "binary", "--gap-fill", "0xff",
                        "install.hex", "check.bin"], cwd=tmp, check=True)
        require((tmp / "check.bin").read_bytes() == boot.ljust(0x10000, b"\xff") + slot,
                "SWD image verification failed")
        return (tmp / "install.hex").read_bytes()


def tls_dir():
    default = Path.home() / "STM32Cube/Repository/STM32Cube_FW_F4_V1.28.3/Middlewares/Third_Party/mbedTLS"
    return Path(os.environ.get("FCU_MBEDTLS", default))


def boot_block(keys):
    # Keep the sector-0 selector freestanding. It executes before Zephyr and
    # must be able to reject a corrupt kernel without using that kernel.
    with tempfile.TemporaryDirectory(prefix="fcu1-loader-") as directory:
        tmp = Path(directory)
        (tmp / "ota_keys.h").write_text(
            'const unsigned char wired_keys[64] __attribute__((used,section(".keys")))={'
            + ",".join(map(str, keys)) + "};\n", encoding="ascii")
        inc = [tmp, tls_dir() / "include", CMSIS / "Include",
               CMSIS / "Device/ST/STM32F4xx/Include"]
        elf = tmp / "loader.elf"
        binary = tmp / "loader.bin"
        subprocess.run([tool("A", "C_COMPILER"), *CPU, "-std=gnu11", "-Os", "-DSTM32F401xC",
                        "-ffreestanding", "-fdata-sections", "-ffunction-sections",
                        "-fno-strict-aliasing", "-nostdlib", "-Wl,--gc-sections",
                        *("-I" + str(p) for p in inc), "-T", CORE / "ota_boot.ld",
                        CORE / "ota_boot.c", CORE / "ota_auth.c", tls_dir() / "library/sha256.c",
                        "-lc", "-lgcc", "-o", elf], check=True)
        subprocess.run([tool("A", "OBJCOPY"), "-O", "binary", "--gap-fill", "0xff",
                        elf, binary], check=True)
        data = binary.read_bytes()
    sp, pc = struct.unpack_from("<II", data)
    require(sp == RESET_SP and 0x08000041 <= pc < 0x08003f00 and pc & 1, "Loader vectors")
    require(len(data) == 0x3f40 and data[0x3f00:] == keys, "Loader key layout")
    return data


def package(version, initial):
    require(version == 1 if initial else 1 < version < 0xffffffff,
            "Use --initial --version 1 for a new board, then increase the version for each release")
    destination = ROOT / "out" / "ota" / f"v{version}"
    require(not destination.exists(), f"Refusing to replace {destination}")
    keys = read_key("bench.key"), read_key("ota.key")
    require(keys[0] != keys[1], "Control and OTA keys must differ")
    files = {f"{name}.fcu": signed(name, version, keys) for name in SLOTS}
    if initial:
        files["wired_A.bin"] = wired_slot(files["A.fcu"])
        files["wired_boot.bin"] = boot_block(b"".join(keys))
        files["install.hex"] = installation_hex(files["wired_boot.bin"], files["wired_A.bin"])
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as directory:
        staged = Path(directory) / "release"
        staged.mkdir()
        with (staged / "SHA256SUMS.txt").open("w", encoding="ascii") as sums:
            for name, data in files.items():
                (staged / name).write_bytes(data)
                print(hashlib.sha256(data).hexdigest(), " " + name, file=sums)
        staged.rename(destination)
    print("Offline packages:", destination)
