"""Build and inspect DRNTEST for Zephyr. Only flash and debug use a probe."""
import argparse
from pathlib import Path
import re
import secrets
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
BUILD = ROOT / "build"
PRIVATE = ROOT / "private"
BOARD = "steval_fcu001v1"
SLOTS = {"A": 0x08010000, "B": 0x08020000}
PROFILES = {"telemetry": "1.1", "bench": "2.0", "remote": "3.0", "A": "3.1", "B": "3.1"}


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def init_keys():
    PRIVATE.mkdir(exist_ok=True)
    path = PRIVATE / "ota.key"
    require(not path.exists(), "OTA key already exists. Keep the original.")
    with path.open("xb") as stream:
        stream.write(secrets.token_bytes(32))
    print("New EVAL only. Back up the OTA key privately in", PRIVATE)


def read_key():
    path = PRIVATE / "ota.key"
    require(path.is_file(), f"Missing {path}. Restore it, or run init-keys for a NEW board.")
    key = path.read_bytes()
    require(len(key) == 32 and len(set(key)) > 1, "Invalid OTA key")
    return key


def tool(profile, name):
    cache = (BUILD / profile / "CMakeCache.txt").read_text(encoding="utf-8")
    match = re.search(rf"^CMAKE_{name}:[^=]+=(.+)$", cache, re.M)
    require(match, f"Missing {name} in CMake cache")
    return match[1]


def verify(profile):
    folder = BUILD / profile / "zephyr"
    image = (folder / "zephyr.bin").read_bytes()
    base = SLOTS.get(profile, 0x08000000)
    require(1024 <= len(image) <= (0xff00 if profile in SLOTS else 256 * 1024),
            f"{profile}: image size out of bounds")
    sp, pc = struct.unpack_from("<II", image)
    require(0x20000000 < sp <= 0x20010000 and not sp % 8, "Invalid initial MSP")
    require(base + 256 <= pc < base + len(image) and pc & 1, "Invalid reset vector")
    with (folder / "zephyr.hex").open(encoding="ascii") as stream:
        # objcopy strips the load address. Check the upper and lower words first.
        require(stream.readline().startswith(f":02000004{base >> 16:04X}") and
                stream.readline()[3:9] == "000000", "Wrong HEX load address")
    with tempfile.TemporaryDirectory(prefix="fcu-verify-") as tmp:
        check = Path(tmp) / "check.bin"
        for ext in ("hex", "elf"):
            fmt = ["-I", "ihex"] if ext == "hex" else []
            subprocess.run([tool(profile, "OBJCOPY"), *fmt, "-O", "binary", "--gap-fill", "0xff",
                            folder / ("zephyr." + ext), check], check=True)
            require(check.read_bytes() == image, f"{profile}: {ext} and bin differ")
    symbols = subprocess.check_output([tool(profile, "NM"), "-n", folder / "zephyr.elf"],
                                      text=True, errors="replace")
    require(re.search(rf"^{base:08x} \w _vector_table$", symbols, re.M), "Wrong VTOR")
    require(re.search(rf"^{pc & ~1:08x} \w z_arm_reset$", symbols, re.M), "Wrong reset handler")
    for name, expected in {
        "fcu_status": True, "control_timer": True, "hci_send_req": True,
        "bench_tick": profile != "telemetry", "rc_tick": profile in ("remote", "A", "B"),
        "ota_command": profile in SLOTS,
    }.items():
        found = bool(re.search(rf"^\w+ \w {name}$", symbols, re.M))
        require(found == expected, f"{profile}: unexpected symbol state for {name}")
    revision = 1 if profile == "telemetry" else 2
    require(f"DRNTEST {PROFILES[profile]} / V{revision}".encode() in image, "Incorrect BLE profile")
    if profile in SLOTS:
        require(b"DRNTEST 3.1 / T2" in image, "Missing trial mode")
        config = (folder / ".config").read_text(encoding="utf-8").splitlines()
        require("CONFIG_ARM_MPU=y" not in config or "CONFIG_MPU_ALLOW_FLASH_WRITE=y" in config,
                "FCU1 slot cannot write the trial confirmation with read-only MPU flash")
    print(f"{profile}: {len(image):,} bytes, MSP {sp:#010x}, reset {pc:#010x}")
    return image


def build(profile, pristine):
    options = []
    if profile in SLOTS:
        options = ["-DEXTRA_CONF_FILE=profiles/ota.conf",
                   f"-DEXTRA_DTC_OVERLAY_FILE=profiles/{profile}.overlay"]
    elif profile != "telemetry":
        options = [f"-DEXTRA_CONF_FILE=profiles/{profile}.conf"]
    args = ["west", "build", "-b", BOARD, "-d", BUILD / profile]
    if pristine:
        args += ["-p", "always"]
    args += ["."]
    if options:
        args += ["--", *options]
    subprocess.run(args, cwd=ROOT, check=True)
    verify(profile)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("init-keys", help="create an OTA key for a new EVAL, never overwrite")
    compile_cmd = commands.add_parser("build", help="build only, default locked telemetry")
    compile_cmd.add_argument("profile", nargs="?", default="telemetry",
                             choices=[*PROFILES, "ota", "all"])
    compile_cmd.add_argument("--pristine", action="store_true")
    pack = commands.add_parser("package", help="sign both verified Zephyr slots offline")
    pack.add_argument("--version", type=int, required=True)
    pack.add_argument("--initial", action="store_true", help="generate SWD boot and slot A once")
    commands.add_parser("test", help="run the Zephyr protocol tests on QEMU")
    flash = commands.add_parser("flash", help="write and verify through ST-LINK")
    flash.add_argument("profile", choices=["telemetry", "bench", "remote", "initial"])
    debug = commands.add_parser("debug", help="open GDB with west attach, no load")
    debug.add_argument("profile", choices=PROFILES)
    args = parser.parse_args()
    if args.action == "init-keys":
        init_keys()
    elif args.action == "build":
        profiles = {"all": PROFILES, "ota": SLOTS}.get(args.profile, [args.profile])
        for profile in profiles:
            build(profile, args.pristine)
    elif args.action == "package":
        from package_fcu import package
        package(args.version, args.initial)
    elif args.action == "test":
        from run_qemu import run
        run()
    else:
        command = "attach" if args.action == "debug" else "flash"
        options = ["--verify"] if command == "flash" else []
        profile = args.profile
        if profile == "initial":
            from package_fcu import boot_block, installation_hex, signed, wired_slot
            key = read_key()
            install = ROOT / "out" / "ota" / "v1" / "install.hex"
            expected = installation_hex(boot_block(key), wired_slot(signed("A", 1, key)))
            require(install.read_bytes() == expected, "Installation file, key or build A changed")
            options += ["--file", install, "--file-type", "hex"]
            profile = "A"
        else:
            verify(profile)
        subprocess.run(["west", command, "--no-rebuild", "-d", BUILD / profile,
                        "-r", "openocd", *options], cwd=ROOT, check=True)


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.CalledProcessError) as err:
        sys.exit(str(err))
