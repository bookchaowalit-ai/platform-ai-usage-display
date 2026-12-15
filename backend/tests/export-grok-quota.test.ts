import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { afterAll, describe, expect, it } from "vitest";

// Runs scripts/export-grok-quota.mjs against a fake Grok CLI. No network.
const script = fileURLToPath(new URL("../scripts/export-grok-quota.mjs", import.meta.url));
const dir = fs.mkdtempSync(path.join(os.tmpdir(), "grok-export-"));
afterAll(() => fs.rmSync(dir, { recursive: true, force: true }));

function fakeGrok(name: string, billing: unknown): string {
  const file = path.join(dir, name);
  fs.writeFileSync(
    file,
    `#!${process.execPath}
const rl = require("node:readline").createInterface({ input: process.stdin });
rl.on("line", (line) => {
  const msg = JSON.parse(line);
  const result = msg.id === 1 ? {} : ${JSON.stringify(billing)};
  process.stdout.write(JSON.stringify({ jsonrpc: "2.0", id: msg.id, result }) + "\\n");
});
`,
    { mode: 0o755 },
  );
  return file;
}

function runExport(cli: string) {
  const output = path.join(dir, `${path.basename(cli)}.json`);
  try {
    execFileSync(process.execPath, [script], {
      env: { ...process.env, GROK_CLI_PATH: cli, GROK_QUOTA_OUTPUT_PATH: output },
      stdio: "pipe",
    });
    return { ok: true, snapshot: JSON.parse(fs.readFileSync(output, "utf8")) };
  } catch (error) {
    return { ok: false, stderr: String((error as { stderr?: Buffer }).stderr ?? "") };
  }
}

const period = {
  type: "USAGE_PERIOD_TYPE_WEEKLY",
  start: "2026-12-15T08:46:33.855+00:00",
  end: "2026-12-22T08:46:33.855+00:00",
};

describe("export-grok-quota script", () => {
  it("exports the weekly usage percent", () => {
    const result = runExport(
      fakeGrok("grok-used", { subscription_tier: "SuperGrok", config: { creditUsagePercent: 40, currentPeriod: period } }),
    );
    expect(result.ok).toBe(true);
    expect(result.snapshot.primary.used_percent).toBe(40);
    expect(result.snapshot.primary.resets_at).toBe("2026-12-22T08:46:33.855Z");
  });

  it("reads a missing usage percent in a current period as 0 (protobuf omits zero)", () => {
    const result = runExport(fakeGrok("grok-fresh-week", { subscription_tier: "SuperGrok", config: { currentPeriod: period } }));
    expect(result.ok).toBe(true);
    expect(result.snapshot.primary.used_percent).toBe(0);
    expect(result.snapshot.primary.remaining_percent).toBe(100);
  });

  it("fails when there is neither a usage percent nor a period", () => {
    const result = runExport(fakeGrok("grok-empty", { config: {} }));
    expect(result.ok).toBe(false);
    expect(result.stderr).toContain("Grok returned no weekly quota");
  });
});
