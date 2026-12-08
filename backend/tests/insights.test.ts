import { mkdtemp, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import path from "node:path";
import { afterEach, describe, expect, it } from "vitest";
import { computeInsights, readSignals } from "../src/lib/insights.js";
import type { DisplayProvider, ProviderUsage, QuotaWindow } from "../src/types/usage.js";

const NOW = new Date("2026-12-09T00:00:00.000Z");
const HOUR = 3_600_000;

function at(hoursFromNow: number): string {
  return new Date(NOW.getTime() + hoursFromNow * HOUR).toISOString();
}

function week(remaining: number, hoursToReset: number): QuotaWindow {
  return {
    id: "weekly",
    label: "week",
    used_percent: 100 - remaining,
    remaining_percent: remaining,
    resets_at: at(hoursToReset),
    duration_minutes: 10080,
  };
}

function fiveHour(remaining: number, hoursToReset: number): QuotaWindow {
  return {
    id: "five_hour",
    label: "5h",
    used_percent: 100 - remaining,
    remaining_percent: remaining,
    resets_at: at(hoursToReset),
    duration_minutes: 300,
  };
}

function provider(
  name: DisplayProvider,
  windows: QuotaWindow[],
  status: "ok" | "stale" | "unavailable" = "ok",
): ProviderUsage {
  return {
    provider: name,
    requests: 0,
    input_tokens: 0,
    output_tokens: 0,
    total_tokens: 0,
    cost_usd: 0,
    status: "unavailable",
    updated_at: NOW.toISOString(),
    quota: { status, windows, updated_at: NOW.toISOString() },
  };
}

describe("computeInsights", () => {
  it("ranks quota that resets soon above an untouched quota with days left", () => {
    const insights = computeInsights(
      [
        provider("claude", [week(48, 24)]),
        provider("gemini", [week(100, 125), fiveHour(100, 5)]),
        provider("grok", [week(97, 130)]),
      ],
      NOW,
    );
    expect(insights.use_next.map((e) => e.provider)).toEqual(["claude", "gemini", "grok"]);
    expect(insights.use_next[0]).toMatchObject({
      remaining_percent: 48,
      hours_to_reset: 24,
      surplus: 33.7,
    });
  });

  it("moves a provider with an exhausted 5h window behind usable ones", () => {
    const insights = computeInsights(
      [
        provider("claude", [week(90, 10), fiveHour(5, 2)]),
        provider("codex", [week(40, 100)]),
      ],
      NOW,
    );
    expect(insights.use_next.map((e) => e.provider)).toEqual(["codex", "claude"]);
  });

  it("skips providers without live quota and keeps at most three", () => {
    const insights = computeInsights(
      [
        provider("kimi", [week(100, 10)], "unavailable"),
        provider("claude", [week(50, 50)]),
        provider("codex", [week(60, 50)]),
        provider("grok", [week(70, 50)]),
        provider("gemini", [week(80, 50)]),
      ],
      NOW,
    );
    expect(insights.use_next).toHaveLength(3);
    expect(insights.use_next.some((e) => e.provider === "kimi")).toBe(false);
  });

  it("uses only the main codex limits and the tightest weekly window", () => {
    const other = { ...week(5, 20), id: "gpt-5-codex-mini" };
    const insights = computeInsights(
      [provider("codex", [{ ...week(80, 100), id: "codex.primary" }, other, { ...week(60, 100), id: "codex.secondary" }])],
      NOW,
    );
    expect(insights.use_next[0]).toMatchObject({ provider: "codex", remaining_percent: 60 });
  });

  it("reports the soonest future reset across all windows", () => {
    const insights = computeInsights(
      [
        provider("claude", [week(48, 24)]),
        provider("gemini", [week(100, 125), fiveHour(100, 3)]),
      ],
      NOW,
    );
    expect(insights.next_reset).toEqual({
      provider: "gemini",
      window: "5h",
      resets_at: at(3),
    });
  });

  it("returns empty hints when no quota is live", () => {
    expect(computeInsights([], NOW)).toEqual({ use_next: [], next_reset: null, signals: [] });
  });
});

describe("readSignals", () => {
  let dir = "";
  afterEach(async () => {
    if (dir) await rm(dir, { recursive: true, force: true });
    dir = "";
  });

  it("keeps two valid signals and trims long text", async () => {
    dir = await mkdtemp(path.join(tmpdir(), "signals-"));
    const file = path.join(dir, "signals.json");
    await writeFile(
      file,
      JSON.stringify([
        { label: "BACKUP-NIGHTLY", value: "OK", level: "ok" },
        { label: "bad", value: 3, level: "ok" },
        { label: "GPU", value: "RENDER 34%", level: "warn" },
        { label: "EXTRA", value: "X", level: "ok" },
      ]),
    );
    expect(await readSignals(file)).toEqual([
      { label: "BACKUP-N", value: "OK", level: "ok" },
      { label: "GPU", value: "RENDER 3", level: "warn" },
    ]);
  });

  it("returns nothing for a missing path or file", async () => {
    expect(await readSignals("")).toEqual([]);
    expect(await readSignals("/nonexistent/signals.json")).toEqual([]);
  });
});
