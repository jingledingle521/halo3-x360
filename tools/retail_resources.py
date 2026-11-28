"""Copy the resource sections of the retail image (the title's SPA data and the Waves effect presets the sound
start-up asks XGetModuleSection for) into files, so the packager can attach them to the new XEX.
  retail_resources.py <retail/default.pe> <out dir>      prints one `name=path` line per resource
The table is the retail XEX's resource header (key 0x2FF): name, address, size. The unpacked image holds them at
address - base."""
import os, sys

BASE = 0x82000000
RESOURCES = (
    ("4D5307E6", 0x831DF900, 0x87810),
    ("radio_qn", 0x83270000, 0x491),
    ("mix_l360", 0x83270500, 0x210),
    ("occl_qn", 0x83270780, 0x449),
    ("obstr_qn", 0x83270C00, 0x437),
    ("01", 0x83280000, 0xA000),
    ("00", 0x83290000, 0x138),
)


def main():
    image = open(sys.argv[1], "rb").read()
    os.makedirs(sys.argv[2], exist_ok=True)
    for name, va, size in RESOURCES:
        data = image[va - BASE: va - BASE + size]
        if len(data) != size:
            raise SystemExit("retail image too short for resource " + name)
        path = os.path.join(sys.argv[2], name + ".bin").replace("\\", "/")
        open(path, "wb").write(data)
        # "01" is working memory: the game clears and fills it (cache_file_reset_security_globals), so it has to be
        # writable. Found in Xenia: the start-up stopped at the first write to it. "00" is kept writable with it.
        print("%s=%s%s" % (name, path, ",RW" if name in ("00", "01") else ""))


if __name__ == "__main__":
    main()
