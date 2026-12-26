/**
 * Panel "Project files and exchange" (docs/assembly/EXCHANGE.md): the files of the assembly with
 * the references between them (replace a path, rename a file), packing the project into one ZIP and
 * unpacking it, the STEP file set with external references, STEP by display state and glTF.
 */

import React, { useState } from 'react';
import type { AssemblyState, ProjectFile, ProjectInspection, ProjectPackOptions } from '../../wasm/bendcore_assembly_api.mjs';
import { useI18n } from '../app/i18n';
import type { MessageKey } from '../app/i18n';
import { readProjectFiles } from './projectFiles';
import { folderPickerAvailable } from './projectFolder';

export interface ProjectSet {
  root: string;
  files: ProjectFile[];
  inspection: ProjectInspection;
  /** Paths changed or renamed since the set was gathered. */
  changed: string[];
}

export interface ProjectPanelProps {
  state: AssemblyState;
  disabled: boolean;
  set: ProjectSet | null;
  /** Gathers the set from the open assembly; `added` are files chosen by the user. */
  onGather: (added: ProjectFile[]) => void;
  onRename: (from: string, to: string) => void;
  onRetarget: (oldTarget: string, newTarget: string) => void;
  /** The opened project folder and its files the set no longer holds; null without a folder. */
  folder?: { name: string; obsolete: string[] } | null;
  onOpenFolder?: () => void;
  onWriteFolder?: () => void;
  /** Removes the obsolete files from the folder; the panel has asked for a confirmation. */
  onRemoveObsolete?: () => void;
  onSaveChanged: () => void;
  onOpenSet: () => void;
  onPack: (options: ProjectPackOptions) => void;
  onUnpack: (file: File) => void;
  onExportStepSet: (pmi: boolean) => void;
  onImportStepSet: (files: ProjectFile[]) => void;
  onExportStepState: (displayState: string, stateLayers: boolean) => void;
  onExportGltf: (binary: boolean) => void;
}

