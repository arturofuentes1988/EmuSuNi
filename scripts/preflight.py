#!/usr/bin/env python3
"""The checks that cost seconds, before a build that costs many minutes (01.97).

01.95 compiled everything and then failed at its link: src/JackSparrowUi.cpp was in the tree, src/Menu.cpp called it,
and CMakeLists.txt didn't name it. scripts/build.sh runs this first (EMUSUNI_PREFLIGHT=0 skips it):

  preflight.py                  the sources, the languages, the tree (below): a second or two, reads only
  preflight.py --stage <dir>    a staged package's loose files (scripts/package.sh runs it: a PKG keeps every file in
                                whole 64 KiB blocks, so many small files cost far more than their bytes - 01.96's
                                Dolphin Sys folder, 728 files of 1.2 MB, took 46 MB)
  preflight.py --variants       compile-checks (-fsyntax-only, the build's own commands from `ninja -t compdb`) the
                                app's sources with each optional console's macro the other way round: a block inside
                                #ifdef EMUSUNI_VITA that the build at hand never compiles, or code outside it that
                                needs it (01.91: s_motion_vita). In WSL, minutes, under the heavy-job lock.

The quick checks:
  1. Every src/**/*.cpp is named in CMakeLists.txt (or matched by one of its GLOBs, which must say CONFIGURE_DEPENDS),
     and every source it names exists.
  2. A header a built source includes whose .cpp exists is built too (the 01.95 case, with the file that needs it).
  3. Every port/ source is named in CMakeLists.txt, the toolchain files or a core's build script.
  4. The twelve languages: each src/<code>-emusuni.txt has es-emusuni.txt's lines (the same English, in order), and
     each <code>.ini ends with its source's lines (else scripts/make-lang.py wasn't run after an edit).
  5. Stray files in the tree (empty files a mistyped shell command left).
  6. (01.99, the owner: "quisiera que las últimas versiones de emusuni sean retrocompatibles con las versiones
     anteriores, me refiero a que pueda entrar a una sala de una versión inferior, que siempre sea esa la regla")
     Online play's promise - a newer version joins an older one's room whenever the match is the same, and only the
     consoles' levels (src/NetplayProtocol.h's NetLevel) say it:
     a. every console RulesFor plays online has a level, is in NET_CONSOLES, and NET_LEVEL_HISTORY's last line of it
        is its level;
     b. what makes each one's match - its core's build script, its source checkout's commit (~/src, when there),
        RulesFor - is as scripts/netlevels.txt recorded it for that level: a change without a level raised is an
        error (raise it, or record that the match stays the same: --netlevels-record <console> "why");
     c. the rule itself, compiled and run (g++, a second): an app of each published version, as it says itself, plays
        with this one exactly where their levels agree - Choose Together's and the link cables' too.

  preflight.py --netlevels-record <console|all> "why"   records 6b's fingerprints now (scripts/netlevels.txt), with
                                                          the why - after a level raised, or a change that plays the
                                                          same frames (a speed change): the build checks them again

Exit 1 on an error (warnings alone: 0). Messages name the file and what to do.
"""
import glob
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
SOURCE_EXT = (".cpp", ".c", ".cc", ".S")
# Sources that are in the tree and deliberately in no build: path -> why.
NOT_BUILT = {
    # (17-11, the performance specialist's sceKernelDelayThread(0) answered inside the recompiler: written and
    # committed, never wired into scripts/build-vita-core.sh. The PS Vita specialist's to wire or to remove.)
    "port/ps4_vita_native_more.cpp": "not wired into the PS Vita core yet",
}
# Optional consoles' macros for --variants (scripts/build.sh's with-...). MUGEN is out since 01.82: not checked.
VARIANT_MACROS = ["VITA", "GAMECUBE", "OPENBOR", "GBLINK", "SATURN"]

errors = []
warnings = []


def rel(path):
    return os.path.relpath(path, ROOT).replace("\\", "/")


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def error(text):
    errors.append(text)


