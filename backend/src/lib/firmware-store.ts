import { createHash, randomUUID } from "node:crypto";
import fs from "node:fs";
import path from "node:path";

/** Version, size and MD5 of the firmware image the device should run. */
export interface FirmwareManifest {
  version: string;
  size: number;
  md5: string;
  sha256: string;
  uploaded_at: string;
}

const VERSION_RE = /^[0-9A-Za-z._-]{1,40}$/;
export const MAX_FIRMWARE_BYTES = 2 * 1024 * 1024;
const MAX_MANIFEST_BYTES = 1024;

interface FirmwareRelease {
  manifest: FirmwareManifest;
  image: Buffer;
}

function readBounded(file: string, limit: number): Buffer | null {
  const fd = fs.openSync(file, "r");
  try {
    return fs.fstatSync(fd).size <= limit ? fs.readFileSync(fd) : null;
  } finally {
    fs.closeSync(fd);
  }
}

function decodeRelease(header: Buffer, image: Buffer): FirmwareRelease | null {
  try {
    const { version, size, md5, sha256, uploaded_at } = JSON.parse(
      header.toString("utf8"),
    ) as Partial<FirmwareManifest>;
    if (typeof version !== "string" || !VERSION_RE.test(version)) return null;
    if (size !== image.length || size > MAX_FIRMWARE_BYTES || image[0] !== 0xe9) return null;
    if (md5 !== createHash("md5").update(image).digest("hex")) return null;
    if (sha256 !== createHash("sha256").update(image).digest("hex")) return null;
    if (typeof uploaded_at !== "string" || !Number.isFinite(Date.parse(uploaded_at))) return null;
    return { manifest: { version, size, md5, sha256, uploaded_at }, image };
  } catch {
    return null;
  }
}

/**
 * OTA images live in a directory (a Railway volume when hosted). They are
 * built without secrets: the device keeps Wi-Fi, URL and token in NVS.
 */
export class FirmwareStore {
  constructor(private readonly dir: string) {}

  private get releasePath(): string {
    return path.join(this.dir, "release.bin");
  }

  private readLegacyRelease(): FirmwareRelease | null {
    try {
      const header = readBounded(path.join(this.dir, "manifest.json"), MAX_MANIFEST_BYTES);
      const image = readBounded(path.join(this.dir, "latest.bin"), MAX_FIRMWARE_BYTES);
      return header && image ? decodeRelease(header, image) : null;
    } catch {
      return null;
    }
  }

  private readRelease(): FirmwareRelease | null {
    try {
      const snapshot = readBounded(this.releasePath, MAX_MANIFEST_BYTES + 1 + MAX_FIRMWARE_BYTES);
      if (!snapshot) return null;
      const separator = snapshot.indexOf(0x0a);
      if (separator <= 0 || separator > MAX_MANIFEST_BYTES) return null;
      return decodeRelease(snapshot.subarray(0, separator), snapshot.subarray(separator + 1));
    } catch (error) {
      if (error instanceof Error && "code" in error && error.code === "ENOENT") {
        return this.readLegacyRelease();
      }
      return null;
    }
  }

  manifest(): FirmwareManifest | null {
    return this.readRelease()?.manifest ?? null;
  }

  binary(): Buffer | null {
    return this.readRelease()?.image ?? null;
  }

  /** Commits the manifest and image together in one store snapshot. */
  publish(version: string, md5: string, image: Buffer, now: Date = new Date()): FirmwareManifest {
    if (!VERSION_RE.test(version)) throw new Error("invalid version");
    if (image.length === 0 || image.length > MAX_FIRMWARE_BYTES) throw new Error("invalid size");
    // ESP32 application images start with the 0xE9 magic byte.
    if (image[0] !== 0xe9) throw new Error("not an ESP32 image");
    const actualMd5 = createHash("md5").update(image).digest("hex");
    if (actualMd5 !== md5.toLowerCase()) throw new Error("md5 mismatch");
    const manifest: FirmwareManifest = {
      version,
      size: image.length,
      md5: actualMd5,
      sha256: createHash("sha256").update(image).digest("hex"),
      uploaded_at: now.toISOString(),
    };
    fs.mkdirSync(this.dir, { recursive: true });
    // The compact JSON header ends at the first newline. Everything after it is the image.
    const snapshot = Buffer.concat([Buffer.from(`${JSON.stringify(manifest)}\n`), image]);
    const staged = `${this.releasePath}.${randomUUID()}.tmp`;
    const fd = fs.openSync(staged, "wx");
    try {
      try {
        fs.writeFileSync(fd, snapshot);
        fs.fsyncSync(fd);
      } finally {
        fs.closeSync(fd);
      }
      fs.renameSync(staged, this.releasePath);
    } catch (error) {
      try {
        fs.rmSync(staged, { force: true });
      } catch {
        // Report the publication error even if its temporary file cannot be removed.
      }
      throw error;
    }
    return manifest;
  }
}
