#!/usr/bin/env bash
# Builds EmuSuNi's online play server (server/emusuni-netd.cpp) on the PC for the server's VM: linked statically (glibc,
# libstdc++, SQLite), one x86-64 file that runs on the VM's older Linux (Ubuntu 20.04, glibc 2.31) whatever the PC's
# is. (02.15) The VM never compiles it: its 1 GB ran out compiling it (g++ -O2 takes ~530 MB) and it stopped answering.
# Run it in WSL or Linux, with g++ and libsqlite3-dev (its libsqlite3.a):
#
#   bash scripts/server/build-netd.sh            -> build/server/emusuni-netd (build/ isn't in git)
#
# Then, from the repository's top, the package for the VM and its install there (deploy.sh installs that file):
#   tar czf netd.tgz build/server/emusuni-netd server src/NetplayProtocol.h scripts/server
#   (on the VM, unpacked in a folder of its own)  sudo bash scripts/server/deploy.sh update
#
# The linker warns that getaddrinfo in a static program needs the glibc it was linked with at run time: netd looks up
# relays.txt's hosts with it. An address (relay-sa SA 1.2.3.4:7777) needs no lookup and works; a host name would need
# the VM's own name libraries, which may not load into it - write the relays' addresses in relays.txt, not names.
# (Built twice from the same source, it gives the same bytes: the sha256 printed at the end names the build.)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
OUT="$REPO/build/server"
mkdir -p "$OUT"
LOG="$(mktemp)"
if ! g++ -std=c++17 -O2 -Wall -static -o "$OUT/emusuni-netd.new" "$REPO/server/emusuni-netd.cpp" -lsqlite3 -lm \
     > "$LOG" 2>&1; then
  cat "$LOG"
  rm -f "$LOG" "$OUT/emusuni-netd.new"
  echo "emusuni-netd: not built (g++ and libsqlite3-dev with its libsqlite3.a are needed)"
  exit 1
fi
# Everything the compiler said but the expected static-linking warnings: getaddrinfo (see the top) and SQLite's dlopen
# (its loadable extensions, which netd never loads), with their "in function" lines.
grep -v -e "requires at runtime the shared libraries from the glibc version used for linking" \
        -e ": in function \`" "$LOG" || true
rm -f "$LOG"
# Statically linked (no program interpreter), x86-64, and it runs: an unknown option of "report" -> usage, exit 2
# (what deploy.sh checks on the VM too).
if readelf -l "$OUT/emusuni-netd.new" | grep -q INTERP; then
  echo "emusuni-netd: not linked statically - not for the VM"
  rm -f "$OUT/emusuni-netd.new"
  exit 1
fi
if ! readelf -h "$OUT/emusuni-netd.new" | grep -q "X86-64"; then
  echo "emusuni-netd: not an x86-64 program - not for the VM"
  rm -f "$OUT/emusuni-netd.new"
  exit 1
fi
RC=0
"$OUT/emusuni-netd.new" report --check-only-that-it-runs > /dev/null 2>&1 || RC=$?
if [ "$RC" != 2 ]; then
  echo "emusuni-netd: built but it doesn't run here (exit $RC)"
  rm -f "$OUT/emusuni-netd.new"
  exit 1
fi
mv -f "$OUT/emusuni-netd.new" "$OUT/emusuni-netd"
echo "built $OUT/emusuni-netd ($(stat -c %s "$OUT/emusuni-netd") bytes, statically linked)"
sha256sum "$OUT/emusuni-netd" | cut -d" " -f1
