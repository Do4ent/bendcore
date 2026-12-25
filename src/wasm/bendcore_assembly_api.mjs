// JS API of the bendcore_assembly_wasm module: the assembly document in the browser and in node
// (docs/ui/ASSEMBLY_UI.md).
//
//   import createBendcoreAssembly from './bendcore_assembly.mjs';
//   import { loadAssembly } from './bendcore_assembly_api.mjs';
//   const assembly = await loadAssembly(createBendcoreAssembly);
//   const doc = assembly.createDocument('Unit');
//   try {
//     const block = doc.insertPart({ name: 'Block', format: 'part-json', data: blockJson, fixed: true });
//     const shaft = doc.insertPart({ name: 'Shaft', format: 'part-json', data: shaftJson });
//     doc.addMate({ type: 'concentric', a: { path: [shaft.occurrence], kind: 'face', index: 0 },
//                   b: { path: [block.occurrence], kind: 'face', index: 6 } });
//     doc.state().solve.totalDof;
//   } finally { doc.dispose(); }
//
// Every failure is thrown as KernelError { code, detail } (bendcore_kernel_api.mjs); code is the
// kernel ErrorCode (InvalidInput, InvalidShape, OperationFailed, ParseError, IoError,
// Unsupported, Fault) or "Disposed" for a call on a disposed document.

import { KernelError, faceOfTriangle } from './bendcore_kernel_api.mjs';

export { KernelError, faceOfTriangle };

/** Typed arrays of points and times become plain arrays (the module reads arrays). */
function traceSpec(spec) {
  if (spec === null || typeof spec !== 'object') return spec;
  const plain = (v) => (ArrayBuffer.isView(v) ? Array.from(v) : v);
  return { ...spec, points: plain(spec.points), times: plain(spec.times) };
}

function unwrap(result) {
  if (!result.ok) throw new KernelError(result.code, result.message);
  return result.value;
}

// Time the module spent in each call (page measurements of the opening of a file, docs/qa/PERFORMANCE.md, section 11.7).
const now = () => (typeof performance !== 'undefined' ? performance.now() : Date.now());
const callTimes = new Map();
function noteCall(name, ms) {
  const t = callTimes.get(name);
  if (t) {
    t.calls += 1;
    t.totalMs += ms;
    if (ms > t.maxMs) t.maxMs = ms;
  } else {
    callTimes.set(name, { name, calls: 1, totalMs: ms, maxMs: ms });
  }
}

export class AssemblyDocumentHandle {
  #module;
  #handle;

  constructor(module, handle) {
    this.#module = module;
    this.#handle = handle;
  }

  /** Registry handle inside the module; 0 after dispose(). */
  get handle() {
    return this.#handle;
  }

  get disposed() {
    return this.#handle === 0;
  }

