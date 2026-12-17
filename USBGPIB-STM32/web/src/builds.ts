/** Branch builds: CI keeps the latest firmware of every branch on the repo's `test-builds` branch
 * (tools/publish_test_build.py). raw.githubusercontent.com lets other sites read it; release assets don't. */
import type { Board } from './adapters';

export const BUILDS_URL = 'https://raw.githubusercontent.com/jlpoltrack/GPIB-Adapters/test-builds/';

export interface Build {
  branch: string;
  commit: string;
  date: string;
  files: Partial<Record<Board, string>>;
}

const FILE = /^[A-Za-z0-9][A-Za-z0-9.-]*\.(bin|dfu)$/;

/** index.json's builds; entries that don't look right are left out. */
export function parseBuilds(index: unknown): Build[] {
  const list = (index as { builds?: unknown } | null)?.builds;
  if (!Array.isArray(list)) return [];
  return (list as Partial<Build>[]).filter(
    (b): b is Build =>
      typeof b?.branch === 'string' &&
      typeof b.commit === 'string' &&
      /^[0-9a-f]{40}$/.test(b.commit) &&
      typeof b.date === 'string' &&
      typeof b.files === 'object' &&
      b.files !== null &&
      Object.values(b.files).every((f) => typeof f === 'string' && FILE.test(f)),
  );
}

export function buildLabel(b: Build): string {
  return `${b.branch} (${b.commit.slice(0, 7)}, ${b.date})`;
}
