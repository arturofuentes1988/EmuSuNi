#!/usr/bin/env bash
# Builds EmuSuNi's eboot.bin in WSL (Ubuntu): clang 21, the PacBrew OpenOrbis toolchain in
# /opt/pacbrew/ps4/openorbis, libc++ 21 and Mesa's RADV built by DolphinPS4's scripts
# (toolchain/build-libcxx.sh, toolchain/build-runtime.sh, scripts/build-mesa.sh) in
# ~/dolphinps4-build, Snes9x in /root/src/snes9x, FCEUmm in /root/src/fceumm and Dear ImGui 1.92.2b
# in /root/src/imgui.
# Vulkan (RADV on GNM) runs under the plain homebrew identity (program authority ID
# 0x3800000000000035, plain param.sfo: 4.5 GiB of direct memory), as DolphinPS4 packages it; the
# system identity (0x3100000000000002, RetroArch's) is only for Sony's OpenGL (Piglet).
# The Nintendo 64's core, Mupen64Plus-Next, is built first by scripts/build-n64-core.sh (in its
# own source tree: again only what changed) and linked in; so is the Game Boy / Game Boy Color /
# Game Boy Advance core, mGBA (/root/src/mgba), by scripts/build-gba-core.sh (in <build>/gba), the
# PlayStation core, SwanStation (/root/src/swanstation), by scripts/build-ps1-core.sh (in <build>/ps1),
# the Nintendo DS core, melonDS DS (/root/src/melonds-ds), by scripts/build-nds-core.sh (in
# <build>/nds), the PSP core, PPSSPP (/root/src/ppsspp), by scripts/build-psp-core.sh (in
# <build>/psp), the Dreamcast core, Flycast (/root/src/flycast), by scripts/build-dc-core.sh (in
# <build>/dc), the SG-1000 / Master System / Game Gear / Mega Drive core, Genesis Plus GX
# (/root/src/Genesis-Plus-GX), by scripts/build-gpgx-core.sh (in <build>/sega), and the Arcade core,
# FinalBurn Neo (/root/src/FBNeo), by scripts/build-arcade-core.sh (in <build>/arcade), and the Nintendo
# 3DS core, Azahar (/root/src/azahar), by scripts/build-3ds-core.sh (in <build>/3ds; experimental, in every
# build since 00.62: its ~27 MB of code and data come out of the PS4's flexible memory, which the other
# cores need too - about 93 MiB of it is left free at display ready with it, 119 without: no-3ds leaves it
# out; its recompilers' 64 MiB are mapped from the system's own flexible memory when a 3DS game starts). Only
# with with-saturn: the Sega Saturn (experimental, 00.68: its tab, Roms/saturn), YabaSanshiro (/root/src/yabasanshiro)
# with its software renderer on threads of its own, by scripts/build-saturn-core.sh (in <build>/saturn); and its
# speed test (00.64), shown in Settings only with the file /data/EmuSuNi/saturn-test. The PC Engine (00.82), Beetle PCE
# Fast (/root/src/beetle-pce-fast-libretro), by scripts/build-beetle-cores.sh (in <build>/beetle; no-pce leaves it out).
# Atari's consoles (00.90): the 2600's Stella (/root/src/stella), the 7800's ProSystem (/root/src/prosystem-libretro) and
# the Jaguar's Virtual Jaguar (/root/src/virtualjaguar-libretro), by scripts/build-atari-cores.sh (in <build>/atari;
# no-atari leaves them out; no-jaguar the Jaguar alone: about 2 MiB less of the app's image).
# The Game Boy link cable online (00.95): SameBoy (/root/src/SameBoy), by scripts/build-gblink-core.sh (in
# <build>/gblink), only with with-gblink while it is tried out.
# OpenBOR (its tab, Roms/openbor: the beat 'em up engine's .pak games), zanac's multi-engine core
# (/root/src/openbor-libretro), by scripts/build-openbor-core.sh (in <build>/openbor), only with with-openbor while it is
# tried out.
# (00.80 to 00.82 also built PicoDrive for the 32X and Beetle NeoPop and Cygne for the Neo Geo Pockets and the
# WonderSwans: gone in 00.83 with those consoles and the Sega CD; their sources stay in /root/src.)
#   build.sh [setup] [no-n64] [no-ps1] [no-nds] [no-psp] [no-dc] [no-sega] [no-arcade] [no-3ds] [with-saturn]
#            [no-pce] [no-atari] [no-jaguar] [with-gblink] [with-openbor] [with-vita] [with-mugen] [with-gamecube]
#            [with-online-testers] [with-online-public]
#   (with-vita: with the PS Vita, experimental and out by default - Vita3K's libretro core, by
#   scripts/build-vita-core.sh in <build>/vita, from ~/vita-port/src/vita3k-libretro and ~/vita-port/src/ffmpeg-7.1;
#   about 28 MiB less flexible memory free at display ready with it.)
#   (with-vita-nokeys: the same console, without Sony's keys in the eboot - Vita3K's source has them written in it,
#   and with-vita puts them inside. This core, in <build>/vita-nokeys, takes them from a file of the player's,
#   /data/EmuSuNi/system/vita3k/vita-keys.txt (scripts/make-vita-keys.py makes it), checked by its SHA-256; without
#   it the firmware can't be installed nor an encrypted game started, and the app says so. Instead of with-vita.)
#   (with-mugen: MUGEN, experimental and out by default (01.27) - Ikemen GO, a Go program, as a libretro core: its
#   tab, Roms/mugen, a folder per game - by scripts/build-mugen-core.sh in <build>/mugen with Go 1.27.4 in
#   /opt/go1.27.4, Ikemen GO in ~/src/Ikemen-GO and its Go modules in ~/src/ikemen-gomod; about 14 MiB of code and data.)
#   (with-gamecube: the Nintendo GameCube, experimental and out by default - Dolphin, libretro/dolphin's core: its tab,
#   Roms/gamecube - by scripts/build-gamecube-core.sh in <build>/gamecube from ~/src/dolphin-libretro; about 14 MiB
#   less flexible memory free at display ready with it; only GameCube discs, no Wii.)
#   (with-online-testers (02.00): the testers' PKG - PS1 and N64 online on in it, as if /data/EmuSuNi/online-testers
#   were there (CMakeLists.txt's EMUSUNI_ONLINE_TESTERS, src/Netplay.cpp's TestersOnline); without it the public
#   build's, off. Only the switch: no game goes in the PKG.)
#   (with-online-public (00.27): a public PKG with PS1 and N64 online on - the testers' PKG's factory values
#   (CMakeLists.txt's EMUSUNI_ONLINE_PUBLIC, src/Netplay.cpp's TestersOnline), without its Test Options nor the
#   GameCube's testers' switches. Instead of with-online-testers.)
#                                                 (setup: configure from scratch; no-n64: without
#                                                 the Nintendo 64; no-ps1: without the PlayStation;
#                                                 no-nds: without the Nintendo DS; no-psp: without
#                                                 the PSP; no-dc: without the Dreamcast; no-sega:
#                                                 without the SG-1000, Master System, Game Gear and
#                                                 Mega Drive; no-arcade: without the Arcade;
#                                                 no-3ds: without the Nintendo 3DS; with-3ds, as
#                                                 before 00.62, is the default now; with-saturn:
#                                                 with the Saturn, out by default; no-pce: without
#                                                 the PC Engine; no-atari: without the Atari 2600,
#                                                 7800 and Jaguar; no-jaguar: without the Jaguar;
#                                                 with-openbor: with OpenBOR, out by default)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$(cd "$HERE/.." && pwd)"
SETUP=0
N64=ON
PS1=ON
NDS=ON
PSP=ON
DC=ON
SEGA=ON
ARCADE=ON
THREEDS=ON
SATURN=OFF
PCE=ON
ATARI=ON
JAGUAR=ON
LYNX=ON
GBLINK=OFF
OPENBOR=OFF
VITA=OFF
MUGEN=OFF
GAMECUBE=OFF
ONLINE_TESTERS=OFF
ONLINE_PUBLIC=OFF
for arg in "$@"; do
    case "$arg" in
        setup) SETUP=1 ;;
        no-n64) N64=OFF ;;
        no-ps1) PS1=OFF ;;
        no-nds) NDS=OFF ;;
        no-psp) PSP=OFF ;;
        no-dc) DC=OFF ;;
        no-sega) SEGA=OFF ;;
        no-arcade) ARCADE=OFF ;;
        no-3ds) THREEDS=OFF ;;
        with-3ds) THREEDS=ON ;;
        with-saturn) SATURN=ON ;;
        no-pce) PCE=OFF ;;
        no-atari) ATARI=OFF ;;
        no-jaguar) JAGUAR=OFF ;;
        no-lynx) LYNX=OFF ;;
        with-gblink) GBLINK=ON ;;
        with-openbor) OPENBOR=ON ;;
        with-vita) VITA=ON ;;
        with-vita-nokeys) VITA_NOKEYS=ON ;;
        with-mugen) MUGEN=ON ;;
        with-gamecube) GAMECUBE=ON ;;
        with-online-testers) ONLINE_TESTERS=ON ;;
        with-online-public) ONLINE_PUBLIC=ON ;;
    esac
