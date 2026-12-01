#!/usr/bin/env bash
# Installs EmuSuNi's online play server (server/emusuni-netd.cpp) on a Linux VM: Ubuntu / Debian (apt) or Oracle Linux
# / RHEL / Fedora (dnf or yum), e.g. an Oracle Cloud "Always Free" VM (1/8 OCPU and 1 GB RAM are plenty: one thread,
# ~2 KiB per room, UDP only). Run it from a copy of the repository, as root:
#
#   sudo bash scripts/server/deploy.sh main [port] [region]         the main server: rooms, the public list, a relay
#   sudo bash scripts/server/deploy.sh relay <name> <region> [port] a relay-only server in another region
#   sudo bash scripts/server/deploy.sh update                       the new build installed and restarted
#
# Port: 7777 (UDP) by default. It installs /opt/emusuni-netd/emusuni-netd, makes the system user emusuni-netd,
# /etc/emusuni-netd/{secret,env,relays.txt} and the systemd unit emusuni-netd.service (started at boot, restarted if it
# stops), and opens the port in the VM's own firewall.
#
# (02.15) The server is never compiled here: build it on the PC with scripts/server/build-netd.sh (WSL or Linux; a
# statically linked x86-64 program that runs on the VM's older Linux) and copy the repository's files with it, e.g.
#   tar czf netd.tgz build/server/emusuni-netd server src/NetplayProtocol.h scripts/server
# A 1 GB VM ran out of memory compiling it (g++ -O2 takes ~530 MB) and stopped answering, SSH and the game included.
# This script checks that build/server/emusuni-netd runs on this machine before it replaces anything, and keeps the
# one it replaces as /opt/emusuni-netd/emusuni-netd.previous (to go back: copy it over and restart emusuni-netd).
#
# The servers' shared secret (/etc/emusuni-netd/secret) signs the relay tickets: every relay server needs the main
# server's file (copy it over before "deploy.sh relay", e.g. with scp; keep it private - it isn't in the app). A relay
# region is added with a line in the main server's /etc/emusuni-netd/relays.txt ("name region host:port") and
# "systemctl restart emusuni-netd" there: the consoles get the list from the main server, no app update needed.
#
# Firewall notes (the cloud's own firewall is outside the VM - this script can't open it):
#  - Oracle Cloud (OCI): the VCN's subnet Security List (or the instance's Network Security Group) needs an Ingress
#    Rule: source 0.0.0.0/0, IP protocol UDP, destination port 7777. Oracle's Ubuntu images also REJECT everything in
#    iptables but SSH: this script adds an ACCEPT before that rule and saves it (netfilter-persistent). Oracle Linux
#    images use firewalld: opened with firewall-cmd.
#  - AWS: the Security Group's inbound rule UDP 7777 from 0.0.0.0/0. Google Cloud: a VPC firewall rule, udp:7777.
#    Azure: the Network Security Group's inbound rule.
#  - Only UDP 7777 is needed (and SSH for you). No TCP port, no IPv6.
# Then tell the consoles where it is: the GitHub repository's netplay/servers.txt ("server=<public IP or name>:7777",
# read by the app at each online start - servers can move without an update), or src/Netplay.h's SERVER (built in),
# or a player's own /data/EmuSuNi/netplay.ini (server=host:port).
#
# The logs (journalctl -u emusuni-netd) have counts and consoles, never an address or a room code.
#
# The main server also keeps the app's anonymous statistics (server/emusuni-netd-stats.h) in /var/lib/emusuni-netd/stats:
# counts and countries, never an address. Its timers: DB-IP's IP to Country Lite downloaded monthly
# (emusuni-netd-geoip.timer, update-geoip.sh; CC BY 4.0, "IP Geolocation by DB-IP"), GitHub's download counts daily
# (emusuni-netd-downloads.timer, record-downloads.sh), the game titles monthly (emusuni-netd-titles.timer,
# update-titles.sh: libretro-database's and FinalBurn Neo's lists), and the public page's numbers every 5 minutes
# (emusuni-netd-publish.timer, publish-stats.sh: aggregates only, pushed as one forced commit to the public repository
# arturofuentes1988/emusuni-stats with a deploy key made here - add its public key, printed at the end, to that
# repository with write access). The report:
#   sudo emusuni-stats [--days 30] [--json]      (/usr/local/bin/emusuni-stats: emusuni-netd report)
#
# (01.07) The world chat's lines and the rooms' chat, kept 30 days in stats.db for the owner's moderation (never an
# address: a keyed hash of it, with a salt only this server reads): the salt in /var/lib/emusuni-netd/chat-salt (700,
# --chat-salt-dir - the unit's ProtectSystem=strict leaves /etc read only), the panel's blocks read from
# /var/lib/emusuni-reports/chat/blocks.tsv (--chat-blocks; that folder's ACL lets emusuni-netd through, made here
# and by deploy-reports.sh, whichever comes second).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
MODE="${1:-}"
case "$MODE" in
  main)
    PORT="${2:-7777}"
    REGION="${3:-}"
    ;;
  relay)
    NAME="${2:-}"
    REGION="${3:-}"
    PORT="${4:-7777}"
    if [ -z "$NAME" ] || [ -z "$REGION" ]; then
      echo "usage: deploy.sh relay <name> <region> [port]   (e.g. deploy.sh relay sa-saopaulo SA)"
      exit 2
    fi
    ;;
  update) PORT="" ;;
  *)
    sed -n '2,12p' "$0"
    exit 2
    ;;
