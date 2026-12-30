import { readFile } from "node:fs/promises";
import type { ApiBudget } from "./api-budget.js";
import type { DisplayProvider, ProviderUsage, QuotaWindow } from "../types/usage.js";

/**
 * Display hints computed from the quota windows, so the ESP32 only draws.
 *
 * "Use next" ranks providers by how much weekly quota would go unused if the
 * owner kept the current pace: remaining percent minus the share of the week
 * still left. A provider with 48% left that resets tomorrow ranks above one
 * with 100% left that resets in five days.
 */
export interface UseNextEntry {
  provider: DisplayProvider;
  remaining_percent: number;
  hours_to_reset: number | null;
  resets_at: string | null;
  /** Remaining percent minus the percent of the week still to run. */
  surplus: number;
}

export interface NextReset {
  provider: DisplayProvider;
  window: string;
  resets_at: string;
}

export interface DisplaySignal {
  label: string;
  value: string;
  level: "ok" | "warn" | "error";
}

export interface UsageInsights {
  use_next: UseNextEntry[];
  next_reset: NextReset | null;
  signals: DisplaySignal[];
  /** Present only when the host exports a pay-per-use API budget. */
  api_budget?: ApiBudget;
  /** The same for the Claude API. */
  claude_api_budget?: ApiBudget;
}

const WEEK_HOURS = 168;
/** A 5h window below this is treated as "not usable right now". */
const FIVE_HOUR_USABLE_MIN = 15;
const MAX_ENTRIES = 3;
const MAX_SIGNALS = 2;

function isWeekly(w: QuotaWindow): boolean {
  return (w.duration_minutes ?? 0) >= 10080 || w.label === "week";
}

function isFiveHour(w: QuotaWindow): boolean {
  return w.duration_minutes === 300 || w.label === "5h";
}

/**
 * Same window choice as the firmware: Codex counts only its main "codex." limits and
 * Gemini only its own Antigravity pool ("gemini."), not the Claude pool beside it.
 */
const MAIN_PREFIX: Partial<Record<DisplayProvider, string>> = { codex: "codex.", gemini: "gemini." };

function mainWindows(provider: DisplayProvider, windows: QuotaWindow[]): QuotaWindow[] {
  const prefix = MAIN_PREFIX[provider];
  if (!prefix) return windows;
  const main = windows.filter((w) => w.id.startsWith(prefix));
  return main.length > 0 ? main : windows;
}

/** The tightest window of a kind: the one with the least quota left. */
function tightest(windows: QuotaWindow[], match: (w: QuotaWindow) => boolean) {
  return windows
    .filter(match)
    .reduce<QuotaWindow | undefined>(
      (low, w) => (!low || w.remaining_percent < low.remaining_percent ? w : low),
      undefined,
    );
}

function hoursUntil(iso: string | null, now: Date): number | null {
  if (!iso) return null;
  const at = Date.parse(iso);
  if (Number.isNaN(at)) return null;
  return Math.max(0, (at - now.getTime()) / 3_600_000);
}

function round1(n: number): number {
  return Math.round(n * 10) / 10;
}

export function computeInsights(
  providers: ProviderUsage[],
  now: Date,
  signals: DisplaySignal[] = [],
): UsageInsights {
  const usable: UseNextEntry[] = [];
  const blocked: UseNextEntry[] = [];
  let nextReset: NextReset | null = null;
  let nextResetAt = Infinity;

  for (const p of providers) {
    const q = p.quota;
    if (!q || (q.status !== "ok" && q.status !== "stale")) continue;

    for (const w of q.windows) {
      if (!w.resets_at) continue;
      const at = Date.parse(w.resets_at);
      if (!Number.isNaN(at) && at > now.getTime() && at < nextResetAt) {
        nextResetAt = at;
        nextReset = { provider: p.provider, window: w.label, resets_at: w.resets_at };
      }
    }

    const windows = mainWindows(p.provider, q.windows);
    const week = tightest(windows, isWeekly);
    if (!week) continue;
    const hours = hoursUntil(week.resets_at, now);
    const weekLeftPercent =
      hours === null ? 0 : (Math.min(hours, WEEK_HOURS) / WEEK_HOURS) * 100;
    const entry: UseNextEntry = {
      provider: p.provider,
      remaining_percent: round1(week.remaining_percent),
      hours_to_reset: hours === null ? null : round1(hours),
      resets_at: week.resets_at,
      surplus: round1(week.remaining_percent - weekLeftPercent),
    };
    const fiveHour = tightest(windows, isFiveHour);
    const blockedNow =
      week.remaining_percent <= 0 ||
      (fiveHour !== undefined && fiveHour.remaining_percent < FIVE_HOUR_USABLE_MIN);
    (blockedNow ? blocked : usable).push(entry);
  }

  const byPriority = (a: UseNextEntry, b: UseNextEntry) =>
    b.surplus - a.surplus || b.remaining_percent - a.remaining_percent;
  usable.sort(byPriority);
  blocked.sort(byPriority);

  return {
    use_next: [...usable, ...blocked].slice(0, MAX_ENTRIES),
    next_reset: nextReset,
    signals: signals.slice(0, MAX_SIGNALS),
  };
}

function isSignal(value: unknown): value is DisplaySignal {
  if (!value || typeof value !== "object") return false;
  const s = value as Record<string, unknown>;
  return (
    typeof s.label === "string" &&
    typeof s.value === "string" &&
    (s.level === "ok" || s.level === "warn" || s.level === "error")
  );
}

/**
 * Reads optional host signals (for example backup or render-queue status)
 * from a JSON array written by another job. Missing or invalid files give an
 * empty list; text is trimmed to what fits on a 100 px tile.
 */
export async function readSignals(path: string): Promise<DisplaySignal[]> {
  if (!path) return [];
  try {
    const parsed: unknown = JSON.parse(await readFile(path, "utf8"));
    if (!Array.isArray(parsed)) return [];
    return parsed
      .filter(isSignal)
      .slice(0, MAX_SIGNALS)
      .map((s) => ({
        label: s.label.slice(0, 8),
        value: s.value.slice(0, 8),
        level: s.level,
      }));
  } catch {
    return [];
  }
}
