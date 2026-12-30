import { execFile } from "node:child_process";
import fs from "node:fs";
import http from "node:http";
import type { AddressInfo } from "node:net";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { afterAll, describe, expect, it } from "vitest";

const script = fileURLToPath(new URL("../scripts/export-claude-api-quota.mjs", import.meta.url));
const dir = fs.mkdtempSync(path.join(os.tmpdir(), "claude-api-budget-"));
afterAll(() => fs.rmSync(dir, { recursive: true, force: true }));

const HOUR = 3_600_000;
const DAY = 24 * HOUR;
const row = (amount: unknown) => ({ data: [{ cost: { currency: "USD", amount } }], has_more: false });

/** Runs the exporter against a fake cost endpoint. No outside network. */
async function runExport(config: unknown, reply: (url: URL) => unknown, status = 200) {
  const urls: URL[] = [];
  const server = http.createServer((req, res) => {
    const url = new URL(req.url ?? "", "http://localhost");
    urls.push(url);
    res.writeHead(status, { "Content-Type": "application/json" });
    res.end(JSON.stringify(reply(url)));
  });
  await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
  const id = Math.random().toString(36).slice(2);
  const configPath = path.join(dir, `config-${id}.json`);
  const output = path.join(dir, `out-${id}.json`);
  fs.writeFileSync(configPath, JSON.stringify(config));
  const result = await new Promise<{ ok: boolean; stderr: string }>((resolve) => {
    execFile(
      process.execPath,
      [script],
      {
        env: {
          ...process.env,
          ANTHROPIC_ADMIN_API_KEY: "test-value",
          ANTHROPIC_USAGE_BASE_URL: `http://127.0.0.1:${(server.address() as AddressInfo).port}`,
          CLAUDE_API_BUDGET_CONFIG_PATH: configPath,
          CLAUDE_API_QUOTA_OUTPUT_PATH: output,
        },
      },
      (error, _stdout, stderr) => resolve({ ok: !error, stderr }),
    );
  });
  server.close();
  const written = fs.existsSync(output) ? JSON.parse(fs.readFileSync(output, "utf8")) : null;
  return { ...result, urls, written };
}

const span = (url: URL) => [
  Date.parse(url.searchParams.get("starting_at") ?? ""),
  Date.parse(url.searchParams.get("ending_at") ?? ""),
];

describe("export-claude-api-quota script", () => {
  it("turns cents into dollars and splits ranges over 31 days", async () => {
    const starts = Math.floor(Date.now() / HOUR) * HOUR - 40 * DAY;
    const run = await runExport(
      { budget_usd: 50, starts_at: new Date(starts).toISOString(), expires_at: "2099-01-01T00:00:00Z" },
      () => row("125.000000"),
    );
    expect(run.ok).toBe(true);
    expect(run.written).toMatchObject({ budget_usd: 50, spent_usd: 2.5 });
    expect(span(run.urls[0]!)).toEqual([starts, starts + 31 * DAY]);
    expect(span(run.urls[1]!)[0]).toBe(starts + 31 * DAY);
  });

  it("starts again each month", async () => {
    const run = await runExport(
      { budget_usd: 50, starts_at: "2026-01-31T10:30:00Z", renews: "monthly" },
      () => row("0"),
    );
    expect(run.ok).toBe(true);
    const now = Date.now();
    const ends = Date.parse(run.written.expires_at);
    expect(ends).toBeGreaterThan(now);
    expect(ends - now).toBeLessThanOrEqual(31 * DAY);
    expect(new Date(ends).toISOString()).toContain("T10:30:00");
    for (const url of run.urls) expect(now - span(url)[0]!).toBeLessThanOrEqual(31 * DAY + HOUR);
  });

  it("counts part hours by the minute at both ends of the budget", async () => {
    const hour = Math.floor(Date.now() / HOUR) * HOUR;
    const starts = hour - 10 * DAY + HOUR / 2;
    const ends = hour - 3 * DAY + HOUR / 4;
    const run = await runExport(
      { budget_usd: 50, starts_at: new Date(starts).toISOString(), expires_at: new Date(ends).toISOString() },
      () => row("100"),
    );
    expect(run.urls.map((url) => [...span(url), url.searchParams.get("time_bucket_width")])).toEqual([
      [starts, starts + HOUR / 2, "1m"],
      [starts + HOUR / 2, ends - HOUR / 4, null],
      [ends - HOUR / 4, ends, "1m"],
    ]);
    expect(run.written).toMatchObject({ spent_usd: 3, today_usd: 0 });
  });

  it("reads no rows as nothing spent", async () => {
    const starts = new Date(Date.now() - 2 * DAY).toISOString();
    const run = await runExport({ budget_usd: 50, starts_at: starts }, () => ({ data: [], has_more: false }));
    expect(run.written).toMatchObject({ spent_usd: 0, today_usd: 0, expires_at: null });
  });

  it("fails without writing on a refused key or a bad amount", async () => {
    const config = { budget_usd: 50, starts_at: new Date(Date.now() - 2 * DAY).toISOString() };
    const refused = await runExport(config, () => ({ error: "no" }), 403);
    expect(refused).toMatchObject({ ok: false, written: null });
    expect(refused.stderr).toContain("HTTP 403");
    expect(refused.stderr).not.toContain("test-value");
    expect(await runExport(config, () => row("many"))).toMatchObject({ ok: false, written: null });
  });
});
