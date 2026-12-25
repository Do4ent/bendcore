/**
 * Canvas of the layout sketch of an assembly (docs/assembly/SKELETON.md, "Холст компоновки"): the block instances at
 * the poses of the layout solution; a block is grabbed at a point and dragged, the mechanism follows within its
 * freedom (the document is asked for the poses of the drag, and stores them when the pointer is released). Requests of
 * a drag are coalesced: while one is running only the last position waits.
 */

import React, { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import type { SketchData } from '../../wasm/bendcore_modeling_api.mjs';
import type { LayoutSolutionInfo } from '../../wasm/bendcore_assembly_api.mjs';
import { useI18n } from '../app/i18n';
import { blockOutlines, fitView, pickInstance, toLocal } from './layoutCanvas';
import type { Vec2, ViewBox } from './layoutCanvas';

export interface LayoutCanvasProps {
  /** The layout sketch (asmLayoutGet); null while it is being read. */
  sketch: SketchData | null;
  /** The stored solution of the layout. */
  solution: LayoutSolutionInfo | undefined;
  /** Poses of the mechanism when the point `local` of the block instance is pulled to `target`; nothing is stored. */
  onPreview: (instance: number, local: [number, number], target: [number, number]) => Promise<LayoutSolutionInfo>;
  /** Stores the drag (one step of the history). */
  onCommit: (instance: number, local: [number, number], target: [number, number]) => Promise<void>;
  /** A refusal of the drag in the language of the page; null clears it. */
  onMessage: (message: string | null) => void;
}

export interface LayoutCanvasTestApi {
  /** Client coordinates of a point of the sketch. */
  sketchToClient(x: number, y: number): { x: number; y: number };
  /** The poses shown now. */
  poses(): { instance: number; x: number; y: number; angle: number }[];
}

declare global {
  interface Window {
    bendcoreLayoutCanvas?: LayoutCanvasTestApi;
  }
}

interface Drag {
  instance: number;
  local: [number, number];
  pointer: number;
  /** the latest position of the pointer (sketch frame) and the one being solved */
  target: Vec2;
  running: boolean;
  moved: boolean;
}

export const LayoutCanvas: React.FC<LayoutCanvasProps> = ({ sketch, solution, onPreview, onCommit, onMessage }) => {
  const { t } = useI18n();
  const svg = useRef<SVGSVGElement | null>(null);
  const [shown, setShown] = useState<LayoutSolutionInfo | null>(null);
  const [selected, setSelected] = useState<number | null>(null);
  const drag = useRef<Drag | null>(null);
  const poses = (shown ?? solution)?.poses ?? [];
  const outlines = useMemo(() => blockOutlines(sketch, poses), [sketch, poses]);
  // The view is fixed while a drag runs and re-fitted when the stored solution changes.
  const [view, setView] = useState<ViewBox>(() => fitView(blockOutlines(sketch, solution?.poses ?? [])));
  useEffect(() => {
    if (!drag.current) setView(fitView(blockOutlines(sketch, solution?.poses ?? [])));
    setShown(null);
  }, [sketch, solution]);

  const toSketchPoint = useCallback(
    (clientX: number, clientY: number): Vec2 => {
      const el = svg.current;
      if (!el) return { x: 0, y: 0 };
      const r = el.getBoundingClientRect();
      // preserveAspectRatio "xMidYMid meet": the scale is the smaller of the two, the view is centred
      const scale = Math.min(r.width / view.width, r.height / view.height);
      const offsetX = (r.width - view.width * scale) / 2;
      const offsetY = (r.height - view.height * scale) / 2;
      return { x: view.x + (clientX - r.left - offsetX) / scale, y: view.y + view.height - (clientY - r.top - offsetY) / scale };
    },
    [view],
  );

  useEffect(() => {
    window.bendcoreLayoutCanvas = {
      sketchToClient: (x, y) => {
        const el = svg.current;
        if (!el) return { x: 0, y: 0 };
        const r = el.getBoundingClientRect();
        const scale = Math.min(r.width / view.width, r.height / view.height);
        const offsetX = (r.width - view.width * scale) / 2;
        const offsetY = (r.height - view.height * scale) / 2;
        return { x: r.left + offsetX + (x - view.x) * scale, y: r.top + offsetY + (view.y + view.height - y) * scale };
      },
      poses: () => poses.map((p) => ({ instance: p.instance, x: p.x, y: p.y, angle: p.angle })),
    };
    return () => {
      delete window.bendcoreLayoutCanvas;
    };
  }, [view, poses]);

  const pump = useCallback(async () => {
    const d = drag.current;
    if (!d || d.running) return;
    d.running = true;
    try {
      // Only the last position matters: while a request runs the pointer keeps writing d.target.
      let asked: Vec2 | null = null;
      while (drag.current === d && (asked === null || asked.x !== d.target.x || asked.y !== d.target.y)) {
        asked = { ...d.target };
        try {
          const solved = await onPreview(d.instance, d.local, [asked.x, asked.y]);
          if (drag.current !== d) return;
          setShown(solved);
          onMessage(null);
        } catch (e) {
          if (drag.current !== d) return;
          onMessage(e instanceof Error ? e.message : String(e));
        }
      }
    } finally {
      d.running = false;
    }
  }, [onPreview, onMessage]);

  const down = (e: React.PointerEvent<SVGSVGElement>) => {
    if (e.button !== 0 || !sketch) return;
    const p = toSketchPoint(e.clientX, e.clientY);
    const el = svg.current;
    const r = el?.getBoundingClientRect();
    const tolerance = r ? (8 * view.width) / Math.max(r.width, 1) : 1;
    const hit = pickInstance(outlines, p, tolerance);
    if (!hit) {
      setSelected(null);
      return;
    }
    setSelected(hit.instance);
    const local = toLocal(hit.pose, hit.scale, p);
    drag.current = { instance: hit.instance, local: [local.x, local.y], pointer: e.pointerId, target: p, running: false, moved: false };
    el?.setPointerCapture?.(e.pointerId);
    onMessage(null);
  };

  const move = (e: React.PointerEvent<SVGSVGElement>) => {
    const d = drag.current;
    if (!d || d.pointer !== e.pointerId) return;
    d.target = toSketchPoint(e.clientX, e.clientY);
    d.moved = true;
    void pump();
  };

  const up = (e: React.PointerEvent<SVGSVGElement>) => {
    const d = drag.current;
    if (!d || d.pointer !== e.pointerId) return;
    svg.current?.releasePointerCapture?.(e.pointerId);
    d.target = toSketchPoint(e.clientX, e.clientY);
    drag.current = null;
    if (!d.moved) return;
    void onCommit(d.instance, d.local, [d.target.x, d.target.y]).then(
      () => setShown(null),
      (err) => {
        setShown(null);
        onMessage(err instanceof Error ? err.message : String(err));
      },
    );
  };

  const flip = `translate(0 ${2 * view.y + view.height}) scale(1 -1)`;
  return (
    <div className="as-layout-canvas" data-testid="layout-canvas-box">
      <svg
        ref={svg}
        className="as-layout-svg"
        data-testid="layout-canvas"
        data-dragging={shown ? 'true' : 'false'}
        viewBox={`${view.x} ${view.y} ${view.width} ${view.height}`}
        role="img"
        aria-label={t('assembly.layout.canvas')}
        onPointerDown={down}
        onPointerMove={move}
        onPointerUp={up}
        onPointerCancel={up}
        style={{ touchAction: 'none', width: '100%', height: 260, background: 'var(--kv-bg, #fff)', border: '1px solid var(--kv-border, #ccc)' }}
      >
        <g transform={flip} vectorEffect="non-scaling-stroke">
          {outlines.map((o) => (
            <g
              key={o.instance}
              data-testid={`layout-block-${o.instance}`}
              data-x={o.pose.x.toFixed(6)}
              data-y={o.pose.y.toFixed(6)}
              data-angle={o.pose.angle.toFixed(6)}
            >
              <path
                d={o.path}
                fill="none"
                stroke={o.instance === selected ? 'var(--app-accent, #1f6feb)' : 'currentColor'}
                strokeWidth={o.instance === selected ? 2.2 : 1.4}
                vectorEffect="non-scaling-stroke"
              />
              <circle cx={o.pose.x} cy={o.pose.y} r={view.width * 0.012} fill="var(--app-accent, #1f6feb)" />
            </g>
          ))}
        </g>
      </svg>
    </div>
  );
};
