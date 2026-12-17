"""Copy the STM32F401CC main flash only. No program, erase, reset, unlock or option-byte commands."""
from datetime import datetime
from pathlib import Path
import hashlib
import os
import re
import shutil
import struct
import subprocess
import tempfile

BASE = 0x08000000
SIZE = 256 * 1024
ROOT = Path(__file__).resolve().parent
CONNECT = ("-c", "port=SWD", "mode=HOTPLUG", "freq=1000")

def programmer():
    found = shutil.which("STM32_Programmer_CLI")
    if found:
        return found
    official = (Path(os.environ.get("ProgramFiles","C:/Program Files")) /
                "STMicroelectronics/STM32Cube/STM32CubeProgrammer/bin/STM32_Programmer_CLI.exe")
    if official.is_file():
        return str(official)
    raise SystemExit("STM32_Programmer_CLI is not installed or not on PATH.")

def cli(*args):
    p = subprocess.run([programmer(),*args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       text=True, errors="replace", timeout=60)
    log = re.sub(r"\x1b\[[0-9;]*m","",p.stdout)
    if p.returncode or re.search(r"\bError\s*:",log,re.I):
        errors = [s.strip() for s in log.splitlines() if re.search("error|failed|not detected",s,re.I)]
        raise SystemExit("\n".join(errors[-3:]) + "\nRead failed. Do not unlock or erase the target.")
    return log

def check_model(log):
    if not re.search(r"Device\s+ID\s*:\s*0x0*423\b",log,re.I):
        raise SystemExit("Expected STM32F401xB/C, ID 0x423. Check connection and target.")
    if not re.search(r"Flash\s+size\s*:\s*256\s*(?:KBytes?|Ki?B)\b",log,re.I):
        raise SystemExit("Expected 256 KiB of flash. Check target and firmware protection.")
    if re.search(r"read.out protection is active|read protection enabled",log,re.I):
        raise SystemExit("Read protection reported. Do not unlock the target.")
    return True

def compare(first,second):
    if len(first) != SIZE or first != second:
        raise SystemExit("Incomplete or inconsistent reads. Do not flash.")
    sp,pc = struct.unpack_from("<II",first)
    if first == b"\xff"*SIZE:
        kind = "Main flash reads as erased (all FF)."
    elif first == b"\0"*SIZE:
        raise SystemExit("All zero read. Check protection and target before proceeding.")
    elif 0x20000000 < sp <= 0x20010000 and sp%4==0 and BASE < pc < BASE+SIZE and pc & 1:
        kind = "Non-empty flash with a plausible boot vector. Preserve this backup."
    else:
        kind = "Non-empty, unknown contents. Inspect the backup before any flash operation."
    return kind, hashlib.sha256(first).hexdigest()

def main():
    listing = cli("-l","st-link")
    count = len(re.findall(r"ST-?LINK\s+SN\s*:",listing,re.I))
    if count != 1:
        raise SystemExit("Need exactly one ST-LINK. Found: "+str(count)+". No target connection attempted.")
    check_model(cli(*CONNECT))
    print("STM32F401xB/C, 256 KiB. Reading main flash twice via SWD...")
    with tempfile.TemporaryDirectory(prefix="fcu-read-") as work:
        samples = []
        for i in range(2):
            path = Path(work)/f"read{i}.bin"
            check_model(cli(*CONNECT,"-u",hex(BASE),hex(SIZE),str(path)))
            if not path.is_file():
                raise SystemExit("No flash data returned. Do not flash.")
            samples.append(path.read_bytes())
        kind, digest = compare(*samples)
        folder = ROOT / "backups" / datetime.now().strftime("%Y%m%d-%H%M%S-%f")
        folder.mkdir(parents=True,exist_ok=False)
        save = folder/"FCU001V1_original.bin"
        save.write_bytes(samples[0])
        if hashlib.sha256(save.read_bytes()).hexdigest()!=digest:
            raise SystemExit("Disk verification failed.")
        (folder/"SHA256SUMS.txt").write_text(digest+"  "+save.name+"\n",encoding="ascii")
        print(kind)
        print("Two matching reads. Saved",save)
        print("SHA256",digest)

if __name__=="__main__":
    main()
