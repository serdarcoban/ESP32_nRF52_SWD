#!/usr/bin/env python3
# images/*.bin|img -> src/images_data.cpp (cihaza yazilacak imajlar programin icine gomulur).
# Kullanim:  python3 tools/gen_images.py   (images/ klasoru degisince yeniden calistir, sonucu commit et)
import hashlib, os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FILES = [  # (sembol, dosya)
    ("boot", "boot.bin"), ("boot_10", "boot_10.bin"),
    ("v4", "v4.img"), ("v4_10", "v4_10.img"),
    ("old", "old.img"), ("old_10", "old_10.img"),
    ("t_guard", "t_guard.img"), ("t_wdt", "t_wdt.img"),
]

out = ["// OTOMATIK URETILDI: tools/gen_images.py. Elle duzenleme.", '#include "images.h"', "namespace img {"]
for sym, fn in FILES:
    d = open(os.path.join(ROOT, "images", fn), "rb").read()
    out.append(f"// {fn}  {len(d)} bayt  sha256 {hashlib.sha256(d).hexdigest()}")
    out.append(f"static const uint8_t {sym}_data[] = {{")
    for i in range(0, len(d), 32):
        out.append(",".join(str(b) for b in d[i:i + 32]) + ",")
    out.append("};")
    out.append(f"const Blob {sym} = {{ {sym}_data, sizeof({sym}_data), \"{fn}\" }};")
out.append("}  // namespace img")
open(os.path.join(ROOT, "src", "images_data.cpp"), "w").write("\n".join(out) + "\n")
print("src/images_data.cpp yazildi")
