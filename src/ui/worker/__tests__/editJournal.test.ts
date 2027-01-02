/**
 * @jest-environment node
 */
// Edit journal and recovery (docs/ui/APP_SHELL.md, «Восстановление после прерывания и сбоя»).
//
// The document here is a small list document with its own undo/redo stacks, independent of the
// journal: its history is built by its own add/remove/undo/redo, so a replay that reproduces the
// expected list *and* stacks shows the journal recorded the right calls in the right order.
// Loading a document from text gives an empty history, as the kernel's loadDocument does.

import { KernelError } from '../../../wasm/bendcore_kernel_api.mjs';
import {
  EditJournal,
  asJournalRecord,
  cloneArgs,
  estimateBytes,
  packJournal,
  replayEntries,
  sameDocument,
  unpackJournal,
} from '../editJournal';
import type { JournalRecord } from '../editJournal';
import { recoverDocument } from '../recovery';
import type { RecoveryEditor } from '../recovery';
import { WorkerHost } from '../workerHost';
import type { Response } from '../protocol';

class ListDoc {
  items: string[];
  undoStack: { label: string; before: string[] }[] = [];
  redoStack: { label: string; before: string[] }[] = [];
  disposed = false;
  constructor(items: string[] = []) {
    this.items = items;
  }
  private change(label: string, next: string[]) {
    this.undoStack.push({ label, before: this.items });
    this.redoStack = [];
    this.items = next;
  }
  add(name: string, position?: number) {
    if (!name) throw new KernelError('InvalidInput', 'add: empty name');
    const next = this.items.slice();
    next.splice(position ?? next.length, 0, name);
    this.change(`add ${name}`, next);
  }
  remove(name: string) {
    if (!this.items.includes(name)) throw new KernelError('NotFound', `remove: no ${name}`);
    this.change(`remove ${name}`, this.items.filter((x) => x !== name));
  }
  undo() {
    const step = this.undoStack.pop();
    if (!step) throw new KernelError('InvalidInput', 'nothing to undo');
    this.redoStack.push({ label: step.label, before: this.items });
    this.items = step.before;
  }
  redo() {
    const step = this.redoStack.pop();
    if (!step) throw new KernelError('InvalidInput', 'nothing to redo');
    this.undoStack.push({ label: step.label, before: this.items });
    this.items = step.before;
  }
  save() {
    return JSON.stringify(this.items);
  }
  history() {
    return JSON.stringify([this.undoStack.map((s) => s.label), this.redoStack.map((s) => s.label)]);
  }
  dispose() {
    this.disposed = true;
  }
}

/** Methods of ListDoc that do not change it. */
const READ_ONLY = new Set(['save', 'history']);

/** A "module" holding documents, as a worker client would: it can be made to fail. */
class FakeClient {
  terminated = false;
  disposed = false;
  calls: string[] = [];
  /** The next call of this method makes the module fail (as a trap: client terminated). */
  failOn: string | null = null;
  readonly root = {
    register: (name: string) => {
      this.calls.push(`register ${name}`);
    },
  };
  load(text: string): ListDoc {
    return new ListDoc(JSON.parse(text) as string[]);
  }
  dispose() {
    this.disposed = true;
    this.terminated = true;
  }
}

/** The document as the journal sees it: every call through a "remote" that can fail with the module. */
function remote(doc: ListDoc, client: FakeClient): ListDoc {
  return new Proxy(doc, {
    get(target, prop) {
      const v = Reflect.get(target, prop);
      if (typeof v !== 'function') return v;
      return (...args: unknown[]) => {
        if (client.terminated) return Promise.reject(new KernelError('ModuleFault', 'the module stopped'));
        if (client.failOn === prop) {
          client.terminated = true;
          return Promise.reject(new KernelError('ModuleFault', `WebAssembly trap: unreachable in ${String(prop)}`));
        }
        try {
          return Promise.resolve(v.apply(target, args));
        } catch (e) {
          return Promise.reject(e);
        }
      };
    },
  }) as ListDoc;
}