esac
if [ "$(id -u)" != 0 ]; then
  echo "run it as root (sudo)"
  exit 1
fi

# ---- The server: built on the PC (build-netd.sh, SQLite inside it), never compiled here (see the top) ----
NETD_BIN="$REPO/build/server/emusuni-netd"
if [ ! -f "$NETD_BIN" ]; then
  echo "$NETD_BIN is missing - nothing changed. Build it on the PC (bash scripts/server/build-netd.sh) and copy it"
  echo "with the rest (tar czf netd.tgz build/server/emusuni-netd server src/NetplayProtocol.h scripts/server)."
  exit 1
fi
# The sqlite3 tool only for the owner's backups of stats.db (sqlite3 stats.db ".backup ..."): netd doesn't need it.
if ! command -v sqlite3 > /dev/null; then
  if command -v apt-get > /dev/null; then
    apt-get install -y -q sqlite3 || true
  elif command -v dnf > /dev/null; then
    dnf install -y -q sqlite || true
  else
    yum install -y -q sqlite || true
  fi
fi
install -d -m 755 /opt/emusuni-netd
install -m 755 "$NETD_BIN" /opt/emusuni-netd/emusuni-netd.new
# Does it run here? An unknown option of its "report" command prints the usage and exits 2; a program this machine
# can't run (another architecture, a newer glibc than this Linux's when not linked statically) exits otherwise.
NETD_RC=0
/opt/emusuni-netd/emusuni-netd.new report --check-only-that-it-runs > /dev/null 2>&1 || NETD_RC=$?
if [ "$NETD_RC" != 2 ]; then
  echo "the new emusuni-netd doesn't run on this machine (exit $NETD_RC) - nothing changed:"
  /opt/emusuni-netd/emusuni-netd.new report --check-only-that-it-runs 2>&1 | head -3 || true
  rm -f /opt/emusuni-netd/emusuni-netd.new
  exit 1
fi
[ -f /opt/emusuni-netd/emusuni-netd ] && cp -p /opt/emusuni-netd/emusuni-netd /opt/emusuni-netd/emusuni-netd.previous
mv -f /opt/emusuni-netd/emusuni-netd.new /opt/emusuni-netd/emusuni-netd
echo "installed /opt/emusuni-netd/emusuni-netd ($(sha256sum /opt/emusuni-netd/emusuni-netd | cut -c1-16)...)"
# The statistics' helpers (the main server's timers run them; a relay never does).
for SCRIPT in update-geoip.sh record-downloads.sh update-titles.sh publish-stats.sh; do
  install -m 755 "$HERE/$SCRIPT" "/opt/emusuni-netd/$SCRIPT"
done
printf '#!/bin/sh\n# EmuSuNi'"'"'s anonymous statistics: emusuni-stats [--days 30] [--json]\nexec /opt/emusuni-netd/emusuni-netd report --stats-dir /var/lib/emusuni-netd/stats "$@"\n' \
  > /usr/local/bin/emusuni-stats
chmod 755 /usr/local/bin/emusuni-stats
for UNIT in emusuni-netd.service emusuni-netd-geoip.service emusuni-netd-geoip.timer emusuni-netd-downloads.service \
            emusuni-netd-downloads.timer emusuni-netd-titles.service emusuni-netd-titles.timer \
            emusuni-netd-publish.service emusuni-netd-publish.timer; do
  install -m 644 "$HERE/$UNIT" "/etc/systemd/system/$UNIT"
done
systemctl daemon-reload

