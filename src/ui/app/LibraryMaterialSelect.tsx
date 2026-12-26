/**
 * Material of the kernel library (docs/kernel/ANALYSIS.md, section 1) chosen in the assembly
 * component properties and in the drawing (docs/ui/ASSEMBLY_UI.md, docs/drawing/DRAWING_DOCUMENT.md):
 * the same grouping by category and the same hints ("not checked") as the part page. Choosing a
 * library material hands its name and density to the editor; the text field next to it stays the
 * manual override — a text that is not a library name shows the first option ("as typed").
 */

import React from 'react';
import { caption, useI18n } from './i18n';
import type { LibraryMaterial } from '../../wasm/bendcore_kernel_api.mjs';

export type { LibraryMaterial };

/** Library material whose id or name is the text (the assembly and the drawing store names). */
export function libraryMaterialOf(materials: readonly LibraryMaterial[], text: string): LibraryMaterial | null {
  const s = text.trim();
  if (!s) return null;
  return materials.find((m) => m.id === s || m.name === s) ?? null;
}

/** Library materials by category, in library order. */
export function libraryMaterialGroups(materials: readonly LibraryMaterial[]): [string, LibraryMaterial[]][] {
  const groups = new Map<string, LibraryMaterial[]>();
  for (const m of materials) groups.set(m.category, [...(groups.get(m.category) ?? []), m]);
  return [...groups.entries()];
}

export interface LibraryMaterialSelectProps {
  materials: readonly LibraryMaterial[];
  /** Current material text: selects the library material with this id or name. */
  value: string;
  onChoose: (material: LibraryMaterial) => void;
  testId: string;
  disabled?: boolean;
}

export const LibraryMaterialSelect: React.FC<LibraryMaterialSelectProps> = ({ materials, value, onChoose, testId, disabled }) => {
  const { t } = useI18n();
  const current = libraryMaterialOf(materials, value);
  return (
    <select
      value={current?.id ?? ''}
      data-testid={testId}
      disabled={disabled || materials.length === 0}
      title={t('material.library.hint')}
      onChange={(e) => {
        const m = materials.find((x) => x.id === e.target.value);
        if (m) onChoose(m);
      }}
    >
      <option value="">{value.trim() ? t('material.library.typed') : t('material.library.none')}</option>
      {libraryMaterialGroups(materials).map(([category, items]) => (
        <optgroup key={category} label={caption(t, 'part.materialCategory.', category)}>
          {items.map((m) => (
            <option key={m.id} value={m.id} title={m.verified ? m.source : t('part.material.unverified')}>
              {m.name}
            </option>
          ))}
        </optgroup>
      ))}
    </select>
  );
};
