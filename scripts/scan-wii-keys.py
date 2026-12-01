"""EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

Are any of Dolphin's built-in Wii secret keys in a file (the GameCube core's object, the app's ELF or eboot.bin)?
scripts/build-gamecube-core.sh zeroes them (the GameCube needs none of them; the Wii is the owner's decision, for later):
the Wii's common keys (retail, RVT and the newer one), the SD card's key and Dolphin's default console private key - 5.
The keys are read here from Dolphin's own IOSC.cpp as git has it in the core's source tree (never written anywhere of
EmuSuNi's), and only how many of them each file holds is printed. The fake SELF (eboot.bin) keeps the program's
segments as they are, so a key in the image is found there too.
    python3 -I scripts/scan-wii-keys.py [--src <dolphin tree>] <file>...
    (default tree: $DOLPHIN_DIR, else ~/src/dolphin-libretro)
Exit status: 0 when no file holds any of them, 1 when one does, 2 when the keys can't be read from the tree."""
import os
import re
import subprocess
import sys


def keys_of(tree):
    src = subprocess.run(['git', '-C', tree, 'show', 'HEAD:Source/Core/Core/IOS/IOSC.cpp'], check=True,
                         capture_output=True).stdout.decode()
    keys = []
    for m in re.finditer(r'HANDLE_(?:COMMON_KEY|SD_KEY|NEW_COMMON_KEY)\] = \{TYPE_SECRET_KEY,\s*ObjectSubType::AES128,'
                         r'\s*\{\{([0-9A-Fa-fx,\s]+)\}\}', src):
        keys.append(bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})', m.group(1))))
    m = re.search(r'DEFAULT_PRIVATE_KEY = \{\{([0-9A-Fa-fx,\s]+)\}\}', src)
    if m:
        keys.append(bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})', m.group(1))))
    return keys


def main():
    args = sys.argv[1:]
    tree = os.environ.get('DOLPHIN_DIR', os.path.expanduser('~/src/dolphin-libretro'))
    if len(args) >= 2 and args[0] == '--src':
        tree, args = args[1], args[2:]
    if not args:
        sys.exit(__doc__)
    try:
        keys = keys_of(tree)
    except (OSError, subprocess.CalledProcessError) as e:
        print("scan-wii-keys: can't read IOSC.cpp from %s: %s" % (tree, e))
        return 2
    if len(keys) != 5 or not all(len(k) in (16, 30) for k in keys):
        print("scan-wii-keys: %d keys found in %s's IOSC.cpp, not the 5 expected" % (len(keys), tree))
        return 2
    found_any = False
    for path in args:
        data = open(path, 'rb').read()
        found = sum(1 for k in keys if k in data)
        found_any = found_any or found > 0
        print("%s: %s" % (path, "none of the 5 Wii keys" if not found else "%d of the 5 Wii keys FOUND" % found))
    return 1 if found_any else 0


sys.exit(main())