def warn(text):
    warnings.append(text)


# ---- 1-3: the sources ----
def cmake_sources():
    """(the sources CMakeLists.txt and the toolchain files name, those its GLOBs match, the GLOBs' problems)."""
    text = read(os.path.join(ROOT, "CMakeLists.txt"))
    text = "\n".join(line.split("#", 1)[0] for line in text.split("\n"))  # (comments name files too)
    named = set(re.findall(r"(?<![\w/.-])((?:src|port)/[\w./+-]+\.(?:cpp|cc|c|S))(?![\w.])", text))
    globbed = set()
    for body in re.findall(r"file\s*\(\s*GLOB(?:_RECURSE)?\s+\w+\s+([^)]*)\)", text):
        patterns = [p for p in body.split() if "/" in p]
        own = [p.replace("${CMAKE_CURRENT_SOURCE_DIR}/", "") for p in patterns
               if p.startswith(("${CMAKE_CURRENT_SOURCE_DIR}/src/", "${CMAKE_CURRENT_SOURCE_DIR}/port/", "src/",
                                "port/"))]
        if not own:
            continue  # (another tree's: a core's or a library's sources)
        if "CONFIGURE_DEPENDS" not in body:
            error("CMakeLists.txt: the GLOB over %s has no CONFIGURE_DEPENDS: a new file there isn't built until "
                  "cmake runs again" % ", ".join(own))
        for pattern in own:
            for path in glob.glob(os.path.join(ROOT, pattern)):
                globbed.add(rel(path))
    return named, globbed


def tree_sources(folder, skip_dirs):
    out = []
    for base, dirs, files in os.walk(os.path.join(ROOT, folder)):
        dirs[:] = [d for d in dirs if d not in skip_dirs]
        for name in files:
            if name.endswith(SOURCE_EXT):
                out.append(rel(os.path.join(base, name)))
    return sorted(out)


def check_sources():
    named, globbed = cmake_sources()
    built = named | globbed
    for path in sorted(named):
        if not os.path.exists(os.path.join(ROOT, path)):
            error("CMakeLists.txt names %s, which isn't in the tree" % path)
    # 1. src/: everything but tests and the third-party folder's own extras (those are named when they are built).
    for path in tree_sources("src", {"test", "tests", "third_party", "shaders"}):
        if path not in built and path not in NOT_BUILT:
            error("%s is in no build: add it to CMakeLists.txt (target_sources(emusuni PRIVATE %s)), or to NOT_BUILT "
                  "in scripts/preflight.py with the reason" % (path, path))
    # 2. A built source's own headers whose .cpp exists.
    include = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
    for path in sorted(built):
        full = os.path.join(ROOT, path)
        if not os.path.exists(full) or not path.startswith("src/"):
            continue
        for header in include.findall(read(full)):
            stem = os.path.splitext(header)[0]
            for folder in (os.path.dirname(path), "src"):
                source = os.path.normpath(os.path.join(folder, stem + ".cpp")).replace("\\", "/")
                if os.path.exists(os.path.join(ROOT, source)) and source not in built and source not in NOT_BUILT:
                    error("%s includes %s, and %s is in no build: the link would fail on its functions" %
                          (path, header, source))
                    break
    # 3. port/: CMakeLists.txt, the toolchain, or a core's build script (the PS Vita's glue is built with its core).
    scripts = ""
    for script in glob.glob(os.path.join(HERE, "build*.sh")) + glob.glob(os.path.join(ROOT, "toolchain", "*")):
        if os.path.isfile(script):
            scripts += read(script)
    for path in tree_sources("port", {"third_party", "mugen", "vita-openssl"}):
        if path in built or path in NOT_BUILT:
            continue
        if os.path.basename(path) not in scripts:
            error("%s is in no build: neither CMakeLists.txt nor a scripts/build-*.sh names it" % path)
    return len(built)


