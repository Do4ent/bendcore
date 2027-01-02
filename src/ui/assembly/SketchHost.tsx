/**
 * The sketch editor of the part modeler inside the assembly page (docs/ui/SKETCH_EDITOR.md, "Из сборки"). It serves the
 * layout sketch of an assembly (docs/assembly/SKELETON.md) and the contour of a cut by a sketch
 * (docs/assembly/ASSEMBLY_FEATURES.md). The modeling module is not part of the assembly module: it is loaded when the
 * first editor opens (a page that never opens one never loads it), holds a temporary part document with one sketch on
 * the XY plane, and is released when the editor closes. "Done" gives the sketch data to the caller as they are;
 * "Cancel" gives nothing.
 */

import React, { useEffect, useRef, useState } from 'react';
import type { ModelingKernel, SketchData } from '../../wasm/bendcore_modeling_api.mjs';
import { useI18n } from '../app/i18n';
import { kernelMessageLine, localizeKernelError } from '../app/kernelMessages';
import { loadModelingFrom, defaultModelingBaseUrl } from '../modeling/modelingLoader';
import SketchEditor from '../modeling/sketch/SketchEditor';
import { parseSketch } from './sketchData';
import type { Remote, WasmClient } from '../worker/wasmClient';
import type { PartDocumentHandle } from '../../wasm/bendcore_modeling_api.mjs';

export interface SketchHostProps {
  /** The sketch to start from, as JSON text; null: an empty sketch. */
  initial: string | null;
  /** Element the sketch ribbon is rendered into. */
  ribbonHost: HTMLElement | null;
  /** The sketch of a mechanism: no conflict marks for block turns (SketchEditor.layoutMode). */
  layoutMode?: boolean;
  /** A line above the editor (the axes of the plane of the operation, the use of the layout). */
  hint?: React.ReactNode;
  /** "Done": the sketch data. The caller closes the host. */
  onDone: (data: SketchData) => void;
  onCancel: () => void;
  /** The modeling module did not start or the temporary document could not be made. */
  onFailed?: (message: string) => void;
  /** The module loader; the page default serves /modeling/. Replaced by tests. */
  loadModeling?: () => Promise<WasmClient<ModelingKernel>>;
}

interface Ready {
  client: WasmClient<ModelingKernel>;
  doc: Remote<PartDocumentHandle>;
  featureId: string;
}

const SketchHost: React.FC<SketchHostProps> = ({ initial, ribbonHost, layoutMode = false, hint, onDone, onCancel, onFailed, loadModeling }) => {
  const { t } = useI18n();
  const [ready, setReady] = useState<Ready | null>(null);
  const [failure, setFailure] = useState<string | null>(null);
  const failedRef = useRef(onFailed);
  failedRef.current = onFailed;
  const loader = useRef(loadModeling);
  loader.current = loadModeling;
  const initialRef = useRef(initial);

  useEffect(() => {
    let cancelled = false;
    let client: WasmClient<ModelingKernel> | null = null;
    let doc: Remote<PartDocumentHandle> | null = null;
    (async () => {
      try {
        client = await (loader.current ?? (() => loadModelingFrom(defaultModelingBaseUrl())))();
        const created = await client.root.createDocument();
        doc = created;
        if (cancelled) return;
        const featureId = await created.addFeature({ type: 'Sketch', options: { plane: 'XY' }, sketch: parseSketch(initialRef.current) });
        if (cancelled) return;
        setReady({ client, doc: created, featureId });
      } catch (e) {
        if (cancelled) return;
        const message = kernelMessageLine(localizeKernelError(t, e));
        setFailure(message);
        failedRef.current?.(message);
      }
    })();
    return () => {
      cancelled = true;
      setReady(null);
      // The temporary document and the module are released with the editor.
      void Promise.resolve(doc?.dispose()).catch(() => undefined);
      client?.dispose();
    };
    // The editor starts once per mount: a changed `initial` is a new session (the caller remounts).
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  return (
    <div className="as-sketch-host" data-testid="sketch-host" data-state={failure ? 'failed' : ready ? 'ready' : 'loading'}>
      {hint && (
        <p className="as-sketch-hint" data-testid="sketch-host-hint">
          {hint}
        </p>
      )}
      {failure && (
        <div className="kv-error" role="alert" data-testid="sketch-host-error">
          {failure}
          <button type="button" data-testid="sketch-host-close" onClick={onCancel}>
            {t('assembly.skeleton.sketchClose')}
          </button>
        </div>
      )}
      {!ready && !failure && <p data-testid="sketch-host-loading">{t('assembly.skeleton.sketchLoading')}</p>}
      {ready && (
        <div className="as-sketch-body">
          <SketchEditor
            doc={ready.doc}
            kernel={ready.client.root}
            featureId={ready.featureId}
            body={null}
            onExit={onDone}
            onCancel={onCancel}
            ribbonHost={ribbonHost}
            layoutMode={layoutMode}
          />
        </div>
      )}
    </div>
  );
};

export default SketchHost;
