#!/usr/bin/env python3
"""Prepare isolated guard probe packer and verifier from phase11 tools."""
import hashlib
from pathlib import Path

base = Path("audio")
manifest = {}
for line in (base / "adsp.sha256").read_text().splitlines():
    digest, name = line.split()
    if hashlib.sha256((base / "fw" / name).read_bytes()).hexdigest() != digest:
        raise ValueError(name)
    manifest["lib/firmware/" + name] = digest
if len(manifest) != 10:
    raise ValueError("unexpected firmware count")

def change(text, old, new):
    if text.count(old) != 1:
        raise ValueError(old)
    return text.replace(old, new)

packer = Path("smp/pack.py").read_text()
packer = change(packer, '        ("TRAILER!!!",', '''        ("lib", 0o40555, b"", 0, 0),
        ("lib/firmware", 0o40555, b"", 0, 0),
        *((name, 0o100444, (Path("audio/fw") / Path(name).name).read_bytes(), 0, 0)
          for name in ''' + repr(sorted(manifest)) + '''),
        ("TRAILER!!!",''')
(base / "pack.py").write_text(packer)

v = Path("display/verify.py").read_text()
v = change(v, "def check_initrd(", "FW = " + repr(manifest) + "\n\ndef check_initrd(")
v = change(v, "decompress(data, 4 << 20)", "decompress(data, 13 << 20)")
v = change(v, 'elif name == "dev/console":', '''elif name in FW:
            require(mode == 0o100444 and hashlib.sha256(content).hexdigest() == FW[name],
                    "Wrong firmware " + name)
        elif name in ("lib", "lib/firmware"):
            require(mode == 0o40555 and size == 0, "Invalid library directory")
        elif name == "dev/console":''')
v = change(v, '"dev/console", "init"}', '"dev/console", "init", "lib", "lib/firmware"} | set(FW)')
v = change(v, "DRM NET CHR_DEV_SG", "DRM NETDEVICES INET IPV6 WIRELESS WLAN BT PACKET UNIX NETFILTER QCOM_Q6V5_MSS CHR_DEV_SG")
v = change(v, "    check_initrd(ramdisk,", '''    require(ra + align(r, page) <= 0x83400000, "ramdisk reaches splash")
    check_initrd(ramdisk,''')
v = change(v, '    print(f"PASS boot=', '''    for key in "NET QRTR QRTR_SMD QCOM_Q6V5_PAS QCOM_SMP2P QCOM_APR SND_SOC_MSM8996 SND_SOC_WCD9335".split():
        require("CONFIG_" + key + "=y" in lines, "Missing " + key)
    print(f"PASS boot=''')
(base / "verify.py").write_text(v)
