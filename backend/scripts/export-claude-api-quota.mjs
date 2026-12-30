#!/usr/bin/env node
// Host-side exporter: how much of the pay-per-use Claude API budget is spent.
// Reads the organization cost analytics endpoint (needs a Claude Console Admin
// API key in ANTHROPIC_ADMIN_API_KEY) and writes dollar totals only; the key
// never leaves this process.
//
// The budget is a small JSON file without secrets (CLAUDE_API_BUDGET_CONFIG_PATH):
//   {"budget_usd": 200, "starts_at": "2026-01-15T00:00:00Z", "renews": "monthly"}
// or, for a single grant, "expires_at" in place of "renews". Anthropic
// refreshes the costs within about 4 hours.
import { mkdirSync, readFileSync, renameSync, writeFileSync } from "node:fs";
import { homedir } from "node:os";
import { dirname, join } from "node:path";

const home = homedir();
const configPath =
  process.env.CLAUDE_API_BUDGET_CONFIG_PATH ||
  join(home, ".config", "ai-usage-display", "claude-api-budget.json");
const outputPath =
  process.env.CLAUDE_API_QUOTA_OUTPUT_PATH ||
  join(home, ".local", "share", "ai-usage-display", "claude-api-quota.json");
const baseUrl = (process.env.ANTHROPIC_USAGE_BASE_URL || "https://api.anthropic.com").replace(/\/+$/, "");
const MINUTE_MS = 60_000;
const HOUR_MS = 60 * MINUTE_MS;
const DAY_MS = 24 * HOUR_MS;
const MAX_SPAN_MS = 31 * DAY_MS;

/** The same day and time `months` later; the 31st becomes the month's last day. */
function addMonths(ms, months) {
  const from = new Date(ms);
  const to = new Date(ms);
  to.setUTCDate(1);
  to.setUTCMonth(from.getUTCMonth() + months);
  const lastDay = new Date(Date.UTC(to.getUTCFullYear(), to.getUTCMonth() + 1, 0)).getUTCDate();
  to.setUTCDate(Math.min(from.getUTCDate(), lastDay));
  return to.getTime();
}

function readBudget(now) {
  const raw = JSON.parse(readFileSync(configPath, "utf8"));
  const budget = Number(raw.budget_usd);
  const anchor = Date.parse(raw.starts_at);
  const monthly = raw.renews === "monthly";
  const expires = raw.expires_at == null ? null : Date.parse(raw.expires_at);
  if (!(budget > 0) || Number.isNaN(anchor) || Number.isNaN(expires)) {
    throw new Error("budget file needs budget_usd above 0 and a valid starts_at (and expires_at)");
  }
  if (anchor > now) throw new Error("starts_at is in the future");
  if (!monthly) return { budget, starts: anchor, expires };
  let months = 0;
  while (addMonths(anchor, months + 1) <= now) months++;
  return { budget, starts: addMonths(anchor, months), expires: addMonths(anchor, months + 1) };
}

async function fetchCents(key, startMs, endMs, byMinute = false) {
  const query = new URLSearchParams({
    starting_at: new Date(startMs).toISOString(),
    ending_at: new Date(endMs).toISOString(),
  });
  // Without buckets the answer is one row for the whole range, in whole hours.
  if (byMinute) {
    query.set("time_bucket_width", "1m");
    query.set("limit", "1000");
  }
  const res = await fetch(`${baseUrl}/v1/organizations/analytics/cost?${query}`, {
    headers: {
      "x-api-key": key,
      "anthropic-version": "2026-10-21",
      "anthropic-beta": "analytics-usage-cost-2026-08-24",
      Accept: "application/json",
    },
    signal: AbortSignal.timeout(20_000),
  });
  if (!res.ok) throw new Error(`Claude cost HTTP ${res.status}`);
  const body = await res.json();
  if (!Array.isArray(body?.data)) throw new Error("Claude cost returned no data list");
  if (body.has_more) throw new Error("Claude cost returned more than one page");
  let total = 0;
  for (const row of body.data) {
    const amount = Number(row?.cost?.amount ?? Number.NaN);
    if (!Number.isFinite(amount)) throw new Error("Claude cost returned an invalid amount");
    total += amount;
  }
  return total;
}

/**
 * Whole hours in pieces of at most 31 days, which is what the endpoint accepts.
 * Part hours at either end go by the minute, so that spending just outside the
 * budget's dates is not counted.
 */
async function spentCents(key, startMs, endMs) {
  if (endMs <= startMs) return 0;
  const firstHour = Math.ceil(startMs / HOUR_MS) * HOUR_MS;
  const lastHour = Math.floor(endMs / HOUR_MS) * HOUR_MS;
  if (firstHour > lastHour) return fetchCents(key, startMs, endMs, true);
  let total = 0;
  if (startMs < firstHour) total += await fetchCents(key, startMs, firstHour, true);
  for (let from = firstHour; from < lastHour; from += MAX_SPAN_MS) {
    total += await fetchCents(key, from, Math.min(from + MAX_SPAN_MS, lastHour));
  }
  if (lastHour < endMs) total += await fetchCents(key, lastHour, endMs, true);
  return total;
}

// The endpoint counts in cents.
const dollars = (cents) => Math.round(Math.max(0, cents)) / 100;

try {
  const key = (process.env.ANTHROPIC_ADMIN_API_KEY || "").trim();
  if (!key) throw new Error("ANTHROPIC_ADMIN_API_KEY is not set");
  const now = Date.now();
  const { budget, starts, expires } = readBudget(now);
  const start = Math.floor(starts / MINUTE_MS) * MINUTE_MS;
  // The current hour has no costs yet, so stop at its start.
  const end =
    expires !== null && expires <= now
      ? Math.floor(expires / MINUTE_MS) * MINUTE_MS
      : Math.floor(now / HOUR_MS) * HOUR_MS;
  const today = Math.max(start, Math.floor(now / DAY_MS) * DAY_MS);
  const snapshot = {
    budget_usd: Math.round(budget * 100) / 100,
    spent_usd: dollars(await spentCents(key, start, end)),
    today_usd: dollars(await spentCents(key, today, end)),
    expires_at: expires === null ? null : new Date(expires).toISOString(),
    updated_at: new Date(now).toISOString(),
  };
  mkdirSync(dirname(outputPath), { recursive: true, mode: 0o700 });
  const tempPath = `${outputPath}.tmp-${process.pid}`;
  writeFileSync(tempPath, `${JSON.stringify(snapshot, null, 2)}\n`, { mode: 0o600 });
  renameSync(tempPath, outputPath);
  console.log(`Claude API budget exported -> ${outputPath}`);
} catch (error) {
  console.error(`Claude API budget export failed: ${error instanceof Error ? error.message : "unknown error"}`);
  process.exit(1);
}
