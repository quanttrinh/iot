#!/bin/sh
set -eu

REPO="${REPO:-quanttrinh/iot}"
LOCK_FILE="/tmp/esphome-ota.lock"
FW_DIR="/tmp/esphome-ota"
WEB_LINK="/www/esphome-ota"

MQTT_HOST="${MQTT_HOST:-127.0.0.1}"
MQTT_PORT="${MQTT_PORT:-$(uci -q get mosquitto.@listener[0].port || echo 1883)}"
MQTT_USER="${MQTT_USER:-}"
MQTT_PASS="${MQTT_PASS:-}"

LAN_IFACE="${LAN_IFACE:-lan}"

if ! command -v mosquitto_pub >/dev/null 2>&1; then
  logger -t esphome-ota "mosquitto_pub not found; install the Mosquitto client package"
  exit 1
fi

exec 9>"$LOCK_FILE"
flock -n 9 || exit 0

trap 'rm -f "$FW_DIR"/*.part' EXIT INT TERM HUP

mkdir -p "$FW_DIR"
if [ -L "$WEB_LINK" ]; then
  [ "$(readlink "$WEB_LINK")" = "$FW_DIR" ] || {
    logger -t esphome-ota "Unexpected symlink at '$WEB_LINK'"
    exit 1
  }
elif [ -e "$WEB_LINK" ]; then
  logger -t esphome-ota "Path '$WEB_LINK' exists and is not the firmware symlink"
  exit 1
else
  ln -s "$FW_DIR" "$WEB_LINK"
fi

LAN_IP="${LAN_IP:-$(ubus call "network.interface.${LAN_IFACE}" status 2>/dev/null | jq -r '.["ipv4-address"][0].address // empty' || true)}"
[ -n "$LAN_IP" ] || { logger -t esphome-ota "No IPv4 address on interface '${LAN_IFACE}'"; exit 1; }

mqtt_pub() {
  set -- -h "$MQTT_HOST" -p "$MQTT_PORT" -q 1 -r -t "$1" -m "$2"
  [ -n "$MQTT_USER" ] && set -- "$@" -u "$MQTT_USER"
  [ -n "$MQTT_PASS" ] && set -- "$@" -P "$MQTT_PASS"
  mosquitto_pub "$@"
}

release_json=$(curl -fsSL --max-time 20 "https://api.github.com/repos/${REPO}/releases/latest")
models=$(printf '%s' "$release_json" | \
  jq -r '.assets[]? | select(.name | endswith("-manifest.json")) | "\(.name | rtrimstr("-manifest.json")) \(.browser_download_url)"')
[ -n "$models" ] || exit 0

printf '%s\n' "$models" | while IFS=' ' read -r model manifest_url; do
  [ -n "$model" ] || continue

  line=$(curl -fsSL --max-time 20 "$manifest_url" | \
    jq -er '. as $manifest |
      ($manifest.ota // $manifest) as $ota |
      select(($manifest.version // "") != "") |
      select(($ota.url // "") | startswith("https://")) |
      select((($ota.md5 // "") | length) == 32) |
      "\($manifest.version) \($ota.url) \($ota.md5)"') || continue
  
  read -r version url md5 <<EOF
$line
EOF
  md5=$(printf '%s' "$md5" | tr 'A-Z' 'a-z')

  asset_name=$(basename "${url%%\?*}")
  ext="${asset_name##*.}"
  [ "$ext" != "$asset_name" ] || ext=bin
  fw="${FW_DIR}/${model}-${version}.ota.${ext}"
  if [ ! -f "$fw" ] || [ "$(md5sum "$fw" | awk '{print $1}')" != "$md5" ]; then
    rm -f "$fw"
    if curl -fsSL --max-time 120 -o "$fw.part" "$url" && \
       [ "$(md5sum "$fw.part" | awk '{print $1}')" = "$md5" ]; then
      mv "$fw.part" "$fw"
    else
      rm -f "$fw.part"
      logger -t esphome-ota "Download or MD5 check failed: $model $version"
      continue
    fi
  fi

  payload=$(jq -nc --arg version "$version" --arg url "http://${LAN_IP}/esphome-ota/$(basename "$fw")" --arg md5 "$md5" \
    '{version: $version, url: $url, md5: $md5}')
  if mqtt_pub "ota/${model}/update" "$payload"; then
    logger -t esphome-ota "Published $model $version"
    for f in "$FW_DIR/${model}-v"*; do
      if [ -e "$f" ] && [ "$f" != "$fw" ]; then
        rm -f "$f"
      fi
    done
  else
    logger -t esphome-ota "MQTT publish failed for $model"
  fi
done
