"""Build two slot-specific OTA packages. The boot block stays on the PC."""
import argparse, hashlib, hmac, os, struct, subprocess, tempfile
from pathlib import Path
import build as b

ROOT=b.HERE
OUT=b.OUTPUT/"ota"
PRIVATE=ROOT/"private"
A,B=0x08010000,0x08020000

def package(image,base,version,key):
    data=image+b'\xff'*(-len(image)%16)
    assert 1024<=len(data)<=0xff00 and base in (A,B) and 0<version<0xffffffff
    meta=struct.pack("<4sIII",b'FCU1',base,version,len(data))
    return meta+hmac.digest(key,meta+data,"sha256")+data

def loader(keys):
    gcc=b.compiler()
    with tempfile.TemporaryDirectory(prefix="fcu-boot-") as tmp:
        d=Path(tmp)
        tls=b.setup_controls(d)
        (d/"ota_keys.h").write_text(
            'const unsigned char wired_keys[64] __attribute__((used,section(".keys")))={'+
            ','.join(map(str,keys))+'};\n',encoding="ascii")
        elf=d/"boot.elf"
        cmd=[gcc,*b.CPU,'-std=gnu11','-Os','-DSTM32F401xC','-ffreestanding','-fdata-sections',
            '-ffunction-sections','-fno-strict-aliasing','--specs=nano.specs','-nostartfiles',
            '-Wall','-Wextra','-Werror','-Wl,--gc-sections',
            *('-I'+str(h) for h in [d,tls/'include',*b.headers]),'-T',ROOT/'ota_boot.ld',
            ROOT/'ota_boot.c',ROOT/'ota_auth.c',tls/'library/sha256.c','-lc','-o',elf]
        subprocess.run(cmd,check=True)
        binary=d/'boot.bin'
        subprocess.run([gcc.replace("arm-none-eabi-gcc","arm-none-eabi-objcopy"),"-O","binary",
                        "--gap-fill","0xff",elf,binary],check=True)
        blob=binary.read_bytes()
        sp,pc=struct.unpack_from("<II",blob)
        assert sp==0x20010000 and 0x08000041<=pc<0x08003f00 and pc%2
        assert len(blob)==0x3f40 and blob[-64:]==keys
        print(f'Bootstrap entry 0x{pc:08x}, reserved sector 0')
        return blob

def save(path,data):
    temp=path.with_suffix(path.suffix+'.tmp')
    temp.write_bytes(data)
    temp.replace(path)
    print(path.name,len(data),hashlib.sha256(data).hexdigest())

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--version',type=int,required=True)
    parser.add_argument('--initial',action='store_true',help='create initial SWD recovery files too')
    args=parser.parse_args()
    if not 0<args.version<0xffffffff or (args.initial and args.version!=1):
        parser.error("Use version 1 for installation, then increase with each update")
    signing=PRIVATE/'ota.key'
    if not (PRIVATE/'bench.key').is_file():raise SystemExit("Missing local bench key")
    if args.initial and not signing.exists():
        with signing.open('xb') as f:f.write(os.urandom(32))
    if not signing.exists():raise SystemExit("Missing OTA key. Restore the original key.")
    key=signing.read_bytes()
    controls=(PRIVATE/'bench.key').read_bytes()
    assert len(controls)==len(key)==32 and key!=controls
    OUT.mkdir(exist_ok=True,parents=True)
    if args.initial:
        boot=loader(controls+key)
        save(OUT/"wired_boot.bin",boot)
    results={}
    for letter,base in [('A',A),('B',B)]:
        data=b.main(remote=True,slot=base)
        blob=package(data,base,args.version,key)
        assert key not in blob and controls not in blob
        results[letter]=blob
    if args.initial:
        first=results["A"]
        installed=first[48:].ljust(0xff00,b'\xff')+first[:48]+struct.pack('<II',0x1357a13b,0x3c52b4c2)
        save(OUT/"wired_A.bin",installed)
    else:
        directory=OUT/"release"
        directory.mkdir(exist_ok=True)
        for letter,blob in results.items():
            save(directory/(letter+'.fcu'),blob)

if __name__=='__main__':main()
