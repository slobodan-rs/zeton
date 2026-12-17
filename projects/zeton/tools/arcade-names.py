#!/usr/bin/env python3
"""Writes romfs/arcade.txt: "<zip name>\t<game name>" for every FBNeo set, from the libretro
database (box art is named after these). BIOS sets get no name, so Zeton leaves them out of the list.

    python3 tools/arcade-names.py [file.dat]
"""
import os
import re
import sys
import urllib.request

URL = "https://raw.githubusercontent.com/libretro/libretro-database/master/metadat/fbneo-split/FBNeo%20-%20Arcade%20Games.dat"
BIOS = {"neogeo", "neocdz", "pgm", "skns", "isgsm", "nmk004", "decocass", "bubsys", "cchip", "midssio",
        "ym2608", "namcoc69", "namcoc70", "namcoc75"}


def main():
    if len(sys.argv) > 1:
        with open(sys.argv[1], encoding="utf-8") as f:
            dat = f.read()
    else:
        dat = urllib.request.urlopen(URL).read().decode("utf-8")
    out = {}
    for block in dat.split("\ngame (")[1:]:
        name = re.search(r'\n\tname "([^"]*)"', block)
        rom = re.search(r"\n\trom \( name (\S+)\.zip ", block)
        if name and rom:
            out[rom.group(1)] = "" if rom.group(1) in BIOS else name.group(1)
    dst = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "romfs", "arcade.txt")
    with open(dst, "w", encoding="utf-8") as f:
        for k in sorted(out):
            f.write("%s\t%s\n" % (k, out[k]))
    print("%d sets -> %s" % (len(out), os.path.normpath(dst)))


if __name__ == "__main__":
    main()
