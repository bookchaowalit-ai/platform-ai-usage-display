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

## API budget

`backend/scripts/export-api-quota.mjs` reads what the OpenAI organization has
spent on pay-per-use API calls (`GET /v1/organization/costs`) and writes dollar
totals to `~/.local/share/ai-usage-display/api-quota.json`
(`API_QUOTA_OUTPUT_PATH`; the backend reads `API_QUOTA_PATH`, same default). It
needs `OPENAI_ADMIN_API_KEY` with the `api.usage.read` scope; an ordinary
project key gets HTTP 403.

Describe the budget in `~/.config/ai-usage-display/api-budget.json`
(`API_BUDGET_CONFIG_PATH`), and change it when a new credit grant arrives:

    {"budget_usd": 100, "starts_at": "2026-01-01T09:00:00Z",
     "expires_at": "2026-02-01T00:00:00Z", "offset_usd": 0}

The Costs API has whole UTC days only. `offset_usd` takes out what was spent on
the first day before `starts_at`. Costs can appear some minutes late.

Install the timer with `deploy/systemd/install-quota-timers.sh api`. Give the
unit the key through a drop-in that wraps `ExecStart` with your secret manager,
rather than writing the key to a file.

### Claude API

`backend/scripts/export-claude-api-quota.mjs` does the same for the Claude API
(`GET /v1/organizations/analytics/cost`, in beta) and writes
`~/.local/share/ai-usage-display/claude-api-quota.json`
(`CLAUDE_API_QUOTA_OUTPUT_PATH`; the backend reads `CLAUDE_API_QUOTA_PATH`). It
needs a Claude Console Admin API key in `ANTHROPIC_ADMIN_API_KEY`. An individual
Console account must set up an organization before it can create one.

The budget file is `~/.config/ai-usage-display/claude-api-budget.json`
(`CLAUDE_API_BUDGET_CONFIG_PATH`). Credits that come with a Claude plan start
again each billing cycle without rolling over, which `renews` covers:

    {"budget_usd": 200, "starts_at": "2026-01-15T09:00:00Z", "renews": "monthly"}

For a single grant use `expires_at` in place of `renews`. The endpoint counts by
the minute at best, so seconds in these times are ignored. Costs usually
appear within 4 hours, at most 24. Install the timer with
`deploy/systemd/install-quota-timers.sh claude-api`.
