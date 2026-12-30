#!/usr/bin/env node
// Host-side exporter: how much of the pay-per-use OpenAI API budget is spent.
// Reads the organization Costs API (needs OPENAI_ADMIN_API_KEY with the
// api.usage.read scope) and writes dollar totals only; the key never leaves
// this process.
//
// The budget is a small JSON file without secrets (API_BUDGET_CONFIG_PATH):
//   {"budget_usd": 100, "starts_at": "2026-01-01T00:00:00Z",
//    "expires_at": "2026-02-01T00:00:00Z", "offset_usd": 0}
// The Costs API only has whole UTC days, so offset_usd takes out what was
// spent on the first day before the budget began.
import { mkdirSync, readFileSync, renameSync, writeFileSync } from "node:fs";
import { homedir } from "node:os";
import { dirname, join } from "node:path";

const home = homedir();
const configPath =
  process.env.API_BUDGET_CONFIG_PATH || join(home, ".config", "ai-usage-display", "api-budget.json");
const outputPath =
  process.env.API_QUOTA_OUTPUT_PATH ||
  join(home, ".local", "share", "ai-usage-display", "api-quota.json");
const baseUrl = (process.env.OPENAI_USAGE_BASE_URL || "https://api.openai.com").replace(/\/+$/, "");
const DAY_SECONDS = 86_400;
const MAX_PAGES = 20;

function readBudget() {
  const raw = JSON.parse(readFileSync(configPath, "utf8"));
  const budget = Number(raw.budget_usd);
  const offset = Number(raw.offset_usd ?? 0);
  const starts = Date.parse(raw.starts_at);
  const expires = raw.expires_at == null ? null : Date.parse(raw.expires_at);
  if (!(budget > 0) || !Number.isFinite(offset) || Number.isNaN(starts) || Number.isNaN(expires)) {
    throw new Error("budget file needs budget_usd above 0 and a valid starts_at (and expires_at)");
  }
  return { budget, offset, starts, expires };
}

async function fetchDays(key, startUnix, endUnix) {
  const days = [];
  let page = "";
  for (let i = 0; i < MAX_PAGES; i++) {
    const query = new URLSearchParams({ start_time: String(startUnix), bucket_width: "1d", limit: "31" });
    if (endUnix) query.set("end_time", String(endUnix));
    if (page) query.set("page", page);
    const res = await fetch(`${baseUrl}/v1/organization/costs?${query}`, {
      headers: { Authorization: `Bearer ${key}`, Accept: "application/json" },
      signal: AbortSignal.timeout(20_000),
    });
    if (!res.ok) throw new Error(`OpenAI costs HTTP ${res.status}`);
    const body = await res.json();
    if (!Array.isArray(body?.data)) throw new Error("OpenAI costs returned no data list");
    days.push(...body.data);
    if (!body.has_more) return days;
    if (!body.next_page) throw new Error("OpenAI costs page is missing next_page");
    page = body.next_page;
  }
  throw new Error("OpenAI costs returned too many pages");
}

function daySum(day) {
  let total = 0;
  for (const row of Array.isArray(day.results) ? day.results : []) {
    const value = Number(row?.amount?.value ?? 0);
    if (!Number.isFinite(value)) throw new Error("OpenAI costs returned an invalid amount");
    total += value;
  }
  return total;
}

const cents = (n) => Math.round(n * 100) / 100;

try {
  const key = (process.env.OPENAI_ADMIN_API_KEY || "").trim();
  if (!key) throw new Error("OPENAI_ADMIN_API_KEY is not set");
  const { budget, offset, starts, expires } = readBudget();
  const startUnix = Math.floor(starts / 1000 / DAY_SECONDS) * DAY_SECONDS;
  // Whole days again: spending after the end date is not part of this budget.
  const endUnix = expires === null ? null : Math.ceil(expires / 1000 / DAY_SECONDS) * DAY_SECONDS;
  const todayUnix = Math.floor(Date.now() / 1000 / DAY_SECONDS) * DAY_SECONDS;
  const days = await fetchDays(key, startUnix, endUnix);
  const total = days.reduce((sum, day) => sum + daySum(day), 0);
  const today = days.filter((d) => d.start_time >= todayUnix).reduce((sum, d) => sum + daySum(d), 0);
  const firstDayOffset = startUnix === todayUnix ? offset : 0;
  const snapshot = {
    budget_usd: cents(budget),
    spent_usd: cents(Math.max(0, total - offset)),
    today_usd: cents(Math.max(0, today - firstDayOffset)),
    expires_at: expires === null ? null : new Date(expires).toISOString(),
    updated_at: new Date().toISOString(),
  };
  mkdirSync(dirname(outputPath), { recursive: true, mode: 0o700 });
  const tempPath = `${outputPath}.tmp-${process.pid}`;
  writeFileSync(tempPath, `${JSON.stringify(snapshot, null, 2)}\n`, { mode: 0o600 });
  renameSync(tempPath, outputPath);
  console.log(`API budget exported -> ${outputPath}`);
} catch (error) {
  console.error(`API budget export failed: ${error instanceof Error ? error.message : "unknown error"}`);
  process.exit(1);
}
