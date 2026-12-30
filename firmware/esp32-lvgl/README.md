# Firmware — ESP32-2432S028 + LVGL

Arduino sketch for the **ESP32-2432S028** 2.8" ILI9341 320×240 touch LCD.

## Security

- The device only talks to **your backend** (`GET /api/ai-usage`).
- Put **only** Wi-Fi credentials, backend URL, and `DEVICE_TOKEN` in `secrets.h`.
- **Never** put Anthropic, OpenAI, xAI, or Kimi credentials in firmware.
- Prefer an `https://` backend. Over a plain `http://` LAN backend the
  `DEVICE_TOKEN` and the quota data travel unencrypted on the network.

### Over-the-air updates

The device pulls an image from `GET /api/firmware/manifest` and
`GET /api/firmware/latest.bin` and flashes it only when all of these hold:

- the backend URL is `https://` (verified against the bundled Let's Encrypt
  roots). Plain `http://` is refused unless the image was built with
  `-DOTA_ALLOW_INSECURE_HTTP=1`, for LAN development only;
- the manifest version is newer than `FW_VERSION` (no downgrades);
- the downloaded image has exactly the manifest's size, its SHA-256 equals the
  manifest's `sha256` (checked while writing; a mismatch aborts before the new
  image is committed) and its MD5 equals `md5`.

What this does not cover: the image is not signed. Anyone who controls the
hosted backend or holds its `RELAY_PUSH_TOKEN` can publish firmware the device
will run, and the SHA-256 only proves the image is the one that backend
published. Full protection needs ESP-IDF secure boot / signed app images
(a signing key kept off the backend, the public key burned into eFuse), which
is a one-way change to the board and is not done here.

## Libraries

| Library | Notes |
|---------|--------|
| TFT_eSPI | Use `User_Setup.h` from this folder |
| XPT2046_Touchscreen | Touch controller |
| lvgl | v8.x optional (`USE_LVGL` if present) |
| ArduinoJson | Parse usage JSON |

## Pins

| Function | GPIO |
|----------|------|
| TFT MISO | 12 |
| TFT MOSI | 13 |
| TFT SCLK | 14 |
| TFT CS | 15 |
| TFT DC | 2 |
| TFT RST | -1 |
| Backlight | 21 |
| Touch CLK | 25 |
| Touch CS | 33 |
| Touch MOSI | 32 |
| Touch MISO | 39 |
| Touch IRQ | 36 |

## Setup

```bash
cp secrets.h.example secrets.h
cp config.h.example config.h
# edit secrets.h
```

See [../../docs/firmware-upload.md](../../docs/firmware-upload.md) and
[../../docs/touch-calibration.md](../../docs/touch-calibration.md).

For an external button/keycap, see
[../../docs/physical-buttons.md](../../docs/physical-buttons.md). The
recommended first input is GPIO27 to GND using `INPUT_PULLUP`; the current
firmware reserves this wiring plan while touch remains the force-refresh
control.

For battery-powered standalone use, see
[../../docs/portable-use.md](../../docs/portable-use.md). After flashing, the
board can run from a 5V USB power bank without a computer.

## UI

One-page 3×2 layout: **CLAUDE**, **CODEX**, **GROK**, **GEMINI**, then the
**USE NEXT** and **OPENAI API** tiles (**TODAY** when no API budget is set up). The Codex card reads the main `codex` limit.
Gemini quota is supplied by the host-side
Antigravity bridge when its snapshot is available; otherwise the display shows -- and does not invent values.

Each card shows:

- separate remaining percentages and slim bars for the rolling `5h` and
  `week` windows, with labels on the left and percentages aligned on the right
- dark panels with thin neutral frames and white provider names; quota color
  stays on the bars: red at 10% or less, orange at 30% or less, muted green above
- reset date and time for both windows, in the configured timezone
- weekly reset text turns red within 1 day and orange within 3 days; the
  frequent 5h reset remains neutral
- `LIVE` for fresh quota, `STALE` for stale snapshots, `OFFLINE` for saved quota
  when the backend is offline, and `NO DATA` when quota is unavailable
- stale quota snapshots keep their last known percentages and reset times, with
  an orange `STALE` label

The backend still returns token/cost telemetry for diagnostics, but the 320×240
screen prioritizes both subscription windows so you can use the allowance
before either one resets. A provider that does not expose one of the windows
shows `--%` and a dashed neutral track for that window instead of inventing a
value. A known 0% window has a solid empty track.

**USE NEXT** reads `insights.use_next` from the backend: the provider whose
weekly quota would go most to waste at the current pace (remaining percent
minus the share of the week still left), with its remaining percent and time
to reset, and the next two below it. A provider whose 5h window is nearly used
up drops to the bottom. Orange means the quota resets within two days with at
least 20% left.

**OPENAI API** shows the pay-per-use API budget from `insights.api_budget`:
dollars left (green, orange at 30% or less, red at 10% or less), spent since the
budget began, spent today (UTC day) and the end date. `STALE` means the host has
not read the costs for two hours; `ENDED` means the budget's end date has passed.
With `insights.claude_api_budget` as well, the tile becomes **API LEFT** with one
row each for OpenAI and Claude: dollars left, a bar and dollars spent. With only
the Claude budget it is **CLAUDE API** in the full layout.
Set it up with [API budget](../../docs/host-quota-timers.md#api-budget).

**TODAY** takes the same place when the backend sends no API budget. It shows the date and a clock taken from the backend's `generated_at`
(no NTP needed), how fresh the data is (`LIVE 12s AGO`, orange `STALE` after
3 minutes, red `OFFLINE`), the next quota reset of any provider, and up to two
host signals from `insights.signals`. Signals come from a JSON file named by
`SIGNALS_PATH` on the backend, for example
`[{"label":"BACKUP","value":"OK","level":"ok"}]` (levels `ok`, `warn`, `error`;
8 characters each). The clock redraws every minute on its own.

Header shows **ONLINE** / **OFFLINE**. On backend failure the last successful
numbers remain on screen with OFFLINE status. Refresh every 60 seconds; tap
the screen to force a refresh.
