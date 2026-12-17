/** Banks in pad order: A01–A16 up to H113–H128. */
export const BANKS = ['A', 'B', 'C', 'D', 'E', 'F', 'G', 'H'] as const;

export type Bank = (typeof BANKS)[number];

export function isBank(value: string): value is Bank {
  return (BANKS as readonly string[]).includes(value);
}

/** First global pad index of a bank (A → 0, H → 112); unknown banks fall back to A. */
export function bankOffset(bank: string): number {
  const index = BANKS.indexOf(bank as Bank);
  return index < 0 ? 0 : index * 16;
}

/** Global pad index → bank label (0 → "A01", 127 → "H16"). */
export function padLabel(pad: number): string {
  const bank = BANKS[Math.floor(pad / 16)] ?? 'A';
  return `${bank}${String((pad % 16) + 1).padStart(2, '0')}`;
}

/** Bank label → global pad index ("B03" → 18). Null when malformed. */
export function parsePadLabel(text: string): number | null {
  const m = /^([A-Ha-h])(0?[1-9]|1[0-6])$/.exec(text.trim());
  if (!m) return null;
  const bank = BANKS.indexOf(m[1].toUpperCase() as Bank);
  if (bank < 0) return null;
  return bank * 16 + (Number(m[2]) - 1);
}
