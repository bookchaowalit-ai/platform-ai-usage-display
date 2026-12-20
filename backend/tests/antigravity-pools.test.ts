import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { afterAll, describe, expect, it } from "vitest";
import { readGeminiQuotaFile } from "../src/adapters/gemini-quota.js";
import { computeInsights } from "../src/lib/insights.js";
import type { ProviderUsage } from "../src/types/usage.js";

// Antigravity's two pools (Gemini, and Claude and GPT) through the exporter, the
// adapter and the use-next insight. A fake agy prints the /usage table; no network.
const script = fileURLToPath(new URL("../scripts/export-gemini-quota.mjs", import.meta.url));
const dir = fs.mkdtempSync(path.join(os.tmpdir(), "agy-export-"));
afterAll(() => fs.rmSync(dir, { recursive: true, force: true }));

const USAGE = [
  "Gemini Models\tWeekly Limit Remaining\t96%\t2026-12-22T12:01:41Z",
  "Gemini Models\tFive Hour Limit Remaining\t40%\t2026-12-20T07:38:26Z",
  "Claude and GPT models\tWeekly Limit Remaining\t12%\t2026-12-22T13:09:53Z",
  "Claude and GPT models\tFive Hour Limit Remaining\t100%\t",
].join("\n");

function fakeAgy(name: string, output: string): string {
  const file = path.join(dir, name);
  fs.writeFileSync(file, `#!${process.execPath}\nprocess.stdout.write(${JSON.stringify(output)} + "\\n");\n`, {
    mode: 0o755,
  });
  return file;
}

function runExport(cli: string) {
  const output = path.join(dir, `${path.basename(cli)}.json`);
  try {
    execFileSync(process.execPath, [script], {
      env: { ...process.env, AGY_CLI_PATH: cli, GEMINI_QUOTA_OUTPUT_PATH: output },
      stdio: "pipe",
    });
    return { ok: true, output, snapshot: JSON.parse(fs.readFileSync(output, "utf8")) };
  } catch (error) {
    return { ok: false, output, stderr: String((error as { stderr?: Buffer }).stderr ?? "") };
  }
}

describe("Antigravity quota pools", () => {
  it("exports both pools with pool-prefixed window ids", () => {
    const result = runExport(fakeAgy("agy-both", USAGE));
    expect(result.ok).toBe(true);
    const ids = result.snapshot.windows.map((w: { id: string }) => w.id);
    expect(ids).toEqual(["gemini.weekly", "gemini.five_hour", "claude.weekly", "claude.five_hour"]);
    const fresh = result.snapshot.windows.find((w: { id: string }) => w.id === "claude.five_hour");
    expect(fresh.remaining_percent).toBe(100);
    expect(fresh.resets_at).toBeNull();
  });

  it("fails when the Gemini pool is missing", () => {
    const result = runExport(fakeAgy("agy-claude-only", USAGE.split("\n").slice(2).join("\n")));
    expect(result.ok).toBe(false);
    expect(result.stderr).toContain("no Gemini quota windows");
  });

  it("keeps the Gemini primary window out of the Claude pool", () => {
    const { output } = runExport(fakeAgy("agy-primary", USAGE));
    const quota = readGeminiQuotaFile(output, new Date("2026-12-20T03:00:00Z"));
    expect(quota.status).toBe("ok");
    expect(quota.windows).toHaveLength(4);
    expect(quota.primary?.id).toBe("gemini.five_hour");
  });

  it("ranks Gemini in use-next by its own pool only", () => {
    const { output } = runExport(fakeAgy("agy-insights", USAGE));
    const now = new Date("2026-12-20T03:00:00Z");
    const quota = readGeminiQuotaFile(output, now);
    const gemini = { provider: "gemini", status: "ok", quota } as unknown as ProviderUsage;
    const [entry] = computeInsights([gemini], now).use_next;
    expect(entry.provider).toBe("gemini");
    expect(entry.remaining_percent).toBe(96);
  });
});
