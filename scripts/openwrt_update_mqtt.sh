#!/bin/sh
set -eu

REPO="quanttrinh/iot"
LOCK_DIR="/tmp/esphome-ota.lock"
TMP_FW="/tmp/esphome-ota.fw"

trap 'rm -f "$TMP_FW"; rmdir "$LOCK_DIR" 2>/dev/null || true' EXIT INT TERM HUP
mkdir "$LOCK_DIR" 2>/dev/null || exit 0

models=$(curl -fsSL --max-time 20 "https://api.github.com/repos/${REPO}/releases/latest" | \
  jq -r '.assets[]?.name | select(endswith("-manifest.json")) | rtrimstr("-manifest.json")')
[ -n "$models" ] || exit 0

leases=$(ubus call luci-rpc getDHCPLeases)

for model in $models; do
  devices=$(printf '%s' "$leases" | jq -r --arg m "$model" \
    '.dhcp_leases[] | select((.hostname // "") | . == $m or startswith($m + "-")) | "\(.ipaddr):\(.hostname)"')
  [ -n "$devices" ] || continue

  line=$(curl -fsSL --max-time 20 "https://github.com/${REPO}/releases/latest/download/${model}-manifest.json" | \
    jq -er 'select(((.version // "") != "") and ((.url // "") | startswith("https://")) and ((.md5 // "") | length == 32)) | "\(.version) \(.url) \(.md5)"') || continue
  read -r version url md5 <<EOF
$line
EOF
  md5=$(printf '%s' "$md5" | tr 'A-Z' 'a-z')

  fw_ready=0
  for dev in $devices; do
    ip="${dev%%:*}"
    name="${dev#*:}"

    dev_model=$(curl -fsS --max-time 5 "http://${ip}/text_sensor/Model" | jq -er '.value // empty') || continue
    [ "$dev_model" = "$model" ] || { logger -t esphome-ota "Model mismatch on $name ($ip): got '$dev_model'"; continue; }

    cur_ver=$(curl -fsS --max-time 5 "http://${ip}/text_sensor/Firmware%20Version" | jq -er '.value // empty') || continue
    [ "$cur_ver" != "dev" ] && [ "$(printf '%s\n%s\n' "$version" "$cur_ver" | sort | tail -n1)" = "$cur_ver" ] && continue

    if [ "$fw_ready" -eq 0 ]; then
      curl -fsSL --max-time 60 -o "$TMP_FW" "$url" || break
      [ "$(md5sum "$TMP_FW" | awk '{print $1}')" = "$md5" ] || { logger -t esphome-ota "MD5 mismatch: $model"; break; }
      fw_ready=1
    fi

    if curl -fsS --max-time 60 -F "update=@${TMP_FW}" "http://${ip}/update" >/dev/null; then
      logger -t esphome-ota "Flashed $name ($ip): $cur_ver -> $version"
    else
      logger -t esphome-ota "Upload failed: $name ($ip)"
    fi
  done
  rm -f "$TMP_FW"
done