# ---- 4: the languages ----
def check_languages():
    lang = os.path.join(ROOT, "assets", "xmb", "lang")
    reference_path = os.path.join(lang, "src", "es-emusuni.txt")
    if not os.path.exists(reference_path):
        warn("no assets/xmb/lang/src/es-emusuni.txt: the languages weren't checked")
        return 0
    reference = read(reference_path).split("\n")
    codes = sorted(os.path.basename(p)[:-len("-emusuni.txt")]
                   for p in glob.glob(os.path.join(lang, "src", "*-emusuni.txt")))
    for code in codes:
        name = "assets/xmb/lang/src/%s-emusuni.txt" % code
        mine = read(os.path.join(lang, "src", code + "-emusuni.txt")).split("\n")
        if len(mine) != len(reference):
            error("%s has %d lines, es-emusuni.txt %d: a text added to one language goes in all twelve" %
                  (name, len(mine), len(reference)))
        said = 0
        for number, (r, m) in enumerate(zip(reference, mine), 1):
            comment = r.startswith("#") or not r.strip()
            if comment:
                bad = r != m and "a comment or blank line differs from es-emusuni.txt's"
            elif " = " not in m:
                bad = "no ' = '"
            elif m.split(" = ", 1)[0] != r.split(" = ", 1)[0]:
                bad = "its English differs from es-emusuni.txt's line (%s)" % r.split(" = ", 1)[0][:60]
            elif not m.split(" = ", 1)[1].strip():
                bad = "no translation"
            else:
                bad = False
            if bad:
                error("%s:%d: %s" % (name, number, bad))
                said += 1
                if said == 3:
                    error("%s: ... (the first three only; scripts/make-lang.py says the rest)" % name)
                    break
        # The .ini is the first part (keys.txt with src/<code>.txt) and then these lines as they are.
        ini_path = os.path.join(lang, code + ".ini")
        if not os.path.exists(ini_path):
            error("assets/xmb/lang/%s.ini isn't there: run scripts/make-lang.py" % code)
            continue
        ini = read(ini_path).rstrip("\n").split("\n")
        tail = [l for l in mine]
        while tail and tail[-1] == "":
            tail.pop()
        if ini[-len(tail):] != tail:
            error("assets/xmb/lang/%s.ini doesn't end with src/%s-emusuni.txt's lines: run scripts/make-lang.py (in "
                  "WSL, with fontenv and /root/noto) after editing the texts" % (code, code))
    return len(codes)


# ---- 5: the tree ----
def check_tree():
    try:
        out = subprocess.run(["git", "-C", ROOT, "ls-files", "--others", "--exclude-standard", "--", ".", ":!local",
                              ":!out", ":!site"],
                             capture_output=True, text=True, timeout=60).stdout
    except (OSError, subprocess.SubprocessError):
        return
    for path in out.split("\n"):
        if not path or path.endswith("/"):
            continue
        full = os.path.join(ROOT, path)
        odd_name = bool(re.search(r"[()<>|&;*?]", os.path.basename(path)))
        try:
            empty = os.path.isfile(full) and os.path.getsize(full) == 0
        except OSError:
            continue
        if empty or odd_name:
            warn("%s: %s, not in git - a mistyped command's leftover? (delete it if so)" %
                 (path, "an empty file" if empty else "an odd name"))
    # (And the empty files that did get into git: scripts/mem went into v00.25's commit that way.)
    try:
        tracked = subprocess.run(["git", "-C", ROOT, "ls-files", "--", "scripts", "src", "port", "toolchain"],
                                 capture_output=True, text=True, timeout=60).stdout
    except (OSError, subprocess.SubprocessError):
        return
    for path in tracked.split("\n"):
        full = os.path.join(ROOT, path)
        if path and os.path.isfile(full) and os.path.getsize(full) == 0 and not path.endswith((".gitkeep", "__init__.py")):
            warn("%s: an empty file in git - a mistyped command's leftover? (git rm it if so)" % path)


