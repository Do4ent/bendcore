// Tools that create a view from a click or an outline: detail, section (simple and stepped), local section.

import React from 'react';
import { SHEET_SIDES } from '../labels';
import { addOutlinePoint, emptyOutline, freeSectionFrame, sheetToViewPoint, viewAt, viewPointToModel } from '../sheetGeometry';
import type { Point, ViewSpec } from '../../../wasm/bendcore_drawing_api.mjs';
import type { ToolContext, ToolDef, ToolParams } from './toolTypes';

export const detailTool: ToolDef = {
  id: 'detail',
  icon: 'view-detail',
  onSheetClick: ({ t, run, sheetId, params, setMessage }, p, view) => {
    if (!view) {
      setMessage(t('drawing.pick.clickView'));
      return;
    }
    const vp = sheetToViewPoint(view, p);
    run(t('drawing.done.detail'), (d) =>
      d.addView(sheetId, { kind: 'detail', parent: view.id, detailCenter: vp, detailRadius: Number(params.detailRadius) || 10 }),
    );
  },
  options: ({ t, params, setParams }) => (
    <label>
      {t('drawing.detailRadius')} <input value={params.detailRadius} onChange={(e) => setParams({ detailRadius: e.target.value })} size={4} />
      <span className="dr-muted">{t('drawing.detailHint')}</span>
    </label>
  ),
};

/** Local section from the drawn outline. */
function finishLocal(ctx: ToolContext, o: { points: Point[] }) {
  const { t, run, sheetId, picture, params, setMessage, setOutline } = ctx;
  if (!picture || o.points.length === 0) return;
  const view = viewAt(picture.views, o.points[0]);
  if (!view) {
    setMessage(t('drawing.pick.clickView'));
    return;
  }
  if (o.points.length < 3) {
    setMessage(t('drawing.help.localSection'));
    return;
  }
  setOutline(emptyOutline);
  run(t('drawing.done.localSection'), (d) =>
    d.addLocalSection(sheetId, view.id, { points: o.points, spline: params.localSpline, depth: Number(params.localDepth) || 10, breakStyle: params.localBreak }),
  );
}

export const localSectionTool: ToolDef = {
  id: 'localSection',
  icon: 'view-local-section',
  usesOutline: () => true,
  finishOutline: finishLocal,
  onEnter: (ctx) => finishLocal(ctx, ctx.outline),
  onSheetClick: (ctx, p) => {
    const next = addOutlinePoint(ctx.outline, p);
    if (next.closed) finishLocal(ctx, next);
    else ctx.setOutline(next);
  },
  options: (ctx) => {
    const { t, params, setParams, outline } = ctx;
    return (
      <>
        <p className="dr-muted">{t('drawing.help.localSection')}</p>
        <label>
          {t('drawing.localDepth')} <input value={params.localDepth} onChange={(e) => setParams({ localDepth: e.target.value })} size={4} data-testid="local-depth" />
        </label>
        <label className="dr-check">
          <input type="checkbox" checked={params.localSpline} onChange={(e) => setParams({ localSpline: e.target.checked })} data-testid="local-spline" />
          {t('drawing.localSpline')}
        </label>
        <label>
          {t('drawing.localBreak')}{' '}
          <select data-testid="local-break" value={params.localBreak} onChange={(e) => setParams({ localBreak: e.target.value as 'wavy' | 'zigzag' })}>
            <option value="wavy">{t('drawing.localBreak.wavy')}</option>
            <option value="zigzag">{t('drawing.localBreak.zigzag')}</option>
          </select>
        </label>
        <button data-testid="local-done" disabled={outline.points.length < 3} onClick={() => finishLocal(ctx, outline)}>{t('drawing.localDone')}</button>
        <div className="dr-muted">{t('drawing.localPoints', { count: outline.points.length })}</div>
      </>
    );
  },
};


/**
 * A1d: the figure of a section made from the tool: a section (cut) keeps the projection side; an extracted section (slice) keeps it
 * too unless it is turned; an overlaid section and a turned one stand outside the projection relation (no side, own orientation).
 */