/** An editor over ListDoc for recoverDocument; `clients` are the workers it started. */
function editor(clients: FakeClient[], setup: (c: FakeClient) => void = () => undefined): RecoveryEditor<FakeClient, ListDoc> {
  return {
    start: async () => {
      const c = new FakeClient();
      setup(c);
      clients.push(c);
      return c;
    },
    load: async (client, text) => remote(client.load(text), client),
    current: async (doc) => ({ snapshot: await doc.save(), history: await doc.history() }),
    dispose: async (doc) => doc.dispose(),
  };
}

/** Editor-side commit, as takeSnapshot does it. */
async function commit(journal: EditJournal, doc: ListDoc) {
  journal.commit(await doc.save(), await doc.history());
}

describe('edit journal', () => {
  test('records changing calls of completed operations, in order; queries are not recorded', async () => {
    const client = new FakeClient();
    const journal = new EditJournal();
    const doc = journal.track(remote(new ListDoc(), client), READ_ONLY);
    await commit(journal, doc); // the base: the empty document
    await doc.add('a');
    await doc.add('b');
    await doc.save();
    await commit(journal, doc);
    await doc.undo();
    await commit(journal, doc);
    const r = journal.record()!;
    expect(r.base).toBe('[]');
    expect(r.entries.map((e) => [e.method, e.args, e.ok])).toEqual([
      ['add', ['a'], true],
      ['add', ['b'], true],
      ['undo', [], true],
    ]);
    expect(r.snapshot).toBe('["a"]');
    expect(r.history).toBe(JSON.stringify([['add a'], ['add b']]));
    expect(journal.lost()).toEqual([]);
  });

  test('a replay on the base rebuilds the document and both history stacks', async () => {
    const clients: FakeClient[] = [];
    const client = new FakeClient();
    const journal = new EditJournal();
    const doc = journal.track(remote(new ListDoc(['x']), client), READ_ONLY);
    await commit(journal, doc);
    for (const step of [() => doc.add('a'), () => doc.add('b', 0), () => doc.remove('x'), () => doc.undo(), () => doc.add('c'), () => doc.undo()]) {
      await step();
      await commit(journal, doc);
    }
    // Independent expectation of the list and stacks after those six steps.
    expect(await doc.save()).toBe('["b","x","a"]');
    const expectedHistory = JSON.stringify([['add a', 'add b'], ['add c']]);
    expect(await doc.history()).toBe(expectedHistory);

    const got = await recoverDocument(journal.record(), null, editor(clients));
    expect(got.outcome).toEqual({ kind: 'history', steps: 6, historyMatches: true, truncated: false });
    expect(await got.doc!.save()).toBe('["b","x","a"]');
    expect(await got.doc!.history()).toBe(expectedHistory);
    // The rebuilt document can be undone/redone like the original one.
    await got.doc!.redo();
    expect(await got.doc!.save()).toBe('["b","x","a","c"]');
    expect(clients).toHaveLength(1);
  });

  test('an interrupted operation is not committed and is reported as lost', async () => {
    const client = new FakeClient();
    const journal = new EditJournal();
    const doc = journal.track(remote(new ListDoc(), client), READ_ONLY);
    await commit(journal, doc);
    await doc.add('a');
    await commit(journal, doc);
    // The next operation: one call done, the second one fails with the module.
    await doc.add('b');
    client.failOn = 'remove';
    await expect(doc.remove('a')).rejects.toMatchObject({ code: 'ModuleFault' });
    expect(journal.lost()).toEqual(['add', 'remove']);
    const r = journal.record()!;
    expect(r.entries.map((e) => e.method)).toEqual(['add']);
    expect(r.snapshot).toBe('["a"]');

    const clients: FakeClient[] = [];
    const got = await recoverDocument(r, null, editor(clients));
    expect(got.outcome.kind).toBe('history');
    expect(await got.doc!.save()).toBe('["a"]');
    expect(await got.doc!.history()).toBe(JSON.stringify([['add a'], []]));
  });

  test('a call in flight when the worker stops is lost, not recorded', async () => {
    const journal = new EditJournal();
    let release: (v: unknown) => void = () => undefined;
    const pending = new Promise((resolve) => (release = resolve));
    const slowDoc = {
      save: async () => '[]',
      rebuild: () => pending,
    };
    const doc = journal.track(slowDoc, new Set(['save']));
    journal.commit('[]', '');
    const call = doc.rebuild();
    await Promise.resolve();
    expect(journal.lost()).toEqual(['rebuild']);
    // The editor restarts the journal for the rebuilt document; the old call settles later.
    journal.restart();
    release('late');
    await call;
    expect(journal.lost()).toEqual([]);
    expect(journal.record()).toBeNull();
  });

  test('a failed call is replayed and must fail again', async () => {
    const client = new FakeClient();
    const journal = new EditJournal();
    const doc = journal.track(remote(new ListDoc(), client), READ_ONLY);
    await commit(journal, doc);
    await expect(doc.add('')).rejects.toMatchObject({ code: 'InvalidInput' });
    await doc.add('a');
    await commit(journal, doc);
    const r = journal.record()!;
    expect(r.entries.map((e) => [e.method, e.ok])).toEqual([
      ['add', false],
      ['add', true],
    ]);
    const replayed = remote(new ListDoc(), new FakeClient());
    expect(await replayEntries(replayed, r.entries)).toEqual({ ok: true });
    expect(await replayed.save()).toBe('["a"]');
    // A recorded failure that now succeeds is a divergence.
    const other = remote(new ListDoc(), new FakeClient());
    const diverged = await replayEntries(other, [{ method: 'add', args: ['z'], ok: false }]);
    expect(diverged).toEqual({ ok: false, step: 0, reason: 'add succeeded, but failed when it was recorded' });
  });

  test('a replay that differs from the snapshot falls back to the snapshot, with the reason', async () => {
    const client = new FakeClient();
    const journal = new EditJournal();
    const doc = journal.track(remote(new ListDoc(), client), READ_ONLY);
    await commit(journal, doc);
    await doc.add('a');
    await commit(journal, doc);
    // A change made outside the journal (e.g. a changing method wrongly taken as read-only).
    (doc as unknown as { items: string[] }).items.push('hidden');
    await commit(journal, doc);
    const r = journal.record()!;
    expect(r.snapshot).toBe('["a","hidden"]');
    const got = await recoverDocument(r, null, editor([]));
    expect(got.outcome).toEqual({ kind: 'snapshot', reason: 'the replayed document differs from the snapshot', truncated: false });
    expect(await got.doc!.save()).toBe('["a","hidden"]');
    expect(await got.doc!.history()).toBe(JSON.stringify([[], []]));
  });

  test('a module failure during the replay starts another worker and loads the snapshot', async () => {
    const client = new FakeClient();
    const journal = new EditJournal();
    const doc = journal.track(remote(new ListDoc(), client), READ_ONLY);
    await commit(journal, doc);
    await doc.add('a');
    await doc.remove('a');
    await doc.add('b');
    await commit(journal, doc);
    const clients: FakeClient[] = [];
    let n = 0;
    const got = await recoverDocument(journal.record(), null, editor(clients, (c) => {
      if (n++ === 0) c.failOn = 'remove';
    }));
    expect(clients).toHaveLength(2);
    expect(clients[0].disposed).toBe(true);
    expect(got.client).toBe(clients[1]);
    expect(got.outcome).toEqual({ kind: 'snapshot', reason: 'ModuleFault: WebAssembly trap: unreachable in remove', truncated: false });
    expect(await got.doc!.save()).toBe('["b"]');
  });

  test('without entries the snapshot is loaded; without a snapshot the outcome is empty', async () => {
    const journal = new EditJournal();
    journal.commit('["q"]', '[[],[]]');
    const got = await recoverDocument(journal.record(), null, editor([]));
    expect(got.outcome).toEqual({ kind: 'snapshot', reason: null, truncated: false });
    expect(await got.doc!.save()).toBe('["q"]');
    const none = await recoverDocument(null, null, editor([]));
    expect(none.outcome).toEqual({ kind: 'empty' });
    expect(none.doc).toBeNull();
    // A snapshot the editor holds without a journal (e.g. after a save in a transaction-free state).
    const plain = await recoverDocument(null, '["s"]', editor([]));
    expect(plain.outcome).toEqual({ kind: 'snapshot', reason: null, truncated: false });
    expect(await plain.doc!.save()).toBe('["s"]');
  });

  test('beyond its limits the journal restarts at the snapshot and says so', async () => {
    const client = new FakeClient();
    const journal = new EditJournal({ maxEntries: 3, maxBytes: 1 << 20 });
    const doc = journal.track(remote(new ListDoc(), client), READ_ONLY);
    await commit(journal, doc);
    await doc.add('a');
    await doc.add('b');
    await commit(journal, doc);
    expect(journal.record()!.entries).toHaveLength(2);
    await doc.add('c');
    await doc.add('d');
    await commit(journal, doc); // 4 entries > 3
    const r = journal.record()!;
    expect(r.truncated).toBe(true);
    expect(r.entries).toEqual([]);
    expect(r.base).toBe('["a","b","c","d"]');
    // The document still tracks: new calls go to the restarted journal.
    await doc.add('e');
    await commit(journal, doc);
    expect(journal.record()!.entries.map((e) => e.args)).toEqual([['e']]);
    const got = await recoverDocument(journal.record(), null, editor([]));
    expect(got.outcome).toEqual({ kind: 'history', steps: 1, historyMatches: false, truncated: true });

    const bytes = new EditJournal({ maxEntries: 100, maxBytes: 64 });
    const d2 = bytes.track(remote(new ListDoc(), new FakeClient()), READ_ONLY);
    await commit(bytes, d2);
    await d2.add('x'.repeat(40));
    await commit(bytes, d2);
    expect(bytes.record()!.truncated).toBe(true);
  });

  test('module calls are kept across documents and replayed on every new worker first', async () => {
    const journal = new EditJournal();
    journal.noteModuleCall('register', ['p1', 'text 1']);
    journal.noteModuleCall('register', ['p2', 'text 2']);
    journal.noteModuleCall('register', ['p1', 'text 1b']);
    journal.restart();
    journal.commit('[]', '');
    const r = journal.record()!;
    expect(r.module.map((e) => e.args)).toEqual([
      ['p2', 'text 2'],
      ['p1', 'text 1b'],
    ]);
    const clients: FakeClient[] = [];
    await recoverDocument(r, null, editor(clients));
    expect(clients[0].calls).toEqual(['register p2', 'register p1']);
  });

  test('a call whose bytes are moved to the worker keeps its own copy in the journal', async () => {
    const journal = new EditJournal();
    const target = { insert: async (spec: { data: Uint8Array }) => structuredClone(spec, { transfer: [spec.data.buffer] }), save: async () => '' };
    const doc = journal.track(target, new Set(['save']));
    journal.commit('', '');
    const data = new Uint8Array([4, 5, 6]);
    await doc.insert({ data });
    expect(data.byteLength).toBe(0); // moved: the caller's array is empty
    journal.commit('s', '');
    const stored = journal.record()!.entries[0].args[0] as { data: Uint8Array };
    expect(Array.from(stored.data)).toEqual([4, 5, 6]); // a replay after a restart still has the bytes
  });

  test('arguments are copied: later changes of the caller do not reach the journal', async () => {
    const journal = new EditJournal();
    const target = { set: async (_v: { list: number[]; bytes: Uint8Array }) => undefined, save: async () => '' };
    const doc = journal.track(target, new Set(['save']));
    journal.commit('', '');
    const arg = { list: [1, 2], bytes: new Uint8Array([7, 8]) };
    await doc.set(arg);
    arg.list.push(3);
    arg.bytes[0] = 0;
    journal.commit('s', '');
    const stored = journal.record()!.entries[0].args[0] as { list: number[]; bytes: Uint8Array };
    expect(stored.list).toEqual([1, 2]);
    expect(Array.from(stored.bytes)).toEqual([7, 8]);
    expect(cloneArgs(stored)).not.toBe(stored);
    expect(estimateBytes({ ab: 'xyz', n: 1, b: new Uint8Array(10) })).toBe(8 + 4 + 6 + 2 + 8 + 2 + 10);
  });

  test('documents are compared as JSON up to key order, also inside embedded JSON strings', () => {
    // The part kernel keeps a loaded file's extra field (material) in its sorted place; a part
    // created fresh gets it appended by save({ material }).
    const created = '{"features":[],"format":"bendcore-part","rollback":null,"version":3,"material":{"id":"custom","density":7850}}';
    const loaded = '{"features":[],"format":"bendcore-part","material":{"id":"custom","density":7850},"rollback":null,"version":3}';
    expect(sameDocument(created, loaded)).toBe(true);
    expect(sameDocument(created, loaded.replace('7850', '7851'))).toBe(false);
    expect(sameDocument('{"a":[1,2]}', '{"a":[2,1]}')).toBe(false);
    expect(sameDocument('{"a":1}', '{"a":1,"b":null}')).toBe(false);
    // A drawing file: the model is a JSON document inside a string.
    const file = (model: string) => JSON.stringify({ format: 'bendcore-drawing-file', model });
    expect(sameDocument(file(created), file(loaded))).toBe(true);
    expect(sameDocument(file(created), file('{"x":1}'))).toBe(false);
    expect(sameDocument('not json', 'not json ')).toBe(false);
  });

  test('a stored journal round-trips, its snapshot left out when it is the draft text', () => {
    const record: JournalRecord = {
      version: 1,
      base: '[]',
      entries: [{ method: 'add', args: ['a'], ok: true }],
      snapshot: '["a"]',
      history: 'h',
      truncated: false,
      bytes: 12,
      module: [],
    };
    const stored = packJournal(record, '["a"]')!;
    expect(stored.snapshot).toBeNull();
    expect(unpackJournal(stored, '["a"]')).toEqual(record);
    expect(packJournal(record, 'other')!.snapshot).toBe('["a"]');
    expect(packJournal(null, 'x')).toBeUndefined();
    expect(asJournalRecord({ version: 2, base: '', snapshot: '', entries: [] })).toBeNull();
    expect(asJournalRecord({ version: 1, base: '', snapshot: '', entries: [{ method: 1 }] })).toBeNull();
    expect(unpackJournal('garbage', 'x')).toBeNull();
  });
});