# ---- --stage: a staged package's loose files ----
def check_stage(stage):
    block = 65536
    folders = {}
    for base, _, files in os.walk(stage):
        for name in files:
            path = os.path.join(base, name)
            size = os.path.getsize(path)
            parts = os.path.relpath(path, stage).replace("\\", "/").split("/")
            key = "/".join(parts[:3]) if len(parts) > 3 else "/".join(parts[:-1]) or "."
            entry = folders.setdefault(key, [0, 0, 0])
            entry[0] += 1
            entry[1] += size
            entry[2] += (size + block - 1) // block * block
    total = [sum(v[i] for v in folders.values()) for i in range(3)]
    print("preflight: stage %s: %d files, %.1f MB of bytes, %.1f MB in the package's 64 KiB blocks" %
          (stage, total[0], total[1] / 1048576, total[2] / 1048576))
    for key, (count, size, rounded) in sorted(folders.items(), key=lambda kv: kv[1][1] - kv[1][2]):
        wasted = rounded - size
        if count >= 40 and wasted >= 2 * 1048576:
            warn("stage: %s has %d loose files: %.1f MB of bytes take %.1f MB of the package (%.1f MB lost to the 64 "
                 "KiB blocks) - one zip the app reads or unpacks would give them back (scripts/make-asset-pack.py)" %
                 (key, count, size / 1048576, rounded / 1048576, wasted / 1048576))
    if not os.path.exists(os.path.join(stage, "eboot.bin")):
        error("stage: no eboot.bin in %s" % stage)


# ---- --variants: each optional console's macro the other way round ----
def check_variants(build):
    import concurrent.futures
    import fcntl
    import json
    import shlex

    lock = open("/root/heavy-job.lock", "w") if os.path.isdir("/root") else None
    if lock and os.environ.get("EMUSUNI_PREFLIGHT_NOLOCK") != "1":
        print("preflight: waiting for the heavy-job lock...")
        fcntl.flock(lock, fcntl.LOCK_EX)
    db = json.loads(subprocess.run(["ninja", "-C", build, "-t", "compdb"], capture_output=True, text=True,
                                   check=True).stdout)
    jobs = []
    for entry in db:
        path = entry["file"].replace("\\", "/")
        if "/src/" not in path or " -MD -MT " not in entry["command"] or not os.path.exists(path):
            continue
        if not os.path.abspath(path).startswith(os.path.abspath(os.path.join(ROOT, "src"))):
            continue
        text = read(path)
        command = entry["command"].split(" -MD -MT ")[0]
        for macro in VARIANT_MACROS:
            if not re.search(r"\bEMUSUNI_%s\b" % macro, text):
                continue
            defined = re.search(r"(?:^|\s)-DEMUSUNI_%s(?:=\S*)?(?=\s|$)" % macro, command) is not None
            if defined:
                flipped = re.sub(r"(?:^|\s)-D\\?\"?EMUSUNI_%s\w*(?:=\S*)?(?=\s|$)" % macro, " ", command)
                label = "without EMUSUNI_%s" % macro
            else:
                flipped = command + " -DEMUSUNI_%s=1" % macro
                label = "with EMUSUNI_%s" % macro
            jobs.append((rel(path), label, flipped + " -fsyntax-only " + shlex.quote(path)))
    print("preflight: %d compile checks (%s), %d at a time" %
          (len(jobs), ", ".join(VARIANT_MACROS), int(os.environ.get("EMUSUNI_JOBS", "4"))))

    def run(job):
        path, label, command = job
        done = subprocess.run(command, shell=True, cwd=build, capture_output=True, text=True)
        return path, label, done.returncode, done.stderr

    with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("EMUSUNI_JOBS", "4"))) as pool:
        for path, label, code, stderr in pool.map(run, jobs):
            if code != 0:
                first = [l for l in stderr.split("\n") if "error" in l][:3]
                error("%s doesn't compile %s:\n    %s" % (path, label, "\n    ".join(first) or stderr[:300]))
            else:
                print("  ok: %s %s" % (path, label))


