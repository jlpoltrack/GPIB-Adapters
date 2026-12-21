import { describe, expect, it } from 'vitest';
import { buildLabel, parseBuilds } from './builds';

const good = {
  branch: 'fix/srq',
  commit: '0123456789abcdef0123456789abcdef01234567',
  date: '2026-12-17',
  files: { stm32: 'USBGPIB-STM32-fix-srq-0123456.bin', wch: 'LANGPIB-WCH-fix-srq-0123456.dfu' },
};

describe('branch builds', () => {
  it('reads the index and labels a build', () => {
    expect(parseBuilds({ builds: [good] })).toEqual([good]);
    expect(buildLabel(good)).toBe('fix/srq (0123456, 2026-12-17)');
  });

  it('leaves out entries that do not look right', () => {
    const bad = [
      null,
      {},
      { ...good, commit: 'main' },
      { ...good, files: null },
      { ...good, files: { wch: '../main/evil.dfu' } },
      { ...good, files: { wch: 'https://example.com/x.dfu' } },
    ];
    expect(parseBuilds({ builds: [...bad, good] })).toEqual([good]);
    expect(parseBuilds(null)).toEqual([]);
    expect(parseBuilds({ builds: 'x' })).toEqual([]);
  });
});