done
# (with-vita-nokeys is the PS Vita too, and wins over with-vita: no keys inside.)
if [ "${VITA_NOKEYS:-OFF}" = ON ]; then
    VITA=NOKEYS
fi
BUILD="${EMUSUNI_BUILD:-$HOME/emusuni-build}"
# (01.97) The checks that cost seconds before the builds that cost minutes (scripts/preflight.py): a source that
# CMakeLists.txt doesn't name - 01.95 compiled everything and failed at its link for src/JackSparrowUi.cpp -, a
# language file out of step with the others, a .ini not made again after its texts changed. EMUSUNI_PREFLIGHT=0 skips
# them.
if [ "${EMUSUNI_PREFLIGHT:-1}" != 0 ]; then
    python3 -I "$HERE/preflight.py" || { echo "build: the preflight failed (EMUSUNI_PREFLIGHT=0 skips it)" >&2; exit 1; }
fi
if [ "$N64" = ON ]; then
    bash "$HERE/build-n64-core.sh" "$BUILD/n64"
    EXTRA="-DEMUSUNI_N64=ON -DN64_CORE_OBJECT=$BUILD/n64/n64_core.o"
else
    EXTRA="-DEMUSUNI_N64=OFF"
fi
bash "$HERE/build-gba-core.sh" "$BUILD/gba"
GBA_OBJECT="$BUILD/gba/gba_core.o"
EXTRA="$EXTRA -DGBA_CORE_OBJECT=$GBA_OBJECT"
if [ "$PS1" = ON ]; then
    bash "$HERE/build-ps1-core.sh" "$BUILD/ps1"
    PS1_OBJECT="$BUILD/ps1/ps1_core.o"
