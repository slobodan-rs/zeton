#!/usr/bin/env python3
"""Download game pictures for Zeton from a computer, for a console that is not online.

Scans the ROM folders on the SD card and saves the pictures where Zeton looks for them.
The SD card can be reached over FTP (ftpd, sys-ftpd) or mounted on this computer:

    zeton-art.py ftp://192.168.1.20:5000
    zeton-art.py ftp://user:pass@192.168.1.20:5000
    zeton-art.py /run/media/me/SWITCH

Options:
    --kind box|title|snap   picture kind (default: the one set in Zeton)
    --retry                 try again games that had no picture before
"""
import argparse
import ftplib
import io
import os
import re
import sys
import time
import urllib.parse
import urllib.request

# id: (thumbnail system, extensions, other folder names) -- as in Zeton's config.cpp
SYSTEMS = {
    "nes": ("Nintendo - Nintendo Entertainment System", "nes,fds,unf,unif,zip,7z", "famicom"),
    "snes": ("Nintendo - Super Nintendo Entertainment System", "sfc,smc,fig,swc,bs,zip,7z", "sfc,superfamicom"),
    "gb": ("Nintendo - Game Boy", "gb,zip,7z", ""),
    "gbc": ("Nintendo - Game Boy Color", "gbc,zip,7z", ""),
    "gba": ("Nintendo - Game Boy Advance", "gba,zip,7z", ""),
    "nds": ("Nintendo - Nintendo DS", "nds,zip,7z", ""),
    "n64": ("Nintendo - Nintendo 64", "n64,z64,v64,zip,7z", ""),
    "md": ("Sega - Mega Drive - Genesis", "md,gen,smd,bin,zip,7z", "genesis,megadrive,mega-drive"),
    "sms": ("Sega - Master System - Mark III", "sms,zip,7z", "master-system,mastersystem"),
    "gg": ("Sega - Game Gear", "gg,zip,7z", "game-gear,gamegear"),
    "pce": ("NEC - PC Engine - TurboGrafx 16", "pce,cue,chd,zip,7z", "pcengine,tg16,turbografx"),
    "psx": ("Sony - PlayStation", "cue,chd,pbp,m3u,iso", "ps1,playstation"),
    "arcade": ("FBNeo - Arcade Games", "zip,7z", "fbneo,mame"),
}
TYPES = ["Named_Boxarts", "Named_Titles", "Named_Snaps"]
ART_DIRS = ["config/zeton/boxart", "config/zeton/titles", "config/zeton/snaps"]
CACHE = os.path.join(os.path.expanduser("~"), ".cache", "zeton-art")
UA = {"User-Agent": "zeton-art/1"}


class Local:
    def __init__(self, root):
        self.root = root

    def _p(self, path):
        return os.path.join(self.root, path.lstrip("/"))

    def listdir(self, path):
        try:
            return [(e.name, e.is_dir()) for e in os.scandir(self._p(path))]
        except OSError:
            return None

    def read(self, path):
        try:
            with open(self._p(path), "rb") as f:
                return f.read()
        except OSError:
            return None

    def write(self, path, data):
        os.makedirs(os.path.dirname(self._p(path)), exist_ok=True)
        with open(self._p(path), "wb") as f:
            f.write(data)


