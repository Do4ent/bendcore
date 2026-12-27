/**
 * Panel "Model items" of the drawing editor (W2-5, docs/ui/DRAWING_UI.md, "Элементы модели"): the dimensions of the
 * sketches, the parameters of the operations and the variables of the part the drawing shows; the view to dimension; "Place"
 * per item and "Place all"; the value of an item is changed in the model (one step of the history, the drawing follows);
 * automatic dimensioning of the view; the completeness report. The kernel finds the supports of an item in the body and the
 * view that shows it at its true size (DrawingHandle.transferModelItems); an item that is not placed is shown with the reason.
 */

import React, { useState } from 'react';
import type { CompletenessReport, DrawingHandle, ModelItemInfo, ModelItemsList, ModelSkipped, SheetInfo } from '../../wasm/bendcore_drawing_api.mjs';
import type { Remote } from '../worker/wasmClient';
import type { MessageKey } from '../app/i18n';
import KernelMessageText from '../app/KernelMessageText';
import type { ToolParams } from './tools/toolTypes';

type Drawing = Remote<DrawingHandle>;
type Translate = (key: MessageKey, params?: Record<string, string | number>) => string;
type Run = (label: string, action: (d: Drawing) => unknown) => Promise<boolean>;

/** The value of an item as the panel writes it: mm with up to 3 decimals, degrees with the sign. */
export function itemValueText(item: ModelItemInfo): string {
  const n = Number(item.value.toFixed(3));
  return item.dimension === 'angle' ? `${n}°` : String(n);
}

/** Whether the value of an item can be typed in: not a formula of several variables. */
export function itemEditable(item: ModelItemInfo): boolean {
  return item.variable !== null || item.kind === 'variable' || item.variables.length === 0;
}

/** Items that have geometry first (they become dimensions), then the operations' other parameters, then the variables. */
export function sortedItems(list: ModelItemsList): { geometry: ModelItemInfo[]; other: ModelItemInfo[]; variables: ModelItemInfo[] } {
  return {
    geometry: list.items.filter((i) => i.hasGeometry),
    other: list.items.filter((i) => !i.hasGeometry && i.kind !== 'variable'),
    variables: list.items.filter((i) => i.kind === 'variable'),
  };
}