function applyFigure(spec: ViewSpec, view: Parameters<typeof freeSectionFrame>[0], params: ToolParams) {
  const figure = params.sectionFigure;
  const angle = Number(params.sectionAngle.replace(',', '.'));
  const turned = figure !== 'cut' && Number.isFinite(angle) && angle !== 0;
  if (figure !== 'cut') spec.sectionKind = 'slice';
  if (figure === 'overlay') spec.sectionOverlay = true;
  if (turned) spec.sectionRotation = angle;
  if (figure === 'overlay' || turned || params.sectionSide === 'none') Object.assign(spec, freeSectionFrame(view));
  else spec.side = params.sectionSide as ViewSpec['side'];
}

function sectionDoneKey(params: ToolParams, stepped: boolean): 'drawing.done.overlay' | 'drawing.done.slice' | 'drawing.done.stepped' | 'drawing.done.section' {
  if (params.sectionFigure === 'overlay') return 'drawing.done.overlay';
  if (params.sectionFigure === 'slice') return 'drawing.done.slice';
  return stepped ? 'drawing.done.stepped' : 'drawing.done.section';
}

/** Stepped section from the picked plane points. */
function finishStepped(ctx: ToolContext, o: { points: Point[] }) {
  const { t, run, sheetId, picture, params, setMessage, setOutline } = ctx;
  if (!picture || o.points.length === 0) return;
  const view = viewAt(picture.views, o.points[0]);
  if (!view) {
    setMessage(t('drawing.pick.clickView'));
    return;
  }
  if (o.points.length < 2) {
    setMessage(t('drawing.sectionSteppedHint'));
    return;
  }
  const planes = o.points.map((q) => viewPointToModel(view, sheetToViewPoint(view, q)));
  const spec: ViewSpec = { kind: 'section', parent: view.id, planePoint: planes[0], stepPoints: planes.slice(1), markView: view.id, ribsUnhatched: true };
  applyFigure(spec, view, params);
  setOutline(emptyOutline);
  run(t(sectionDoneKey(params, true)), (d) => d.addView(sheetId, spec));
}

/**
 * Broken section (three or more points) or section by a plane at an angle (two points) from the picked cutting line: the points are
 * kept in the coordinates of the marking view (format v9, sectionPath).
 */
function finishPath(ctx: ToolContext, o: { points: Point[] }) {
  const { t, run, sheetId, picture, params, setMessage, setOutline } = ctx;
  if (!picture || o.points.length === 0) return;
  const view = viewAt(picture.views, o.points[0]);
  if (!view) {
    setMessage(t('drawing.pick.clickView'));
    return;
  }
  const angled = params.sectionMode === 'angled';
  if (o.points.length < (angled ? 2 : 3)) {
    setMessage(t(angled ? 'drawing.sectionAngledHint' : 'drawing.sectionBrokenHint'));
    return;
  }
  const sectionPath = o.points.map((q) => sheetToViewPoint(view, q));
  const spec: ViewSpec = { kind: 'section', parent: view.id, markView: view.id, sectionPath };
  if (params.sectionFlip) spec.sectionFlip = true;
  setOutline(emptyOutline);
  run(t(angled ? 'drawing.done.angled' : 'drawing.done.broken'), (d) => d.addView(sheetId, spec));
}

function pathMode(params: { sectionMode: string }): boolean {
  return params.sectionMode === 'broken' || params.sectionMode === 'angled';
}

