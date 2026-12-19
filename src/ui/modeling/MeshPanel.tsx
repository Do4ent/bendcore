/**
 * Panel "Сетка" (docs/modeling/MESH_TO_BREP.md, stage D2): the result of a mesh node (body or shell, free edges), the regions
 * the node recognised (type, parameters, area, error) with a highlight of the chosen region in the viewport, the cut of a
 * reference mesh by a plane and the measures of meshes (distance, area of a region, volume of a closed mesh). The page calls the
 * kernel; the panel keeps the form values.
 */

import React, { useState } from 'react';
import type { MeshNodeResultView } from '../../wasm/bendcore_modeling_api.mjs';
import { AXIS_NORMALS, clipPlane, parsePoint, regionParams } from './meshPanelModel';
import { useI18n } from '../app/i18n';
import type { MessageKey } from '../app/i18n';

export interface MeshPanelNode {
  id: string;
  label: string;
  result: MeshNodeResultView;
}

export interface MeshPanelMesh {
  id: string;
  label: string;
  closed: boolean;
  volume: number;
}

export interface MeshPanelProps {
  nodes: readonly MeshPanelNode[];
  meshes: readonly MeshPanelMesh[];
  /** Node shown; null: the last one. */
  selectedNode: string | null;
  onSelectNode(id: string): void;
  /** The region highlighted in the viewport: node id and region index; null: none. */
  highlight: { node: string; region: number } | null;
  onHighlight(highlight: { node: string; region: number } | null): void;
  /** Cuts mesh `id` by the plane; resolves with the id of the new mesh. */
  onClip(id: string, plane: { origin: [number, number, number]; normal: [number, number, number] }, cap: boolean): Promise<string>;
  onDistance(a: string, b: string): Promise<number>;
  onPointDistance(id: string, point: [number, number, number]): Promise<number>;
  onRegionArea(node: string, region: number): Promise<number>;
  onClose(): void;
}

const fmt = (v: number, digits = 3) => Number(v.toFixed(digits)).toString();