# ---- 6. Online play's promise (01.99) ----
NETLEVELS = os.path.join(HERE, "netlevels.txt")
# What makes each console's match beside RulesFor: its core's build script(s) in the repo, its source checkout(s) in
# ~/src (Snes9x and FCEUmm: CMakeLists.txt builds them from there). Choose Together: its messages (Netplay.cpp) and the
# chosen game's console's own.
NET_INPUTS = {
    "nes": ([], ["fceumm"]),
    "snes": ([], ["snes9x"]),
    "md": (["scripts/build-gpgx-core.sh"], ["Genesis-Plus-GX"]),
    "sms": (["scripts/build-gpgx-core.sh"], ["Genesis-Plus-GX"]),
    "gg": (["scripts/build-gpgx-core.sh"], ["Genesis-Plus-GX"]),
    "sg1000": (["scripts/build-gpgx-core.sh"], ["Genesis-Plus-GX"]),
    "pce": (["scripts/build-beetle-cores.sh"], ["beetle-pce-fast-libretro"]),
    "atari2600": (["scripts/build-atari-cores.sh"], ["stella"]),
    "atari7800": (["scripts/build-atari-cores.sh"], ["prosystem-libretro"]),
    "arcade": (["scripts/build-arcade-core.sh"], ["FBNeo"]),
    "gblink": (["scripts/build-gblink-core.sh"], ["SameBoy"]),
    "gbalink": (["scripts/build-gba-core.sh"], ["mgba"]),
    "*": ([], []),
    # (02.00, for testers) SwanStation; Mupen64Plus-Next with ParaLLEl-RDP and ParaLLEl-RSP in its tree.
    "ps1": (["scripts/build-ps1-core.sh"], ["swanstation"]),
    "n64": (["scripts/build-n64-core.sh"], ["mupen64plus-next"]),
}
RULE_TEST = r"""
#include <cstdio>
#include "NetplayProtocol.h"
using namespace NetProto;
int main()
{
  int fails = 0, checked = 0;
  const std::string now = "99.99";
  const NetCaps ours = ThisNetCaps();
  std::vector<std::string> versions;
  for (const NetLevelSince& e : NET_LEVEL_HISTORY)
  {
    if (std::find(versions.begin(), versions.end(), e.published) == versions.end())
      versions.push_back(e.published);
  }
  for (const std::string& old_version : versions)
  {
    // An app of that published version as it says itself: its levels of the consoles it played (Choose Together's
    // never said before 01.99).
    NetCaps old;
    old.known = true;
    for (const char* x : NET_CONSOLES)
    {
      const int level = LevelIn(x, old_version);
      if (level > 0 && std::string(x) != TOGETHER)
        old.levels.emplace_back(x, static_cast<uint8_t>(level));
    }
    for (const char* c : NET_CONSOLES)
    {
      const bool same = LevelIn(c, old_version) > 0 && LevelIn(c, old_version) == NetLevel(c);
      const bool joins = PlayTogether(c, old_version, old, now, ours);                 // the server's Join
      const bool listed = CanJoinRoom(old_version, c, old.Level(c), now);              // the app's list
      const bool listed_old_server = CanJoinRoom(old_version, c, 0, now);              // a server before 01.99
      checked++;
      if (joins != same || listed != same || listed_old_server != same)
      {
        std::printf("online play's rule: %s in a room of EmuSuNi %s: levels %d / %d, joins %d, listed %d %d\n", c,
                    old_version.c_str(), LevelIn(c, old_version), NetLevel(c), joins, listed, listed_old_server);
        fails++;
      }
      // (02.00) The server makes that version's rooms of the consoles it played; one newer than it said by a modified
      // app of it (23-11's "Gab": PS1 rooms "of v00.24 / 00.25") is neither made, joined nor listed as playable.
      checked++;
      NetCaps fake = old;
      fake.levels.emplace_back(c, static_cast<uint8_t>(NetLevel(c)));
      if (LevelIn(c, old_version) > 0 && !CanCreateRoom(c, old_version, old))
      {
        std::printf("online play's rule: the server doesn't make EmuSuNi %s's %s rooms\n", old_version.c_str(), c);
        fails++;
      }
      std::string first;  // (the console's first published version, read here: not ConsoleAfter's own answer)
      for (const NetLevelSince& e : NET_LEVEL_HISTORY)
      {
        if (first.empty() && std::string(c) == e.console)
          first = e.published;
      }
      if (std::string(c) != TOGETHER && !first.empty() && VersionBefore(old_version, first) &&
          (CanCreateRoom(c, old_version, fake) || PlayTogether(c, old_version, fake, now, ours) ||
           CanJoinRoom(old_version, c, NetLevel(c), now)))
      {
        std::printf("online play's rule: %s said by a modified EmuSuNi %s is played\n", c, old_version.c_str());
        fails++;
      }
    }
  }
  // (02.00) v00.23's Choose Together (no level of it said, none in the history) and its consoles: made as ever; a
  // console no version plays, said by none: not made.
  checked++;
  if (!CanCreateRoom(TOGETHER, "00.23", OldNetCaps("00.23")) || !CanCreateRoom("nes", "00.23", OldNetCaps("00.23")) ||
      CanCreateRoom("nonesuch", now, ours))
  {
    std::printf("online play's rule: v00.23's rooms not made, or a console of none made\n");
    fails++;
  }
  for (const char* c : NET_CONSOLES)
  {
    if (NetLevel(c) <= 0 || LevelIn(c, now) != NetLevel(c))
    {
      std::printf("online play's rule: %s's level %d, the history's last %d\n", c, NetLevel(c), LevelIn(c, now));
      fails++;
    }
  }
  std::printf("%d %d\n", checked, fails);
  return fails ? 1 : 0;
}
"""


