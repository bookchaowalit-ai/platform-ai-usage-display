#!/usr/bin/env bash
# Install the host quota exporters as systemd user timers (every 60 s).
#
#   deploy/systemd/install-quota-timers.sh                  claude, gemini and grok
#   deploy/systemd/install-quota-timers.sh claude kimi      only these
#   deploy/systemd/install-quota-timers.sh --remove [names] stop and delete them
#   deploy/systemd/install-quota-timers.sh --print claude   show the units, change nothing
#
# Each provider needs backend/scripts/export-<provider>-quota.mjs and a signed-in
# CLI on this host. NODE_BIN picks the node binary (default: fnm's default alias,
# else the node on PATH). BACKEND_DIR picks the backend the units run from
# (default: this checkout's backend/). The units go to ~/.config/systemd/user.
# For refresh after a reboot before anyone logs in: sudo loginctl enable-linger "$USER"
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
backend="$(cd "${BACKEND_DIR:-$here/../../backend}" && pwd)"
unit_dir="${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user"
mode=install
case "${1:-}" in
  --remove) mode=remove; shift ;;
  --print)  mode=print; shift ;;
  -h|--help) sed -n '2,14p' "$0"; exit 0 ;;
esac
providers=("$@")
[ ${#providers[@]} -gt 0 ] || providers=(claude gemini grok)

if [ "$mode" = remove ]; then
  for p in "${providers[@]}"; do
    systemctl --user disable --now "ai-usage-display-$p-quota.timer" 2>/dev/null || true
    rm -f "$unit_dir/ai-usage-display-$p-quota.service" "$unit_dir/ai-usage-display-$p-quota.timer"
    echo "removed ai-usage-display-$p-quota"
  done
  systemctl --user daemon-reload
  exit 0
fi

node_bin="${NODE_BIN:-}"
if [ -z "$node_bin" ] && [ -x "$HOME/.local/share/fnm/aliases/default/bin/node" ]; then
  node_bin="$HOME/.local/share/fnm/aliases/default/bin/node"
fi
[ -n "$node_bin" ] || node_bin="$(command -v node || true)"
[ -x "$node_bin" ] || { echo "node not found: set NODE_BIN" >&2; exit 1; }
node_dir="$(dirname "$node_bin")"

render() {  # render <template> <provider>
  sed -e "s|@PROVIDER@|$2|g" -e "s|@BACKEND_DIR@|$backend|g" -e "s|@NODE_DIR@|$node_dir|g" "$1"
}

for p in "${providers[@]}"; do
  case "$p" in *[!a-z0-9-]*|'') echo "bad provider name: $p" >&2; exit 2 ;; esac
  [ -f "$backend/scripts/export-$p-quota.mjs" ] || { echo "no exporter: backend/scripts/export-$p-quota.mjs" >&2; exit 2; }
done

for p in "${providers[@]}"; do
  if [ "$mode" = print ]; then
    echo "# --- ai-usage-display-$p-quota.service"; render "$here/ai-usage-display-quota.service.in" "$p"
    echo "# --- ai-usage-display-$p-quota.timer";   render "$here/ai-usage-display-quota.timer.in" "$p"
    continue
  fi
  mkdir -p "$unit_dir"
  render "$here/ai-usage-display-quota.service.in" "$p" > "$unit_dir/ai-usage-display-$p-quota.service"
  render "$here/ai-usage-display-quota.timer.in" "$p"   > "$unit_dir/ai-usage-display-$p-quota.timer"
done
[ "$mode" = print ] && exit 0

systemctl --user daemon-reload
for p in "${providers[@]}"; do
  systemctl --user enable --now "ai-usage-display-$p-quota.timer" >/dev/null
done
systemctl --user list-timers 'ai-usage-display-*' --no-pager
