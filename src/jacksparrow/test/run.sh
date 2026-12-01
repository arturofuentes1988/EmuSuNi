#!/usr/bin/env bash
# EmuSuNi - JackSparrow (the download manager) inside EmuSuNi: the PC's test of jsp::* (WSL). GPL-2.0-or-later.
#
# Compiles src/jacksparrow (without Http.cpp: curl and the PS4's network are the console's; here a fake network) with
# the PC's g++ and Mbed TLS 2.16.6's AES (the console's), makes the MEGA test data with Python, starts JackSparrow's
# PC server twice (JSP_SERVIDOR: GestorDescargasPS4/pc/jacksparrow_servidor.py; the sync's tests talk to it for real)
# and runs the tests. Under the heavy-job lock.
#   src/jacksparrow/test/run.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
JSP="$(cd "$HERE/.." && pwd)"
EMUSUNI="$(cd "$JSP/../.." && pwd)"
W="${JSP_TEST:-/root/jsp-emusuni-test}"
SERVER="${JSP_SERVIDOR:-/mnt/c/Users/fuent/GestorDescargasPS4/pc/jacksparrow_servidor.py}"
mkdir -p "$W/obj"
exec 9> /root/heavy-job.lock
flock 9
if [ ! -f "$W/mbedtls/library/aes.c" ]; then
    mkdir -p "$W/mbedtls"
    tar xzf "${MBEDTLS_TARBALL:-/root/src/mbedtls-2.16.6-apache.tgz}" -C "$W/mbedtls" --strip-components=1
fi
for f in aes aesni padlock platform_util; do
    [ -f "$W/obj/$f.o" ] || gcc -O2 -c -I "$W/mbedtls/include" "$W/mbedtls/library/$f.c" -o "$W/obj/$f.o"
done
python3 -I "$HERE/make_fixtures.py" "$W/datos"
SOURCES=()
for f in "$JSP"/*.cpp; do
    [ "$(basename "$f")" = Http.cpp ] || SOURCES+=("$f")
done
g++ -std=c++20 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -I "$JSP" \
    -I "$W/mbedtls/include" "$HERE/jsp_tests.cpp" "${SOURCES[@]}" "$W"/obj/*.o -lz -lpthread -o "$W/jsp_tests"
rm -rf "$W/trabajo" "$W/pcdatos" "$W/pcdatos2"
PIDS=()
if [ -f "$SERVER" ]; then
    JSP_PUERTO=18195 JSP_DATOS="$W/pcdatos" JSP_IP=127.0.0.1 JSP_CLAVE_PS4=clave-de-prueba python3 -I "$SERVER" \
        > "$W/servidor.log" 2>&1 &
    PIDS+=($!)
    mkdir -p "$W/pcdatos2"
    python3 -I -c 'import json, sys, time; json.dump({"clave_ps4": "NUEVA6789", "clave_ps4_anterior": "VIEJA2345", "clave_ps4_hasta": int(time.time()) + 3600}, open(sys.argv[1], "w"))' "$W/pcdatos2/estado.json"
    JSP_PUERTO=18196 JSP_DATOS="$W/pcdatos2" JSP_IP=127.0.0.1 JSP_CLAVE_PS4=VIEJA2345 python3 -I "$SERVER" \
        > "$W/servidor2.log" 2>&1 &
    PIDS+=($!)
    export JSP_PC_PUERTO=18195 JSP_PC_CLAVE=clave-de-prueba JSP_PC2_PUERTO=18196
    sleep 1
else
    echo "(sin $SERVER: las pruebas de la web fallan)"
fi
trap 'kill ${PIDS[*]} 2>/dev/null || true' EXIT
"$W/jsp_tests" "$W/datos" "$W/trabajo" "$EMUSUNI/assets/xmb/jacksparrow"