  #call(name, ...args) {
    if (this.#handle === 0) throw new KernelError('Disposed', `${name}() called on a disposed assembly`);
    const started = now();
    try {
      return unwrap(this.#module[name](this.#handle, ...args));
    } finally {
      noteCall(name, now() - started);
    }
  }

  /** Releases the document, its history and its cached meshes. Idempotent. */
  dispose() {
    if (this.#handle === 0) return;
    const handle = this.#handle;
    this.#handle = 0;
    unwrap(this.#module.asmDispose(handle));
  }

  /** Definitions, occurrence tree with DOF, mates with status, patterns, views, solve report, history. */
  state() {
    return this.#call('asmState');
  }

  /** JSON "bendcore-assembly"; embedGeometry stores part BReps in the file (default true). */
  save(options = {}) {
    return this.#call('asmSave', options);
  }

  /** STEP text (AP214 by default, { schema: 'AP242' }): structure, names, colours, placements. */
  exportStep(options = {}) {
    return this.#call('asmExportStep', options);
  }

  /** STEP as a set of files with external references, the main file first: [{ name, data }]. */
  exportStepSet(options = {}) {
    return this.#call('asmExportStepSet', options).files;
  }

  /**
   * The same with the notes of the export: { files, warnings }. `options.pmi` writes the saved
   * measurements of the parts as AP242 dimensions (nominal values); `warnings` names the parts
   * whose dimensions could not be written.
   */
  exportStepSetReport(options = {}) {
    return this.#call('asmExportStepSet', options);
  }

  /** File bytes: format 'step' | 'iges' | 'stl' | '3mf' (docs/ui/DATA_EXCHANGE.md). */
  exportFile(format, options = {}) {
    return this.#call('asmExport', format, options);
  }

  /**
   * Mass, centre of mass and inertia of the assembly with nested subassemblies, suppression and the
   * active configuration (docs/assembly/ANALYSIS.md, section 1): { volume, area, parts, complete,
   * partsWithoutDensity, mass: MassProperties | null, components, nodes }.
   */
  massProperties() {
    return this.#call('asmMassProperties');
  }

  /**
   * { name, format: 'part-json' | 'step' | 'iges', data, placement, properties, fixed, parent, source?, configuration? }
   * → { definition, occurrence }. A part document with a configuration table is registered as a
   * part source (source, default "<name>.part.json"); configuration picks its configuration.
   * STEP and IGES data may be a Uint8Array of the file: read without a copy in module memory.
   */
  insertPart(spec) {
    return this.#call('asmInsertPart', spec);
  }

  /** Another occurrence of an existing definition; returns the occurrence id. */
  insertOccurrence(spec) {
    return this.#call('asmInsertOccurrence', spec);
  }

  /** External subassembly from a source registered with AssemblyKernel.registerSource. */
  insertSubassembly(spec) {
    return this.#call('asmInsertSubassembly', spec);
  }

  /**
   * Opens a subassembly of the document for editing in place (section 18 of docs/assembly/ASSEMBLY_DOCUMENT.md):
   * its document becomes the one this handle edits, so mates, insertion, patterns, executions and undo
   * work on the subassembly. Returns the state of the subassembly document.
   */
  editSubassembly(definition) {
    return this.#call('asmEditSubassembly', definition);
  }

  /**
   * Leaves the subassembly being edited: commit = true writes it into the definition (one history step of
   * the document it was opened from, none when it was not edited), false discards the edit.
   */
  finishSubassembly(commit = true) {
    return this.#call('asmFinishSubassembly', commit);
  }

  /** Files of external subassemblies edited in place and not saved yet: [{ source, text }]. */
  pendingSources() {
    return this.#call('asmPendingSources');
  }

  /** The file `source` is saved with `text`: it is the registered text now and the edit is no longer pending. */
  sourceSaved(source, text) {
    this.#call('asmSourceSaved', source, text);
  }

  /**
   * External subassemblies and parts whose registered file changed (or that have unsaved edits made in place):
   * [{ definition, name, source, kind: 'part' | 'assembly', state, message }]. A part is compared by the hash of its
   * file text, nothing is parsed (also in the lightweight mode); a part from a file saved before format v36 is not listed.
   */
  externalChanges() {
    return this.#call('asmExternalChanges');
  }

  /** Reads the registered file of an external subassembly again; the edit made in place is discarded. */
  reloadSubassembly(definition) {
    return this.#call('asmReloadSubassembly', definition);
  }

  /**
   * Reads the registered file of a part again (an undo step): geometry, cache, mates and the hash of the file text.
   * If the geometry is the same only the hash is renewed. Returns { kept, remapped, broken: [{ mate, reason }] }.
   */
  reloadPart(definition) {
    return this.#call('asmReloadPart', definition);
  }

  removeOccurrence(id) {
    this.#call('asmRemoveOccurrence', id);
  }

  /**
   * { fixed, suppressed, name, designation, placement, color, configuration, flexible } — one history step.
   * configuration: designation of a configuration of the component's part document ('' — as saved).
   * flexible: true — the parts of the subassembly are variables of the top-level solver (section 16 of
   * docs/assembly/ASSEMBLY_DOCUMENT.md), false — the subassembly is one rigid body.
   */
  setOccurrence(id, changes) {
    this.#call('asmSetOccurrence', id, changes);
  }

  /**
   * A part of a flexible subassembly by its path [occurrence, ...part]: { placement, fixed } — one
   * history step. The placement lives in the occurrence frame; other occurrences of the same
   * subassembly keep their own.
   */
  setComponent(path, changes) {
    this.#call('asmSetComponent', path, changes);
  }

  /** { designation, name, material, density (kg/m^3, null clears) } of a definition. */
  setProperties(definition, properties) {
    this.#call('asmSetProperties', definition, properties);
  }

  /**
   * { type, a, b, value (mm; angle in degrees), alignment, internal, name, definition? } → mate id.
   * definition: a subassembly definition — the mate is written into it (paths are relative to it) and
   * is solved with the occurrences inserted as flexible.
   */
  addMate(spec) {
    return this.#call('asmAddMate', spec);
  }

  editMate(id, spec) {
    this.#call('asmEditMate', id, spec);
  }

  removeMate(id) {
    this.#call('asmRemoveMate', id);
  }

  // ---- automatic mates, mate references and folders (docs/assembly/ASSEMBLY_DOCUMENT.md, section 18)

  /**
   * { a, b } — the element of the moving component and the element under the cursor →
   * { kind, classA, classB, radiusA, radiusB, mates: [MateSpec] }. Nothing changes.
   */
  suggestMates(spec) {
    return this.#call('asmSuggestMates', spec);
  }

  /** { occurrence, mates } → { placement, success, residual, dof }: trial solution, nothing changes. */
  previewMates(spec) {
    return this.#call('asmPreviewMates', spec);
  }

  /** { occurrence, mates, label? } → mate ids: moves the component and adds the mates (one undo step). */
  applyMates(spec) {
    return this.#call('asmApplyMates', spec);
  }

  /** Mates the component by its mate references → { mates, skipped: [{ name, reason }], totalDof }. */
  mateByReferences(occurrence) {
    return this.#call('asmMateByReferences', occurrence);
  }

  // ---- part in the context of the assembly (docs/assembly/IN_CONTEXT.md)

  /** New part on a flat face, fixed in place (one undo step) → { definition, occurrence, sketch, extrude, reference, upToReference, state }. */
  createPartInContext(spec) {
    return this.#call('asmCreatePartInContext', spec);
  }

  /** Activates the component: its part document is edited in the context of the assembly → state. */
  contextOpen(occurrence) {
    return this.#call('asmContextOpen', occurrence);
  }

  /** Finishes the editing: commit = true writes the part (one undo step), false drops the changes → state. */
  contextClose(commit) {
    return this.#call('asmContextClose', commit);
  }

  /** { source: [occurrence path], kind: 'face' | 'edges', elements: [{ index | name }], name? } → { reference, state }. */
  contextAddLink(spec) {
    return this.#call('asmContextAddLink', spec);
  }

  /** op: 'freeze' | 'unfreeze' | 'lock' | 'unlock' | 'break' | 'remove' | 'rename' (arg: the new name) → state. */
  contextLink(reference, op, arg) {
    return this.#call('asmContextLink', reference, op, arg ?? null);
  }

  /** Refreshes the links from the sources; apply = true also takes the new geometry and rebuilds → { entries, changed, state }. */
  contextRefresh(apply) {
    return this.#call('asmContextRefresh', apply);
  }

  /** { type, id?, label?, parameters?, options?, links? } → { id, state }. */
  contextAddFeature(spec) {
    return this.#call('asmContextAddFeature', spec);
  }

  /** { parameters?, options? } of a feature in one undo step of the part → state. */
  contextEditFeature(id, patch) {
    return this.#call('asmContextEditFeature', id, patch);
  }

  contextRemoveFeature(id) {
    return this.#call('asmContextRemoveFeature', id);
  }

  /** Projects the edges of the link into a sketch of the part → { created: [curve numbers], state }. */
  contextProjectEdges(sketch, link, construction = true) {
    return this.#call('asmContextProjectEdges', sketch, link, construction);
  }

  contextUndo() {
    return this.#call('asmContextUndo', false);
  }

  contextRedo() {
    return this.#call('asmContextUndo', true);
  }

  /** Rebuild on demand of the parts with stale links (one undo step) → { rebuilt, entries, passes, state }. */
  rebuildInContext(only) {
    return this.#call('asmRebuildInContext', only ?? null);
  }

  // ---- engineering generators (docs/assembly/GENERATORS.md)

  /** { kind, params: JSON text, name? } -> { generator, state }. */
  createGenerator(spec) {
    return this.#call('asmGeneratorCreate', spec);
  }

  /** { generator, params: JSON text } -> { state, notes }: recalculates and rebuilds the parts; notes: features of the user that no longer build. */
  updateGenerator(spec) {
    return this.#call('asmGeneratorUpdate', spec);
  }

  /** Report of a stored generator. */
  generatorReport(id) {
    return this.#call('asmGeneratorReport', id);
  }

  // ---- pipelines (docs/assembly/PIPING.md)

  /** { params: JSON text of the route, name? } -> { route, state }. */
  createPipeRoute(spec) {
    return this.#call('asmPipeCreate', spec);
  }

  /** { route, params? } -> { state }: rebuilds the pipeline (without params: with the stored ones). */
  updatePipeRoute(spec) {
    return this.#call('asmPipeUpdate', spec);
  }

  /** { data: frame part document text, name?, components? (default true), source?, placement? }
      -> { occurrence, members, definitions, state }: places a welded frame. */
  insertFrame(spec) {
    return this.#call('asmInsertFrame', spec);
  }

  /** { occurrence, data } -> { state }: rebuilds the components of a frame from the changed part. */
  updateFrame(spec) {
    return this.#call('asmUpdateFrame', spec);
  }

  /** Lengths, specification and bending table of a stored route. */
  pipeReport(id) {
    return this.#call('asmPipeReport', id);
  }

  // ---- cables and harnesses (docs/assembly/HARNESS.md)

  /** { params: JSON text {type, name?, position?, direction?, component?, face?} } -> { connector, state }. */
  insertConnector(spec) {
    return this.#call('asmConnectorInsert', spec);
  }

  /** { params: JSON text of the harness, name? } -> { harness, state }. */
  createHarness(spec) {
    return this.#call('asmHarnessCreate', spec);
  }

  /** { harness, params? } -> { state }: rebuilds the harness (without params: with the stored ones). */
  updateHarness(spec) {
    return this.#call('asmHarnessUpdate', spec);
  }

  /** Lengths, connection table and flat development of a stored harness. */
  harnessReport(id) {
    return this.#call('asmHarnessReport', id);
  }

  // ---- skeleton, published geometry and layout sketch (docs/assembly/SKELETON.md)

  /** { name, document: part document text } -> { definition, occurrence, state }. */
  addSkeleton(spec) {
    return this.#call('asmAddSkeleton', spec);
  }

  /** -> { definition, publications: [{ id, name, kind, dangling, reason }], features: [{ id, type, label }] }. */
  publications(occurrence) {
    return this.#call('asmPublications', occurrence);
  }

  /** { occurrence, name, feature } or { occurrence, name, element: { kind, index } } -> { publication, state }. */
  publish(spec) {
    return this.#call('asmPublish', spec);
  }

  /** op: 'rename' (arg: the new name) | 'remove' -> state. */
  editPublication(definition, publication, op, arg = '') {
    return this.#call('asmPublicationEdit', definition, publication, op, arg);
  }

  /** { name, skeleton, sketch, upTo?, distance?, linked? } -> { definition, occurrence, state }. */
  partFromSkeleton(spec) {
    return this.#call('asmPartFromSkeleton', spec);
  }

  /** Copies publications of the component `source` into the part edited in context -> { features, state }. */
  contextCopyGeometry(source, publications, linked = true) {
    return this.#call('asmContextCopyGeometry', source, publications, linked);
  }

  // Assembly features and hole series (B3).
  addAssemblyFeature(spec) {
    return this.#call('asmAddAssemblyFeature', spec);
  }

  editAssemblyFeature(id, spec) {
    return this.#call('asmEditAssemblyFeature', id, spec);
  }

  removeAssemblyFeature(id) {
    return this.#call('asmRemoveAssemblyFeature', id);
  }

  suppressAssemblyFeature(id, suppressed) {
    return this.#call('asmSuppressAssemblyFeature', id, suppressed);
  }

  addHoleSeries(spec) {
    return this.#call('asmAddHoleSeries', spec);
  }

  updateHoleSeries(id, spec) {
    return this.#call('asmUpdateHoleSeries', id, spec);
  }

  /** The series follows the parts of its stack by itself after edits (on by default). */
  setHoleSeriesAutoUpdate(id, autoUpdate) {
    return this.#call('asmSetHoleSeriesAutoUpdate', id, autoUpdate);
  }

  removeHoleSeries(id) {
    return this.#call('asmRemoveHoleSeries', id);
  }

  smartFastener(id, spec) {
    return this.#call('asmSmartFastener', id, spec);
  }

  /** The layout sketch as the JSON text of a sketch -> state. */
  setLayout(text) {
    return this.#call('asmLayoutSet', text);
  }

  removeLayout() {
    return this.#call('asmLayoutRemove');
  }

  /** Sets a driving dimension of the layout, the components follow -> state. */
  driveLayout(constraint, value) {
    return this.#call('asmLayoutDrive', constraint, value);
  }

  /** -> { complete, failedAt, steps: [{ value, solution }] }. */
  sweepLayout(constraint, from, to, steps) {
    return this.#call('asmLayoutSweep', constraint, from, to, steps);
  }

  /** Creates or updates the block parts and components -> { created, rebuilt, added, moved, removed, state }.
   * levels: { [instance]: level }; block: one block only (the others are not touched). */
  layoutParts(thickness, levels, block) {
    return this.#call('asmLayoutParts', thickness ?? null, levels ?? null, block ?? null);
  }

  /** The layout sketch as the JSON text of a sketch, null without a layout. */
  layoutSketch() {
    return this.#call('asmLayoutGet');
  }

  /** Poses with the point `local` ([x, y] in the block frame) of the block instance pulled to `target`; changes nothing. */
  layoutDragPreview(instance, local, target) {
    return this.#call('asmLayoutDragPreview', instance, local[0], local[1], target[0], target[1]);
  }

  /** The same drag as one step of the history -> state. */
  layoutDrag(instance, local, target) {
    return this.#call('asmLayoutDrag', instance, local[0], local[1], target[0], target[1]);
  }

  /** Size of a skeleton, mm, or { fit: margin } -> { size, state }. */
  skeletonSize(definition, size) {
    return this.#call('asmSkeletonSize', definition, size);
  }

  /** Direct links of the parts to sources that publish geometry ('direct') or nothing ('noPublications'). */
  publicationViolations() {
    return this.#call('asmPublicationViolations');
  }

  /** Rebinds a direct link to a publication (omitted: the covering one) -> { violations, state }. */
  rebindLink(definition, reference, publication) {
    return this.#call('asmRebindLink', definition, reference, publication ?? null);
  }

  /** Strict publication mode on or off -> state. */
  strictPublications(on) {
    return this.#call('asmStrictPublications', on);
  }

  /** Marks a variable of the part being edited in context as adaptive (the assembly drives its value) or clears the mark;
   * bounds = { min?, max? } → state. */
  contextAdaptive(variable, adaptive, bounds) {
    return this.#call('asmContextAdaptive', variable, adaptive, bounds ?? null);
  }

  /** Sets a variable of the part being edited in context (an expression); an empty expression removes it → state. */
  contextVariable(name, expression) {
    return this.#call('asmContextVariable', name, expression);
  }

  /** Solves the mates with the adaptive parameters as unknowns and rebuilds the parts (one undo step)
   * → { parameters, converged, residualNorm, iterations, evaluations, state }. */
  solveAdaptive() {
    return this.#call('asmSolveAdaptive');
  }

  /** Links of all parts with their state: current, stale, frozen, broken, lost. */
  externalLinks() {
    return this.#call('asmExternalLinks');
  }

  /** Puts another element on a side of the mate: side 0 — a, 1 — b, 2.. — extra. */
  retargetMate(id, side, ref) {
    this.#call('asmRetargetMate', id, side, ref);
  }

  /** Ids of the mates in which the occurrence takes part. */
  matesOf(occurrence) {
    return this.#call('asmMatesOf', occurrence);
  }

  /** { name, mates? } → folder id (top-level mates; a mate is in at most one folder). */
  addMateFolder(spec) {
    return this.#call('asmAddMateFolder', spec);
  }

  renameMateFolder(id, name) {
    this.#call('asmRenameMateFolder', id, name);
  }

  /** The mates stay, outside any folder. */
  removeMateFolder(id) {
    this.#call('asmRemoveMateFolder', id);
  }

  /** folder: id, or null to take the mate out of its folder. */
  moveMateToFolder(mate, folder) {
    this.#call('asmMoveMateToFolder', mate, folder ?? null);
  }

  setMateFolderSuppressed(id, suppressed) {
    this.#call('asmSetMateFolderSuppressed', id, Boolean(suppressed));
  }

  setMateSuppressed(id, suppressed) {
    this.#call('asmSetMateSuppressed', id, Boolean(suppressed));
  }

  /** Solves the mates as a history step; returns the solve report. */
  solve() {
    return this.#call('asmSolve');
  }

  undo() {
    this.#call('asmUndo');
  }

  redo() {
    this.#call('asmRedo');
  }

  /** Grabs a top-level occurrence at a world point; returns { localPoint }. */
  dragBegin(occurrence, point) {
    return this.#call('asmDragBegin', occurrence, point);
  }

  /** Grabs a part of a flexible subassembly (path [occurrence, ...part]) at a world point. */
  dragBeginComponent(path, point) {
    return this.#call('asmDragBeginComponent', path, point);
  }

  /**
   * Re-solves with the grabbed point pulled to target: { solve, placement, grabbed, placements, collision }.
   * With the collision settings of the document on (mode highlight or stop, or physical movement) the move stops
   * at the contact or the contacts are reported or the other components are pushed (docs/assembly/COLLISION.md);
   * collision = { mode, physical, sound, blocked, fraction, contacts, baseline, pushed }, null when off.
   */
  dragMove(target, options = {}) {
    return this.#call('asmDragMove', target, options);
  }

  /** Commits the drag as one history step. */
  dragEnd() {
    this.#call('asmDragEnd');
  }

  dragCancel() {
    this.#call('asmDragCancel');
  }

  /** { kind: 'linear' | 'circular' | 'feature' | 'curve' | 'chain' | 'points' | 'table', seed, skip?, ... } → pattern id */
  addPattern(spec) {
    return this.#call('asmAddPattern', spec);
  }

  removePattern(id) {
    this.#call('asmRemovePattern', id);
  }

  /** Replaces the parameters of a pattern (same spec shape as addPattern). */
  editPattern(id, spec) {
    this.#call('asmEditPattern', id, spec);
  }

  /** Sets the keys of skipped instances of a pattern. */
  setPatternSkip(id, keys) {
    this.#call('asmSetPatternSkip', id, keys);
  }

  /** Splits a pattern into independent occurrences that keep their world poses. */
  explodePattern(id) {
    this.#call('asmExplodePattern', id);
  }

  /** { occurrence, plane: { point, normal }, mode: 'auto' | 'rotated' | 'new', localPlane?, name? } → report */
  mirrorComponent(spec) {
    return this.#call('asmMirrorComponent', spec);
  }

  /**
   * Subassembly from the selected components (all children of one parent): { components: [path], name?,
   * flexible? } → { occurrence, definition, flexible, internalMates, externalMates }. Mates between the
   * components move into the subassembly, the others go through the new occurrence; world poses and the
   * degrees of freedom are kept.
   */
  formSubassembly(spec) {
    return this.#call('asmFormSubassembly', spec);
  }

  /** Dissolves the subassembly occurrence at `path` into its parent → { occurrences, mates, copied }. */
  dissolveSubassembly(path) {
    return this.#call('asmDissolveSubassembly', path);
  }

  /** Moves a component to another level of the tree: { source: path, parent: path | [] } → { path, placement, rewritten, dropped }. */
  moveToParent(spec) {
    return this.#call('asmMoveToParent', spec);
  }

  /**
   * Copy with mates: { components: [path], step?: placement, count?, withMates?, keepExternalReferences? } →
   * { copies: [[occurrence]], mates, pending: [{ source, copy, spec, freeSides, definition? }] }. A pending mate
   * is added with addMate after its free sides get the new references.
   */
  copyComponents(spec) {
    return this.#call('asmCopyComponents', spec);
  }

  /** Free movement: { components: [path], kind: 'translate' | 'rotate' | 'triples', ... , solve? } → { delta }. */
  moveComponents(spec) {
    return this.#call('asmMoveComponents', spec);
  }

  /** Moves the component to the position of the mates without adding them: { occurrence, mates } → { placement }. */
  alignComponent(spec) {
    return this.#call('asmAlignComponent', spec);
  }

  /**
   * { name, sequential?, showLines?, animation?: { duration, easing }, steps: [{ kind?: 'linear' | 'rotate' | 'radial',
   * occurrences, nested?, direction (linear), pivot + axis (rotate, radial), angle in degrees (rotate), distance }] }
   * → view index. nested: paths of nested occurrences.
   */
  addExplodedView(view) {
    return this.#call('asmAddExplodedView', view);
  }

  removeExplodedView(index) {
    this.#call('asmRemoveExplodedView', index);
  }

  /** Replaces the exploded view `index` (the fields of addExplodedView). */
  setExplodedView(index, view) {
    this.#call('asmSetExplodedView', index, view);
  }

  /**
   * Explode by the mates ({ mode: 'mates' | 'radial', gap, minDistance, pivot, axis, distance, name,
   * avoidCollisions }) → the view with `pathCollisions`; it is not added: pass it to addExplodedView.
   */
  autoExplodedView(options = {}) {
    return this.#call('asmAutoExplodedView', options);
  }

  /** Explode lines (trajectories, ГОСТ 2.303 thin dash-dot): { view, progress?, extension?, arcSegments? } → lines. */
  explodeLines(options) {
    return this.#call('asmExplodeLines', options);
  }

  /** Progress of every frame of the explode or assembly animation: { view, fps?, assemble? } → { frames, duration, easing }. */
  explodeAnimation(options) {
    return this.#call('asmExplodeAnimation', options);
  }

  /** Display states (visibility, colour, opacity, style by component path), independent of the configurations. */
  addDisplayState(state) {
    this.#call('asmAddDisplayState', state);
  }

  setDisplayState(name, state) {
    this.#call('asmSetDisplayState', name, state);
  }

  removeDisplayState(name) {
    this.#call('asmRemoveDisplayState', name);
  }

  /** '' — no state. */
  activateDisplayState(name) {
    this.#call('asmActivateDisplayState', name);
  }

  /** How every part is shown under the state `name` (default — the active one). */
  resolveDisplay(name = '') {
    return this.#call('asmResolveDisplay', name);
  }

  /** { meshes: { key: KernelMesh }, occurrences } — meshes in part coordinates, world matrices per occurrence. */
  tessellate(options = {}) {
    return this.#call('asmTessellate', options);
  }

  /** Parts of a lightweight document whose B-rep is not parsed yet. */
  pendingGeometry() {
    return this.#call('asmPendingGeometry');
  }

  /** Parses every deferred B-rep of a lightweight document. */
  loadGeometry() {
    return this.#call('asmLoadGeometry');
  }

  /** {id?, name, rules} - adds (no id) or changes a simplified representation; returns its id. */
  setRepresentation(spec) {
    return this.#call('asmSetRepresentation', spec);
  }

  removeRepresentation(id) {
    return this.#call('asmRemoveRepresentation', id);
  }

  /** [{path, reason}] - parts excluded by {minSize, fasteners, internal, exclude, keep}. */
  evaluateRules(rules) {
    return this.#call('asmEvaluateRules', rules);
  }

  /** Envelope of a top-level occurrence ({rules, minFeature, removeInvisible}); the original is suppressed. */
  shrinkwrap(occurrence, options = {}) {
    return this.#call('asmShrinkwrap', occurrence, options);
  }

  /**
   * Wraps the source of a shell made by `shrinkwrap` again with the recorded options (an undo step); the shell keeps its
   * occurrences and mates. Returns { definition, volume, bodies, solids, facesBefore, facesAfter, featuresRemoved,
   * replace: { kept, remapped, broken } }. `state().shrinkwraps` tells which shells are stale.
   */
  updateShrinkwrap(definition) {
    return this.#call('asmUpdateShrinkwrap', definition);
  }

  /** {step, parts, definitions, featuresRemoved, excluded} - STEP without excluded parts and small features. */
  exportSupplierStep(options = {}) {
    return this.#call('asmExportSupplierStep', options);
  }

  /** World placements of all placed parts ({ view, progress } for an exploded view). */
  placements(options = {}) {
    return this.#call('asmPlacements', options);
  }

  /** { path, kind, index, geometry, name, entity } of an element of a placed part. */
  element(ref) {
    return this.#call('asmElement', ref);
  }

  /**
   * Measurement between elements of placed parts in world coordinates: spec { type: 'distance' |
   * 'angle' | 'length' | 'area' | 'radius', a: { path, kind, index }, b: { path, kind, index } } ->
   * { type, unit, value, points } (mm, degrees; docs/kernel/ANALYSIS.md, section 4).
   */
  measure(spec) {
    return this.#call('asmMeasure', spec);
  }

  /**
   * Saved sections and measurements (docs/ui/ASSEMBLY_UI.md, "Сохранённые сечения и измерения"):
   * kept in the file, listed in getState() as `sections` ({ id, name, plane: 'X'|'Y'|'Z', offset,
   * flip, visible, origin, normal } in world mm) and `measurements` ({ id, label, type, unit, value,
   * diameter, dangling, reason, points (world mm), a, b }), recomputed at every state. A component
   * or element that is gone makes a measurement dangling with the reason; the last value stays.
   * Every edit is one undo step.
   */
  addSection(spec) {
    return this.#call('asmAddSection', spec);
  }

  editSection(id, edits) {
    return this.#call('asmEditSection', id, edits);
  }

  removeSection(id) {
    return this.#call('asmRemoveSection', id);
  }

  /** { type, a: { path, kind, index }, b?, label? } as asmMeasure -> id. The element is saved by name. */
  addMeasurement(spec) {
    return this.#call('asmAddMeasurement', spec);
  }

  removeMeasurement(id) {
    return this.#call('asmRemoveMeasurement', id);
  }

  setMeasurementLabel(id, label) {
    return this.#call('asmSetMeasurementLabel', id, label);
  }

  /**
   * Section of the whole assembly by the plane { origin, normal }: every placed part (world frame,
   * as in the view `options` {view, progress}) is cut by the kernel -> { area (sum of the part
   * sections, mm^2), polylines: Float32Array[], parts (number of cut parts) }.
   */
  section(plane, deflection = 0.05, options = {}) {
    return this.#call('asmSection', plane, deflection, options);
  }

  /**
   * Reference mesh component (docs/assembly/ASSEMBLY_DOCUMENT.md, section 14): an STL/3MF file
   * embedded in the document, placed by moving only; not in BOM, mass, interference or mates.
   * spec { fileName, data: Uint8Array, format?, name?, unit?, placement? } -> mesh id.
   */
  insertMesh(spec) {
    return this.#call('asmInsertMesh', spec);
  }

  /** changes { name?, unit?, placement?, visible?, opacity? } as one undo step. */
  setMesh(id, changes) {
    this.#call('asmSetMesh', id, changes);
  }

  removeMesh(id) {
    this.#call('asmRemoveMesh', id);
  }

  /** World mesh for display: { positions, indices }. */
  meshGeometry(id) {
    return this.#call('asmMeshGeometry', id);
  }

  /** Section of the world mesh by { origin, normal }: { area, length, polylines, closed }. */
  meshSection(id, plane) {
    return this.#call('asmMeshSection', id, plane);
  }

  /**
   * { parts, pairs: [{ a, b, kind, volume, distance, coincidentArea }], totalPairs, candidatePairs,
   * totalVolume, fastenerVolume }. Level 2 options (docs/assembly/ANALYSIS.md, section 4):
   * fastenerFilter, separateCoincidentFaces, sortByVolume.
   */
  interference(options = {}) {
    return this.#call('asmInterference', options);
  }

  /**
   * Clearance between parts or groups (docs/assembly/ANALYSIS.md, section 2): { threshold, bodies,
   * pairs: [{ a, b, kind: 'violation' | 'contact', distance, pointA, pointB }], totalPairs,
   * candidatePairs, violations, contacts, minimum }.
   */
  clearance(options = {}) {
    return this.#call('asmClearance', options);
  }

  /** Smallest distance between two groups { name, members: [path] } → { distance, pointA, pointB }. */
  minimumDistance(a, b) {
    return this.#call('asmMinimumDistance', a, b);
  }

  /** Holes of different parts on one axis (section 3): { holes, pairs, deviations }. */
  coaxiality(options = {}) {
    return this.#call('asmCoaxiality', options);
  }

  /** Thresholds of the analysis panels, saved in the file (format v8); one history step. */
  setAnalysisSettings(changes) {
    return this.#call('asmSetAnalysisSettings', changes);
  }

  /**
   * Comparison with a base assembly (docs/assembly/ANALYSIS.md, section 8). `base` is an open document
   * (this API's document object) or the text of a saved one; this document is the current one. Returns
   * { changes: [{ kind: 'added' | 'removed' | 'changed', pathName, pathA, pathB, definitionA, definitionB,
   * replaced, configurationChanged, suppressionChanged, geometryChanged, moved, shift, shiftDistance,
   * axis, angle, parts }], added, removed, changed, unchanged, configurationA, configurationB, identical }.
   */
  compare(base, options = {}) {
    return this.#call('asmCompare', typeof base === 'string' ? base : base.handle, options);
  }

  /**
   * Colouring and sorted list by the visualization settings of the document (section 10); `options`
   * ({ mode, property, descending }) override them without changing the document. { settings,
   * components: [{ path, pathName, label, value, hasValue, color, rank, category }], order, legend }.
   */
  visualization(options) {
    return this.#call('asmVisualization', options ?? null);
  }

  /** Visualization settings of the document (format v10); one history step. */
  setVisualization(changes) {
    return this.#call('asmSetVisualization', changes);
  }

  /** Collision settings of the document (format v16) { mode: 'off' | 'highlight' | 'stop', physical, sound }; one history step. */
  setCollision(changes) {
    return this.#call('asmSetCollision', changes);
  }

  /** The pairs of parts that collide now: { contacts: [{ a, b, nameA, nameB, containment, volume, note, point }], parts };
   *  options { deflection, clearance, contactTolerance, volumeTolerance }. */
  collisions(options) {
    return this.#call('asmCollisions', options ?? null);
  }

  /** Adds a motor (docs/assembly/MOTION.md) { mate, law: { kind, start, speed, table, smooth, expression }, name?, enabled? } -> its ID; one history step. */
  addMotor(spec) {
    return this.#call('asmAddMotor', spec);
  }

  editMotor(id, changes) {
    return this.#call('asmEditMotor', id, changes);
  }

  removeMotor(id) {
    return this.#call('asmRemoveMotor', id);
  }

  /** The current value of the driven quantity of a mate (angle in degrees, distance in mm): { value, kind }. */
  measureMate(mate) {
    return this.#call('asmMeasureMate', mate);
  }

  /** Duration, steps and probes of the motion study { duration?, steps?, probes? } (format v19); one history step. */
  setMotionStudy(changes) {
    return this.#call('asmSetMotionStudy', changes);
  }

  /** Keyframe animation { fps?, keyframes? } (format v19); one history step. */
  setAnimation(spec) {
    return this.#call('asmSetAnimation', spec);
  }

  /** States of the animation at the times (seconds): [{ time, placements, visibility, camera, explode }]. */
  sampleAnimation(times) {
    return this.#call('asmSampleAnimation', times);
  }

  /** Runs the motion study on a copy of the document (the document is not changed): typed arrays per sample. */
  runMotion(options) {
    return this.#call('asmRunMotion', options ?? null);
  }

  /** A trajectory as a sketch curve (the same as AssemblyKernel.traceSketch; here for the page, which holds a document). */
  traceSketch(spec) {
    return unwrap(this.#module.asmTraceSketch(traceSpec(spec)));
  }

  /** Sensors (section 9): { sensors: [{ id, name, kind, condition, status, value, unit, ... }], alerts, newAlerts }. */
  sensors() {
    return this.#call('asmSensors');
  }

  /** Dimension chains (docs/assembly/TOLERANCE_CHAINS.md): { chains: [{ chain, evaluation }] }. */
  chains() {
    return this.#call('asmChains');
  }

  /** Chain between elements a and b through part dimensions and mates: { chain, evaluation }. */
  buildChain(spec) {
    return this.#call('asmChainBuild', spec);
  }

  /** { link } between two elements (nominal measured in the model). */
  manualChainLink(spec) {
    return this.#call('asmChainManualLink', spec);
  }

  addChain(chain) {
    return this.#call('asmChainAdd', chain);
  }

  editChain(id, chain) {
    this.#call('asmChainEdit', id, chain);
  }

  removeChain(id) {
    this.#call('asmChainRemove', id);
  }

  /** Inverse problem (no write): { id, method, rule, requiredT?, fixed?, fields? } -> proposal per link. */
  chainDistribute(spec) {
    return this.#call('asmChainDistribute', spec);
  }

  /** { id, format: 'csv' | 'svg' | 'dxf', russian } -> { text }. */
  chainReport(spec) {
    return this.#call('asmChainReport', spec);
  }

  /** Adds a sensor → its ID; one history step. */
  addSensor(spec) {
    return this.#call('asmAddSensor', spec);
  }

  editSensor(id, changes) {
    return this.#call('asmEditSensor', id, changes);
  }

  removeSensor(id) {
    return this.#call('asmRemoveSensor', id);
  }

  /** 'flat' | 'structured' → { rows, totalMass, totalVolume, totalParts, materials } */
  bom(mode = 'flat') {
    return this.#call('asmBom', mode);
  }

  /** Assembly configuration table with current values (docs/assembly/ASSEMBLY_DOCUMENT.md, 8.2). */
  configurationTable() {
    return this.#call('asmConfigurations');
  }

  /** { columns: [{ kind, target }], rows: [{ designation, name, cells }], active } — one undo step. */
  setConfigurationTable(table) {
    this.#call('asmSetConfigurationTable', table);
  }

  /** Composition of the configuration ('' — base values), then solve; one undo step. */
  activateConfiguration(designation) {
    if (typeof designation !== 'string') throw new KernelError('InvalidInput', 'designation must be a string');
    return this.#call('asmActivateConfiguration', designation);
  }

  /**
   * { decimal: '.' | ',', bom } → CSV text of the table. With the byte order mark (default) the
   * text starts with U+FEFF: the module's UTF-8 decoding of a string drops the mark the kernel
   * wrote, so it is restored here, the same way as in the part API.
   */
  configurationsToCsv(options = {}) {
    const csv = this.#call('asmConfigurationsToCsv', options);
    const bom = !options || options.bom === undefined || options.bom === null ? true : Boolean(options.bom);
    return bom && typeof csv === 'string' && !csv.startsWith('\uFEFF') ? `\uFEFF${csv}` : csv;
  }

  /** XLSX file of the table (Uint8Array): one sheet, the same headers as the CSV. */
  configurationsToXlsx() {
    return this.#call('asmConfigurationsToXlsx');
  }

  /** XLSX bytes (Uint8Array) → table (not applied; pass it to setConfigurationTable). */
  configurationsFromXlsx(bytes) {
    return this.#call('asmConfigurationsFromXlsx', bytes);
  }

  /** CSV text → table (not applied; pass it to setConfigurationTable). */
  configurationsFromCsv(csv) {
    if (typeof csv !== 'string') throw new KernelError('InvalidInput', 'csv must be a string');
    return this.#call('asmConfigurationsFromCsv', csv);
  }

  /** Composition of every configuration: { configurations, rows, parts } with quantities per configuration. */
  configurationBom() {
    return this.#call('asmConfigurationBom');
  }

  /** Holes of a part for a fastener: { part, insertion, radius } → sites. */
  findHoles(spec) {
    return this.#call('asmFindHoles', spec);
  }

  /** Definitions of standard parts whose table rows have changed since they were inserted. */
  outdatedStandardParts() {
    return this.#call('asmOutdatedStandardParts');
  }

  /** Rebuilds them: { state, updated, failed, brokenMates }; one history step. */
  updateStandardParts() {
    return this.#call('asmUpdateStandardParts');
  }

  /** A standard part: { family, designation, length?, placement?, fixed?, beside?, matchReferences? }. */
  insertStandardPart(spec) {
    return this.#call('asmInsertStandardPart', spec);
  }

  /** Bolt/screw stack in holes: { part, insertion, radius, holes, screw, headWashers, nutWashers, nut }. */
  insertFasteners(spec) {
    return this.#call('asmInsertFasteners', spec);
  }
}

export class AssemblyKernel {
  #module;

  constructor(module) {
    this.#module = module;
  }

  /** { occtVersion, liveDocuments, cachedMeshes, sources, formatVersion, threads } */
  info() {
    return this.#module.assemblyInfo();
  }

  /** Fastener standards: { id, designation, kind, gost, counterpart, sizes, verified, source, verification } */
  fastenerCatalog() {
    return unwrap(this.#module.fastenerCatalog());
  }

  /** Pipe standards with their sizes. */
  pipeCatalog() {
    return unwrap(this.#module.pipeCatalog());
  }

  /** Connector types, wire table and wire colours. */
  harnessCatalog() {
    return unwrap(this.#module.harnessCatalog());
  }

  /** Engineering generators: { kind, title, fields: { key, type, label, unit, default, options } }. */
  generatorCatalog() {
    return unwrap(this.#module.generatorCatalog());
  }

  /** Calculation report of a generator without a model: { kind, params: JSON text }. */
  calculateGenerator(spec) {
    return unwrap(this.#module.generatorCalculate(spec));
  }

  /** Standard part families: { id, standard, designations, verified, source, verification } */
  standardPartCatalog() {
    return unwrap(this.#module.standardPartCatalog());
  }

  /** Model data of one standard part { family, designation }: designation, mass, dimensions. */
  describeStandardPart(spec) {
    return unwrap(this.#module.standardPartDescribe(spec));
  }

  /** A user library part: { name, designation, configurations, mateReferences }. */
  describeLibraryPart(text) {
    return unwrap(this.#module.asmDescribeLibraryPart(text));
  }

  /**
   * The part document of a library part with its configuration table made of the rows of a library
   * table (format "bendcore-library-table"); `source` is the source name of the part, `table` must name it.
   * Throws for an unknown variable (named in the message), another tableId or a size that does not rebuild.
   */
  applyLibraryTable(text, table, source) {
    return unwrap(this.#module.asmApplyLibraryTable(text, table, source));
  }

  /** Built-in material library: [{ id, name, category, density (kg/m3), color, source, verified, ... }]. */
  materials() {
    return unwrap(this.#module.asmMaterialLibrary());
  }

  /** Materials of the user or project level ('bendcore-materials' text; '' clears the level). */
  loadMaterials(level, text) {
    return unwrap(this.#module.asmLoadMaterials(level, text));
  }

  /** A standard table of the user or project level: { ok, errors, tableId, replaced, added }. */
  loadStandardTable(level, text) {
    return unwrap(this.#module.asmLoadStandardTable(level, text));
  }

  /** Removes the standard tables of the user or project level. */
  clearStandardTables(level) {
    return unwrap(this.#module.asmClearStandardTables(level));
  }

  /** Model data of one fastener { standard, size, length }: designation, volume, mass, thread, dimensions. */
  describeFastener(spec) {
    return unwrap(this.#module.fastenerDescribe(spec));
  }

  /** Text of an external subassembly document by its source name (insertSubassembly, loadDocument). */
  /** Document from a STEP file set ([{ path, data }], mainName the main file); `options.pmi` (default true) reads the dimensions into DefinitionInfo.importedDimensions. */
  importStepSet(files, mainName, options = {}) {
    return new AssemblyDocumentHandle(this.#module, unwrap(this.#module.asmImportStepSet(files, mainName, options)));
  }

  /** Files of a project ([{ path, data }]) with their kinds and every reference between them. */
  projectInspect(files) {
    return unwrap(this.#module.asmProjectInspect(files));
  }

  /** Renames a file and updates every reference → { files, changed }. */
  projectRename(files, from, to) {
    return unwrap(this.#module.asmProjectRename(files, from, to));
  }

  /** Points the references of one file at another file of the set → { files, changed }. */
  projectRetarget(files, oldTarget, newTarget) {
    return unwrap(this.#module.asmProjectRetarget(files, oldTarget, newTarget));
  }

  /** Makes definitions of an assembly refer to document files of the set → { files, changed }. */
  projectBind(files, bindings) {
    return unwrap(this.#module.asmProjectBind(files, bindings));
  }

  /** ZIP of the assembly with its documents: { prefix, suffix, drawings, allowMissing, bindings } → Uint8Array. */
  projectPack(files, root, options = {}) {
    return unwrap(this.#module.asmProjectPack(files, root, options));
  }

  /** → { root, files: [{ path, data }] } */
  projectUnpack(bytes) {
    return unwrap(this.#module.asmProjectUnpack(bytes));
  }

  registerSource(name, text) {
    if (typeof name !== 'string' || typeof text !== 'string') {
      throw new KernelError('InvalidInput', 'registerSource expects (name, text) strings');
    }
    unwrap(this.#module.asmRegisterSource(name, text));
  }

  /** Part document whose configurations components may use; returns { configurations }. */
  registerPartSource(name, text) {
    if (typeof name !== 'string' || typeof text !== 'string') {
      throw new KernelError('InvalidInput', 'registerPartSource expects (name, text) strings');
    }
    return unwrap(this.#module.asmRegisterPartSource(name, text));
  }

  /** The text of a part document registered by registerPartSource, or null (DefinitionInfo.partSource is its name). */
  partSourceText(name) {
    return unwrap(this.#module.asmPartSourceText(name));
  }

  /** A trajectory as a sketch curve: { points, times?, origin?, xAxis?, normal?, tolerance? } -> { points, sketch, ... }. */
  traceSketch(spec) {
    return unwrap(this.#module.asmTraceSketch(traceSpec(spec)));
  }

  createDocument(name = 'Assembly') {
    return new AssemblyDocumentHandle(this.#module, unwrap(this.#module.asmCreate(name)));
  }

  /** Time spent in the module by call since the last reset: [{ name, calls, totalMs, maxMs }]. */
  callTimings() {
    return [...callTimes.values()].map((t) => ({ ...t }));
  }

  resetCallTimings() {
    callTimes.clear();
  }

  /** Loads an assembly file; returns { document, report }. */
  loadDocument(json, options = {}) {
    if (typeof json !== 'string') throw new KernelError('InvalidInput', 'loadDocument expects a JSON string');
    const started = now();
    const loaded = unwrap(this.#module.asmLoadWith(json, options));
    noteCall('asmLoadWith', now() - started);
    return { document: new AssemblyDocumentHandle(this.#module, loaded.handle), report: loaded.report };
  }

  /**
   * New document from a STEP assembly (structure, names, colours, placements). `input` is the
   * text or the file bytes; a Uint8Array is read in pieces without a copy of the file in module
   * memory (docs/kernel/XCAF_IO.md, «Чтение без копии файла»).
   */
  importStep(input) {
    if (typeof input !== 'string' && !(input instanceof Uint8Array)) {
      throw new KernelError('InvalidInput', 'importStep expects STEP text or a Uint8Array');
    }
    return new AssemblyDocumentHandle(this.#module, unwrap(this.#module.asmImportStep(input)));
  }

  /** New document from IGES (XCAF): one part per solid, names and colours of the file; text or bytes as importStep. */
  importIges(input) {
    if (typeof input !== 'string' && !(input instanceof Uint8Array)) {
      throw new KernelError('InvalidInput', 'importIges expects IGES text or a Uint8Array');
    }
    return new AssemblyDocumentHandle(this.#module, unwrap(this.#module.asmImportIges(input)));
  }
}

/** Instantiates the Emscripten module (factory = default export of bendcore_assembly.mjs). */
export async function loadAssembly(factory, moduleOptions = {}) {
  const module = await factory(moduleOptions);
  return new AssemblyKernel(module);
}