export const sectionTool: ToolDef = {
  id: 'section',
  icon: 'view-section',
  usesOutline: (params) => params.sectionMode !== 'simple',
  finishOutline: (ctx, o) => (pathMode(ctx.params) ? finishPath(ctx, o) : finishStepped(ctx, o)),
  onEnter: (ctx) => {
    if (ctx.params.sectionMode === 'stepped') finishStepped(ctx, ctx.outline);
    else if (pathMode(ctx.params)) finishPath(ctx, ctx.outline);
  },
  onSheetClick: (ctx, p, view) => {
    const { t, run, sheetId, params, outline, setOutline, setMessage } = ctx;
    if (params.sectionMode === 'angled') {
      // Two clicks make the plane: the second one creates the section.
      const points = [...outline.points, p];
      if (points.length < 2) setOutline({ points, closed: false });
      else finishPath(ctx, { points });
      return;
    }
    if (params.sectionMode === 'stepped' || params.sectionMode === 'broken') {
      setOutline({ points: [...outline.points, p], closed: false });
      return;
    }
    if (!view) {
      setMessage(t('drawing.pick.clickView'));
      return;
    }
    const vp = sheetToViewPoint(view, p);
    const spec: ViewSpec = { kind: 'section', parent: view.id, planePoint: viewPointToModel(view, vp), markView: view.id, ribsUnhatched: true };
    applyFigure(spec, view, params);
    run(t(sectionDoneKey(params, false)), (d) => d.addView(sheetId, spec));
  },
  options: (ctx) => {
    const { t, params, setParams, outline, setOutline } = ctx;
    return (
      <>
        <label>
          {t('drawing.sectionMode')}
          <select
            value={params.sectionMode}
            data-testid="section-mode"
            onChange={(e) => {
              setParams({ sectionMode: e.target.value as ToolParams['sectionMode'] });
              setOutline(emptyOutline);
            }}
          >
            <option value="simple">{t('drawing.sectionSimple')}</option>
            <option value="stepped">{t('drawing.sectionStepped')}</option>
            <option value="broken">{t('drawing.sectionBroken')}</option>
            <option value="angled">{t('drawing.sectionAngled')}</option>
          </select>
          {pathMode(params) && (
            <>
              <span className="dr-muted">{t(params.sectionMode === 'angled' ? 'drawing.sectionAngledHint' : 'drawing.sectionBrokenHint')}</span>
              <label className="dr-check">
                <input type="checkbox" checked={params.sectionFlip} data-testid="section-flip" onChange={(e) => setParams({ sectionFlip: e.target.checked })} />
                {t('drawing.sectionFlip')}
              </label>
              {params.sectionMode === 'broken' && (
                <button data-testid="section-create" disabled={outline.points.length < 3} onClick={() => finishPath(ctx, outline)}>{t('drawing.sectionCreate')}</button>
              )}
            </>
          )}
          {params.sectionMode === 'stepped' && (
            <>
              <span className="dr-muted">{t('drawing.sectionSteppedHint')}</span>
              <button data-testid="section-create" disabled={outline.points.length < 2} onClick={() => finishStepped(ctx, outline)}>{t('drawing.sectionCreate')}</button>
            </>
          )}
        </label>
        {!pathMode(params) && (
          <label>
            {t('drawing.sectionFigure')}
            <select
              value={params.sectionFigure}
              data-testid="section-figure"
              onChange={(e) => setParams({ sectionFigure: e.target.value as ToolParams['sectionFigure'] })}
            >
              <option value="cut">{t('drawing.sectionFigureCut')}</option>
              <option value="slice">{t('drawing.sectionFigureSlice')}</option>
              <option value="overlay">{t('drawing.sectionFigureOverlay')}</option>
            </select>
            {params.sectionFigure !== 'cut' && (
              <>
                <span className="dr-muted">{t(params.sectionFigure === 'overlay' ? 'drawing.sectionFigureOverlayHint' : 'drawing.sectionFigureSliceHint')}</span>
                {t('drawing.sectionAngle')}{' '}
                <input
                  value={params.sectionAngle}
                  size={4}
                  data-testid="section-angle"
                  title={t('drawing.sectionAngleHint')}
                  onChange={(e) => setParams({ sectionAngle: e.target.value })}
                />
              </>
            )}
          </label>
        )}
        {!pathMode(params) && (
        <label>
          {t('drawing.sectionSide')}
          <select value={params.sectionSide} data-testid="section-side" onChange={(e) => setParams({ sectionSide: e.target.value })}>
            {SHEET_SIDES.map((s) => (
              <option key={s} value={s}>{t(`drawing.sectionAt.${s}`)}</option>
            ))}
            <option value="none">{t('drawing.sectionFree')}</option>
          </select>
          <span className="dr-muted">{t('drawing.sectionHint')}</span>
        </label>
        )}
      </>
    );
  },
};
