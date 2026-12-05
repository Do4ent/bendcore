/**
 * @jest-environment node
 */
// Undo history in a document file (docs/ui/APP_SHELL.md, «История отмены в файле»).
//
// A small list document with its own undo/redo stacks stands for the kernel document: the file
// round trip must give back a document whose undo walks through the same states, which are
// computed here by hand from the typed edits.

import { EditJournal, unpackJournal } from '../editJournal';
import { recoverDocument } from '../recovery';
import type { RecoveryEditor } from '../recovery';
import { HISTORY_FIELD, MIB, decodeValue, embedHistory, encodeValue, splitHistory } from '../historyFile';
import type { HistorySettings } from '../historyFile';

class ListDoc {
  items: string[];
  undoStack: { label: string; before: string[] }[] = [];
  redoStack: { label: string; before: string[] }[] = [];
  constructor(items: string[] = []) {
    this.items = items;
  }
  private change(label: string, next: string[]) {
    this.undoStack.push({ label, before: this.items });
    this.redoStack = [];
    this.items = next;
  }
  add(name: string) {
    this.change(`add ${name}`, [...this.items, name]);
  }
  addBytes(bytes: Uint8Array) {
    this.change(`bytes ${bytes.length}`, [...this.items, `b${[...bytes].join('.')}`]);
  }
  undo() {
    const step = this.undoStack.pop();
    if (!step) throw new Error('nothing to undo');
    this.redoStack.push({ label: step.label, before: this.items });
    this.items = step.before;
  }
  save() {
    return JSON.stringify({ format: 'list', version: 1, items: this.items });
  }
  history() {
    return JSON.stringify([this.undoStack.map((s) => s.label), this.redoStack.map((s) => s.label)]);
  }
}

const ON: HistorySettings = { enabled: true, maxBytes: 4 * MIB };

/** The document after the given edits; each edit is a completed operation (journal commit). */
async function edited(run: (doc: ListDoc) => Promise<void>): Promise<{ journal: EditJournal; doc: ListDoc }> {
  const journal = new EditJournal();
  const raw = new ListDoc();
  const remote = journal.track(
    new Proxy(raw, {
      get: (t, p) => {
        const v = Reflect.get(t, p);
        return typeof v === 'function' ? (...a: unknown[]) => Promise.resolve().then(() => (v as (...x: unknown[]) => unknown).apply(t, a)) : v;
      },
    }),
    new Set(['save', 'history']),
  );
  journal.commit(raw.save(), raw.history());
  const committing = new Proxy(remote, {
    get: (t, p) => {
      const v = Reflect.get(t, p);
      if (typeof v !== 'function') return v;
      return async (...a: unknown[]) => {
        const r = await (v as (...x: unknown[]) => unknown).apply(t, a);
        journal.commit(raw.save(), raw.history());
        return r;
      };
    },
  });
  await run(committing);
  return { journal, doc: raw };
}

const editor = (): RecoveryEditor<{ terminated: boolean; root: object; dispose(): void }, ListDoc> => ({
  start: async () => ({ terminated: false, root: {}, dispose: () => undefined }),
  load: async (_c, text) => new ListDoc((JSON.parse(text) as { items: string[] }).items),
  current: async (doc) => ({ snapshot: doc.save(), history: doc.history() }),
  dispose: async () => undefined,
});

