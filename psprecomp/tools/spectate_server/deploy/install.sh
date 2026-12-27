#!/usr/bin/env bash
# Install the Dissidia spectator server at https://dissidia.schindlershadow.com/watch  (idempotent).
#   ./install.sh user      build the web app + install the server as a systemd USER service (no sudo)
#   sudo ./install.sh root Apache vhost, homepage, certbot SAN expansion (each step is printed and confirmed)
#   sudo ./install.sh homepage   only copy the homepage (for an update of it; no questions, Apache is not touched)
#   ./install.sh           = user, then prints what to run next (and the manual checklist)
# Env: INSTALL_PREFIX (default $HOME; use a scratch dir to test), HTTP_PORT (8800), UDP_PORT (27610), SKIP_SYSTEMD=1 (write files only),
#      SKIP_BUILD=1 (reuse spectator/web/dist), NO_RESTART=1 (web-only update: files are served from disk, the server keeps running), ASSUME_YES=1 (root part: no confirmations), CERT_NAME (schindlershadow.duckdns.org),
#      REPLAY_JOBS (/var/lib/dissidia-replays/jobs: the queue setup_replays.sh makes; when it is there players can upload Battle Replay saves),
#      SITE_NAME (dissidia.schindlershadow.com), APACHE_DIR (/etc/apache2), WEBROOT (/var/www/dissidia)
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRV="$(dirname "$HERE")"                         # psprecomp/tools/spectate_server
REPO="$(cd "$SRV/../../.." && pwd)"
PREFIX="${INSTALL_PREFIX:-$HOME}"
LIB="$PREFIX/.local/lib/dissidia_spectate"
DATA="$PREFIX/.local/share/dissidia_spectate"
UNITDIR="$PREFIX/.config/systemd/user"
PORT="${HTTP_PORT:-8800}"; UDP="${UDP_PORT:-27610}"
SITE="${SITE_NAME:-dissidia.schindlershadow.com}"
CERT_NAME="${CERT_NAME:-schindlershadow.duckdns.org}"
APACHE="${APACHE_DIR:-/etc/apache2}"; WEBROOT="${WEBROOT:-/var/www/dissidia}"
JOBS="${REPLAY_JOBS:-/var/lib/dissidia-replays/jobs}"
say() { printf '\n== %s\n' "$*"; }

