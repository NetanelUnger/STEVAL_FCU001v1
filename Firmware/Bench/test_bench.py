"""Offline checks only. No programmer or BLE access."""
import hashlib
from pathlib import Path
import struct
import unittest
import backup
import build

class BackupTests(unittest.TestCase):
    def test_model(self):
        sample = "Device ID   : 0x423\nFlash size : 256 KBytes"
        self.assertTrue(backup.check_model(sample))
        for bad in (sample.replace("423","431"),sample.replace("256","128"),sample+"\nRead protection enabled", ""):
            with self.assertRaises(SystemExit):
                backup.check_model(bad)

    def test_comparison(self):
        ff = b"\xff"*backup.SIZE
        image = struct.pack("<II",0x20010000,0x08001001)+ff[8:]
        self.assertIn("erased",backup.compare(ff,ff)[0])
        self.assertIn("boot vector",backup.compare(image,image)[0])
        self.assertEqual(backup.compare(image,image)[1],hashlib.sha256(image).hexdigest())
        for a,b in ((ff,image),(ff[:12],ff[:12]),(bytes(backup.SIZE),bytes(backup.SIZE))):
            with self.assertRaises(SystemExit):
                backup.compare(a,b)

class ImageTests(unittest.TestCase):
    def test_image_files(self):
        self.check_image(build.OUTPUT,b"DRNTEST 1.1 / V1")

    @unittest.skipUnless((build.OUTPUT/"controls").is_dir(),"Build with --bench-controls to test the optional image")
    def test_controls_image(self):
        self.check_image(build.OUTPUT/"controls",b"DRNTEST 2.0 / V2")

    @unittest.skipUnless((build.OUTPUT/"remote").is_dir(),"Build with --remote to test the remote image")
    def test_remote_image(self):
        self.check_image(build.OUTPUT/"remote",b"DRNTEST 3.0 / V2")

    def check_image(self,folder,version):
        manifest = (folder/"SHA256SUMS.txt").read_text().splitlines()
        self.assertEqual(len(manifest),3)
        for line in manifest:
            digest,name = line.split()
            self.assertEqual(hashlib.sha256((folder/name).read_bytes()).hexdigest(),digest)
        binary = (folder/(build.TARGET+".bin")).read_bytes()
        self.assertIn(version,binary)
        segments = {}
        base = 0
        finished = False
        for line in (folder/(build.TARGET+".hex")).read_text().splitlines():
            self.assertFalse(finished)
            self.assertEqual(line[0],":")
            record = bytes.fromhex(line[1:])
            self.assertEqual(sum(record)%256,0)
            length,offset,typ = struct.unpack(">BHB",record[:4])
            payload = record[4:-1]
            self.assertEqual(len(payload),length)
            if typ==4:
                base = int.from_bytes(payload,"big")<<16
            elif typ==0:
                for i,b in enumerate(payload):
                    addr = base+offset+i
                    self.assertTrue(backup.BASE<=addr<backup.BASE+backup.SIZE)
                    self.assertNotIn(addr,segments)
                    segments[addr] = b
            elif typ==1:
                finished = True
            elif typ==5:
                self.assertEqual(int.from_bytes(payload,"big"),struct.unpack_from("<I",binary,4)[0])
            else:
                self.fail("Unexpected HEX record type")
        self.assertTrue(finished)
        self.assertEqual(min(segments),backup.BASE)
        self.assertEqual(len(segments),len(binary))
        self.assertEqual(binary,bytes(segments[i] for i in range(backup.BASE,backup.BASE+len(binary))))
        self.assertIn(b"DRNTEST",binary)
        self.assertNotIn(bytes.fromhex("1bc5d5a5020036ace111010000800000"),binary)
        for index in (1,15,16+10):  # reset, SysTick and EXTI4 vectors
            vector = struct.unpack_from("<I",binary,index*4)[0]
            self.assertTrue(backup.BASE<vector<backup.BASE+len(binary) and vector&1)

if __name__=="__main__":
    unittest.main()
