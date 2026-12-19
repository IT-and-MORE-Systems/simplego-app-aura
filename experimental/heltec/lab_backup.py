from ch13_lab import ROOT, backup, loader, require

PATH = ROOT/"results"/"ch13_single.dpapi"

if __name__ == "__main__":
    require(not PATH.exists(), "Backup already exists")
    with loader(purpose="verified-backup") as (stub, identity):
        data = backup(stub, identity, PATH)
        print("Verified double read and DPAPI readback", len(data))
        for pos in (0x1000, 0x8000, 0x10000):
            print(hex(pos), data[pos:pos+4].hex(), "empty", data[pos:pos+4096]==b"\xff"*4096)
        for pos in range(0x8000,0x9000,32):
            if data[pos:pos+2]!=b"\xaa\x50":
                break
            print("partition", data[pos+2:pos+4].hex(),hex(int.from_bytes(data[pos+4:pos+8],"little")),hex(int.from_bytes(data[pos+8:pos+12],"little")))