else
    PS1_OBJECT=""
fi
EXTRA="$EXTRA -DPS1_CORE_OBJECT=$PS1_OBJECT"
if [ "$NDS" = ON ]; then
    bash "$HERE/build-nds-core.sh" "$BUILD/nds"
    NDS_OBJECT="$BUILD/nds/nds_core.o"
else
    NDS_OBJECT=""
fi
EXTRA="$EXTRA -DNDS_CORE_OBJECT=$NDS_OBJECT"
if [ "$PSP" = ON ]; then
    bash "$HERE/build-psp-core.sh" "$BUILD/psp"
    PSP_OBJECT="$BUILD/psp/psp_core.o"
else
    PSP_OBJECT=""
fi
EXTRA="$EXTRA -DPSP_CORE_OBJECT=$PSP_OBJECT"
if [ "$DC" = ON ]; then
    bash "$HERE/build-dc-core.sh" "$BUILD/dc"
    DC_OBJECT="$BUILD/dc/dc_core.o"
else
    DC_OBJECT=""
fi
EXTRA="$EXTRA -DDC_CORE_OBJECT=$DC_OBJECT"
if [ "$SEGA" = ON ]; then
    bash "$HERE/build-gpgx-core.sh" "$BUILD/sega"
    SEGA_OBJECT="$BUILD/sega/sega_core.o"
else
    SEGA_OBJECT=""
fi
EXTRA="$EXTRA -DSEGA_CORE_OBJECT=$SEGA_OBJECT"
if [ "$ARCADE" = ON ]; then
    bash "$HERE/build-arcade-core.sh" "$BUILD/arcade"
    ARCADE_OBJECT="$BUILD/arcade/arcade_core.o"
else
    ARCADE_OBJECT=""
fi
EXTRA="$EXTRA -DARCADE_CORE_OBJECT=$ARCADE_OBJECT"
if [ "$THREEDS" = ON ]; then
    bash "$HERE/build-3ds-core.sh" "$BUILD/3ds"
    THREEDS_OBJECT="$BUILD/3ds/3ds_core.o"
else
    THREEDS_OBJECT=""
