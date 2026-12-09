# Host quota timers

Some providers only report quota to a signed-in CLI on the host, which the
Docker backend cannot reach. For those, a host exporter writes percentages and
reset timestamps (never tokens, prompts or responses) to a JSON snapshot that
the backend mounts read-only. A systemd user timer runs each exporter every
60 seconds.

| Provider | Exporter | Snapshot (default) | Backend variable |
|---|---|---|---|
| Claude Code | `backend/scripts/export-claude-quota.mjs` | `~/.local/share/ai-usage-display/claude-quota.json` | `CLAUDE_QUOTA_PATH` |
| Gemini (Antigravity) | `backend/scripts/export-gemini-quota.mjs` | `~/.local/share/ai-usage-display/gemini-quota.json` | `GEMINI_QUOTA_PATH` |
| Grok | `backend/scripts/export-grok-quota.mjs` | `~/.local/share/ai-usage-display/grok-quota.json` | `GROK_QUOTA_PATH` |

Codex and Kimi have exporters too (`export-codex-quota.mjs`,
`export-kimi-quota.mjs`) but no timer by default; the backend reads them
directly. Pass their names to the installer to add timers for them.

## Install

The unit files are templates in `deploy/systemd/`. The installer fills in the
provider, the backend path and the node binary, writes the units to
`~/.config/systemd/user`, and enables the timers:

    deploy/systemd/install-quota-timers.sh               # claude, gemini, grok
    deploy/systemd/install-quota-timers.sh claude        # only Claude
    deploy/systemd/install-quota-timers.sh --print grok  # show the units, change nothing
    deploy/systemd/install-quota-timers.sh --remove      # stop and delete all three

`NODE_BIN` picks the node binary (default: fnm's default alias, else the
`node` on `PATH`). `BACKEND_DIR` picks the backend the units run from
(default: this checkout's `backend/`). Run the installer again after moving
the checkout or changing node. Edit the templates, not the installed copies.

For refresh after a reboot before anyone logs in:

    sudo loginctl enable-linger "$USER"

## Check

    systemctl --user list-timers 'ai-usage-display-*'
    systemctl --user start ai-usage-display-grok-quota.service
    journalctl --user -u ai-usage-display-grok-quota.service -n 20

Each CLI must already be signed in on the host. If a CLI is logged out or
returns no quota, the exporter fails (the unit shows `failed` and the journal
says why) and keeps the last valid snapshot; the backend marks it `stale`
after `QUOTA_SNAPSHOT_MAX_AGE_SECONDS`.

## Grok

The Grok exporter starts the Grok CLI (`~/.grok/bin/grok`, else `grok` on
`PATH`) and reads the billing extension that `/usage` uses.
`GROK_QUOTA_OUTPUT_PATH` overrides where it writes. Point the backend at the
snapshot with `GROK_QUOTA_PATH`. The transport is tied to the installed CLI
version and may change upstream.