class Ftp:
    def __init__(self, url):
        u = urllib.parse.urlparse(url)
        self.ftp = ftplib.FTP()
        self.ftp.connect(u.hostname, u.port or 21, timeout=30)
        self.ftp.login(urllib.parse.unquote(u.username or "anonymous"), urllib.parse.unquote(u.password or ""))
        self.made = set()

    def listdir(self, path):
        path = "/" + path.strip("/")
        try:
            return [(n, f.get("type") == "dir") for n, f in self.ftp.mlsd(path) if n not in (".", "..")]
        except ftplib.error_perm as e:
            if not str(e).startswith("500") and not str(e).startswith("502"):
                return None
        # no MLSD: a name is a folder if we can change into it
        try:
            names = [n.rsplit("/", 1)[-1] for n in self.ftp.nlst(path)]
        except ftplib.error_perm:
            return None
        out = []
        for n in names:
            try:
                self.ftp.cwd(path + "/" + n)
                out.append((n, True))
            except ftplib.error_perm:
                out.append((n, False))
        self.ftp.cwd("/")
        return out

    def read(self, path):
        buf = io.BytesIO()
        try:
            self.ftp.retrbinary("RETR /" + path.strip("/"), buf.write)
        except ftplib.error_perm:
            return None
        return buf.getvalue()

    def write(self, path, data):
        d = "/" + os.path.dirname(path.strip("/"))
        if d not in self.made:
            cur = ""
            for part in d.strip("/").split("/"):
                cur += "/" + part
                try:
                    self.ftp.mkd(cur)
                except ftplib.error_perm:
                    pass
            self.made.add(d)
        self.ftp.storbinary("STOR /" + path.strip("/"), io.BytesIO(data))


def get(url):
    try:
        with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=60) as r:
            return r.read()
    except urllib.error.HTTPError:
        return None


def thumb_name(s):
    return re.sub(r'[&*/:`<>?\\|"]', "_", s)


def match_key(name):
    # "Legend of Zelda, The - A Link (USA) [!]" -> "legendofzeldaalink"
    t = re.sub(r"\([^)]*\)|\[[^\]]*\]", "", name).lower()
    return "".join(w for w in re.split(r"[^a-z0-9]+", t) if w and w != "the")


def region_score(cand, rom):
    s = 4
    for i, r in enumerate(["USA", "World", "Europe", "Japan"]):
        if r in cand:
            s = i
            break
    for r in ["USA", "Europe", "Japan"]:
        if r in rom and r in cand:
            s -= 2
    for bad in ["(Beta", "(Proto", "(Demo", "(Sample", "(Pirate", "(Unl"]:
        if bad in cand:
            s += 10
    return s


def game_names(thumb_system):
    """Every game name the libretro database has for a system, cached for a month."""
    os.makedirs(CACHE, exist_ok=True)
    f = os.path.join(CACHE, thumb_system + ".txt")
    if os.path.exists(f) and time.time() - os.path.getmtime(f) < 30 * 86400:
        with open(f, encoding="utf-8") as fh:
            return fh.read().split("\n")
    names = []
    for s in ["no-intro", "redump", "fbneo-split"]:
        body = get("https://raw.githubusercontent.com/libretro/libretro-database/master/metadat/%s/%s.dat"
                   % (s, urllib.parse.quote(thumb_system)))
        if body:
            names = re.findall(r'\n\tname "([^"]*)"', body.decode("utf-8", "replace"))
            break
    with open(f, "w", encoding="utf-8") as fh:
        fh.write("\n".join(names))
    return names


def lookup(index, key, title):
    """Matching games with a penalty: 0 for the same name, 5 for a longer one ("FireRed" ->
    "FireRed Version"), a cut-off one ("... The Directo" -> "...") or the part before " - "
    ("Pepsiman - The Running Hero" -> "Pepsiman")."""
    found = [(n, 0) for n in index.get(key, [])]
    if len(key) >= 5:
        longer = [k for k in index if k.startswith(key) and k != key]
        if longer:
            found += [(n, 5) for n in index[min(longer, key=len)]]
        shorter = [k for k in index if key.startswith(k) and k != key and len(k) >= 0.7 * len(key)]
        if shorter:
            found += [(n, 5) for n in index[max(shorter, key=len)]]
    if " - " in title:
        found += [(n, 5) for n in index.get(match_key(title.split(" - ", 1)[0]), [])]
    return found


def candidates(index, names, base, title):
    v = [base] if base in names else []
    found = lookup(index, match_key(base), title)
    for n, _ in sorted(found, key=lambda f: region_score(f[0], base) + f[1]):
        if n not in v and len(v) < 4:
            v.append(n)
    if not v:
        v = [base] + [title + r for r in [" (USA)", " (World)", " (Europe)", " (USA, Europe)", " (Japan)"]]
    return v


