"""Run Zephyr ztest without depending on a console or a physical board."""
import re
import subprocess
import threading

from fcu import BUILD, ROOT, require


def run():
    folder = BUILD / "qemu"
    subprocess.run(["west", "build", "-b", "qemu_cortex_m3", "-d", folder,
                    ROOT / "tests" / "protocol"], cwd=ROOT, check=True)
    cache = (folder / "CMakeCache.txt").read_text(encoding="utf-8")
    executable = re.search(r"^QEMU:FILEPATH=(.+)$", cache, re.M)
    require(executable, "Install QEMU for ARM in the Zephyr SDK")
    command = [executable[1], "-cpu", "cortex-m3", "-machine", "lm3s6965evb", "-nographic",
               "-monitor", "none", "-serial", "stdio", "-net", "none", "-no-reboot",
               "-kernel", folder / "zephyr" / "zephyr.elf"]
    passed = False
    # ztest prints its verdict and idles on this machine. Close only our child.
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, errors="replace") as proc:
        deadline = threading.Timer(30, proc.kill)
        deadline.start()
        try:
            for line in proc.stdout:
                print(line, end="")
                if "PROJECT EXECUTION" in line:
                    passed = "PROJECT EXECUTION SUCCESSFUL" in line
                    break
        finally:
            deadline.cancel()
            proc.terminate()
    require(passed, "Zephyr protocol tests failed or timed out")
