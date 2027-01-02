// Helpers of the mould check panel (docs/modeling/MOLDS.md): the pull directions of the list and the threshold field.

export const MOLD_PULLS = ['+Z', '-Z', '+X', '-X', '+Y', '-Y'] as const;

/** Unit vector of a pull direction of MOLD_PULLS. */
export function moldPullVector(pull: string): [number, number, number] {
  const sign = pull.startsWith('-') ? -1 : 1;
  const v: [number, number, number] = [0, 0, 0];
  v[pull.endsWith('X') ? 0 : pull.endsWith('Y') ? 1 : 2] = sign;
  return v;
}

/** The draft threshold in degrees of the field (a number in [0, 90)), or null. */
export function parseThreshold(text: string): number | null {
  const v = Number(text.trim().replace(',', '.'));
  return text.trim() !== '' && Number.isFinite(v) && v >= 0 && v < 90 ? v : null;
}