def sha12(data):
    import hashlib
    return hashlib.sha256(data).hexdigest()[:12]


def function_body(text, signature):
    at = text.find(signature)
    if at < 0:
        return None
    open_at = text.find("{", at)
    depth = 0
    for i in range(open_at, len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[open_at:i + 1]
    return None


def net_levels():
    """NetLevel's levels, NET_CONSOLES and NET_LEVEL_HISTORY, read from src/NetplayProtocol.h."""
    proto = read(os.path.join(ROOT, "src/NetplayProtocol.h"))
    names = dict(re.findall(r'constexpr char (\w+)\[\] = "([^"]+)";', proto))
    def value(token):
        token = token.strip()
        return token[1:-1] if token.startswith('"') else names.get(token, token)
    levels = {}
    body = function_body(proto, "inline int NetLevel(const std::string& console)") or ""
    for cond, level in re.findall(r"if \((.*?)\)\s*return (\d+);", body, re.S):
        for token in re.findall(r'console == ("[^"]+"|\w+)', cond):
            levels[value(token)] = int(level)
    array = re.search(r"NET_CONSOLES\[\] = \{(.*?)\};", proto, re.S)
    consoles = [value(t) for t in re.findall(r'"[^"]+"|\b[A-Z][A-Z0-9_]+\b', array.group(1))] if array else []
    history = [(value(c), int(l), pub, test) for c, l, pub, test in
               re.findall(r'\{("[^"]+"|\w+), (\d+), "([\d.]+)", "([\d.]+)"\}',
                          (re.search(r"NET_LEVEL_HISTORY\[\] = \{(.*?)\n\};", proto, re.S) or [None, ""])[1]
                          if re.search(r"NET_LEVEL_HISTORY\[\] = \{(.*?)\n\};", proto, re.S) else "")]
    return levels, consoles, history


def net_fingerprints(console, rules):
    scripts, checkouts = NET_INPUTS.get(console, ([], []))
    script = "-"
    if scripts:
        script = sha12(b"".join(open(os.path.join(ROOT, f), "rb").read() for f in scripts))
    commit = "-"
    if checkouts:
        commits = []
        for c in checkouts:
            src = os.path.join(os.path.expanduser("~/src"), c)
            got = subprocess.run(["git", "-C", src, "rev-parse", "HEAD"], capture_output=True, text=True) \
                if os.path.isdir(src) else None
            commits.append(got.stdout.strip()[:12] if got and got.returncode == 0 else "?")
        commit = ",".join(commits)
    return script, commit, rules


def read_netlevels():
    recorded = {}
    if os.path.exists(NETLEVELS):
        for line in read(NETLEVELS).splitlines():
            words = line.split()
            if len(words) >= 5 and not line.startswith("#"):
                recorded[words[0]] = (int(words[1]), words[2], words[3], words[4])
    return recorded


def check_netplay():
    levels, consoles, history = net_levels()
    if not levels or not consoles or not history:
        error("src/NetplayProtocol.h: NetLevel, NET_CONSOLES or NET_LEVEL_HISTORY not found (preflight.py reads them)")
        return
    netplay = read(os.path.join(ROOT, "src/Netplay.cpp"))
    rules_body = function_body(netplay, "Rules RulesFor(const std::string& key)") or ""
    online = set()
    for token in re.findall(r'key == ("[^"]+"|NetProto::\w+)', rules_body):
        online.add(token[1:-1] if token.startswith('"') else
                   dict(re.findall(r'constexpr char (\w+)\[\] = "([^"]+)";',
                                   read(os.path.join(ROOT, "src/NetplayProtocol.h")))).get(token.split("::")[1]))
    # a. Every console played online has a level, said by the app, and the history ends at it.
    for console in sorted(online | {"*"}):
        if levels.get(console, 0) <= 0:
            error("online play: %s is played online (RulesFor) but has no level in NetLevel (src/NetplayProtocol.h)"
                  % console)
        elif console not in consoles:
            error("online play: %s isn't in NET_CONSOLES (src/NetplayProtocol.h): an app says its level of those"
                  % console)
    for console in consoles:
        own = [h for h in history if h[0] == console]
        if not own or own[-1][1] != levels.get(console, 0):
            error("online play: NET_LEVEL_HISTORY's last line of %s says level %s, NetLevel %d: a level raised adds "
                  "its line there (src/NetplayProtocol.h)" % (console, own[-1][1] if own else "none",
                                                              levels.get(console, 0)))
        if console not in NET_INPUTS:
            error("online play: %s has no inputs in scripts/preflight.py's NET_INPUTS (what makes its match)" % console)
    # b. What makes each match, as recorded for its level.
    rules = sha12(rules_body.encode("utf-8"))
    recorded = read_netlevels()
    for console in consoles:
        level = levels.get(console, 0)
        now = net_fingerprints(console, rules)
        if console not in recorded:
            error("online play: %s isn't in scripts/netlevels.txt: python3 scripts/preflight.py --netlevels-record %s "
                  "\"why\"" % (console, console))
            continue
        was_level, *was = recorded[console]
        changed = [name for name, a, b in zip(("its build script", "its source's commit", "RulesFor"), was, now)
                   if a != b and "?" not in a and "?" not in b]
        if "?" in now[1]:
            warn("online play: %s's source checkout isn't in ~/src here: its commit not compared" % console)
        if level != was_level and level > was_level and not changed:
            continue  # (raised: record it again when convenient)
        if changed and level == was_level:
            error("online play: %s: %s changed, its level (%d) didn't - an older version's room would play another "
                  "match. If its match changed (a core's emulation, its options, a rule): raise its level (NetLevel "
                  "and NET_LEVEL_HISTORY, src/NetplayProtocol.h). If it plays the same frames (a speed change): "
                  "python3 scripts/preflight.py --netlevels-record %s \"why\""
                  % (console, " and ".join(changed), level, console))
        elif changed or level != was_level:
            warn("online play: %s's level is %d now (%d recorded): python3 scripts/preflight.py --netlevels-record %s "
                 "\"why\"" % (console, level, was_level, console))
    # c. The rule, compiled and run.
    import shutil
    import tempfile
    compiler = shutil.which("g++") or shutil.which("clang++")
    if not compiler:
        warn("online play: no g++ here: the rule's test (6c) not run")
        return
    with tempfile.TemporaryDirectory() as tmp:
        source = os.path.join(tmp, "rule.cpp")
        with open(source, "w") as f:
            f.write(RULE_TEST)
        program = os.path.join(tmp, "rule")
        built = subprocess.run([compiler, "-std=c++17", "-O0", "-I", os.path.join(ROOT, "src"), source, "-o", program],
                               capture_output=True, text=True)
        if built.returncode != 0:
            error("online play: the rule's test didn't compile: " + (built.stderr.strip().splitlines() or ["?"])[0])
            return
        ran = subprocess.run([program], capture_output=True, text=True)
        for line in ran.stdout.splitlines()[:-1]:
            error(line + " (src/NetplayProtocol.h's PlayTogether / CanJoinRoom: a newer version joins an older "
                  "one's room wherever its console's level is the same)")
        return ran.stdout.splitlines()[-1].split()[0] if ran.stdout.strip() else "0"


def record_netlevels(which, why):
    import datetime
    levels, consoles, _ = net_levels()
    netplay = read(os.path.join(ROOT, "src/Netplay.cpp"))
    rules = sha12((function_body(netplay, "Rules RulesFor(const std::string& key)") or "").encode("utf-8"))
    recorded = read_netlevels()
    lines = [line for line in (read(NETLEVELS).splitlines() if os.path.exists(NETLEVELS) else [])
             if line.startswith("#")]
    if not lines:
        lines = ["# Online play's promise (scripts/preflight.py, check 6): each console's level and what made its match",
                 "# when it was recorded - its build script's sha256, its source checkout's commit, RulesFor's sha256",
                 "# (12 characters; - none, ? not there). A change with its level kept is an error at the next build.",
                 "# Recorded again only with: preflight.py --netlevels-record <console|all> \"why\""]
    stamp = datetime.date.today().isoformat()
    for console in consoles:
        if which != "all" and console != which:
            continue
        script, commit, _ = net_fingerprints(console, rules)
        if "?" in commit and console in recorded:
            commit = recorded[console][2]  # (no checkout here: the one recorded kept)
        recorded[console] = (levels.get(console, 0), script, commit, rules)
    lines.append("# %s %s: %s" % (stamp, which, why))
    if which != "all" and which not in consoles:
        sys.exit("preflight: %s isn't in NET_CONSOLES" % which)
    table = ["%s %d %s %s %s" % (c, *recorded[c]) for c in consoles if c in recorded]
    with open(NETLEVELS, "w", newline="\n") as f:
        f.write("\n".join(lines + table) + "\n")
    print("preflight: scripts/netlevels.txt recorded (%s)" % which)


def main():
    args = sys.argv[1:]
    if args[:1] == ["--netlevels-record"] and len(args) == 3:
        record_netlevels(args[1], args[2])
        return
    if args[:1] == ["--stage"] and len(args) == 2:
        check_stage(args[1])
    elif args[:1] == ["--variants"]:
        check_variants(args[1] if len(args) > 1 else os.environ.get("EMUSUNI_BUILD",
                                                                   os.path.expanduser("~/emusuni-build")))
    elif not args:
        built = check_sources()
        languages = check_languages()
        check_tree()
        rule_checks = check_netplay()
        print("preflight: %d sources in the build, %d languages looked at, online play's rule: %s checks"
              % (built, languages, rule_checks or "no"))
    else:
        sys.exit(__doc__)
    for text in warnings:
        print("preflight: warning: " + text)
    for text in errors:
        print("preflight: ERROR: " + text)
    if errors:
        print("preflight: %d error(s): nothing was built" % len(errors))
        sys.exit(1)
    print("preflight: ok" + (" (%d warning(s))" % len(warnings) if warnings else ""))


if __name__ == "__main__":
    main()
