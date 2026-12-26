import { collisionMarks, collisionStatus, contactKey, createBeeper, hasNewCollision, withCollisionChange, DEFAULT_COLLISION } from '../collision';
import type { AudioLike } from '../collision';
import type { CollisionContact, CollisionMoveInfo } from '../../../wasm/bendcore_assembly_api.mjs';

const contact = (a: number[], b: number[]): CollisionContact => ({ a, b, nameA: `P${a.join('/')}`, nameB: `P${b.join('/')}`, containment: false, point: [0, 0, 0] });
const info = (over: Partial<CollisionMoveInfo>): CollisionMoveInfo => ({
  mode: 'stop', physical: false, sound: true, blocked: false, fraction: 1, contacts: [], baseline: [], pushed: [], ...over,
});

describe('collision helpers', () => {
  it('keys a pair independently of the order', () => {
    expect(contactKey(contact([1], [2, 3]))).toBe(contactKey(contact([2, 3], [1])));
    expect(contactKey(contact([1], [2]))).not.toBe(contactKey(contact([1], [3])));
  });

  it('marks the parts of the colliding pairs', () => {
    const marks = collisionMarks([contact([1], [2]), contact([2], [3, 4])], (p) => p.join('/'));
    expect(marks).toEqual({ '1': 'interference', '2': 'interference', '3/4': 'interference' });
    expect(collisionMarks([], (p) => p.join('/'))).toEqual({});
  });

  it('detects a new collision only for a pair that was not there', () => {
    const ab = contact([1], [2]);
    const bc = contact([2], [3]);
    expect(hasNewCollision([], [])).toBe(false);
    expect(hasNewCollision([], [ab])).toBe(true);
    expect(hasNewCollision([ab], [ab])).toBe(false);
    expect(hasNewCollision([ab], [contact([2], [1])])).toBe(false);
    expect(hasNewCollision([ab], [ab, bc])).toBe(true);
    expect(hasNewCollision([ab, bc], [bc])).toBe(false);
  });

  it('summarises a drag step', () => {
    expect(collisionStatus(null).kind).toBe('free');
    expect(collisionStatus(info({})).kind).toBe('free');
    expect(collisionStatus(info({ contacts: [contact([1], [2])] }))).toEqual({ kind: 'colliding', pairs: ['P1 × P2'], pushed: [] });
    expect(collisionStatus(info({ blocked: true, fraction: 0.4, contacts: [contact([1], [2])] })).kind).toBe('stopped');
    expect(collisionStatus(info({ pushed: [5, 6] }))).toEqual({ kind: 'pushing', pairs: [], pushed: [5, 6] });
  });

  it('changes the settings field by field', () => {
    expect(withCollisionChange(DEFAULT_COLLISION, { mode: 'stop' })).toEqual({ mode: 'stop', physical: false, sound: true });
    expect(withCollisionChange({ mode: 'stop', physical: true, sound: false }, { sound: true })).toEqual({ mode: 'stop', physical: true, sound: true });
  });
});

describe('collision beeper', () => {
  const fake = () => {
    const events: string[] = [];
    const ctx: AudioLike = {
      state: 'suspended',
      currentTime: 2,
      destination: 'out',
      resume: async () => void events.push('resume'),
      close: async () => void events.push('close'),
      createOscillator: () => ({
        type: '',
        frequency: { value: 0 },
        connect: () => undefined,
        start: (t) => void events.push(`start@${t}`),
        stop: (t) => void events.push(`stop@${t}`),
      }),
      createGain: () => ({
        gain: { value: 0, setValueAtTime: () => undefined, exponentialRampToValueAtTime: () => undefined },
        connect: () => undefined,
      }),
    };
    return { ctx, events };
  };

  it('plays a tone through one context and releases it', () => {
    const { ctx, events } = fake();
    let made = 0;
    const b = createBeeper(() => (made++, ctx));
    expect(b.beep()).toBe(true);
    expect(b.beep()).toBe(true);
    expect(made).toBe(1);
    expect(events).toContain('start@2');
    expect(events).toContain('resume');
    b.dispose();
    expect(events).toContain('close');
  });

  it('reports false when there is no audio or it throws, and stops trying', () => {
    expect(createBeeper(() => null).beep()).toBe(false);
    let calls = 0;
    const b = createBeeper(() => {
      calls++;
      throw new Error('blocked');
    });
    expect(b.beep()).toBe(false);
    expect(b.beep()).toBe(false);
    expect(calls).toBe(1);
  });
});
