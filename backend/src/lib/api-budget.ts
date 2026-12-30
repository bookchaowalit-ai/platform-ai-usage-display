import { readFile } from "node:fs/promises";

/** Pay-per-use API budget (OpenAI or Claude) on the bottom-right tile. Dollars only. */
export interface ApiBudget {
  budget_usd: number;
  spent_usd: number;
  /** Negative when more than the budget was spent. */
  remaining_usd: number;
  /** Spent since 00:00 UTC. */
  today_usd: number;
  expires_at: string | null;
  updated_at: string;
  status: "ok" | "stale" | "expired";
}

/** The exporter runs every few minutes; hours without an update is a fault. */
const STALE_AFTER_MS = 2 * 3_600_000;

function dollars(value: unknown): number | null {
  return typeof value === "number" && Number.isFinite(value) && value >= 0 ? value : null;
}

/**
 * Reads the snapshot written by scripts/export-api-quota.mjs or
 * scripts/export-claude-api-quota.mjs. A missing or
 * invalid file gives undefined, and the display then keeps its Today tile.
 */
export async function readApiBudget(
  path: string,
  now: Date = new Date(),
): Promise<ApiBudget | undefined> {
  if (!path) return undefined;
  try {
    const raw = JSON.parse(await readFile(path, "utf8")) as Record<string, unknown>;
    const budget = dollars(raw.budget_usd);
    const spent = dollars(raw.spent_usd);
    const today = dollars(raw.today_usd);
    const updatedAt = typeof raw.updated_at === "string" ? raw.updated_at : "";
    const updated = Date.parse(updatedAt);
    if (!budget || spent === null || today === null || Number.isNaN(updated)) return undefined;
    const expiresAt = typeof raw.expires_at === "string" ? raw.expires_at : null;
    const expired = expiresAt !== null && Date.parse(expiresAt) <= now.getTime();
    const stale = now.getTime() - updated > STALE_AFTER_MS;
    // Just after midnight the last snapshot still holds yesterday's amount.
    const sameDay = updatedAt.slice(0, 10) === now.toISOString().slice(0, 10);
    return {
      budget_usd: budget,
      spent_usd: spent,
      remaining_usd: Math.round((budget - spent) * 100) / 100,
      today_usd: sameDay ? today : 0,
      expires_at: expiresAt,
      updated_at: updatedAt,
      status: expired ? "expired" : stale ? "stale" : "ok",
    };
  } catch {
    return undefined;
  }
}
