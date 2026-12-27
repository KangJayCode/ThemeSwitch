"""Inspect release PE architecture, subsystem, mitigations and imported DLL names."""
from pathlib import Path
import json
import struct
from PIL import Image
ROOT = Path(__file__).resolve().parents[1]
b = (ROOT / "ThemeSwitch.exe").read_bytes()
u16 = lambda offset: struct.unpack_from("<H", b, offset)[0]
u32 = lambda offset: struct.unpack_from("<I", b, offset)[0]
pe = u32(0x3c)
assert b[pe:pe+4] == b"PE\0\0"
o = pe + 24
machine = u16(pe+4)
count = u16(pe+6)
opt_size = u16(pe+20)
magic = u16(o)
sections = []
for n in range(count):
    sec = o + opt_size + n*40
    sections.append((u32(sec+12), max(u32(sec+8), u32(sec+16)), u32(sec+20)))
def file_offset(rva):
    for virtual, size, raw in sections:
        if virtual <= rva < virtual+size:
            return raw+rva-virtual
    raise ValueError(f"RVA {rva:x} not found")
imports = []
imp = u32(o+112+8) if magic == 0x20b else u32(o+96+8)
if imp:
    pos = file_offset(imp)
    while any(b[pos:pos+20]):
        name_pos = file_offset(u32(pos+12))
        imports.append(b[name_pos:b.index(0,name_pos)].decode("ascii"))
        pos += 20
result = {"sizeBytes": len(b), "machine": hex(machine), "peMagic": hex(magic),
    "subsystem": u16(o+68), "dllCharacteristics": hex(u16(o+70)), "importedDlls": imports}
result["iconSizes"] = {}
for path in sorted((ROOT / "assets").glob("*.ico")):
    with Image.open(path) as im:
        result["iconSizes"][path.name] = sorted([list(s) for s in im.ico.sizes()])
print(json.dumps(result, indent=2))
assert machine == 0x8664 and magic == 0x20b, "AMD64 expected"
assert result["subsystem"] == 2, "Windows GUI subsystem expected"
assert u16(o+70) & 0x160 == 0x160, "DEP/ASLR/high-entropy ASLR expected"
assert not any(x.lower().startswith(("vcruntime", "msvcp", "libstdc++", "libgcc", "python", "coreclr")) for x in imports)
(ROOT / "binary-inspection.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