export function ModelItemsPanel(props: {
  sheet: SheetInfo;
  list: ModelItemsList;
  view: string;
  setView(view: string): void;
  params: ToolParams;
  setParams(patch: Partial<ToolParams>): void;
  run: Run;
  t: Translate;
}) {
  const { sheet, list, view, setView, params, setParams, run, t } = props;
  const [typed, setTyped] = useState<Record<string, string>>({});
  const [failure, setFailure] = useState<{ id: string; error: unknown } | null>(null);
  const [skipped, setSkipped] = useState<ModelSkipped[]>([]);
  const [report, setReport] = useState<CompletenessReport | null>(null);
  const [auto, setAuto] = useState<{ skipped: ModelSkipped[] } | null>(null);
  const offset = Number(params.dimOffset) || 10;
  const { geometry, other, variables } = sortedItems(list);
  const placed = new Set(sheet.dimensions.filter((d) => d.source).map((d) => `${d.source!.kind}:${d.source!.nodeId}:${d.source!.key}`));
  const isPlaced = (i: ModelItemInfo) => placed.has(`${i.kind}:${i.nodeId ?? ''}:${i.key}`);
  const reasonText = (reason: string) => t(`drawing.modelItems.reason.${reason}` as MessageKey);

  const place = (ids: string[], label: string) => {
    setFailure(null);
    void run(label, async (d) => {
      const r = await d.transferModelItems(sheet.id, { views: view ? [view] : undefined, items: ids.length ? ids : undefined, offset });
      setSkipped(r.skipped);
      return r;
    });
  };
  const apply = (item: ModelItemInfo) => {
    const text = typed[item.id] ?? String(Number(item.value.toFixed(6)));
    let refused: unknown = null;
    setFailure(null);
    void run(t('drawing.done.modelItemValue', { item: item.label, value: text }), async (d) => {
      try {
        return await d.setModelItemValue(item.id, text);
      } catch (e) {
        refused = e;
        throw e;
      }
    }).then((ok) => {
      if (!ok && refused) setFailure({ id: item.id, error: refused });
      else setTyped((prev) => Object.fromEntries(Object.entries(prev).filter(([k]) => k !== item.id)));
    });
  };
  const row = (item: ModelItemInfo, withPlace: boolean) => (
    <li
      key={item.id}
      data-testid={`model-item-${item.id}`}
      data-kind={item.kind}
      data-value={item.value}
      data-placed={isPlaced(item) ? 'true' : 'false'}
      className={isPlaced(item) ? 'dr-placed' : ''}
    >
      <span>{item.label}</span>{' '}
      {item.dimension && <span className="dr-muted">{t(`drawing.dimType.${item.dimension}` as MessageKey)}</span>}
      <br />
      <input
        size={8}
        data-testid={`model-item-value-${item.id}`}
        value={typed[item.id] ?? itemValueText(item)}
        disabled={!itemEditable(item)}
        title={itemEditable(item) ? undefined : t('drawing.modelItems.formula', { expression: item.expression, variables: item.variables.join(', ') })}
        onChange={(e) => setTyped({ ...typed, [item.id]: e.target.value })}
        onKeyDown={(e) => {
          if (e.key === 'Enter') apply(item);
        }}
      />{' '}
      <button data-testid={`model-item-apply-${item.id}`} disabled={!itemEditable(item) || typed[item.id] === undefined} onClick={() => apply(item)}>
        {t('drawing.modelItems.apply')}
      </button>
      {withPlace && (
        <button data-testid={`model-item-place-${item.id}`} disabled={!view || isPlaced(item)} onClick={() => place([item.id], t('drawing.done.modelItems', { view }))}>
          {t('drawing.modelItems.place')}
        </button>
      )}
      <span className="dr-muted"> {item.variable ? t('drawing.modelItems.byVariable', { name: item.variable }) : item.expression}</span>
      {!itemEditable(item) && <div className="dr-muted">{t('drawing.modelItems.formula', { expression: item.expression, variables: item.variables.join(', ') })}</div>}
      {failure?.id === item.id && (
        <div className="dr-error-text" data-testid={`model-item-error-${item.id}`}>
          <KernelMessageText error={failure.error} />
        </div>
      )}
    </li>
  );

  return (
    <div className="dr-box" data-testid="model-items-panel">
      <h2>{t('drawing.modelItems.title')}</h2>
      {sheet.views.length === 0 ? (
        <div className="dr-muted">{t('drawing.reference.noView')}</div>
      ) : (
        <label>
          {t('drawing.reference.view')}{' '}
          <select value={view} data-testid="model-items-view" onChange={(e) => setView(e.target.value)}>
            {sheet.views.map((v) => (
              <option key={v.id} value={v.id}>{v.label ? `${v.id} (${v.label})` : v.id}</option>
            ))}
          </select>
        </label>
      )}
      <div className="dr-row">
        <button data-testid="model-items-place-all" disabled={!view || geometry.length === 0} onClick={() => place([], t('drawing.done.modelItemsAll', { view }))}>
          {t('drawing.modelItems.placeAll')}
        </button>
      </div>
      {skipped.length > 0 && (
        <ul className="dr-list" data-testid="model-items-skipped">
          {skipped.map((k) => (
            <li key={k.item} data-reason={k.reason}>
              <span>{k.item}</span> <span className="dr-muted">{reasonText(k.reason)}</span>
            </li>
          ))}
        </ul>
      )}
      {geometry.length === 0 ? (
        <div className="dr-muted" data-testid="model-items-none">{t('drawing.modelItems.none')}</div>
      ) : (
        <ul className="dr-list" data-testid="model-items-list">{geometry.map((i) => row(i, true))}</ul>
      )}
      {variables.length > 0 && (
        <>
          <h3>{t('drawing.modelItems.variables')}</h3>
          <ul className="dr-list" data-testid="model-items-variables">{variables.map((i) => row(i, false))}</ul>
        </>
      )}
      {other.length > 0 && (
        <details>
          <summary>{t('drawing.modelItems.otherParameters', { count: other.length })}</summary>
          <ul className="dr-list" data-testid="model-items-other">{other.map((i) => row(i, false))}</ul>
        </details>
      )}

      <h3>{t('drawing.autoDim.title')}</h3>
      <div className="dr-box">
        <label className="dr-check">
          <input type="checkbox" checked={params.autoOverall} data-testid="auto-overall" onChange={(e) => setParams({ autoOverall: e.target.checked })} />
          {t('drawing.autoDim.overall')}
        </label>
        <label className="dr-check">
          <input type="checkbox" checked={params.autoHoles} data-testid="auto-holes" onChange={(e) => setParams({ autoHoles: e.target.checked })} />
          {t('drawing.autoDim.holes')}
        </label>
        <label className="dr-check">
          <input type="checkbox" checked={params.autoHoleNotes} data-testid="auto-hole-notes" onChange={(e) => setParams({ autoHoleNotes: e.target.checked })} />
          {t('drawing.autoDim.holeNotes')}
        </label>
        <label>
          {t('drawing.autoDim.positions')}{' '}
          <select data-testid="auto-positions" value={params.autoPositions} onChange={(e) => setParams({ autoPositions: e.target.value as ToolParams['autoPositions'] })}>
            {(['ordinate', 'table', 'none'] as const).map((p) => (
              <option key={p} value={p}>{t(`drawing.autoDim.positions.${p}` as MessageKey)}</option>
            ))}
          </select>
        </label>
        <button
          data-testid="auto-dimension"
          disabled={!view}
          onClick={() =>
            void run(t('drawing.done.autoDimension', { view }), async (d) => {
              const r = await d.autoDimension(sheet.id, view, {
                overall: params.autoOverall,
                holes: params.autoHoles,
                holeNotes: params.autoHoleNotes,
                positions: params.autoPositions,
                offset,
              });
              setAuto({ skipped: r.skipped });
              return r;
            })
          }
        >
          {t('drawing.autoDim.run')}
        </button>
        {auto && auto.skipped.length > 0 && (
          <ul className="dr-list" data-testid="auto-skipped">
            {auto.skipped.map((k, i) => (
              <li key={`${k.item}-${i}`} data-reason={k.reason}>
                <span>{k.item}</span> <span className="dr-muted">{reasonText(k.reason)}</span>
              </li>
            ))}
          </ul>
        )}
      </div>

      <h3>{t('drawing.completeness.title')}</h3>
      <div className="dr-box" data-testid="completeness-box">
        <button
          data-testid="completeness-check"
          onClick={() => {
            void run(t('drawing.done.completeness'), async (d) => {
              const r = await d.completenessReport(sheet.id);
              setReport(r);
              return { warnings: [] };
            });
          }}
        >
          {t('drawing.completeness.check')}
        </button>
        {report && (
          <div data-testid="completeness-report">
            {report.missing.length === 0 ? (
              <div className="dr-muted" data-testid="completeness-complete">{t('drawing.completeness.complete')}</div>
            ) : (
              <ul className="dr-list" data-testid="completeness-missing">
                {report.missing.map((m) => (
                  <li key={m.feature} className="dr-dangling" data-feature={m.feature} data-type={m.type}>
                    <span>{m.label}</span> <span className="dr-muted">{m.type}</span>{' '}
                    <button
                      data-testid={`completeness-ignore-${m.feature}`}
                      title={t('drawing.completeness.ignoreHint')}
                      onClick={() => void run(t('drawing.done.completenessIgnored', { feature: m.label }), (d) => d.setCompletenessIgnored(sheet.id, [...report.ignored, m.feature]).then((r) => ({ ...r })))}
                    >
                      {t('drawing.completeness.ignore')}
                    </button>
                  </li>
                ))}
              </ul>
            )}
            {report.withoutModelItem.length > 0 && (
              <div className="dr-muted" data-testid="completeness-handmade">
                {t('drawing.completeness.handmade', { ids: report.withoutModelItem.join(', ') })}
              </div>
            )}
            <div className="dr-muted" data-testid="completeness-not-checked">
              {t('drawing.completeness.notChecked', { what: report.notChecked.map((k) => t(`drawing.completeness.not.${k}` as MessageKey)).join(', ') })}
            </div>
          </div>
        )}
      </div>
    </div>
  );
}