export const ProjectPanel: React.FC<ProjectPanelProps> = (props) => {
  const { state, set, disabled } = props;
  const { t } = useI18n();
  const [added, setAdded] = useState<ProjectFile[]>([]);
  const [names, setNames] = useState<Record<string, string>>({});
  const [targets, setTargets] = useState<Record<string, string>>({});
  const [prefix, setPrefix] = useState('');
  const [suffix, setSuffix] = useState('');
  const [drawings, setDrawings] = useState(true);
  const [allowMissing, setAllowMissing] = useState(false);
  const [display, setDisplay] = useState('');
  const [layers, setLayers] = useState(true);
  const [pmi, setPmi] = useState(false);
  const [confirmRemove, setConfirmRemove] = useState(false);

  const add = async (list: FileList | null) => {
    if (!list?.length) return;
    const files = await readProjectFiles(list);
    const next = [...added.filter((a) => !files.some((f) => f.path === a.path)), ...files];
    setAdded(next);
    props.onGather(next);
  };
  const displayState = display || state.displayStates[0]?.name || '';
  const missing = set?.inspection.references.filter((r) => r.missing) ?? [];

  return (
    <div className="as-panel" data-testid="project-panel">
      <h3>{t('assembly.project.title')}</h3>
      <button type="button" data-testid="project-gather" disabled={disabled} onClick={() => props.onGather(added)}>
        {t('assembly.project.gather')}
      </button>
      {folderPickerAvailable() && props.onOpenFolder && (
        <>
          <button type="button" data-testid="project-open-folder" disabled={disabled} onClick={props.onOpenFolder}>
            {t('assembly.project.openFolder')}
          </button>
          {props.folder && (
            <p className="as-muted" data-testid="project-folder-name">{t('assembly.project.folder', { name: props.folder.name })}</p>
          )}
        </>
      )}
      <label className="as-field">
        {t('assembly.project.addFiles')}
        <input type="file" multiple data-testid="project-files-input" onChange={(e) => { void add(e.target.files); e.target.value = ''; }} />
      </label>
      <label className="as-field">
        {t('assembly.project.addFolder')}
        <input
          type="file"
          data-testid="project-folder-input"
          {...({ webkitdirectory: '' } as object)}
          onChange={(e) => { void add(e.target.files); e.target.value = ''; }}
        />
      </label>

      {set && (
        <>
          <h4>{t('assembly.project.files', { count: set.files.length })}</h4>
          <table className="as-table" data-testid="project-files">
            <tbody>
              {set.inspection.files.map((f) => (
                <tr key={f.path} data-path={f.path}>
                  <td>
                    {f.path}
                    <div className="as-muted">{t(`assembly.project.kind.${f.kind}` as MessageKey)}</div>
                  </td>
                  <td>
                    <input
                      aria-label={t('assembly.project.newName', { file: f.path })}
                      value={names[f.path] ?? f.path}
                      onChange={(e) => setNames({ ...names, [f.path]: e.target.value })}
                    />
                  </td>
                  <td>
                    <button
                      type="button"
                      disabled={disabled || !names[f.path] || names[f.path] === f.path}
                      onClick={() => { props.onRename(f.path, names[f.path]); setNames({}); }}
                    >
                      {t('assembly.project.rename')}
                    </button>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>

          <h4>{t('assembly.project.references')}</h4>
          {missing.length > 0 && <p className="as-hint" role="status">{t('assembly.project.missing', { count: missing.length })}</p>}
          <table className="as-table" data-testid="project-references">
            <tbody>
              {set.inspection.references.map((r) => {
                const key = `${r.from}|${r.kind}|${r.reference}|${r.name}|${r.definition}`;
                const old = r.target || r.reference;
                return (
                  <tr key={key} data-missing={r.missing ? 'yes' : 'no'}>
                    <td>
                      {r.from}
                      <div className="as-muted">{t(`assembly.project.ref.${r.kind}` as MessageKey)}{r.name ? `: ${r.name}` : ''}</div>
                    </td>
                    <td>
                      {r.kind === 'external-geometry' ? t('assembly.project.inAssembly') : r.reference}
                      {r.missing && <div className="as-muted">{t('assembly.project.notFound')}</div>}
                    </td>
                    <td>
                      {r.kind !== 'external-geometry' && (
                        <select
                          aria-label={t('assembly.project.replace', { file: r.reference })}
                          value={targets[key] ?? r.target}
                          disabled={disabled}
                          onChange={(e) => {
                            setTargets({});
                            if (e.target.value && e.target.value !== r.target) props.onRetarget(old, e.target.value);
                          }}
                        >
                          <option value="">—</option>
                          {set.files.filter((f) => f.path !== r.from).map((f) => (
                            <option key={f.path} value={f.path}>{f.path}</option>
                          ))}
                        </select>
                      )}
                    </td>
                  </tr>
                );
              })}
            </tbody>
          </table>
          <button type="button" data-testid="project-save-changed" disabled={disabled || set.changed.length === 0} onClick={props.onSaveChanged}>
            {t('assembly.project.saveChanged', { count: set.changed.length })}
          </button>
          {folderPickerAvailable() && props.folder && props.onWriteFolder && (
            <button type="button" data-testid="project-write-folder" disabled={disabled || set.changed.length === 0} onClick={props.onWriteFolder}>
              {t('assembly.project.writeFolder', { count: set.changed.length })}
            </button>
          )}
          {props.folder && props.folder.obsolete.length > 0 && props.onRemoveObsolete && (
            <div className="as-hint" data-testid="project-obsolete" role="status">
              <div>{t('assembly.project.obsolete', { count: props.folder.obsolete.length })}</div>
              <ul>
                {props.folder.obsolete.map((p) => <li key={p}>{p}</li>)}
              </ul>
              {!confirmRemove ? (
                <button type="button" data-testid="project-obsolete-ask" disabled={disabled} onClick={() => setConfirmRemove(true)}>
                  {t('assembly.project.obsoleteRemove')}
                </button>
              ) : (
                <>
                  <button
                    type="button"
                    data-testid="project-obsolete-confirm"
                    disabled={disabled}
                    onClick={() => { setConfirmRemove(false); props.onRemoveObsolete!(); }}
                  >
                    {t('assembly.project.obsoleteConfirm', { count: props.folder.obsolete.length })}
                  </button>
                  <button type="button" data-testid="project-obsolete-keep" onClick={() => setConfirmRemove(false)}>
                    {t('assembly.project.obsoleteKeep')}
                  </button>
                </>
              )}
            </div>
          )}
          <button type="button" data-testid="project-open-set" disabled={disabled} onClick={props.onOpenSet}>
            {t('assembly.project.openSet', { file: set.root })}
          </button>
        </>
      )}

      <h4>{t('assembly.project.pack')}</h4>
      <label className="as-field">
        {t('assembly.project.prefix')}
        <input value={prefix} data-testid="project-prefix" onChange={(e) => setPrefix(e.target.value)} />
      </label>
      <label className="as-field">
        {t('assembly.project.suffix')}
        <input value={suffix} data-testid="project-suffix" onChange={(e) => setSuffix(e.target.value)} />
      </label>
      <label className="as-field">
        <input type="checkbox" checked={drawings} onChange={(e) => setDrawings(e.target.checked)} />
        {t('assembly.project.drawings')}
      </label>
      <label className="as-field">
        <input type="checkbox" checked={allowMissing} data-testid="project-allow-missing" onChange={(e) => setAllowMissing(e.target.checked)} />
        {t('assembly.project.allowMissing')}
      </label>
      <button type="button" data-testid="project-pack" disabled={disabled} onClick={() => props.onPack({ prefix, suffix, drawings, allowMissing })}>
        {t('assembly.project.packButton')}
      </button>
      <label className="as-field">
        {t('assembly.project.unpack')}
        <input
          type="file"
          accept=".zip"
          data-testid="project-unpack-input"
          onChange={(e) => { const f = e.target.files?.[0]; e.target.value = ''; if (f) { setAdded([]); props.onUnpack(f); } }}
        />
      </label>

      <h4>{t('assembly.project.exchange')}</h4>
      <label className="as-field">
        <input type="checkbox" checked={pmi} data-testid="project-step-set-pmi" onChange={(e) => setPmi(e.target.checked)} />
        {t('assembly.project.stepSetPmi')}
      </label>
      <button type="button" data-testid="project-step-set" disabled={disabled} onClick={() => props.onExportStepSet(pmi)}>
        {t('assembly.project.stepSet')}
      </button>
      <label className="as-field">
        {t('assembly.project.stepSetImport')}
        <input
          type="file"
          multiple
          accept=".stp,.step"
          data-testid="project-step-set-input"
          onChange={(e) => {
            const list = e.target.files ? Array.from(e.target.files) : [];
            e.target.value = '';
            if (list.length) void readProjectFiles(list).then(props.onImportStepSet);
          }}
        />
      </label>
      {state.definitions.some((d) => d.importedDimensions?.length) && (
        <table className="as-table" data-testid="project-imported-dimensions">
          <caption>{t('assembly.project.importedDims')}</caption>
          <tbody>
            {state.definitions.flatMap((d) =>
              (d.importedDimensions ?? []).map((dim, i) => (
                <tr key={`${d.id}:${i}`} data-type={dim.type}>
                  <td>{d.name}</td>
                  <td>{t(`assembly.project.dim.${dim.type}` as MessageKey)}</td>
                  <td>{dim.value}{dim.type === 'angle' ? '°' : ' mm'}</td>
                </tr>
              )),
            )}
          </tbody>
        </table>
      )}
      <label className="as-field">
        {t('assembly.project.displayState')}
        <select value={displayState} data-testid="project-display-state" onChange={(e) => setDisplay(e.target.value)}>
          {state.displayStates.map((d) => (
            <option key={d.name} value={d.name}>{d.name}</option>
          ))}
        </select>
      </label>
      <label className="as-field">
        <input type="checkbox" checked={layers} onChange={(e) => setLayers(e.target.checked)} />
        {t('assembly.project.layers')}
      </label>
      <button
        type="button"
        data-testid="project-step-state"
        disabled={disabled || !displayState}
        onClick={() => props.onExportStepState(displayState, layers)}
      >
        {t('assembly.project.stepState')}
      </button>
      <button type="button" data-testid="project-gltf" disabled={disabled} onClick={() => props.onExportGltf(false)}>
        {t('assembly.project.gltf')}
      </button>
      <button type="button" data-testid="project-glb" disabled={disabled} onClick={() => props.onExportGltf(true)}>
        {t('assembly.project.glb')}
      </button>
    </div>
  );
};