fi
EXTRA="$EXTRA -DTHREEDS_CORE_OBJECT=$THREEDS_OBJECT"
if [ "$SATURN" = ON ]; then
    bash "$HERE/build-saturn-core.sh" "$BUILD/saturn"
    SATURN_OBJECT="$BUILD/saturn/saturn_core.o"
else
    SATURN_OBJECT=""
fi
EXTRA="$EXTRA -DSATURN_CORE_OBJECT=$SATURN_OBJECT"
# The PC Engine's core (00.82): a minute the first time, then only what changed.
if [ "$PCE" = ON ]; then
    bash "$HERE/build-beetle-cores.sh" "$BUILD/beetle"
    PCE_OBJECT="$BUILD/beetle/pce_core.o"
else
    PCE_OBJECT=""
fi
EXTRA="$EXTRA -DPCE_CORE_OBJECT=$PCE_OBJECT"
# The Game Boy link cable's core (00.95, with-gblink): half a minute the first time, then only what changed.
if [ "$GBLINK" = ON ]; then
    bash "$HERE/build-gblink-core.sh" "$BUILD/gblink"
    GBLINK_OBJECT="$BUILD/gblink/gblink_core.o"
else
    GBLINK_OBJECT=""
fi
EXTRA="$EXTRA -DGBLINK_CORE_OBJECT=$GBLINK_OBJECT"
# OpenBOR's core (with-openbor): about a minute the first time, then only what changed.
if [ "$OPENBOR" = ON ]; then
    bash "$HERE/build-openbor-core.sh" "$BUILD/openbor"
    OPENBOR_OBJECT="$BUILD/openbor/openbor_core.o"
else
    OPENBOR_OBJECT=""
fi
EXTRA="$EXTRA -DOPENBOR_CORE_OBJECT=$OPENBOR_OBJECT"
# Atari's cores (00.90): a few minutes the first time (Stella's C++), then only what changed.
if [ "$ATARI" = ON ]; then
    bash "$HERE/build-atari-cores.sh" "$BUILD/atari"
    A2600_OBJECT="$BUILD/atari/a2600_core.o"
    A7800_OBJECT="$BUILD/atari/a7800_core.o"
    JAGUAR_OBJECT=""
    [ "$JAGUAR" = ON ] && JAGUAR_OBJECT="$BUILD/atari/jaguar_core.o"
else
    A2600_OBJECT=""
    A7800_OBJECT=""
    JAGUAR_OBJECT=""
fi
EXTRA="$EXTRA -DA2600_CORE_OBJECT=$A2600_OBJECT -DA7800_CORE_OBJECT=$A7800_OBJECT -DJAGUAR_CORE_OBJECT=$JAGUAR_OBJECT"
# Mbed TLS (curl's TLS, HTTPS): PacBrew's libraries with bignum.c rebuilt with upstream's fix (00.73: PacBrew's fail
# every RSA handshake), by scripts/build-mbedtls.sh (once).
# The Atari Lynx: Handy (/root/src/libretro-handy), by scripts/build-lynx-core.sh (in <build>/lynx; no-lynx leaves it
# out).
if [ "$LYNX" = ON ]; then
    bash "$HERE/build-lynx-core.sh" "$BUILD/lynx"
    LYNX_OBJECT="$BUILD/lynx/lynx_core.o"
else
    LYNX_OBJECT=""
fi
EXTRA="$EXTRA -DLYNX_CORE_OBJECT=$LYNX_OBJECT"
bash "$HERE/build-mbedtls.sh" "$BUILD/mbedtls"
MBEDTLS_LIB_DIR="$BUILD/mbedtls/lib"
EXTRA="$EXTRA -DMBEDTLS_LIB_DIR=$MBEDTLS_LIB_DIR"
# The PS Vita's core (with-vita; after Mbed TLS, whose sources its decryption is built with): about ten minutes the
# first time (FFmpeg 7.1 too), then only what changed.
VITA_KEYS_SHA256=""
if [ "$VITA" = ON ]; then
    bash "$HERE/build-vita-core.sh" "$BUILD/vita"
    VITA_OBJECT="$BUILD/vita/vita_core.o"