# The main server's statistics: their timers (the country database and the game titles monthly, GitHub's download
# counts daily, the public page's numbers every 5 minutes) and the deploy key that publishes those numbers.
STATE=/var/lib/emusuni-netd
CHAT_ARGS="--chat-salt-dir $STATE/chat-salt --chat-blocks /var/lib/emusuni-reports/chat/blocks.tsv"
# (01.07) The world chat's salt folder (the server's user only), and the reports' folder's ACL for the panel's blocks
# once emusuni-reports is there (deploy-reports.sh): emusuni-netd may go through it, not list it nor read the reports.
chat_extras() {
  install -d -m 700 -o emusuni-netd -g emusuni-netd "$STATE/chat-salt"
  if [ -d /var/lib/emusuni-reports ]; then
    if ! command -v setfacl > /dev/null; then
      if command -v apt-get > /dev/null; then
        apt-get install -y -q acl
      elif command -v dnf > /dev/null; then
        dnf install -y -q acl
      else
        yum install -y -q acl
      fi
    fi
    setfacl -m u:emusuni-netd:x /var/lib/emusuni-reports
  fi
}
stats_extras() {
  if ! command -v git > /dev/null; then
    if command -v apt-get > /dev/null; then
      apt-get install -y -q git
    elif command -v dnf > /dev/null; then
      dnf install -y -q git
    else
      yum install -y -q git
    fi
  fi
  install -d -m 750 -o emusuni-netd -g emusuni-netd "$STATE"
  install -d -m 700 -o emusuni-netd -g emusuni-netd "$STATE/publish"
  if [ ! -f "$STATE/publish/deploy_key" ]; then
    runuser -u emusuni-netd -- ssh-keygen -q -t ed25519 -N "" -C "emusuni-stats publisher" -f "$STATE/publish/deploy_key"
    echo "made the statistics' deploy key: $STATE/publish/deploy_key"
  fi
  # GitHub's SSH host keys, from its API over HTTPS: the publisher checks github.com against them.
  if KEYS=$(curl -fsSL -m 30 https://api.github.com/meta | grep -o '"ssh-[a-z0-9-]* [A-Za-z0-9+/=]*"' | tr -d '"') &&
     [ -n "$KEYS" ]; then
    printf '%s\n' "$KEYS" | sed 's/^/github.com /' > "$STATE/publish/known_hosts"
    chown emusuni-netd:emusuni-netd "$STATE/publish/known_hosts"
  fi
  systemctl enable emusuni-netd-geoip.timer emusuni-netd-downloads.timer emusuni-netd-titles.timer \
    emusuni-netd-publish.timer
  systemctl start emusuni-netd-geoip.timer emusuni-netd-downloads.timer emusuni-netd-titles.timer \
    emusuni-netd-publish.timer
  [ -s "$STATE/dbip-country-lite.csv" ] ||
    systemctl start emusuni-netd-geoip.service || echo "DB-IP's file couldn't be downloaded now: countries \"??\" until it is"
  [ -s "$STATE/titles.txt" ] ||
    systemctl start emusuni-netd-titles.service || echo "the game titles couldn't be made now (tried monthly)"
  systemctl start emusuni-netd-downloads.service || echo "GitHub's download counts couldn't be read now (tried daily)"
}
stats_key_note() {
  echo
  echo "The public statistics' deploy key (add it to github.com/arturofuentes1988/emusuni-stats -> Settings -> Deploy"
  echo "keys, with write access; until then publishing fails quietly in journalctl -u emusuni-netd-publish):"
  cat "$STATE/publish/deploy_key.pub"
}

if [ "$MODE" = update ]; then
  # (A main server made before the statistics: its env gets them.)
  if grep -q -- "--name main" /etc/emusuni-netd/env 2>/dev/null && ! grep -q -- "--stats-dir" /etc/emusuni-netd/env; then
    sed -i 's|--name main|--name main --stats-dir /var/lib/emusuni-netd/stats --geoip /var/lib/emusuni-netd/dbip-country-lite.csv|' \
      /etc/emusuni-netd/env
  fi
  # ((01.07) A main server made before the world chat: its env gets its options.)
  if grep -q -- "--name main" /etc/emusuni-netd/env 2>/dev/null && ! grep -q -- "--chat-salt-dir" /etc/emusuni-netd/env; then
    sed -i "/^EMUSUNI_NETD_ARGS=/ s|\"\$| $CHAT_ARGS\"|" /etc/emusuni-netd/env
  fi
  if grep -q -- "--name main" /etc/emusuni-netd/env 2>/dev/null; then
    stats_extras
    chat_extras
  fi
  systemctl restart emusuni-netd
  systemctl --no-pager status emusuni-netd | head -5
  grep -q -- "--name main" /etc/emusuni-netd/env 2>/dev/null && stats_key_note
  exit 0
fi
id emusuni-netd > /dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin emusuni-netd
install -d -m 750 -o root -g emusuni-netd /etc/emusuni-netd
if [ ! -s /etc/emusuni-netd/secret ]; then
  if [ "$MODE" = relay ]; then
    echo "/etc/emusuni-netd/secret is missing: copy the main server's file here first (the same secret signs and"
    echo "checks the relay tickets), e.g.: scp main:/etc/emusuni-netd/secret /etc/emusuni-netd/secret"
    exit 1
  fi
  head -c 48 /dev/urandom | base64 > /etc/emusuni-netd/secret
  echo "made a new shared secret: /etc/emusuni-netd/secret (copy it to every relay server)"
fi
chown root:emusuni-netd /etc/emusuni-netd/secret
chmod 640 /etc/emusuni-netd/secret
if [ "$MODE" = main ]; then
  if [ ! -f /etc/emusuni-netd/relays.txt ]; then
    cat > /etc/emusuni-netd/relays.txt << 'TXT'
# EmuSuNi's relay servers besides this one, one a line: name region host:port (systemctl restart emusuni-netd after a
# change). The consoles of a room use the relay nearest both of them. Example:
# sa-saopaulo SA relay-sa.example.com:7777
TXT
  fi
  printf 'EMUSUNI_NETD_PORT=%s\nEMUSUNI_NETD_ARGS="--relays /etc/emusuni-netd/relays.txt --name main --region %s --stats-dir /var/lib/emusuni-netd/stats --geoip /var/lib/emusuni-netd/dbip-country-lite.csv %s"\n' \
    "$PORT" "${REGION:-?}" "$CHAT_ARGS" > /etc/emusuni-netd/env
else
  printf 'EMUSUNI_NETD_PORT=%s\nEMUSUNI_NETD_ARGS="--relay-only --name %s --region %s"\n' "$PORT" "$NAME" "$REGION" \
    > /etc/emusuni-netd/env
fi
chmod 644 /etc/emusuni-netd/env
[ -f /etc/emusuni-netd/relays.txt ] && chmod 644 /etc/emusuni-netd/relays.txt
if [ "$MODE" = main ]; then
  stats_extras
  chat_extras
fi
systemctl enable --now emusuni-netd
systemctl restart emusuni-netd

# ---- The VM's own firewall ----
if command -v ufw > /dev/null && ufw status | grep -q "Status: active"; then
  ufw allow "$PORT/udp"
fi
if command -v firewall-cmd > /dev/null && firewall-cmd --state > /dev/null 2>&1; then
  firewall-cmd --permanent --add-port="$PORT/udp"
  firewall-cmd --reload
fi
if command -v iptables > /dev/null && iptables -S INPUT 2>/dev/null | grep -q -- "-j REJECT"; then
  # (Oracle Cloud's Ubuntu images: everything but SSH rejected - the port accepted before that rule, and kept.)
  if ! iptables -C INPUT -p udp --dport "$PORT" -j ACCEPT 2>/dev/null; then
    LINE=$(iptables -L INPUT --line-numbers | awk '/REJECT/ {print $1; exit}')
    iptables -I INPUT "${LINE:-1}" -p udp --dport "$PORT" -j ACCEPT
  fi
  if command -v netfilter-persistent > /dev/null; then
    netfilter-persistent save
  elif [ -d /etc/iptables ]; then
    iptables-save > /etc/iptables/rules.v4
  fi
fi

sleep 1
systemctl --no-pager status emusuni-netd | head -6
IP=$(curl -s -m 5 https://ifconfig.me || true)
echo
echo "emusuni-netd runs on UDP $PORT. Open UDP $PORT in the cloud's firewall too (see the notes at the top)."
if [ "$MODE" = main ]; then
  echo "For the consoles: netplay/servers.txt in the GitHub repository -> server=${IP:-<this VM's public IP>}:$PORT"
else
  echo "On the main server, add to /etc/emusuni-netd/relays.txt: $NAME $REGION ${IP:-<this VM's public IP>}:$PORT"
  echo "and run: systemctl restart emusuni-netd"
fi
if [ "$MODE" = main ]; then
  stats_key_note
fi
