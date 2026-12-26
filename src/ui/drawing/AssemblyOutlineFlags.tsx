// Flags of an assembly view that replace the model lines of the standard fasteners and springs with the
// outline images of GOST 2.315 and 2.401 (docs/drawing/ANNOTATIONS.md, "Крепёж и пружины").
import React from 'react';
import type { MessageKey } from '../app/i18n';

type Translate = (key: MessageKey) => string;

export interface AssemblyOutlineFlagsProps {
  t: Translate;
  fasteners: boolean;
  springs: boolean;
  onToggle: (flag: 'fasteners' | 'springs') => void;
}

export function AssemblyOutlineFlags({ t, fasteners, springs, onToggle }: AssemblyOutlineFlagsProps) {
  return (
    <>
      <label className="dr-check" title={t('drawing.fastenersHint')}>
        <input type="checkbox" checked={fasteners} data-testid="view-fasteners" onChange={() => onToggle('fasteners')} />
        {t('drawing.fasteners')}
      </label>
      <label className="dr-check" title={t('drawing.springsHint')}>
        <input type="checkbox" checked={springs} data-testid="view-springs" onChange={() => onToggle('springs')} />
        {t('drawing.springs')}
      </label>
    </>
  );
}

// The views that can show them: not a detail, an axonometric view or a flat pattern.
export const showsOutlineFlags = (modelKind: string, viewKind: string) =>
  modelKind === 'assembly' && viewKind !== 'detail' && viewKind !== 'axonometric' && viewKind !== 'flat';