elif [ "$VITA" = NOKEYS ]; then
    # (with-vita-nokeys: its own folder, so that both cores stay built; the SHA-256 the player's keys file is taken
    # by, the same for the core and the app.)
    VITA_CORE_NOKEYS=1 bash "$HERE/build-vita-core.sh" "$BUILD/vita-nokeys"
    VITA_OBJECT="$BUILD/vita-nokeys/vita_core.o"
    VITA_KEYS_SHA256="$(cat "$BUILD/vita-nokeys/vita-keys.sha256")"
else
    VITA_OBJECT=""
fi
EXTRA="$EXTRA -DVITA_CORE_OBJECT=$VITA_OBJECT -DVITA_KEYS_SHA256=$VITA_KEYS_SHA256"
# MUGEN's object (with-mugen: Ikemen GO and Go's test): about four minutes the first time (Go's library and Ikemen for
# the PS4), then about one.
if [ "$MUGEN" = ON ]; then
    bash "$HERE/build-mugen-core.sh" "$BUILD/mugen"
    MUGEN_OBJECT="$BUILD/mugen/mugen_core.o"
else
    MUGEN_OBJECT=""
fi
EXTRA="$EXTRA -DMUGEN_CORE_OBJECT=$MUGEN_OBJECT"
# The GameCube's object (with-gamecube: Dolphin): about ten minutes the first time on this PC (1300 files), then only
# what changed.
if [ "$GAMECUBE" = ON ]; then
    bash "$HERE/build-gamecube-core.sh" "$BUILD/gamecube"
    GAMECUBE_OBJECT="$BUILD/gamecube/gamecube_core.o"
else
    GAMECUBE_OBJECT=""
fi
EXTRA="$EXTRA -DGAMECUBE_CORE_OBJECT=$GAMECUBE_OBJECT"
# Opus (00.23, the voice chat's codec: src/Voice.h), by scripts/build-opus.sh (once; 20 s).
bash "$HERE/build-opus.sh" "$BUILD/opus"
OPUS_DIR="$BUILD/opus"
EXTRA="$EXTRA -DOPUS_DIR=$OPUS_DIR"
# (02.00) The testers' switch built in (with-online-testers) or not.
EXTRA="$EXTRA -DEMUSUNI_ONLINE_TESTERS=$ONLINE_TESTERS"
# (00.27) PS1 and N64 online in the public PKG (with-online-public) or not.
EXTRA="$EXTRA -DEMUSUNI_ONLINE_PUBLIC=$ONLINE_PUBLIC"
source "$HERE/ps4-env.sh"
# From scratch also when the Nintendo 64 comes in or goes out.
if [ "$SETUP" = 1 ] || [ ! -f "$BUILD/build.ninja" ] || \
   ! grep -q "^EMUSUNI_N64:BOOL=$N64\$" "$BUILD/CMakeCache.txt"; then
    rm -rf "$BUILD/CMakeFiles" "$BUILD/CMakeCache.txt" "$BUILD/build.ninja"
    ps4_cmake -S "$SRC" -B "$BUILD" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$SRC/toolchain/ps4-love-modern.cmake" \
        -DEMUSUNI_VERSION="${EMUSUNI_VERSION:-00.10}" \
        -DPS4_PAID="${PS4_PAID:-0x3800000000000035}" $EXTRA
