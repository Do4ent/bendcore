// Pure helpers of the collision detection while dragging (docs/assembly/COLLISION.md,
// docs/ui/ASSEMBLY_UI.md, "Столкновения"): viewport marks, the new-collision test that triggers the
// beep, the beeper (Web Audio) and the settings texts. Tested by src/ui/assembly/__tests__/collision.test.ts.

import type { CollisionContact, CollisionMode, CollisionMoveInfo, CollisionSettings } from '../../wasm/bendcore_assembly_api.mjs';

export const COLLISION_MODES: readonly CollisionMode[] = ['off', 'highlight', 'stop'];

export const DEFAULT_COLLISION: CollisionSettings = { mode: 'off', physical: false, sound: true };

/** Key of a colliding pair; the same for (a, b) and (b, a). */
export function contactKey(c: Pick<CollisionContact, 'a' | 'b'>): string {
  const a = c.a.join('/');
  const b = c.b.join('/');
  return a < b ? `${a}|${b}` : `${b}|${a}`;
}

/** Parts of the colliding pairs → the 'interference' mark of the viewport (path key → mark). */
export function collisionMarks(contacts: readonly CollisionContact[], pathKey: (path: readonly number[]) => string): Record<string, 'interference'> {
  const marks: Record<string, 'interference'> = {};
  for (const c of contacts) {
    marks[pathKey(c.a)] = 'interference';
    marks[pathKey(c.b)] = 'interference';
  }
  return marks;
}

/** True when `next` has a pair that `previous` did not have: the moment of the beep. */
export function hasNewCollision(previous: readonly CollisionContact[], next: readonly CollisionContact[]): boolean {
  const seen = new Set(previous.map(contactKey));
  return next.some((c) => !seen.has(contactKey(c)));
}

/** The status line of a drag step: which pairs collide, whether the move stopped, who was pushed. */
export function collisionStatus(info: CollisionMoveInfo | null): { kind: 'free' | 'colliding' | 'stopped' | 'pushing'; pairs: string[]; pushed: number[] } {
  if (!info) return { kind: 'free', pairs: [], pushed: [] };
  const pairs = info.contacts.map((c) => `${c.nameA} × ${c.nameB}`);
  if (info.blocked) return { kind: 'stopped', pairs, pushed: info.pushed };
  if (info.pushed.length > 0) return { kind: 'pushing', pairs, pushed: info.pushed };
  if (info.contacts.length > 0) return { kind: 'colliding', pairs, pushed: [] };
  return { kind: 'free', pairs: [], pushed: [] };
}

/** Settings after one change; "off" with physical movement on stays a valid state. */
export function withCollisionChange(settings: CollisionSettings, changes: Partial<CollisionSettings>): CollisionSettings {
  return { ...settings, ...changes };
}

export interface AudioLike {
  state?: string;
  currentTime: number;
  destination: unknown;
  resume?: () => Promise<void>;
  close?: () => Promise<void>;
  createOscillator(): {
    type: string;
    frequency: { value: number };
    connect(node: unknown): unknown;
    start(when?: number): void;
    stop(when?: number): void;
  };
  createGain(): {
    gain: { value: number; setValueAtTime(v: number, t: number): unknown; exponentialRampToValueAtTime(v: number, t: number): unknown };
    connect(node: unknown): unknown;
  };
}

export interface Beeper {
  /** Plays one short tone; false when the audio is unavailable. */
  beep(): boolean;
  dispose(): void;
}

/**
 * The collision beeper on Web Audio: one lazily created AudioContext (a drag is a user gesture, so the
 * browser allows it), a 140 ms square-wave tone at 880 Hz with a decay. `factory` replaces the context
 * (tests).
 */
export function createBeeper(factory?: () => AudioLike | null): Beeper {
  let ctx: AudioLike | null = null;
  let failed = false;
  const make = (): AudioLike | null => {
    if (factory) return factory();
    const w = globalThis as unknown as { AudioContext?: new () => AudioLike; webkitAudioContext?: new () => AudioLike };
    const C = w.AudioContext ?? w.webkitAudioContext;
    return C ? new C() : null;
  };
  return {
    beep() {
      if (failed) return false;
      try {
        if (!ctx) ctx = make();
        if (!ctx) {
          failed = true;
          return false;
        }
        if (ctx.state === 'suspended') void ctx.resume?.();
        const now = ctx.currentTime;
        const osc = ctx.createOscillator();
        const gain = ctx.createGain();
        osc.type = 'square';
        osc.frequency.value = 880;
        gain.gain.setValueAtTime(0.08, now);
        gain.gain.exponentialRampToValueAtTime(0.0001, now + 0.14);
        osc.connect(gain);
        gain.connect(ctx.destination);
        osc.start(now);
        osc.stop(now + 0.15);
        return true;
      } catch {
        failed = true;
        return false;
      }
    },
    dispose() {
      const c = ctx;
      ctx = null;
      void c?.close?.().catch(() => undefined);
    },
  };
}