const MeshPanel: React.FC<MeshPanelProps> = ({
  nodes,
  meshes,
  selectedNode,
  onSelectNode,
  highlight,
  onHighlight,
  onClip,
  onDistance,
  onPointDistance,
  onRegionArea,
  onClose,
}) => {
  const { t } = useI18n();
  const node = nodes.find((n) => n.id === selectedNode) ?? nodes[nodes.length - 1];
  const result = node?.result;
  const [clipMesh, setClipMesh] = useState<string>('');
  const [axis, setAxis] = useState<'X' | 'Y' | 'Z'>('Z');
  const [offset, setOffset] = useState('0');
  const [cap, setCap] = useState(true);
  const [message, setMessage] = useState<string | null>(null);
  const [meshA, setMeshA] = useState('');
  const [meshB, setMeshB] = useState('');
  const [point, setPoint] = useState('0; 0; 0');
  const a = meshes.find((m) => m.id === meshA) ?? meshes[0];
  const clipId = meshes.find((m) => m.id === clipMesh)?.id ?? meshes[0]?.id ?? '';

  const guarded = (job: () => Promise<string>) => {
    void job().then(setMessage, (e: unknown) => setMessage(e instanceof Error ? e.message : String(e)));
  };

  return (
    <section data-testid="mesh-fit-panel" className="pm-analysis">
      <h2>{t('mesh.panel.title')}</h2>
      {nodes.length === 0 && (
        <p className="pm-hint" data-testid="mesh-no-nodes">
          {t('mesh.panel.noNodes')}
        </p>
      )}
      {nodes.length > 1 && (
        <label className="pm-field">
          <span>{t('mesh.panel.node')}</span>
          <select value={node?.id ?? ''} data-testid="mesh-node" onChange={(e) => onSelectNode(e.target.value)}>
            {nodes.map((n) => (
              <option key={n.id} value={n.id}>
                {n.label}
              </option>
            ))}
          </select>
        </label>
      )}
      {result && (
        <>
          <p className="pm-hint" data-testid="mesh-body-state">
            {result.closed
              ? t('mesh.panel.closed', { faces: String(result.faces), triangles: String(result.triangles) })
              : t('mesh.panel.open', { edges: String(result.freeEdges.length) })}
            {result.skipped > 0 && ` ${t('mesh.panel.skipped', { n: String(result.skipped) })}`}
          </p>
          {!result.closed && (
            <details data-testid="mesh-free-edges">
              <summary>{t('mesh.free.title', { n: String(result.freeEdges.length) })}</summary>
              <ul>
                {result.freeEdges.slice(0, 50).map((e, i) => (
                  <li key={i}>
                    ({e.a.map((c) => fmt(c)).join('; ')}) - ({e.b.map((c) => fmt(c)).join('; ')})
                  </li>
                ))}
              </ul>
            </details>
          )}
          {result.warnings.map((w, i) => (
            <p className="pm-hint" key={i} data-testid="mesh-warning">
              {w}
            </p>
          ))}
          {result.fitted && (
            <>
              <h3>{t('mesh.panel.regions')}</h3>
              {result.regions.length === 0 ? (
                <p className="pm-hint">{t('mesh.panel.noRegions')}</p>
              ) : (
                <table className="pm-table" data-testid="mesh-regions">
                  <thead>
                    <tr>
                      {(['kind', 'params', 'triangles', 'area', 'error', 'built'] as const).map((c) => (
                        <th key={c}>{t(`mesh.panel.col.${c}` as MessageKey)}</th>
                      ))}
                    </tr>
                  </thead>
                  <tbody>
                    {result.regions.map((r) => {
                      const p = regionParams(r);
                      const on = highlight?.node === node.id && highlight.region === r.index;
                      return (
                        <tr
                          key={r.index}
                          data-testid={`mesh-region-${r.index}`}
                          data-kind={r.kind}
                          aria-selected={on}
                          style={{ cursor: 'pointer', fontWeight: on ? 600 : 400 }}
                          title={t(on ? 'mesh.panel.clear' : 'mesh.panel.highlight')}
                          onClick={() => onHighlight(on ? null : { node: node.id, region: r.index })}
                        >
                          <td>{t(`mesh.kind.${r.kind}` as MessageKey)}</td>
                          <td data-testid={`mesh-region-params-${r.index}`}>{t(p.key, p.values)}</td>
                          <td>{r.triangles}</td>
                          <td>{fmt(r.area, 2)}</td>
                          <td>{fmt(r.maxError, 4)}</td>
                          <td>{t(r.built ? 'mesh.panel.built.yes' : 'mesh.panel.built.no')}</td>
                        </tr>
                      );
                    })}
                  </tbody>
                </table>
              )}
              <p className="pm-hint" data-testid="mesh-facets">
                {t('mesh.panel.facets', { n: String(result.facets), tolerance: fmt(result.tolerance, 4) })}
              </p>
            </>
          )}
        </>
      )}

      {meshes.length > 0 && (
        <>
          <fieldset className="pm-group" data-testid="mesh-clip">
            <legend>{t('mesh.clip.title')}</legend>
            <label className="pm-field">
              <span>{t('mesh.clip.mesh')}</span>
              <select value={clipId} data-testid="mesh-clip-mesh" onChange={(e) => setClipMesh(e.target.value)}>
                {meshes.map((m) => (
                  <option key={m.id} value={m.id}>
                    {m.id}: {m.label}
                  </option>
                ))}
              </select>
            </label>
            <label className="pm-field">
              <span>{t('mesh.clip.axis')}</span>
              <select value={axis} data-testid="mesh-clip-axis" onChange={(e) => setAxis(e.target.value as 'X' | 'Y' | 'Z')}>
                {(Object.keys(AXIS_NORMALS) as ('X' | 'Y' | 'Z')[]).map((k) => (
                  <option key={k} value={k}>
                    {k}
                  </option>
                ))}
              </select>
            </label>
            <label className="pm-field">
              <span>{t('mesh.clip.offset')}</span>
              <input value={offset} data-testid="mesh-clip-offset" onChange={(e) => setOffset(e.target.value)} />
            </label>
            <label className="pm-field">
              <span>{t('mesh.clip.cap')}</span>
              <input type="checkbox" checked={cap} data-testid="mesh-clip-cap" onChange={(e) => setCap(e.target.checked)} />
            </label>
            <button
              type="button"
              data-testid="mesh-clip-run"
              disabled={!clipId || !Number.isFinite(Number(offset.replace(',', '.')))}
              onClick={() =>
                guarded(async () => {
                  const id = await onClip(clipId, clipPlane(axis, Number(offset.replace(',', '.'))), cap);
                  return t('mesh.clip.done', { id });
                })
              }
            >
              {t('mesh.clip.run')}
            </button>
          </fieldset>

          <fieldset className="pm-group" data-testid="mesh-measure">
            <legend>{t('mesh.measure.title')}</legend>
            <label className="pm-field">
              <span>{t('mesh.measure.a')}</span>
              <select value={a?.id ?? ''} data-testid="mesh-measure-a" onChange={(e) => setMeshA(e.target.value)}>
                {meshes.map((m) => (
                  <option key={m.id} value={m.id}>
                    {m.id}
                  </option>
                ))}
              </select>
            </label>
            <label className="pm-field">
              <span>{t('mesh.measure.b')}</span>
              <select value={meshB} data-testid="mesh-measure-b" onChange={(e) => setMeshB(e.target.value)}>
                <option value="" />
                {meshes
                  .filter((m) => m.id !== a?.id)
                  .map((m) => (
                    <option key={m.id} value={m.id}>
                      {m.id}
                    </option>
                  ))}
              </select>
            </label>
            <button
              type="button"
              data-testid="mesh-measure-distance"
              disabled={!a || !meshB}
              onClick={() => guarded(async () => t('mesh.measure.distanceValue', { value: fmt(await onDistance(a.id, meshB), 4) }))}
            >
              {t('mesh.measure.distance')}
            </button>
            <label className="pm-field">
              <span>{t('mesh.measure.point')}</span>
              <input value={point} data-testid="mesh-measure-point" onChange={(e) => setPoint(e.target.value)} />
            </label>
            <button
              type="button"
              data-testid="mesh-measure-point-run"
              disabled={!a}
              onClick={() =>
                guarded(async () => {
                  const p = parsePoint(point);
                  if (!p) return t('mesh.measure.bad');
                  return t('mesh.measure.distanceValue', { value: fmt(await onPointDistance(a.id, p), 4) });
                })
              }
            >
              {t('mesh.measure.pointDistance')}
            </button>
            {a && (
              <p className="pm-hint" data-testid="mesh-fit-volume">
                {a.closed ? t('mesh.measure.volume', { value: fmt(a.volume, 3) }) : t('mesh.measure.open')}
              </p>
            )}
            {result?.fitted && highlight && highlight.node === node.id && (
              <button
                type="button"
                data-testid="mesh-region-area"
                onClick={() => guarded(async () => t('mesh.measure.regionArea', { value: fmt(await onRegionArea(highlight.node, highlight.region), 3) }))}
              >
                {t('mesh.measure.regionArea', { value: '?' })}
              </button>
            )}
          </fieldset>
        </>
      )}
      {message && (
        <p className="pm-hint" data-testid="mesh-message">
          {message}
        </p>
      )}
      <div className="pm-buttons">
        <button type="button" data-testid="mesh-close" onClick={onClose}>
          {t('mesh.panel.close')}
        </button>
      </div>
    </section>
  );
};

export default MeshPanel;
