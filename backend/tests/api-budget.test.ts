import { execFile } from "node:child_process";
import fs from "node:fs";
import http from "node:http";
import type { AddressInfo } from "node:net";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { afterAll, describe, expect, it } from "vitest";
import { readApiBudget } from "../src/lib/api-budget.js";

const script = fileURLToPath(new URL("../scripts/export-api-quota.mjs", import.meta.url));
const dir = fs.mkdtempSync(path.join(os.tmpdir(), "api-budget-"));
afterAll(() => fs.rmSync(dir, { recursive: true, force: true }));

const NOW = new Date("2026-06-10T12:00:00.000Z");
const snapshot = {
  budget_usd: 50,
  spent_usd: 12.5,
  today_usd: 1.25,
  expires_at: "2026-07-01T00:00:00.000Z",
  updated_at: "2026-06-10T11:55:00.000Z",
};

function write(name: string, value: unknown): string {
  const file = path.join(dir, name);
  fs.writeFileSync(file, typeof value === "string" ? value : JSON.stringify(value));
  return file;
}

describe("readApiBudget", () => {
  it("adds what is left", async () => {
    expect(await readApiBudget(write("ok.json", snapshot), NOW)).toEqual({
      ...snapshot,
      remaining_usd: 37.5,
      status: "ok",
    });
  });

  it("shows overspending as a negative amount", async () => {
    const file = write("over.json", { ...snapshot, spent_usd: 53 });
    expect((await readApiBudget(file, NOW))?.remaining_usd).toBe(-3);
  });

  it("marks old and expired budgets", async () => {
    const file = write("ok2.json", snapshot);
    expect((await readApiBudget(file, new Date("2026-06-10T14:00:00Z")))?.status).toBe("stale");
    expect((await readApiBudget(file, new Date("2026-07-01T00:00:00Z")))?.status).toBe("expired");
  });

  it("does not show yesterday's spending as today", async () => {
    const file = write("ok3.json", { ...snapshot, updated_at: "2026-06-10T23:59:00.000Z" });
    expect(await readApiBudget(file, new Date("2026-06-11T00:30:00Z"))).toMatchObject({
      today_usd: 0,
      status: "ok",
    });
  });

  it("returns nothing for a missing or invalid file", async () => {
    expect(await readApiBudget("", NOW)).toBeUndefined();
    expect(await readApiBudget(path.join(dir, "none.json"), NOW)).toBeUndefined();
    expect(await readApiBudget(write("bad.json", "{"), NOW)).toBeUndefined();
    expect(await readApiBudget(write("neg.json", { ...snapshot, spent_usd: null }), NOW)).toBeUndefined();
  });
});

const today = Math.floor(Date.now() / 86_400_000) * 86_400;
const day = (start: number, ...values: Array<number | string>) => ({
  start_time: start,
  results: values.map((value) => ({ amount: { value, currency: "usd" } })),
});

/** Runs the exporter against a fake Costs API. No outside network. */
async function runExport(pages: unknown[], status = 200) {
  const urls: string[] = [];
  const server = http.createServer((req, res) => {
    urls.push(req.url ?? "");
    res.writeHead(status, { "Content-Type": "application/json" });
    res.end(JSON.stringify(pages[Math.min(urls.length, pages.length) - 1]));
  });
  await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
  const output = path.join(dir, `out-${Math.random()}.json`);
  const config = write("budget.json", {
    budget_usd: 50,
    starts_at: new Date((today - 86_400) * 1000 + 3_600_000).toISOString(),
    expires_at: "2099-01-01T00:00:00Z",
    offset_usd: 2,
  });
  const result = await new Promise<{ ok: boolean; stderr: string }>((resolve) => {
    execFile(
      process.execPath,
      [script],
      {
        env: {
          ...process.env,
          OPENAI_ADMIN_API_KEY: "test-value",
          OPENAI_USAGE_BASE_URL: `http://127.0.0.1:${(server.address() as AddressInfo).port}`,
          API_BUDGET_CONFIG_PATH: config,
          API_QUOTA_OUTPUT_PATH: output,
        },
      },
      (error, _stdout, stderr) => resolve({ ok: !error, stderr }),
    );
  });
  server.close();
  const written = fs.existsSync(output) ? JSON.parse(fs.readFileSync(output, "utf8")) : null;
  return { ...result, urls, written };
}

describe("export-api-quota script", () => {
  it("adds all pages from the first UTC day and takes out the offset", async () => {
    const run = await runExport([
      { data: [day(today - 86_400, 5, "1.5")], has_more: true, next_page: "p2" },
      { data: [day(today, 0.75)], has_more: false },
    ]);
    expect(run.ok).toBe(true);
    expect(run.urls[0]).toContain(`start_time=${today - 86_400}`);
    expect(run.urls[0]).toContain(`end_time=${Date.parse("2099-01-01T00:00:00Z") / 1000}`);
    expect(run.urls[1]).toContain("page=p2");
    expect(run.written).toMatchObject({ budget_usd: 50, spent_usd: 5.25, today_usd: 0.75 });
  });

  it("fails without writing when OpenAI refuses the key", async () => {
    const run = await runExport([{ error: "no" }], 403);
    expect(run).toMatchObject({ ok: false, written: null });
    expect(run.stderr).toContain("HTTP 403");
    expect(run.stderr).not.toContain("test-value");
  });
});
