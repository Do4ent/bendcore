// "Свой материал" of the properties block: every field of a material, the range checks of the kernel
// (validateMaterial runs in loadMaterials), the user's library in the browser storage and its
// export and import as 'bendcore-materials' (docs/ui/PART_MODELING_UI.md, «Материал»).

import React, { useState } from 'react';

import { useI18n } from './i18n';
import { materialsDocument, materialsOfDocument, mergeMaterials, readUserMaterials, writeUserMaterials } from './dataLibrary';
import type { DataTarget, MaterialRecord } from './dataLibrary';

const CATEGORIES = ['steel', 'stainless_steel', 'aluminum', 'titanium', 'plastic', 'other'] as const;

const NUMBERS = [
  ['density_kg_m3', 'material.custom.density'],
  ['young_modulus_mpa', 'material.custom.young'],
  ['poisson_ratio', 'material.custom.poisson'],
  ['yield_strength_mpa', 'material.custom.yield'],
  ['thermal_conductivity_w_mk', 'material.custom.conductivity'],
] as const;

const TEXTS = [
  ['name', 'material.custom.name'],
  ['designation', 'material.custom.designation'],
  ['standard', 'material.custom.standard'],
  ['edition', 'material.custom.edition'],
  ['source', 'material.custom.source'],
] as const;

export interface CustomMaterialPanelProps {
  /** The module that checks and takes the library. */
  target: DataTarget;
  /** The library has changed; `chosen` is the id of the saved material. */
  onChanged: (chosen: string | null) => void;
  onClose: () => void;
}

/** A new id of the user's library for a material name. */
export function materialId(name: string, taken: readonly string[]): string {
  const base = `user_${name.trim().toLowerCase().replace(/[^\p{L}\p{N}]+/gu, '_').replace(/^_+|_+$/g, '') || 'material'}`;
  let id = base;
  for (let i = 2; taken.includes(id); ++i) id = `${base}_${i}`;
  return id;
}

export const CustomMaterialPanel: React.FC<CustomMaterialPanelProps> = ({ target, onChanged, onClose }) => {
  const { t } = useI18n();
  const [list, setList] = useState<MaterialRecord[]>(() => readUserMaterials());
  const [editing, setEditing] = useState('');
  const [fields, setFields] = useState<Record<string, string>>({ category: 'steel', color: '#a0a0a0' });
  const [error, setError] = useState('');
  const set = (key: string, value: string) => setFields((f) => ({ ...f, [key]: value }));

  const choose = (id: string) => {
    setEditing(id);
    setError('');
    const m = list.find((x) => x.id === id);
    setFields(
      m
        ? Object.fromEntries(Object.entries(m).map(([k, v]) => [k, k === 'color' ? String(v).toLowerCase() : String(v)]))
        : { category: 'steel', color: '#a0a0a0' },
    );
  };

  /** Loads the new library into the module (the kernel refuses bad values) and stores it. */
  const commit = async (next: MaterialRecord[], chosen: string | null) => {
    try {
      await target.loadMaterials('user', next.length ? materialsDocument(next) : '');
    } catch (e) {
      setError((e as Error).message);
      return false;
    }
    writeUserMaterials(next);
    setList(next);
    setError('');
    onChanged(chosen);
    return true;
  };

  const save = async () => {
    const id = editing || materialId(fields.name ?? '', list.map((m) => m.id));
    const record: MaterialRecord = {
      id,
      name: (fields.name ?? '').trim(),
      category: fields.category,
      density_kg_m3: Number(fields.density_kg_m3?.replace(',', '.') || Number.NaN),
      color: fields.color,
      source: (fields.source ?? '').trim(),
      verified: false,
      version: 1,
    };
    for (const [key] of NUMBERS.slice(1)) {
      const value = fields[key]?.trim();
      if (value) record[key] = Number(value.replace(',', '.'));
    }
    for (const key of ['designation', 'standard', 'edition'] as const) {
      const value = fields[key]?.trim();
      if (value) record[key] = value;
    }
    const wrong = NUMBERS.find(([key]) => record[key] !== undefined && !Number.isFinite(record[key]));
    if (wrong) {
      setError(t('material.custom.notANumber', { field: t(wrong[1]) }));
      return;
    }
    if (await commit(mergeMaterials(list, [record]), id)) setEditing(id);
  };

  const remove = async () => {
    if (await commit(list.filter((m) => m.id !== editing), null)) choose('');
  };

  const exportLibrary = () => {
    const url = URL.createObjectURL(new Blob([materialsDocument(list)], { type: 'application/json' }));
    const a = document.createElement('a');
    a.href = url;
    a.download = 'materials.bendcore-materials.json';
    a.click();
    URL.revokeObjectURL(url);
  };

  const importLibrary = async (file: File) => {
    const added = materialsOfDocument(await file.text());
    if (!added.length) {
      setError(t('material.custom.badFile'));
      return;
    }
    await commit(mergeMaterials(list, added), null);
  };

  return (
    <div data-testid="custom-material" style={{ display: 'grid', gap: 4 }}>
      <label>
        {t('material.custom.entry')}{' '}
        <select value={editing} onChange={(e) => choose(e.target.value)} data-testid="custom-material-entry">
          <option value="">{t('material.custom.new')}</option>
          {list.map((m) => (
            <option key={m.id} value={m.id}>
              {m.name}
            </option>
          ))}
        </select>
      </label>
      <label>
        {t('material.custom.category')}{' '}
        <select value={fields.category} onChange={(e) => set('category', e.target.value)} data-testid="custom-material-category">
          {CATEGORIES.map((c) => (
            <option key={c} value={c}>
              {t(`part.materialCategory.${c}`)}
            </option>
          ))}
        </select>
      </label>
      {[...TEXTS, ...NUMBERS].map(([key, label]) => (
        <label key={key}>
          {t(label)}{' '}
          <input value={fields[key] ?? ''} onChange={(e) => set(key, e.target.value)} data-testid={`custom-material-${key}`} />
        </label>
      ))}
      <label>
        {t('material.custom.color')}{' '}
        <input type="color" value={fields.color} onChange={(e) => set('color', e.target.value)} />
      </label>
      {error && (
        <p role="alert" data-testid="custom-material-error">
          {error}
        </p>
      )}
      <div>
        <button type="button" onClick={() => void save()} data-testid="custom-material-save">
          {t('material.custom.save')}
        </button>
        <button type="button" disabled={!editing} onClick={() => void remove()} data-testid="custom-material-remove">
          {t('material.custom.remove')}
        </button>
        <button type="button" disabled={!list.length} onClick={exportLibrary} data-testid="custom-material-export">
          {t('material.custom.export')}
        </button>
        <button type="button" onClick={onClose}>
          {t('material.custom.close')}
        </button>
      </div>
      <label>
        {t('material.custom.import')}{' '}
        <input
          type="file"
          accept=".json"
          data-testid="custom-material-import"
          onChange={(e) => {
            const file = e.target.files?.[0];
            e.target.value = '';
            if (file) void importLibrary(file);
          }}
        />
      </label>
    </div>
  );
};