describe('worker test fault hook', () => {
  const root = { work: (n: number) => n * 2 };

  function host() {
    const posted: Response[] = [];
    const h = new WorkerHost(root, (m) => posted.push(m));
    return { h, posted };
  }

  test("'trap' makes the next call of the method a WebAssembly trap; later calls are refused", () => {
    const { h, posted } = host();
    h.armTestFault({ method: 'work', mode: 'trap' }, () => undefined);
    h.handle({ type: 'call', id: 1, target: 0, method: 'work', args: [2] });
    h.handle({ type: 'call', id: 2, target: 0, method: 'work', args: [3] });
    expect(posted[0]).toMatchObject({ type: 'error', id: 1, error: { code: 'ModuleFault' } });
    expect((posted[0] as { error: { detail: string } }).error.detail).toContain('test fault hook');
    expect(posted[1]).toMatchObject({ type: 'error', id: 2, error: { code: 'ModuleFault' } });
    expect(h.faulted).toBe(true);
  });

  test("'crash' leaves the call unanswered and hands the crash to the worker; other methods run", () => {
    const { h, posted } = host();
    let crashed = 0;
    h.armTestFault({ method: 'work', mode: 'crash' }, () => crashed++);
    h.handle({ type: 'call', id: 1, target: 0, method: 'other', args: [] });
    h.handle({ type: 'call', id: 2, target: 0, method: 'work', args: [5] });
    expect(crashed).toBe(1);
    expect(posted.map((p) => (p as { id: number }).id)).toEqual([1]);
  });

  test("'delay' holds the call for the given time, then runs it", () => {
    const { h, posted } = host();
    h.armTestFault({ method: 'work', mode: 'delay', ms: 120 }, () => undefined);
    const t0 = Date.now();
    h.handle({ type: 'call', id: 1, target: 0, method: 'work', args: [21] });
    expect(Date.now() - t0).toBeGreaterThanOrEqual(120);
    expect(posted[0]).toEqual({ type: 'result', id: 1, value: 42 });
    // Armed once: the next call is immediate.
    const t1 = Date.now();
    h.handle({ type: 'call', id: 2, target: 0, method: 'work', args: [1] });
    expect(Date.now() - t1).toBeLessThan(100);
  });
});
