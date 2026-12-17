"""Use MSVC from a Developer PowerShell. This harness has no device APIs."""
import hashlib,hmac,subprocess,tempfile,os
from pathlib import Path
root=Path(__file__).resolve().parent
tls=Path(os.environ.get("FCU_MBEDTLS",str(Path.home()/"STM32Cube/Repository/STM32Cube_FW_F4_V1.28.3/Middlewares/Third_Party/mbedTLS")))
with tempfile.TemporaryDirectory(prefix="bench-sim-") as d:
    tmp=Path(d)
    (tmp/"bench_key.h").write_text("static const uint8_t bench_key[32]={0};\n",encoding="ascii")
    subprocess.run(["cl","/nologo","/std:c11","/O2","/DFCU_NATIVE_TEST","/I"+str(root),"/I"+d,
        "/I"+str(tls/"include"),str(root/"test_controls.c"),str(tls/"library/sha256.c"),
        str(tls/"library/platform_util.c"),"/Fetest.exe"],cwd=d,check=True)
    packets=bytearray()
    for m in range(5):
        for seq in range(33):
            data=bytes([0xd2,m,36 if seq==32 else (35 if m else 0),0 if seq==32 else seq])
            packets+=data+hmac.digest(bytes(32),bytes(range(1,9))+data,hashlib.sha256)[:16]
    subprocess.run([str(tmp/"test.exe")],cwd=d,input=packets,check=True)
    subprocess.run(["cl","/nologo","/std:c11","/O2","/DFCU_NATIVE_TEST","/I"+str(root),"/I"+d,
        "/I"+str(tls/"include"),str(root/"test_remote.c"),str(tls/"library/sha256.c"),
        str(tls/"library/platform_util.c"),"/Feremote.exe"],cwd=d,check=True)
    frames=bytearray()
    for live,seq,throttle,yaw,roll,pitch,*profile in [
            (1,0,0,0,0,0),(1,1,50,0,0,0),(1,0,10,0,0,0),
            (0,0,0,0,0,0),(0,1,45,10,5,8),(1,2,45,10,5,8),
            (1,2,50,0,100,0),(1,3,50,0,0,100),(1,4,50,100,0,0),
            (1,2,0,0,0,0),(1,3,50,0,0,0),(0,2,50,-50,0,0),
            (0,3,0,0,0,0),(0,4,50,50,0,0),
            (1,3,50,0,-100,0),(1,4,50,0,0,100),(1,5,50,0,0,-100),
            (1,6,50,0,0,0),
            (0,0,0,0,0,0,0xf5),(0,1,100,0,0,0,0xf5),
            (1,0,0,0,0,0,0xf5),(1,1,100,0,0,0,0xf5),
            (1,2,0,0,0,0,0xf5),(1,3,50,0,0,0,0xf5),
            (1,0,20,0,0,0,0xf5)]:
        data=bytes([profile[0] if profile else 0xf3,live,seq,0,throttle,yaw & 255,roll & 255,pitch & 255])
        frames+=data+hmac.digest(bytes(32),bytes(range(1,9))+data,hashlib.sha256)[:12]
    subprocess.run([str(tmp/"remote.exe")],cwd=d,input=frames,check=True)
    import sys,struct
    sys.path.insert(0,str(root.parent))
    from ota_build import package,A,B
    for slot,other in ((A,B),(B,A)):
        exe=f"ota_{slot:x}.exe"
        subprocess.run(["cl","/nologo","/std:c11","/O2","/DOTA_TEST",f"/DAPP_SLOT={hex(slot)}u",
            "/I"+str(tls/"include"),str(root/"test_ota.c"),str(root.parent/"ota.c"),
            str(root.parent/"ota_auth.c"),str(tls/"library/sha256.c"),
            str(tls/"library/platform_util.c"),"/Fe"+exe],cwd=d,check=True)
        def proof(action,number):
            p=struct.pack("<BBI",0xf6,action,number)
            msg=b"FCUGATE1"+bytes(range(1,9))+struct.pack("<I",slot)+p
            return p+hmac.digest(bytes(32),msg,"sha256")[:14]
        def firmware(base,number):
            path=root.parent/"out"/"ota"/("A" if base==A else "B")/"FCU001V1_DRNTEST.bin"
            image=path.read_bytes() if path.is_file() else struct.pack("<II",0x20010000,base+0x201)+bytes(2048)
            return package(image,base,number,bytes(32))
        cur=firmware(slot,1)
        payload=firmware(other,2)
        flash=cur[48:].ljust(0xff00,b'\xff')+cur[:48]+struct.pack("<II",0x1357a13b,0x3c52b4c2)
        blob=flash.ljust(65536,b'\xff')+proof(1,2)+proof(2,1)+struct.pack("<I",len(payload))+payload
        subprocess.run([str(tmp/exe)],cwd=d,input=blob,check=True)