def arcade_names():
    """romfs/arcade.txt: zip name -> game name, empty for BIOS sets."""
    f = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "romfs", "arcade.txt")
    m = {}
    if os.path.exists(f):
        with open(f, encoding="utf-8") as fh:
            for line in fh:
                k, _, v = line.rstrip("\n").partition("\t")
                m[k] = v
    return m


def read_ini(fs):
    data = fs.read("config/zeton/systems.ini")
    ini, sec = {}, None
    for line in (data or b"").decode("utf-8", "replace").splitlines():
        line = line.strip()
        if not line or line[0] in ";#":
            continue
        if line.startswith("[") and line.endswith("]"):
            sec = ini.setdefault(line[1:-1], {})
        elif "=" in line and sec is not None:
            k, v = line.split("=", 1)
            sec[k.strip()] = v.strip()
    return ini


def sd_path(p):
    return p[len("sdmc:"):].lstrip("/") if p.startswith("sdmc:") else p.lstrip("/")


def roms(fs, d, exts, depth=0):
    for name, is_dir in fs.listdir(d) or []:
        if name.startswith("."):
            continue
        if is_dir:
            if depth < 2:
                yield from roms(fs, d + "/" + name, exts, depth + 1)
        elif "." in name and name.rsplit(".", 1)[1].lower() in exts:
            yield name


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("sd", help="ftp://host:port or the SD card's folder")
    ap.add_argument("--kind", choices=["box", "title", "snap"])
    ap.add_argument("--retry", action="store_true")
    a = ap.parse_args()

    fs = Ftp(a.sd) if a.sd.startswith("ftp://") else Local(a.sd)
    ini = read_ini(fs)
    general = ini.get("general", {})
    kinds = ["box", "title", "snap"]
    kind = kinds.index(a.kind or general.get("art", "box"))
    roms_root = sd_path(general.get("roms_root", "sdmc:/roms"))

    got = missed = had = 0
    for sid, (thumbs, exts, alts) in SYSTEMS.items():
        conf = ini.get(sid, {})
        thumbs = conf.get("thumbnails", thumbs)
        exts = set(conf.get("extensions", exts).split(","))
        if conf.get("enabled") == "0" or not thumbs:
            continue
        dirs = [sd_path(conf["rom_dir"])] if "rom_dir" in conf else \
               [roms_root + "/" + d for d in [sid] + [x for x in alts.split(",") if x]]
        files = sorted({f for d in dirs for f in roms(fs, d, exts)})
        if not files:
            continue
        art = ART_DIRS[kind] + "/" + sid
        present = {n for n, _ in fs.listdir(art) or []}
        todo = []
        for f in files:
            base = f.rsplit(".", 1)[0]
            if base + ".png" in present or base + ".jpg" in present or (base + ".nf" in present and not a.retry):
                had += 1
            else:
                todo.append(base)
        print("%s: %d games, %d to look up" % (sid, len(files), len(todo)))
        if not todo:
            continue
        names = game_names(thumbs)
        index = {}
        for n in names:
            index.setdefault(match_key(n), []).append(n)
        nameset = set(names)
        raw = "https://raw.githubusercontent.com/libretro-thumbnails/%s/master/" % urllib.parse.quote(thumbs.replace(" ", "_"))
        arcade = arcade_names() if sid == "arcade" else {}
        for base in todo:
            if arcade.get(base.lower()) == "":
                continue  # a BIOS set
            name = arcade.get(base.lower(), base)
            title = re.split(r"[(\[]", name, maxsplit=1)[0].strip() or name
            png = None
            for t in [kind, (kind + 1) % 3, (kind + 2) % 3]:
                for n in candidates(index, nameset, name, title):
                    body = get(raw + TYPES[t] + "/" + urllib.parse.quote(thumb_name(n)) + ".png")
                    if body and body[:4] == b"\x89PNG":
                        png = body
                        break
                if png:
                    break
            if png:
                fs.write(art + "/" + base + ".png", png)
                got += 1
                print("  + " + base)
            else:
                fs.write(art + "/" + base + ".nf", b"")
                missed += 1
                print("  - " + base)
    print("done: %d downloaded, %d not found, %d already there" % (got, missed, had))


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(1)
