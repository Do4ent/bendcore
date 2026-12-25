/**
 * State and actions of the motion page (docs/assembly/MOTION.md): the run of the study, the playback of the run and of
 * the keyframe animation in the viewport, the hidden components, the capture of keyframes, the trajectory as a
 * sketch and the video export. The kernel calls and the undo steps of document edits go through `exec`.
 */

import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { flushSync } from 'react-dom';
import type {
  AnimationFrame,
  AnimationKeyframe,
  AssemblyAnimation,
  AssemblyDocumentHandle,
  AssemblyState,
  MotionOptions,
  MotionResult,
  PlacedPart,
  Placement,
  TraceSketchResult,
} from '../../wasm/bendcore_assembly_api.mjs';
import type { Remote } from '../worker/wasmClient';
import { isCancelled } from '../worker/wasmClient';
import type { AssemblyViewportHandle } from './AssemblyViewport';
import {
  animationLength,
  frameTimes,
  hiddenAtFrame,
  partsAtTime,
  partsOfFrame,
  probeTrajectory,
  visibleParts,
} from './motion';
import type { VideoFormat } from './motion';
import { recordVideo } from './videoExport';

type Doc = Remote<AssemblyDocumentHandle>;

export type PlaybackSource = 'run' | 'animation';

export interface MotionEnv {
  docRef: { current: Doc | null };
  queueRef: { current: Promise<unknown> };
  viewportRef: { current: AssemblyViewportHandle | null };
  state: AssemblyState | null;
  parts: PlacedPart[];
  setParts: (parts: PlacedPart[]) => void;
  /** Reads the document again into the viewport (ends a playback). */
  restore: () => Promise<void>;
  /** A document edit as one undo step. */
  exec: (action: (doc: Doc) => Promise<unknown> | unknown) => Promise<boolean>;
  /** The exploded view of the viewport (the page's own explode state). */
  explode: { view: number | null; progress: number };
  setExplode: (view: number | null, progress: number) => void;
  fail: (e: unknown) => void;
}

const nextFrame = () => new Promise<void>((resolve) => requestAnimationFrame(() => resolve()));