else
    # A new version number, or a core's object not yet in the cache (a build directory from before
    # mGBA, SwanStation, melonDS DS, PPSSPP, Flycast, Genesis Plus GX, FinalBurn Neo or Azahar):
    # configure again, without building everything again.
    AGAIN=()
    if [ -n "${EMUSUNI_VERSION:-}" ] && \
       ! grep -q "^EMUSUNI_VERSION:STRING=${EMUSUNI_VERSION}\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DEMUSUNI_VERSION="$EMUSUNI_VERSION")
    fi
    if ! grep -q "^GBA_CORE_OBJECT:FILEPATH=$GBA_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DGBA_CORE_OBJECT="$GBA_OBJECT")
    fi
    # The PlayStation core's object in or out (no-ps1), or a build directory from before it.
    if ! grep -q "^PS1_CORE_OBJECT:FILEPATH=$PS1_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DPS1_CORE_OBJECT="$PS1_OBJECT")
    fi
    # The Nintendo DS core's object in or out (no-nds), or a build directory from before it.
    if ! grep -q "^NDS_CORE_OBJECT:FILEPATH=$NDS_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DNDS_CORE_OBJECT="$NDS_OBJECT")
    fi
    # The PSP core's object in or out (no-psp), or a build directory from before it.
    if ! grep -q "^PSP_CORE_OBJECT:FILEPATH=$PSP_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DPSP_CORE_OBJECT="$PSP_OBJECT")
    fi
    # The Dreamcast core's object in or out (no-dc), or a build directory from before it.
    if ! grep -q "^DC_CORE_OBJECT:FILEPATH=$DC_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DDC_CORE_OBJECT="$DC_OBJECT")
    fi
    # The Sega consoles' core's object in or out (no-sega), or a build directory from before it.
    if ! grep -q "^SEGA_CORE_OBJECT:FILEPATH=$SEGA_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DSEGA_CORE_OBJECT="$SEGA_OBJECT")
    fi
    # The Arcade core's object in or out (no-arcade), or a build directory from before it.
    if ! grep -q "^ARCADE_CORE_OBJECT:FILEPATH=$ARCADE_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DARCADE_CORE_OBJECT="$ARCADE_OBJECT")
    fi
    # The Nintendo 3DS core's object in or out (no-3ds), or a build directory from before it.
    if ! grep -q "^THREEDS_CORE_OBJECT:FILEPATH=$THREEDS_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DTHREEDS_CORE_OBJECT="$THREEDS_OBJECT")
    fi
    # The Saturn's speed test's object in (with-saturn) or out, or a build directory from before it.
    if ! grep -q "^SATURN_CORE_OBJECT:FILEPATH=$SATURN_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DSATURN_CORE_OBJECT="$SATURN_OBJECT")
    fi
    # The PC Engine's core in or out (no-pce), or a build directory from before it (00.82).
    if ! grep -q "^PCE_CORE_OBJECT:FILEPATH=$PCE_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DPCE_CORE_OBJECT="$PCE_OBJECT")
    fi
    # The Game Boy link cable's core in (with-gblink) or out, or a build directory from before it (00.95).
    if ! grep -q "^GBLINK_CORE_OBJECT:FILEPATH=$GBLINK_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DGBLINK_CORE_OBJECT="$GBLINK_OBJECT")
    fi
    # OpenBOR's core in (with-openbor) or out, or a build directory from before it.
    if ! grep -q "^OPENBOR_CORE_OBJECT:FILEPATH=$OPENBOR_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DOPENBOR_CORE_OBJECT="$OPENBOR_OBJECT")
    fi
    # The PS Vita's core in (with-vita) or out, or a build directory from before it.
    if ! grep -q "^VITA_CORE_OBJECT:FILEPATH=$VITA_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DVITA_CORE_OBJECT="$VITA_OBJECT")
    fi
    # Its keys inside (with-vita) or from the player's file (with-vita-nokeys), or a build directory from before that.
    if ! grep -q "^VITA_KEYS_SHA256:STRING=$VITA_KEYS_SHA256\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DVITA_KEYS_SHA256="$VITA_KEYS_SHA256")
    fi
    # MUGEN's object in (with-mugen) or out, or a build directory from before it (01.27).
    if ! grep -q "^MUGEN_CORE_OBJECT:FILEPATH=$MUGEN_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DMUGEN_CORE_OBJECT="$MUGEN_OBJECT")
    fi
    # The GameCube's object in (with-gamecube) or out, or a build directory from before it.
    if ! grep -q "^GAMECUBE_CORE_OBJECT:FILEPATH=$GAMECUBE_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DGAMECUBE_CORE_OBJECT="$GAMECUBE_OBJECT")
    fi
    # Atari's cores in or out (no-atari), or a build directory from before them (00.90).
    if ! grep -q "^A2600_CORE_OBJECT:FILEPATH=$A2600_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DA2600_CORE_OBJECT="$A2600_OBJECT")
    fi
    # The Lynx's core's object in or out (no-lynx), or a build directory from before it.
    if ! grep -q "^LYNX_CORE_OBJECT:FILEPATH=$LYNX_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DLYNX_CORE_OBJECT="$LYNX_OBJECT")
    fi
    if ! grep -q "^A7800_CORE_OBJECT:FILEPATH=$A7800_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DA7800_CORE_OBJECT="$A7800_OBJECT")
    fi
    if ! grep -q "^JAGUAR_CORE_OBJECT:FILEPATH=$JAGUAR_OBJECT\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DJAGUAR_CORE_OBJECT="$JAGUAR_OBJECT")
    fi
    # A build directory of 00.80 to 00.82: the 32X's, the Neo Geo Pockets' and the WonderSwans' cores out of its cache
    # (CMakeLists.txt no longer reads them; emptied so that nothing of theirs is linked by an old rule).
    for gone in PICO_CORE_OBJECT NGP_CORE_OBJECT WSWAN_CORE_OBJECT; do
        if grep -q "^$gone:FILEPATH=." "$BUILD/CMakeCache.txt"; then
            AGAIN+=(-U"$gone")
        fi
    done
    # The fixed Mbed TLS (00.73), or a build directory from before it.
    if ! grep -q "^MBEDTLS_LIB_DIR:PATH=$MBEDTLS_LIB_DIR\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DMBEDTLS_LIB_DIR="$MBEDTLS_LIB_DIR")
    fi
    # Opus (00.23), or a build directory from before it.
    if ! grep -q "^OPUS_DIR:PATH=$OPUS_DIR\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DOPUS_DIR="$OPUS_DIR")
    fi
    # (02.00) The testers' switch in (with-online-testers) or out - a build without it turns it off again.
    if ! grep -q "^EMUSUNI_ONLINE_TESTERS:BOOL=$ONLINE_TESTERS\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DEMUSUNI_ONLINE_TESTERS="$ONLINE_TESTERS")
    fi
    # (00.27) The same for with-online-public.
    if ! grep -q "^EMUSUNI_ONLINE_PUBLIC:BOOL=$ONLINE_PUBLIC\$" "$BUILD/CMakeCache.txt"; then
        AGAIN+=(-DEMUSUNI_ONLINE_PUBLIC="$ONLINE_PUBLIC")
    fi
    if [ ${#AGAIN[@]} -gt 0 ]; then
        env -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS -u LIBS cmake "${AGAIN[@]}" "$BUILD" > /dev/null
    fi
fi
# At most 4 jobs: the PC blue-screened once under a full load.
ninja -C "$BUILD" -j "${EMUSUNI_JOBS:-4}"
ls -la "$BUILD/emusuni_eboot/eboot.bin"
# (with-vita-nokeys) The eboot was to have none of Sony's keys inside: each one of Vita3K's source, and FFmpeg's
# OpenMG ones, is looked for in it (as bytes and as text), and the build stops here when one is there.
if [ "$VITA" = NOKEYS ]; then
    python3 -I "$HERE/make-vita-keys.py" --scan "$BUILD/emusuni_eboot/eboot.bin" \
        "${VITA3K_DIR:-$HOME/vita-port/src/vita3k-libretro}" "${VITA_FFMPEG_DIR:-$HOME/vita-port/src/ffmpeg-7.1}"
fi
# The program is taken out of the PS4's flexible memory, the games' pool too, at load: every load segment of the
# OELF whole, its .bss included (MemSiz, not FileSiz: the free memory the owner's logs show at "display ready"
# fell by code, data and .bss each time cores came in: 00.32 -> 00.33, 00.33 -> 00.36, 00.46 -> 00.48, 00.55 ->
# 00.58). About 438 - MemSiz MiB of it is free at display ready (00.55: 287 MiB, 152 free; 00.59: 384, 54; 00.60:
# 319, 119); the heap's first line in xmb-trace.log reads about 6 more. Shown here, so that a build that grows it
# is noticed.
OELF="$BUILD/emusuni_eboot/emusuni.oelf"
if [ -f "$OELF" ] && command -v llvm-readelf-21 > /dev/null; then
    file=0
    memory=0
    # (LOAD: Offset VirtAddr PhysAddr FileSiz MemSiz...; the SCE relro segment, 0x61000010: type first, then the same.)
    while read -r kind a b c d e f rest; do
        case "$kind" in
            LOAD) file=$((file + d)); memory=$((memory + e)) ;;
            "<unknown>:") if [ "$a" = 0x61000010 ]; then file=$((file + e)); memory=$((memory + f)); fi ;;
        esac
    done < <(llvm-readelf-21 -lW "$OELF" 2>/dev/null) || true
    file_tenths=$((file * 10 / 1048576))
    memory_tenths=$((memory * 10 / 1048576))
    echo "image: $((file_tenths / 10)).$((file_tenths % 10)) MiB of file, $((memory_tenths / 10)).$((memory_tenths % 10)) MiB" \
         "of memory at load (MemSiz): about $(((4380 - memory_tenths + 5) / 10)) MiB of flexible memory free at display ready"
fi
