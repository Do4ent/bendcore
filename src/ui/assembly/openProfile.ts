/**
 * Stages of opening an assembly file in the page (docs/qa/PERFORMANCE.md, section 11.7): reading the file, the
 * registration of the sources, `loadDocument`, `state`, `tessellate`, the passage of the result from the worker, React
 * (the effect of the viewport) and the first frame. Every stage is a `performance.measure` named `asm:<stage>` (visible
 * in the profiler of the browser) and an entry of `report()`, which the end-to-end measurement reads through
 * `window.bendcoreAssembly.openProfile()`. Recording stops at the first frame after the document is shown.
 */

export interface OpenStage {
  name: string;
  /** ms from the start of the opening. */
  start: number;
  ms: number;
}

export interface OpenProfileReport {
  /** ms from the choice of the file to the first frame (null: the first frame did not come yet). */
  total: number | null;
  stages: OpenStage[];
  /** Instants (ms from the start): `viewportEffect` (the viewport got the parts), `frame` (the first frame after it). */
  marks: Record<string, number>;
}

class OpenProfile {
  private t0 = 0;
  private recording = false;
  private stages: OpenStage[] = [];
  private marks = new Map<string, number>();

  /** Starts a new recording (the file was chosen). */
  begin(): void {
    this.t0 = performance.now();
    this.recording = true;
    this.stages = [];
    this.marks = new Map();
    try {
      performance.mark('asm:open');
    } catch {
      // no User Timing in this environment: the report still works
    }
  }

  /** Runs `action` as the stage `name` (the time of the action is recorded while a recording is on). */
  async time<T>(name: string, action: () => Promise<T> | T): Promise<T> {
    if (!this.recording) return action();
    const start = performance.now();
    try {
      return await action();
    } finally {
      const end = performance.now();
      this.stages.push({ name, start: start - this.t0, ms: end - start });
      try {
        performance.measure(`asm:${name}`, { start, end });
      } catch {
        // no User Timing in this environment
      }
    }
  }

  /** An instant of the opening; recorded once per opening. `frame` ends the recording. */
  mark(name: 'viewportEffect' | 'frame'): void {
    if (!this.recording || this.marks.has(name)) return;
    if (name === 'frame' && !this.marks.has('viewportEffect')) return;
    const now = performance.now();
    this.marks.set(name, now - this.t0);
    try {
      performance.mark(`asm:${name}`);
    } catch {
      // no User Timing in this environment
    }
    if (name === 'frame') this.recording = false;
  }

  report(): OpenProfileReport {
    const frame = this.marks.get('frame');
    return {
      total: frame ?? null,
      stages: [...this.stages].sort((a, b) => a.start - b.start),
      marks: Object.fromEntries(this.marks),
    };
  }
}

export const openProfile = new OpenProfile();
