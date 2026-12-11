import json
import sys

sys.stdout.reconfigure(encoding="utf-8")
d = json.load(open(r"E:\PCIe\PCIePlatform\docs\spec\contract.json", encoding="utf-8"))
want = ("IOCTRL_DMA_READ", "IOCTRL_DMA_WRITE", "IOCTRL_READ_DWORDS",
        "IOCTRL_WRITE_DWORDS", "IOCTRL_READ_UPLOAD_DATA", "IOCTRL_UPLOAD_START")
for e in d["ioctls"]:
    if e["name"] in want:
        abi = e["abi"]
        print("%-26s method=%-16s direction=%-4s in.size=%-4s out.size=%-4s handler=%s" % (
            e["name"], e["method"], abi.get("direction"),
            abi["in"].get("size"), abi["out"].get("size"), e.get("handler")))