export function useMotionStudy(env: MotionEnv) {
  const [run, setRun] = useState<MotionResult | null>(null);
  const [running, setRunning] = useState(false);
  const [source, setSource] = useState<PlaybackSource>('run');
  const [time, setTime] = useState(0);
  const [playing, setPlaying] = useState(false);
  const [hidden, setHidden] = useState<ReadonlySet<number>>(new Set());
  const [playHidden, setPlayHidden] = useState<ReadonlySet<number> | null>(null);
  const [trace, setTrace] = useState<TraceSketchResult | null>(null);
  const [exporting, setExporting] = useState<{ done: number; total: number } | null>(null);
  const [exportError, setExportError] = useState<string | null>(null);
  const baseParts = useRef<PlacedPart[]>([]);
  const basePlacements = useRef<Map<number, Placement>>(new Map());
  const abort = useRef<AbortController | null>(null);
  const envRef = useRef(env);
  envRef.current = env;
  const runRef = useRef<MotionResult | null>(null);
  runRef.current = run;
  // Frames of a video or of PNG files: the state of a frame is committed (and the viewport has applied it) before the
  // canvas is drawn and read, however busy the page is; otherwise a frame can show the previous state.
  const syncRef = useRef(false);
  const commit = (apply: () => void) => (syncRef.current ? flushSync(apply) : apply());

  /** The components the viewport draws: the user's hidden set, or the one of the animation while it plays. */
  const shownHidden = playHidden ?? hidden;
  const visible = useCallback((parts: PlacedPart[]) => visibleParts(parts, shownHidden), [shownHidden]);

  const freeze = useCallback(() => {
    const e = envRef.current;
    baseParts.current = e.parts;
    basePlacements.current = new Map((e.state?.occurrences ?? []).map((o) => [o.id, o.placement]));
  }, []);

  const showRun = useCallback((result: MotionResult, t: number) => {
    commit(() => envRef.current.setParts(partsAtTime(baseParts.current, result, t)));
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  const showFrame = useCallback(
    async (frame: AnimationFrame) => {
      const e = envRef.current;
      if (frame.camera) {
        e.viewportRef.current?.setCamera({
          position: frame.camera.position,
          target: frame.camera.target,
          up: frame.camera.up,
          fov: frame.camera.fov,
        });
      }
      commit(() => {
        setPlayHidden(hiddenAtFrame(frame, hidden));
        // The explode of a frame uses the kernel's own exploded view; the placements of the frame are drawn only when no
        // explode is set (the viewport shows one or the other, docs/assembly/MOTION.md).
        if (frame.explode && frame.explode.progress > 0 && frame.explode.view >= 0) {
          e.setExplode(frame.explode.view, frame.explode.progress);
        } else {
          if (e.explode.view !== null) e.setExplode(null, 0);
          e.setParts(partsOfFrame(baseParts.current, frame, basePlacements.current));
        }
      });
    },
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [hidden],
  );

  const seek = useCallback(
    async (t: number, from: PlaybackSource = source) => {
      setTime(t);
      try {
        if (from === 'run') {
          if (envRef.current.state && run) showRun(run, t);
        } else {
          const doc = envRef.current.docRef.current;
          if (!doc) return;
          const [frame] = await doc.sampleAnimation([t]);
          await showFrame(frame);
        }
      } catch (e) {
        if (!isCancelled(e)) envRef.current.fail(e);
      }
    },
    [run, showFrame, showRun, source],
  );

  const stop = useCallback(async () => {
    setPlaying(false);
    setPlayHidden(null);
    await envRef.current.restore();
  }, []);

  const runStudy = useCallback(async (options: MotionOptions) => {
    const e = envRef.current;
    const doc = e.docRef.current;
    if (!doc) return;
    setRunning(true);
    try {
      await e.queueRef.current;
      freeze();
      const result = await doc.runMotion({ ...options, recordPoses: true });
      setRun(result);
      setSource('run');
      setTime(0);
      setTrace(null);
      showRun(result, 0);
    } catch (err) {
      if (!isCancelled(err)) e.fail(err);
    } finally {
      setRunning(false);
    }
  }, [freeze, showRun]);

  const duration = source === 'run' ? (run && run.times.length ? run.times[run.times.length - 1] : 0) : animationLength(env.state?.animation ?? { fps: 30, keyframes: [] });

  // Real-time playback: the time advances with the clock.
  useEffect(() => {
    if (!playing) return;
    let frame = 0;
    let last = performance.now();
    let t = time >= duration ? 0 : time;
    const tick = (now: number) => {
      t += (now - last) / 1000;
      last = now;
      if (t >= duration) {
        t = duration;
        setPlaying(false);
      }
      void seek(t);
      if (t < duration) frame = requestAnimationFrame(tick);
    };
    frame = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(frame);
    // The clock restarts only when playback starts or the source changes; `seek` follows the run.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [playing, source, run]);

  /** The keyframe of the current state: placements of the components, visibility, camera, explode. */
  const captureKeyframe = useCallback(
    async (at: number, label: string, ease: 'linear' | 'smooth') => {
      const e = envRef.current;
      const st = e.state;
      if (!st) return;
      const frame: AnimationKeyframe = {
        time: at,
        label,
        ease,
        placements: st.occurrences.map((o) => ({ occurrence: o.id, placement: { position: o.placement.position, rotation: o.placement.rotation } })) as AnimationKeyframe['placements'],
        visibility: st.occurrences.map((o) => ({ occurrence: o.id, visible: !hidden.has(o.id) })),
        camera: e.viewportRef.current?.getCamera() ?? null,
        explode: e.explode.view !== null ? { view: e.explode.view, progress: e.explode.progress } : { view: -1, progress: 0 },
      };
      const rest = st.animation.keyframes.filter((k) => Math.abs(k.time - at) > 1e-9);
      const keyframes = [...rest, frame].sort((a, b) => a.time - b.time);
      await e.exec((doc) => doc.setAnimation({ fps: st.animation.fps, keyframes: keyframes.map(keyframeInput) }));
    },
    [hidden],
  );

  const removeKeyframe = useCallback(async (index: number) => {
    const st = envRef.current.state;
    if (!st) return;
    const keyframes = st.animation.keyframes.filter((_, i) => i !== index);
    await envRef.current.exec((doc) => doc.setAnimation({ fps: st.animation.fps, keyframes: keyframes.map(keyframeInput) }));
  }, []);

  const setFps = useCallback(async (fps: number) => {
    const st = envRef.current.state;
    if (!st) return;
    await envRef.current.exec((doc) => doc.setAnimation({ fps, keyframes: st.animation.keyframes.map(keyframeInput) }));
  }, []);

  const toggleHidden = useCallback((id: number) => {
    setHidden((h) => {
      const next = new Set(h);
      if (next.has(id)) next.delete(id);
      else next.add(id);
      return next;
    });
  }, []);

  const makeTrace = useCallback(
    async (probe: number, plane: { origin: [number, number, number]; xAxis: [number, number, number]; normal: [number, number, number] }, tolerance: number) => {
      const e = envRef.current;
      const doc = e.docRef.current;
      if (!doc || !run) return;
      try {
        const points = probeTrajectory(run, probe);
        setTrace(await doc.traceSketch({ points: points as unknown as number[], times: Array.from(run.times), ...plane, tolerance }));
      } catch (err) {
        if (!isCancelled(err)) e.fail(err);
      }
    },
    [run],
  );

  /** The state at `t` drawn into the viewport (the frame of a video or of a PNG): the page sets the parts, then draws. */
  const drawAt = useCallback(
    async (viewport: AssemblyViewportHandle, t: number, from: PlaybackSource) => {
      // The animation moves the parts of the document as they are now: without a run of the study nothing has kept them yet.
      if (baseParts.current.length === 0) freeze();
      syncRef.current = true;
      try {
        await seek(t, from);
      } finally {
        syncRef.current = false;
      }
      // The page draws the parts after the state is set: wait for the viewport to show them.
      await nextFrame();
      await nextFrame();
      viewport.renderNow();
    },
    [seek, freeze],
  );

  /** Times of the frames of the run or of the animation at `fps` (the same rule as the video: ceil(T * fps) + 1). */
  const framePlan = useCallback((fps: number, from: PlaybackSource): { duration: number; times: number[] } => {
    const r = runRef.current;
    const length =
      from === 'run'
        ? r && r.times.length
          ? r.times[r.times.length - 1]
          : 0
        : animationLength(envRef.current.state?.animation ?? { fps: 30, keyframes: [] });
    return { duration: length, times: frameTimes(length, fps) };
  }, []);

  /**
   * The frame at `t` as a PNG data URL with the size of the canvas. The canvas is read in the same task as the draw call:
   * the drawing buffer of a WebGL canvas is not kept between tasks (scripts/render_motion_frames.mjs).
   */
  const frameImage = useCallback(
    async (t: number, from: PlaybackSource): Promise<{ png: string; width: number; height: number }> => {
      const viewport = envRef.current.viewportRef.current;
      if (!viewport) throw new Error('the assembly view is not ready');
      await drawAt(viewport, t, from);
      const canvas = viewport.canvas();
      return { png: canvas.toDataURL('image/png'), width: canvas.width, height: canvas.height };
    },
    [drawAt],
  );

  /** Video of the run or of the animation: every frame is drawn by the page and captured. */
  const exportVideo = useCallback(
    async (format: VideoFormat, fps: number): Promise<Blob | null> => {
      const e = envRef.current;
      const viewport = e.viewportRef.current;
      if (!viewport) return null;
      const length = duration;
      const times = frameTimes(length, fps);
      abort.current = new AbortController();
      setExportError(null);
      setPlaying(false);
      setExporting({ done: 0, total: times.length });
      try {
        const blob = await recordVideo({
          canvas: viewport.canvas(),
          format,
          fps,
          times,
          signal: abort.current.signal,
          draw: (t) => drawAt(viewport, t, source),
          progress: (done, total) => setExporting({ done, total }),
        });
        return blob;
      } catch (err) {
        if ((err as { name?: string }).name !== 'AbortError') setExportError(err instanceof Error ? err.message : String(err));
        return null;
      } finally {
        setExporting(null);
        abort.current = null;
      }
    },
    [duration, drawAt, source],
  );

  const cancelExport = useCallback(() => abort.current?.abort(), []);

  return useMemo(
    () => ({
      run, running, source, setSource, time, playing, setPlaying, duration, hidden, toggleHidden, visible, trace, exporting, exportError,
      runStudy, seek, stop, captureKeyframe, removeKeyframe, setFps, makeTrace, exportVideo, cancelExport, freeze, setHidden,
      framePlan, frameImage,
    }),
    [run, running, source, time, playing, duration, hidden, toggleHidden, visible, trace, exporting, exportError, runStudy, seek, stop, captureKeyframe, removeKeyframe, setFps, makeTrace, exportVideo, cancelExport, freeze, framePlan, frameImage],
  );
}

type KeyframeInput = Parameters<AssemblyDocumentHandle['setAnimation']>[0] extends { keyframes?: (infer K)[] } ? K : never;

/** The input of setAnimation for a keyframe read from the state (the placements without their matrices). */
function keyframeInput(k: AssemblyAnimation['keyframes'][number]): KeyframeInput {
  return {
    time: k.time,
    label: k.label,
    ease: k.ease,
    placements: k.placements.map((p) => ({ occurrence: p.occurrence, placement: { position: p.placement.position, rotation: p.placement.rotation } })),
    visibility: k.visibility,
    camera: k.camera,
    explode: k.explode,
  };
}
