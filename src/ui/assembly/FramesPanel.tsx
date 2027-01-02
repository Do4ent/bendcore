/**
 * Panel "Frames" (docs/assembly/FRAMES_IN_ASSEMBLY.md): inserts a welded frame from a part document, its members as
 * separate components or the part as one, and rebuilds the members of a frame from a changed part file.
 */

import React, { useState } from 'react';
import { useI18n } from '../app/i18n';

export interface FramesPanelProps {
  /** Frame subassemblies of the top level. */
  frames: { id: number; name: string }[];
  onInsert: (data: string, components: boolean) => void;
  onUpdate: (occurrence: number, data: string) => void;
}

/** A hidden file input behind a label: reads the chosen file as text. */
const FileButton: React.FC<{ label: string; testId: string; onText: (text: string) => void }> = ({ label, testId, onText }) => (
  <label className="as-file-button">
    <span>{label}</span>
    <input
      type="file"
      accept=".json"
      data-testid={testId}
      onChange={(e) => {
        const file = e.target.files?.[0];
        e.target.value = '';
        if (file) void file.text().then(onText);
      }}
    />
  </label>
);

export const FramesPanel: React.FC<FramesPanelProps> = ({ frames, onInsert, onUpdate }) => {
  const { t } = useI18n();
  const [components, setComponents] = useState(true);
  return (
    <div className="as-panel" data-testid="frames-panel">
      <h3>{t('assembly.frames.title')}</h3>
      <p className="as-hint">{t('assembly.frames.hint')}</p>
      <label>
        <input type="checkbox" checked={components} onChange={(e) => setComponents(e.target.checked)} data-testid="frames-components" />
        {t('assembly.frames.components')}
      </label>
      <FileButton label={t('assembly.frames.insert')} testId="frames-insert" onText={(data) => onInsert(data, components)} />
      <h4>{t('assembly.frames.existing')}</h4>
      {frames.length === 0 && <p className="as-hint">{t('assembly.frames.none')}</p>}
      <ul>
        {frames.map((f) => (
          <li key={f.id} data-testid={`frame-${f.id}`}>
            {f.name}
            <FileButton label={t('assembly.frames.update')} testId={`frame-update-${f.id}`} onText={(data) => onUpdate(f.id, data)} />
          </li>
        ))}
      </ul>
    </div>
  );
};