describe('undo history in the file', () => {
  it('round trip: the saved file opens with the undo walking back to the states typed in', async () => {
    const { journal, doc } = await edited(async (d) => {
      await d.add('A');
      await d.add('B');
      await d.addBytes(new Uint8Array([1, 2, 255]));
      await d.add('D');
    });
    expect(doc.items).toEqual(['A', 'B', 'b1.2.255', 'D']);
    const text = doc.save();
    const e = embedHistory(text, journal.record(), ON);
    expect(e.embedded).toBe(true);
    expect(e.text).toContain(`"${HISTORY_FIELD}"`);

    // The kernel sees its own text only.
    const split = splitHistory(e.text);
    expect(split.text).toBe(text);
    expect(split.ignored).toBeUndefined();
    const stored = unpackJournal(split.journal, split.text);
    expect(stored?.entries.map((x) => x.method)).toEqual(['add', 'add', 'addBytes', 'add']);
    // The typed array came back as a typed array.
    expect(stored?.entries[2].args[0]).toBeInstanceOf(Uint8Array);

    const r = await recoverDocument(stored, split.text, editor());
    expect(r.outcome.kind).toBe('history');
    const reopened = r.doc as ListDoc;
    const states = [reopened.items.join('')];
    for (let i = 0; i < 4; i++) {
      reopened.undo();
      states.push(reopened.items.join(''));
    }
    // States before each edit, computed by hand from the edits typed above.
    expect(states).toEqual(['ABb1.2.255D', 'ABb1.2.255', 'AB', 'A', '']);
    expect(() => reopened.undo()).toThrow();
  });

  it('a file without history is returned as it is, an older program ignores the extra field', async () => {
    const plain = JSON.stringify({ format: 'list', version: 1, items: ['x'] });
    expect(splitHistory(plain)).toEqual({ text: plain });
    const { journal, doc } = await edited(async (d) => d.add('x'));
    const e = embedHistory(doc.save(), journal.record(), ON);
    // What an older loader reads: the JSON with the unknown field.
    const parsed = JSON.parse(e.text) as { items: string[]; format: string };
    expect(parsed.format).toBe('list');
    expect(parsed.items).toEqual(['x']);
  });

  it('writes nothing when disabled, empty, stale or over the limit, and says why', async () => {
    const { journal, doc } = await edited(async (d) => {
      await d.add('A');
      await d.add('B');
    });
    const text = doc.save();
    const skip = (s: HistorySettings, t = text, rec = journal.record()) => {
      const r = embedHistory(t, rec, s);
      return r.embedded ? null : r.skip;
    };
    expect(skip({ ...ON, enabled: false })).toEqual({ reason: 'disabled' });
    expect(skip(ON, text, null)).toEqual({ reason: 'empty' });
    expect(skip(ON, JSON.stringify({ format: 'list', version: 1, items: ['other'] }))).toEqual({ reason: 'stale' });
    expect(skip({ enabled: true, maxBytes: 100 })).toMatchObject({ reason: 'tooLarge', limit: 100 });
    // The text is the kernel's, unchanged.
    expect(embedHistory(text, journal.record(), { enabled: false, maxBytes: MIB }).text).toBe(text);
  });

  it('a newer or damaged history field is ignored with the reason, the document text still loads', () => {
    const base = '{"format":"list","version":1,"items":[]';
    const newer = splitHistory(`${base},"${HISTORY_FIELD}":{"version":9,"base":"","entries":[]}}`);
    expect(newer.text).toBe(`${base}}`);
    expect(newer.journal).toBeUndefined();
    expect(newer.ignored).toMatch(/newer/);
    const damaged = splitHistory(`${base},"${HISTORY_FIELD}":{"version":1,"base":5}}`);
    expect(damaged.journal).toBeUndefined();
    expect(damaged.ignored).toBeDefined();
    expect(JSON.parse(damaged.text)).toEqual({ format: 'list', version: 1, items: [] });
  });

  it('reads a file that another tool pretty-printed', async () => {
    const { journal, doc } = await edited(async (d) => {
      await d.add('A');
    });
    const e = embedHistory(doc.save(), journal.record(), ON);
    const pretty = JSON.stringify(JSON.parse(e.text), null, 2);
    const split = splitHistory(pretty);
    expect(JSON.parse(split.text)).toEqual({ format: 'list', version: 1, items: ['A'] });
    expect(split.journal?.entries).toHaveLength(1);
  });

  it('values JSON cannot carry are refused, typed arrays round trip', () => {
    expect(() => encodeValue([Number.NaN])).toThrow();
    const f = new Float32Array([1.5, -2]);
    const back = decodeValue(JSON.parse(JSON.stringify(encodeValue({ f, n: [1, 'a', null] })))) as { f: Float32Array; n: unknown[] };
    expect([...back.f]).toEqual([1.5, -2]);
    expect(back.n).toEqual([1, 'a', null]);
  });
});
