"""Offline, build only. Works with the STM32CubeIDE GNU toolchain or GNU Arm on PATH."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import hashlib
import os
import re
import shutil
import struct
import subprocess
import tempfile
import secrets
import sys

HERE = Path(__file__).resolve().parent
ST = HERE.parent / "ST_Drone_FCU_F401" / "STM32 FW Project" / "Official release - 170120"
IDE = ST / "CubeIDE" / "STEVAL-FCU"
BSP = ST / "Drivers" / "BSP"
HAL = ST / "Drivers" / "STM32F4xx_HAL_Driver"
CMSIS = ST / "Drivers" / "CMSIS"
BLE = ST / "Middlewares" / "ST" / "STM32_BlueNRG"
HCI = BLE / "SimpleBlueNRG_HCI"
OUTPUT = HERE / "out"
TARGET = "FCU001V1_DRNTEST"
CPU = "-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard".split()

def compiler():
    explicit = os.getenv("ARM_GCC") or shutil.which("arm-none-eabi-gcc")
    if explicit:
        return str(Path(explicit).resolve())
    candidates = sorted(Path("C:/ST").glob("STM32CubeIDE_*/STM32CubeIDE/plugins/"
        "com.st.stm32cube.ide.mcu.externaltools.gnu-tools-for-stm32.*/tools/bin/arm-none-eabi-gcc.exe"))
    if not candidates:
        raise SystemExit("Set ARM_GCC to the full path of arm-none-eabi-gcc.")
    return str(candidates[-1])

components = "Common lsm6dsl lps22hb lis2mdl lis3mdl lsm303agr spbtlerf".split()
headers = [ST/"Inc", HAL/"Inc", HAL/"Inc/Legacy", CMSIS/"Include",
           CMSIS/"Device/ST/STM32F4xx/Include", BSP/"Board", BSP/"STEVAL_FCU001_V1",
           HCI/"includes", *(BSP/"Components"/sub for sub in components)]
sources = [HERE/"bench.c", ST/"Src/stm32f4xx_hal_msp.c", ST/"CubeIDE/startup_stm32f401xc.s",
           CMSIS/"Device/ST/STM32F4xx/Source/Templates/system_stm32f4xx.c",
           *sorted((BSP/"STEVAL_FCU001_V1").glob("steval_fcu001_v1*.c")),
           BLE/"Interface/bluenrg_itf_template.c", HCI/"hci/hci.c",
           *(HCI/"hci/controller"/("bluenrg_"+n+".c") for n in
              ["gap_aci","gatt_aci","hal_aci","l2cap_aci","utils"]),
           *(HCI/"utils"/(n+".c") for n in ["ble_list","gp_timer","osal"]),
           *(HAL/"Src"/("stm32f4xx_hal"+n+".c") for n in
             ["","_adc","_adc_ex","_cortex","_dma","_flash","_flash_ex","_gpio",
              "_pwr","_pwr_ex","_rcc","_rcc_ex","_spi"])]
for sub in components[1:]:
    for path in sorted((BSP/"Components"/sub).glob("*.c")):
        if path.stem.lower().endswith(("_driver","_driver_hl","spbtle_rf")):
            sources.append(path)

def setup_controls(root):
    # Use the SHA-256 implementation from the local STM32CubeF4 package.
    base = Path(os.environ.get("FCU_MBEDTLS", str(Path.home()/
        "STM32Cube/Repository/STM32Cube_FW_F4_V1.28.3/Middlewares/Third_Party/mbedTLS")))
    if not (base/"library/sha256.c").is_file():
        raise SystemExit("Set FCU_MBEDTLS to the STM32CubeF4 mbedTLS 2.x folder.")
    keyfile = HERE/"private"/"bench.key"
    keyfile.parent.mkdir(parents=True,exist_ok=True)
    if not keyfile.exists():
        with keyfile.open("xb") as f:
            f.write(secrets.token_bytes(32))
    key = keyfile.read_bytes()
    if len(key)!=32:
        raise SystemExit("Invalid local key file.")
    (root/"bench_key.h").write_text("static const uint8_t bench_key[32]={"+
        ",".join(map(str,key))+"};\n",encoding="ascii")
    return base

def main(controls=False,remote=False,slot=None):
    if slot is not None and (slot not in (0x08010000,0x08020000) or not remote):
        raise ValueError("Unknown slot")
    base=slot or 0x08000000
    controls = controls or remote
    output = OUTPUT/"remote" if remote else OUTPUT/"controls" if controls else OUTPUT
    if slot: output=OUTPUT/"ota"/("A" if slot==0x08010000 else "B")
    gcc = compiler()
    def tool(name):
        return gcc.replace("arm-none-eabi-gcc","arm-none-eabi-"+name)
    def run(*cmd):
        return subprocess.check_output(cmd, text=True, errors="replace", stderr=subprocess.STDOUT)
    print(run(gcc,"--version").splitlines()[0], flush=True)
    flags = [*CPU, "-std=gnu11","-Os","-DUSE_HAL_DRIVER","-DSTM32F401xC",
             "-ffunction-sections","-fdata-sections","-fcommon","-fno-strict-aliasing",
             "--specs=nano.specs", *("-I"+str(h) for h in headers)]
    with tempfile.TemporaryDirectory(prefix="fcu-v1-") as temp:
        root = Path(temp)
        inputs = list(sources)
        if controls:
            tls = setup_controls(root)
            flags += ["-DBENCH_CONTROLS", "-I"+str(root), "-I"+str(tls/"include")]
            inputs += [HERE/"bench_controls.c",tls/"library/sha256.c",tls/"library/platform_util.c"]
        if remote:
            flags += ["-DRC_MODE"]
            inputs += [HERE/"remote.c"]
        if slot:
            flags += ["-DOTA_MODE",f"-DAPP_SLOT=0x{slot:08x}u","-I"+str(HERE)]
            # Neither control nor update key may be embedded in a wireless package.
            (root/"bench_key.h").write_text('#include "ota.h"\n#define bench_key OUTPUT_KEY\n',encoding="ascii")
            inputs += [HERE/"ota.c",HERE/"ota_auth.c"]
            system=next(s for s in inputs if s.name=="system_stm32f4xx.c")
            code=system.read_text(encoding="latin-1")
            code,count=re.subn(r"(?m)^#define VECT_TAB_OFFSET\s+0x00\b",
                               f"#define VECT_TAB_OFFSET 0x{slot-0x8000000:x}",code)
            assert count==1
            relocated=root/system.name
            relocated.write_text(code,encoding="latin-1")
            inputs[inputs.index(system)]=relocated
        def compile_object(src):
            obj = root/(src.stem+".o")
            options = ["-Wall","-Wextra","-Werror"] if src.parent == HERE else []
            if src.suffix==".s":
                options = ["-x","assembler-with-cpp"]
            log = run(gcc,*flags,*options,"-c",src,"-o",obj)
            if log.strip():
                print(log)
            return obj
        assert len({s.stem for s in inputs}) == len(inputs)
        with ThreadPoolExecutor(max_workers=6) as pool:
            objs = list(pool.map(compile_object,inputs))
        elf = root/(TARGET+".elf")
        binary = elf.with_suffix(".bin")
        ihex = elf.with_suffix(".hex")
        # Keep the original ST memory layout. In newer binutils these arrays
        # otherwise mark the entire flash segment as writable in the ELF.
        layout = (IDE/"STM32F401VC_FLASH.ld").read_text(encoding="latin-1")
        if slot:
            layout,count=re.subn(r'ORIGIN = 0x8000000, LENGTH = 256K',
                                 f'ORIGIN = 0x{slot:08x}, LENGTH = 0xff00',layout)
            assert count==1
        if int(run(gcc,"-dumpversion").split(".")[0]) >= 12:
            layout = re.sub(r"(\.(?:preinit|init|fini)_array)\s*:",r"\1 (READONLY) :",layout)
        ld = root/"v1.ld"
        ld.write_text(layout,encoding="latin-1")
        print(run(gcc,*CPU,"-nostartfiles","--specs=nano.specs","-Wl,--gc-sections",
                  "-Wl,--wrap=LPS22HB_Set_I2C",
                  "-T",ld, *objs,"-Wl,--start-group","-lc","-lm",
                  "-Wl,--end-group","-o",elf))
        run(tool("objcopy"),"-O","binary",elf,binary)
        # Match the BIN's zero padding between aligned loadable sections.
        run(tool("objcopy"),"--gap-fill=0x00","-O","ihex",elf,ihex)
        print(run(tool("size"),elf))
        symbols = run(tool("nm"),elf)
        if re.search(r"HAL_TIM_|PWM|jo(y|i)data|[mM]otor|[Ff]light_[Cc]ontrol|rc_enable|init_remote",symbols):
            raise SystemExit("Unexpected control code in image")
        data = binary.read_bytes()
        sp,pc = struct.unpack_from("<II",data)
        assert sp==0x20010000 and base+1 <= pc < base+len(data) and pc&1
        assert 1024 < len(data) <= 256*1024 and b"DRNTEST" in data
        assert re.search(rf"^{base:08x} \w g_pfnVectors$", symbols, re.M)
        assert not re.search(r" T LPS22HB_Set_I2C$",symbols,re.M)
        for sym in ["__wrap_LPS22HB_Set_I2C","SysTick_Handler","EXTI4_IRQHandler","HAL_GPIO_EXTI_Callback",
                    "HCI_Event_CB","HAL_GPIO_LockPin","aci_gap_set_discoverable"]:
            assert re.search(r" T "+sym+"$",symbols,re.M), sym
        assert (" T bench_tick" in symbols) == controls
        assert (" T bench_command" in symbols) == controls
        assert (b"DRNTEST 2.0 / V1" in data) == (controls and not remote)
        assert (b"DRNTEST 3.0 / V1" in data) == (remote and not slot)
        assert (b"DRNTEST 3.1 / V1" in data) == bool(slot)
        if slot:
            assert len(data)<=0xff00 and (HERE/"private"/"bench.key").read_bytes() not in data
        assert (" T rc_tick" in symbols) == remote
        if controls:
            assert len(data) <= 65536
        output.mkdir(exist_ok=True,parents=True)
        with (output/"SHA256SUMS.txt").open("w",encoding="ascii") as manifest:
            for src in [elf,binary,ihex]:
                shutil.copyfile(src,output/src.name)
                print(hashlib.sha256(src.read_bytes()).hexdigest(), " "+src.name, file=manifest)
        print(f"Verified {len(data)} bytes, SP 0x{sp:08X}, reset 0x{pc:08X}.")
        print("Remote and bench modes." if remote else "Single-channel bench control enabled." if controls else "Telemetry only.")
        print(output/ihex.name)
        return data

if __name__=="__main__":
    try:
        if sys.argv[1:] not in ([],["--bench-controls"],["--remote"]):
            raise SystemExit("Usage: build.py [--bench-controls | --remote]")
        main("--bench-controls" in sys.argv,"--remote" in sys.argv)
    except subprocess.CalledProcessError as e:
        raise SystemExit(e.output)