user_part() {
  say "USER PART (no sudo): build, install, user service"
  [ "$(id -u)" != 0 ] || { echo "run the user part as your normal user, not root"; exit 1; }
  command -v python3 >/dev/null || { echo "python3 missing"; exit 1; }
  if [ "${SKIP_BUILD:-0}" != 1 ]; then
    command -v npm >/dev/null || { echo "npm missing (needed to build the web app)"; exit 1; }
    say "build web app (base /watch/)"
    (cd "$REPO/spectator/web" && npm ci --no-audit --no-fund && SPECTATOR_BASE=/watch/ npm run build)
  fi
  [ -f "$REPO/spectator/web/dist/index.html" ] || { echo "spectator/web/dist missing"; exit 1; }
  say "install to $LIB, data in $DATA"
  mkdir -p "$LIB" "$DATA" "$UNITDIR"; chmod o-rwx "$DATA"
  install -m 644 "$SRV"/*.py "$LIB/"   # every server module (ranking.py etc.)
  rm -rf "$LIB/web.new" && cp -r "$REPO/spectator/web/dist" "$LIB/web.new" && rm -rf "$LIB/web" && mv "$LIB/web.new" "$LIB/web"
  if [ ! -f "$DATA/config.json" ]; then
    key="$(python3 -c 'import secrets;print(secrets.token_hex(16))')"
    cat > "$DATA/config.json" <<CFG
{"http_host": "127.0.0.1", "http_port": $PORT, "udp_host": "0.0.0.0", "udp_port": $UDP, "base_path": "/watch",
 "public_url": "https://$SITE/watch", "db_path": "$DATA/spectate.db", "static_dir": "$LIB/web", "admin_key": "$key", "log_level": "INFO"}
CFG
    chmod 600 "$DATA/config.json"; echo "wrote $DATA/config.json (new admin key inside)"
  else echo "keeping existing $DATA/config.json"; fi
  sed -e "s|@PORT@|$PORT|g" -e "s|@UDP@|$UDP|g" -e "s|@LIB@|$LIB|g" -e "s|@DATA@|$DATA|g" -e "s|@JOBS@|$JOBS|g" "$HERE/dissidia-spectate.service.in" > "$UNITDIR/dissidia-spectate.service"
  echo "wrote $UNITDIR/dissidia-spectate.service"
  if [ -w "$JOBS/in" ]; then
    python3 -I - "$DATA/config.json" "$JOBS" <<'PY'
import json, os, sys
p, d = sys.argv[1:]; c = json.load(open(p))
if c.get("replay_jobs_dir") != d:
    c["replay_jobs_dir"] = d; t = p + ".new"
    with open(os.open(t, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f: json.dump(c, f, indent=1)
    os.replace(t, p); print("replay uploads are on (config: replay_jobs_dir)")
PY
  else echo "no replay uploads yet: sudo $HERE/setup_replays.sh sets them up"; fi
  if [ "${SKIP_SYSTEMD:-0}" = 1 ]; then echo "SKIP_SYSTEMD=1: not enabling/starting the service"; return; fi
  if ss -ltn "sport = :$PORT" 2>/dev/null | grep -q LISTEN && ! systemctl --user is-active -q dissidia-spectate; then
    echo "TCP port $PORT is in use by something else; set HTTP_PORT"; exit 1; fi
  systemctl --user daemon-reload
  systemctl --user enable dissidia-spectate
  if systemctl --user is-active -q dissidia-spectate; then
    # the web app (static files) is read from disk on every request: a web-only update needs no restart (NO_RESTART=1).
    # A restart is graceful (live matches are suspended and resume when the publisher keeps sending), but warn when matches are live.
    live="$(curl -fsS "http://127.0.0.1:$PORT/watch/api/live" 2>/dev/null | python3 -c 'import sys,json;print(len(json.load(sys.stdin)["matches"]))' 2>/dev/null || echo 0)"
    if [ "${NO_RESTART:-0}" = 1 ]; then echo "NO_RESTART=1: server code NOT restarted (web app files are already live; restart later: systemctl --user restart dissidia-spectate)"; return; fi
    if [ "$live" != 0 ] && [ "${ASSUME_YES:-0}" != 1 ]; then
      echo "WARNING: $live match(es) are live right now. Restarting suspends them and they resume if the publisher keeps sending (idle timeout 15 s), but viewers are disconnected."
      read -r -p "   restart the server now? [y/N] " a
      [[ "$a" =~ ^[yY] ]] || { echo "not restarted (files installed). Restart later: systemctl --user restart dissidia-spectate"; return; }
    fi
  fi
  systemctl --user restart dissidia-spectate
  loginctl enable-linger "$USER" 2>/dev/null || echo "(could not enable linger; the service will stop when you log out)"
  say "health check"
  for i in $(seq 60); do                         # (a busy machine took 25 s)
    if curl -fsS "http://127.0.0.1:$PORT/healthz" && echo && curl -fsS -o /dev/null "http://127.0.0.1:$PORT/watch/"; then echo "OK: server up, /watch/ served"; return; fi
    sleep 1                                      # startup grace only
  done
  echo "health check FAILED: journalctl --user -u dissidia-spectate -n 50"; exit 1
}

confirm() {   # confirm "description" ; prints the description, asks y/N
  printf '\n-- %s\n' "$1"
  [ "${ASSUME_YES:-0}" = 1 ] && return 0
  read -r -p "   run this step? [y/N] " a; [[ "$a" =~ ^[yY] ]]
}

copy_homepage() { mkdir -p "$WEBROOT"; cp -rT --no-preserve=all "$HERE/homepage" "$WEBROOT"; rm -f "$WEBROOT/placeholder.html"; echo "homepage copied to $WEBROOT"; }

root_part() {
  say "ROOT PART (sudo): Apache vhost $SITE, homepage, certificate"
  [ "$(id -u)" = 0 ] || { echo "run: sudo $0 root"; exit 1; }
  local conf="$APACHE/sites-available/$SITE.conf"
  if confirm "1. write $conf (80 -> https redirect, 443: /watch proxied to 127.0.0.1:$PORT incl. websockets, / = homepage)"; then
    sed -e "s|@NAME@|$SITE|g" -e "s|@PORT@|$PORT|g" -e "s|@DOCROOT@|$WEBROOT|g" \
        -e "s|@CERT@|/etc/letsencrypt/live/$CERT_NAME/fullchain.pem|g" -e "s|@KEY@|/etc/letsencrypt/live/$CERT_NAME/privkey.pem|g" "$HERE/dissidia.conf.in" > "$conf"
    echo "wrote $conf"
  fi
  if confirm "2. install the homepage (deploy/homepage: index.html + fonts/) into $WEBROOT"; then
    copy_homepage
  fi
  if confirm "3. enable Apache modules (proxy proxy_http proxy_wstunnel rewrite headers ssl) and the site: a2enmod ...; a2ensite $SITE"; then
    a2enmod proxy proxy_http proxy_wstunnel rewrite headers ssl >/dev/null; a2ensite "$SITE"
  fi
  if confirm "4. apache2ctl configtest, then reload Apache"; then apache2ctl configtest && systemctl reload apache2; fi
  if confirm "5. certbot: add $SITE to the existing certificate $CERT_NAME (all current names are kept; DNS CNAME must already exist)"; then
    local live="/etc/letsencrypt/live/$CERT_NAME/cert.pem" names args=()
    names="$(openssl x509 -in "$live" -noout -ext subjectAltName | tr ',' '\n' | sed -n 's/.*DNS:\([^ ]*\).*/\1/p')"
    echo "current names:"; echo "$names" | sed 's/^/   /'
    for n in $names "$SITE"; do args+=(-d "$n"); done
    # de-duplicate
    local uniq=() seen=" "; for ((i=0;i<${#args[@]};i+=2)); do n="${args[i+1]}"; [[ "$seen" == *" $n "* ]] || { uniq+=(-d "$n"); seen+="$n "; }; done
    echo "certbot --apache --cert-name $CERT_NAME --expand --no-redirect ${uniq[*]}"
    certbot --apache --cert-name "$CERT_NAME" --expand --no-redirect "${uniq[@]}"
  fi
  if confirm "6. apache2ctl configtest, then reload Apache"; then apache2ctl configtest && systemctl reload apache2; fi
  say "root part done"
}

checklist() {
cat <<TXT

== BY HAND (nothing here is automated)
 1. DNS: add a CNAME record   dissidia  ->  schindlershadow.duckdns.org   (same as party/jellyfin/...). Wait until it resolves:  getent hosts $SITE
    (certbot step 5 fails until it does).
 2. Router: forward UDP $UDP -> this host (same as the relay's UDP 27500). The game's "Spectator server" setting is  $SITE:$UDP
    (or the DNS name you choose); HTTPS needs only 443, which Apache already serves.
 3. Check:   curl -s https://$SITE/watch/api/live      and open https://$SITE/watch/
 4. Logs:    journalctl --user -u dissidia-spectate -f        Admin key: grep admin_key $DATA/config.json
TXT
}

case "${1:-}" in
  user) user_part ;;
  root) root_part ;;
  homepage) copy_homepage ;;
  "")   user_part; checklist; echo; echo "NEXT (needs sudo):  sudo $HERE/install.sh root" ;;
  *)    echo "usage: $0 [user|root|homepage]"; exit 2 ;;
esac
