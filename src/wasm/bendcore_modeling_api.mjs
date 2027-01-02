// JS API of the bendcore_modeling_wasm module: the part document in the browser and in node
// (docs/ui/PART_MODELING_UI.md).
//
//   import createBendcoreModeling from './bendcore_modeling.mjs';
//   import { loadModeling } from './bendcore_modeling_api.mjs';
//   const modeling = await loadModeling(createBendcoreModeling);
//   const doc = modeling.createDocument();
//   try {
//     doc.setVariable('W', '40');
//     doc.addFeature({ type: 'Sketch', id: 'Profile', options: { plane: 'XY' },
//                      sketch: modeling.sketchTemplate({ profiles: [{ kind: 'rectangle', x: 0, y: 0, width: 'W', height: 20 }] }) });
//     doc.addFeature({ type: 'Extrude', id: 'Body', parameters: { distance: 10 }, links: { sketch: 'Profile' } });
//     doc.rebuild();
//     doc.properties('final').volume;   // 8000
//   } finally { doc.dispose(); }
//
// Every failure is thrown as KernelError { code, detail } (bendcore_kernel_api.mjs); code is the
// kernel ErrorCode (InvalidInput, InvalidShape, OperationFailed, ParseError, IoError,
// Unsupported, Fault) or "Disposed" for a call on a disposed document.

import { KernelError, faceOfTriangle } from './bendcore_kernel_api.mjs';

export { KernelError, faceOfTriangle };

// Base64 of file bytes (works in the browser and in Node; chunks keep the argument list of fromCharCode short).
function bytesToBase64(bytes) {
  let text = '';
  for (let i = 0; i < bytes.length; i += 0x8000) text += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
  return btoa(text);
}

function unwrap(result) {
  if (!result.ok) throw new KernelError(result.code, result.message);
  return result.value;
}

export class PartDocumentHandle {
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
    if (this.#handle === 0) throw new KernelError('Disposed', `${name}() called on a disposed document`);
    return unwrap(this.#module[name](this.#handle, ...args));
  }

  /** Releases the document and its shapes. Idempotent. */
  dispose() {
    if (this.#handle === 0) return;
    const handle = this.#handle;
    this.#handle = 0;
    unwrap(this.#module.docDispose(handle));
  }

  /**
   * JSON "bendcore-part" v3; includeCache stores BRep results keyed by input hashes.
   * options.material = { id, density } is written as the top-level field "material" (the part's
   * material from the kernel library, docs/ui/PART_MODELING_UI.md); the v3 reader ignores it.
   */
  save(options = {}) {
    const { material, ...kernelOptions } = options;
    const text = this.#call('docSave', kernelOptions);
    if (material === undefined || material === null) return text;
    if (typeof material.id !== 'string' || !(Number.isFinite(material.density) && material.density > 0)) {
      throw new KernelError('InvalidInput', 'save: material must be { id: string, density: kg/m3 > 0 }');
    }
    const doc = JSON.parse(text);
    doc.material = { id: material.id, density: material.density };
    return JSON.stringify(doc);
  }

  /**
   * Configuration table (docs/modeling/PART_DOCUMENT.md, "Таблица параметров"): { columns: [{ kind:
   * 'variable' | 'suppression' | 'material', target, title }], rows: [{ designation, fullDesignation,
   * name, cells }], active, material }.
   */
  configurations() {
    return this.#call('docConfigurations');
  }

  /**
   * Document properties (docs/modeling/PART_DOCUMENT.md, "Свойства документа"): { designation, name,
   * material, density, developer, organization, note, effective: { designation, name, material,
   * density } } - effective: as the active configuration shows them.
   */
  documentProperties() {
    return this.#call('docDocumentProperties');
  }

  /**
   * Sheet metal settings (docs/modeling/SHEET_METAL.md): { thickness, radius, kFactor, kSource,
   * relief, reliefWidth, reliefDepth, material, flatFixedFace } (expressions) or null.
   */
  sheetMetal() {
    return this.#call('docSheetMetal');
  }

  /** Sets (partial object) or removes (null) the sheet metal settings; one undo entry, call rebuild() after. */
  setSheetMetal(settings) {
    this.#call('docSetSheetMetal', settings);
  }

  /**
   * Flat pattern of the sheet body: { width, height, area, thickness, fixedFace, outline: [[x, y, ...]],
   * bends: [{ id, up, angle, radius, kFactor, allowance, deduction, length, line }], formMarks,
   * warnings, dxf, bendTableCsv }. options { fixedFace: TopoReference }.
   */
  flatPattern(options = {}) {
    return this.#call('docFlatPattern', options);
  }

  /** Changes the given fields (density null clears it); one undo entry, no rebuild needed. */
  setDocumentProperties(properties) {
    this.#call('docSetDocumentProperties', properties);
  }

  /** Replaces the table { columns, rows, active } (checked against the document; one undo entry). */
  setConfigurations(table) {
    this.#call('docSetConfigurations', table);
  }

  setConfigurationCell(row, column, value) {
    this.#call('docSetConfigurationCell', row, column, value);
  }

  /** Adds a column { kind, target }; every row takes the current base value. */
  addConfigurationColumn(column) {
    this.#call('docAddConfigurationColumn', column);
  }

  /** Makes a configuration active ('' — base values); call rebuild() afterwards. */
  activateConfiguration(designation) {
    this.#call('docActivateConfiguration', designation);
  }

  /** Builds every configuration: [{ designation, fullDesignation, ok, problems, volume }]. */
  checkConfigurations() {
    return this.#call('docCheckConfigurations');
  }

  /**
   * CSV text of the table; options { decimal: '.' | ',', bom: boolean }. With the byte order mark
   * (default) the text starts with U+FEFF: the module's UTF-8 decoding of a string drops the mark
   * the kernel wrote, so it is restored here, the same way as in the assembly API.
   */
  exportConfigurationsCsv(options = {}) {
    const csv = this.#call('docExportConfigurationsCsv', options);
    const bom = !options || options.bom === undefined || options.bom === null ? true : Boolean(options.bom);
    return bom && typeof csv === 'string' && !csv.startsWith('\uFEFF') ? `\uFEFF${csv}` : csv;
  }

  /**
   * Cut list of a frame node (docs/modeling/FRAMES.md; empty id: the last frame node): rows
   * { position, standard, designation, length, angle1, angle2, endKind1, endKind2, quantity, massEach,
   * massTotal, segments, bodies }.
   */
  cutList(id = '') {
    return this.#call('docCutList', id);
  }

  /**
   * Weld seams of a frame node (docs/modeling/FRAMES.md section 9; empty id: the last frame node): { name, kind
   * 'cosmetic' | 'fillet', standard, designation, bodyA, bodyB, leg, length, dashLength, pitch, pattern, contour,
   * field, visible, volume, mass, edgeCount, anchor, standardText, sizeText, segments, bodies }.
   */
  weldList(id = '') {
    return this.#call('docWeldList', id);
  }

  /** The cut list as CSV text; with the byte order mark (default) it starts with U+FEFF, as the table of configurations. */
  exportCutListCsv(id = '', options = {}) {
    const csv = this.#call('docExportCutListCsv', id);
    const bom = !options || options.bom === undefined || options.bom === null ? true : Boolean(options.bom);
    return bom && typeof csv === 'string' && !csv.startsWith('\uFEFF') ? `\uFEFF${csv}` : csv;
  }

  /** Replaces the table by a CSV file (';' separator, decimal point or comma). */
  importConfigurationsCsv(text) {
    this.#call('docImportConfigurationsCsv', text);
  }

  /** XLSX file of the table (Uint8Array): one sheet "Configurations", the headers of the CSV. */
  exportConfigurationsXlsx() {
    return this.#call('docExportConfigurationsXlsx');
  }

  /** Replaces the table by the first sheet of an XLSX file (Uint8Array), as importConfigurationsCsv. */
  importConfigurationsXlsx(bytes) {
    this.#call('docImportConfigurationsXlsx', bytes);
  }

  variables() {
    return this.#call('docVariables');
  }

  /**
   * Measure variables: mass, volume, area of the part or the distance between two elements as
   * variables of expressions (docs/modeling/EXPRESSIONS.md). [{ name, quantity, after, a, b, unit,
   * value, error, measuredAfter }]
   */
  measureVariables() {
    return this.#call('docMeasureVariables');
  }

  /** spec { name, quantity: 'mass'|'volume'|'area'|'distance', after?, a?, b? } (a, b: references of the 'after' shape). */
  setMeasureVariable(spec) {
    this.#call('docSetMeasureVariable', spec);
  }

  removeMeasureVariable(name) {
    this.#call('docRemoveMeasureVariable', name);
  }

  /** Rules with the result of the last rebuild: [{ id, condition, message, messageEn, severity, satisfied, value, error }]. */
  rules() {
    return this.#call('docRules');
  }

  /** rule { id, condition, message?, messageEn?, severity?: 'error'|'warning' }; replaces the rule with the same id. */
  setRule(rule) {
    this.#call('docSetRule', rule);
  }

  removeRule(id) {
    this.#call('docRemoveRule', id);
  }

  /** Violated rules of the last rebuild: [{ id, severity, message, messageEn, condition, detail, text }]. */
  violations() {
    return this.#call('docViolations');
  }

  /** Connects the part to a project variable set: its name (published in the module) or the set itself. */
  attachProjectVariables(setOrName, source) {
    this.#call('docAttachProjectVariables', setOrName, source);
  }

  detachProjectVariables() {
    this.#call('docDetachProjectVariables');
  }

  /** { source, name, revision, variables: [{ name, expression, comment, value, error, overridden }] } or null. */
  projectVariables() {
    return this.#call('docProjectVariables');
  }

  /** Takes the published version of the connected set; true when the part changed (call rebuild()). */
  syncProjectVariables() {
    return this.#call('docSyncProjectVariables');
  }

  setVariable(name, expression) {
    this.#call('docSetVariable', name, expression);
  }

  removeVariable(name) {
    this.#call('docRemoveVariable', name);
  }

  /** Nodes in tree order with state, messages, expressions, values, references, links. */
  features() {
    return this.#call('docFeatures');
  }

  feature(id) {
    const f = this.features().find((x) => x.id === id);
    if (!f) throw new KernelError('InvalidInput', `no feature '${id}'`);
    return f;
  }

  /** { size, rollback, canUndo, canRedo, inTransaction, undoHistory, redoHistory } */
  state() {
    return this.#call('docState');
  }

  /** Adds a node (takes effect at rebuild()); returns its id. position: index or null. */
  addFeature(spec, position = null) {
    return this.#call('docAddFeature', spec, position);
  }

  /** Several edits of one node as one undo entry: { label, parameters, options, links, references, sketch, suppressed }. */
  editFeature(id, edits) {
    this.#call('docEditFeature', id, edits);
  }

  /**
   * Solves 3D sketch data for the editor (docs/modeling/SKETCH3D.md): returns the solved points, degrees of
   * freedom, definition, constraint names (conflicting, redundant), measured dimensions and a polyline per curve.
   * `references` ({ vertices, edges, faces }: TopoReference lists) are resolved in the body before node `beforeId`
   * (null: the final body).
   */
  solveSketch3D(sketch3d, references = {}, beforeId = null) {
    return this.#call('docSolveSketch3D', sketch3d, references, beforeId);
  }

  removeFeature(id) {
    this.#call('docRemoveFeature', id);
  }

  moveFeature(id, index) {
    this.#call('docMoveFeature', id, index);
  }

  setSuppressed(id, suppressed) {
    this.#call('docSetSuppressed', id, suppressed);
  }

  /** Features at index >= position are rolled back; null removes the marker. */
  setRollback(position) {
    this.#call('docSetRollback', position);
  }

  beginTransaction(name) {
    this.#call('docBeginTransaction', name);
  }

  commitTransaction() {
    this.#call('docCommitTransaction');
  }

  /** Restores the state at beginTransaction (call rebuild() afterwards). */
  abortTransaction() {
    this.#call('docAbortTransaction');
  }

  undo() {
    return this.#call('docUndo');
  }

  redo() {
    return this.#call('docRedo');
  }

  /** { recomputed, reused, fromCache, failed, rulesOk, violations } */
  rebuild() {
    return this.#call('docRebuild');
  }

  /** Reference { name, kind, signature } to element `index` of `kind` in the target shape. */
  makeReference(target, kind, index) {
    return this.#call('docMakeReference', target, kind, index);
  }

  /**
   * Expands an edge selection: mode 'tangentChain' (edge indices → the same edges and the edges that
   * continue them smoothly) or 'faceEdges' (face indices → indices of all edges of those faces).
   * Returns edge indices of the target.
   */
  expandEdges(target, mode, indices) {
    return this.#call('docExpandEdges', target, mode, indices);
  }

  /** Element record { index, kind, name, origin, feature, aliases, signature }. */
  element(target, kind, index) {
    return this.#call('docElement', target, kind, index);
  }

  /** Mesh of the target shape (same layout as KernelShape.tessellate). */
  tessellate(target = 'final', params = {}) {
    return this.#call('docTessellate', target, params);
  }

  /** Surface bodies of the part: [{ name, area, faces, freeEdges, closed, visible }] (docs/modeling/SURFACES.md). */
  surfaceBodies() {
    return this.#call('docSurfaceBodies');
  }

  /**
   * Holes, fillets, chamfers and bosses recognised in the shape before node `beforeId` (default: the final
   * shape): [{ id, kind, faces: [names], diameter, depth, through, bottom, radius, length, distance1, distance2,
   * convex, editType }] (docs/modeling/DIRECT_EDIT.md).
   */
  recognizedElements(beforeId = '') {
    return this.#call('docRecognizedElements', beforeId);
  }

  /** Adds the editable node (EditHole, ChangeFilletRadius, ChangeChamfer, EditBoss) of a recognised element; returns its id. */
  convertRecognized(elementId) {
    return this.#call('docConvertRecognized', elementId);
  }

  /**
   * Adds an ImportBody node with the bytes of a STEP / IGES / BRep file (Uint8Array); the direct editing
   * operations work on it. Returns the id of the node.
   */
  importBody(bytes, format = 'step', id = undefined) {
    const spec = { type: 'ImportBody', options: { format, data: bytesToBase64(bytes) } };
    if (id) spec.id = id;
    return this.addFeature(spec);
  }

  /** Shows or hides a surface body (display only; one undo entry, kept in the file). */
  setSurfaceVisible(name, visible) {
    this.#call('docSetSurfaceVisible', name, visible);
  }

  /**
   * Pairs of parallel faces of thin walls for the mid surface: [{ first, second, thickness }], face indices in the
   * target. `threshold` is the largest wall thickness; `bodyFaces` (face indices) limit the search to their solids.
   */
  findMidPairs(target, threshold, bodyFaces = []) {
    return this.#call('docFindMidPairs', target, threshold, bodyFaces);
  }

  /**
   * Check before the mould split (docs/modeling/MOLDS.md): faces of the target whose draft angle for the pull
   * direction `pull` ([x, y, z]) is below `thresholdDeg` (vertical faces included) and the undercuts; face
   * indices of the target. `bothSides` (default true): a mould of two halves.
   */
  moldCheck(target, pull, thresholdDeg, bothSides = true) {
    return this.#call('docMoldCheck', target, pull, thresholdDeg, bothSides);
  }

  /** Indices of the elements of `kind` with the given names in the target (-1: no such element). */
  findElements(target, kind, names) {
    return this.#call('docFindElements', target, kind, names);
  }

  /** { counts, volume, centerOfMass, mass, area, boundingBox }; density in kg/m^3, mass in kg. */
  properties(target = 'final', density = null) {
    return this.#call('docProperties', target, density);
  }

  /**
   * File bytes of a target body: format 'step' | 'iges' | 'stl' | '3mf' | 'glb' | 'gltf' | 'obj' |
   * 'obj-zip' (docs/ui/DATA_EXCHANGE.md, docs/modeling/EXCHANGE_LEVEL2.md). The mesh formats with
   * colours carry the material colour of the part; options.pmi adds the dimensions and
   * tolerances of the saved measurements to a STEP AP242 file (target 'final').
   */
  exportFile(format, options = {}, target = 'final') {
    return this.#call('docExport', target, format, options);
  }

  /**
   * { triangles, vertices, area, volume } of the tessellation the mesh formats take with
   * options.linearDeflection / angularDeflectionDeg: what a precision costs, before export.
   */
  meshStats(options = {}, target = 'final') {
    return this.#call('docMeshStats', target, options);
  }

  /** Mass, centre of mass, inertia tensor and principal axes for a density in kg/m³. */
  massProperties(density, target = 'final') {
    return this.#call('docMassProperties', target, density);
  }

  /**
   * Measurement between elements of the target (kernel indices): spec { type: 'distance' | 'angle'
   * | 'length' | 'area' | 'radius', a: { kind, index }, b: { kind, index } } -> { type, unit, value,
   * points } (docs/kernel/ANALYSIS.md, section 4). Distances in mm, angles in degrees.
   */
  measure(spec, target = 'final') {
    return this.#call('docMeasure', target, spec);
  }

  /** Section of the target by the plane { origin, normal }: { area, polylines: Float32Array[] }. */
  section(plane, target = 'final', deflection = 0.05) {
    return this.#call('docSection', target, plane, deflection);
  }

  /**
   * Reference meshes (docs/modeling/PART_DOCUMENT.md, "Справочная сетка"): STL/3MF files embedded
   * in the document, outside the feature tree (no body, no mass). Each entry: { id, label,
   * fileName, format, bytes, unit, rotation, translation, visible, opacity, report, properties }.
   */
  meshes() {
    return this.#call('docMeshes');
  }

  /** Inserts a mesh file: { fileName, data: Uint8Array, unit?, rotation?, translation?, ... } -> id. */
  addMesh(spec) {
    return this.#call('docAddMesh', spec);
  }

  removeMesh(id) {
    return this.#call('docRemoveMesh', id);
  }

  /** Parts inserted into this one with a link (A6): [{ id, name, configuration, revision, error, warnings, bodies, usedBy, mirrored }]. */
  derivedSources() {
    return this.#call('docDerivedSources');
  }

  /** { name, json, configuration? } -> id "Source001"; json is docSave() of the source part. */
  addDerivedSource(spec) {
    return this.#call('docAddDerivedSource', spec);
  }

  /** Link update from a new version of the source part; true when the content changed (then rebuild()). */
  updateDerivedSource(id, json) {
    return this.#call('docUpdateDerivedSource', id, json);
  }

  setDerivedSourceConfiguration(id, configuration) {
    return this.#call('docSetDerivedSourceConfiguration', id, configuration);
  }

  removeDerivedSource(id) {
    return this.#call('docRemoveDerivedSource', id);
  }

  /** Text of the part saved by saveBodiesAsPart (the new document is disposed): a file for "bodies as a part". */
  saveBodiesAsPartText(bodyNames, name, options = {}) {
    const part = this.saveBodiesAsPart(bodyNames, name);
    try {
      return part.save(options);
    } finally {
      part.dispose();
    }
  }

  /** Saves bodies (all when the list is empty) as a new part linked to this one; returns the new document. */
  saveBodiesAsPart(bodyNames, name) {
    const handle = this.#call('docSaveBodiesAsPart', bodyNames, name);
    return new PartDocumentHandle(this.#module, handle);
  }

  /** { label?, unit?, rotation?, translation?, visible?, opacity? } as one undo step. */
  editMesh(id, edits) {
    return this.#call('docEditMesh', id, edits);
  }

  /** Placed mesh for display: { positions, indices } in part mm. */
  meshGeometry(id) {
    return this.#call('docMeshGeometry', id);
  }

  /** Section of the placed mesh by { origin, normal }: { area, length, polylines, closed }. */
  meshSection(id, plane) {
    return this.#call('docMeshSection', id, plane);
  }

  /** Section by a base plane ('XY' | 'XZ' | 'YZ') at `offset` mm as a sketch of construction lines -> sketch id. */
  meshSectionSketch(id, plane, offset) {
    return this.#call('docMeshSectionSketch', id, plane, offset);
  }

  /** Facets (Uint32Array of triangle indices of the placed mesh) of region `region` of a built mesh node: for the highlight. */
  meshRegionTriangles(nodeId, region) {
    return this.#call('docMeshRegionTriangles', nodeId, region);
  }

  /** Area (mm^2) of region `region` of the mesh node. */
  meshRegionArea(nodeId, region) {
    return this.#call('docMeshRegionArea', nodeId, region);
  }

  /**
   * Keeps the part of the placed mesh on the side the normal points away from, as a new reference mesh (STL, mm):
   * { origin, normal }, cap (closed mesh: the cut is closed by a planar face), optional new id -> id.
   */
  clipMesh(id, plane, cap = true, newId = '') {
    return this.#call('docClipMesh', id, plane, cap, newId);
  }

  /** Distance (mm) of a point [x, y, z] to the surface of the placed mesh. */
  meshPointDistance(id, point) {
    return this.#call('docMeshPointDistance', id, point);
  }

  /** Smallest distance (mm) between the surfaces of two placed meshes (vertex to triangle, both ways). */
  meshDistance(a, b) {
    return this.#call('docMeshDistance', a, b);
  }

  /**
   * Saved sections (docs/ui/KERNEL_VIEWPORT.md, "Сохранённые сечения и измерения"), kept in the
   * file: [{ id, name, plane: 'X'|'Y'|'Z'|'datum', datum, offset, flip, visible, dangling, reason,
   * origin, normal }]. A datum section follows the datum plane feature `datum`; it is dangling
   * (with the reason) when the plane is gone. Edits are undo steps (`undo()` / `redo()`).
   */
  sections() {
    return this.#call('docSections');
  }

  /** { name?, plane, datum?, offset?, flip?, visible? } -> id. */
  addSection(spec) {
    return this.#call('docAddSection', spec);
  }

  /** The same fields; those given replace the saved ones. */
  editSection(id, edits) {
    return this.#call('docEditSection', id, edits);
  }

  removeSection(id) {
    return this.#call('docRemoveSection', id);
  }

  /**
   * Saved measurements, found again by topological naming and recomputed at every call:
   * [{ id, label, type, unit, value, diameter, dangling, reason, points, a: { kind, name, index }, b }].
   * A dangling one (an element is gone) keeps its last value and the reason; index is null.
   */
  measurements() {
    return this.#call('docMeasurements');
  }

  /**
   * Mate references of the part (A1b): names on elements of the final shape that the assembly mates
   * by. [{ id, name, use, kind, dangling, reason, elementName, index }]; index is null when dangling.
   */
  mateReferences() {
    return this.#call('docMateReferences');
  }

  /** { name, kind: 'face'|'edge'|'vertex', index, use?: 'auto'|'axis'|'point' } → id; one undo step. */
  addMateReference(spec) {
    return this.#call('docAddMateReference', spec);
  }

  /** { name?, use? }: the fields given replace the saved ones; one undo step. */
  editMateReference(id, edits) {
    return this.#call('docEditMateReference', id, edits);
  }

  removeMateReference(id) {
    return this.#call('docRemoveMateReference', id);
  }

  /** { type, a: { kind, index }, b?, label? } with element indices of the final shape -> id. */
  addMeasurement(spec) {
    return this.#call('docAddMeasurement', spec);
  }

  removeMeasurement(id) {
    return this.#call('docRemoveMeasurement', id);
  }

  setMeasurementLabel(id, label) {
    return this.#call('docSetMeasurementLabel', id, label);
  }

  /**
   * Geometry analysis (docs/modeling/ANALYSIS_LEVEL2.md). Saved analyses with their elements found again:
   * [{ id, name, kind, numbers, texts, elements: [{ kind, name, index }], dangling, reason }].
   */
  analyses() {
    return this.#call('docAnalyses');
  }

  /** { kind, name?, numbers?, texts?, elements?: [{ kind, index }] } (indices of the target shape) -> id. */
  addAnalysis(spec) {
    return this.#call('docAddAnalysis', spec);
  }

  editAnalysis(id, edits) {
    return this.#call('docEditAnalysis', id, edits);
  }

  removeAnalysis(id) {
    return this.#call('docRemoveAnalysis', id);
  }

  /**
   * Runs an analysis (a spec as of addAnalysis, or the id of a saved one) without changing the model: the
   * result is arrays over the vertices of its own mesh (draft, thickness, curvature, compare, undercut), a
   * comb of curvature or a list of findings (check). options.referenceBrep: text BRep that replaces the
   * reference of a comparison. A zebra has no result of the kernel: the viewer draws it.
   */
  runAnalysis(spec, options) {
    return this.#call('docRunAnalysis', spec, options);
  }

  /**
   * Solves sketch data in the context of sketch node `featureId` (variables, placement, projected
   * edges) without changing the document (docs/ui/SKETCH_EDITOR.md): solved points and curves,
   * intersections, dof, definition, conflicting/redundant constraints, profile regions and the
   * data moved to the solution. options.drag = { point, x, y } pulls a free point.
   */
  solveSketch(featureId, sketch, options = {}) {
    return this.#call('docSketchSolve', featureId, sketch, options);
  }

  /**
   * Applies a sketch editing tool (trim, extend, offset, mirror, linear-pattern,
   * circular-pattern, fillet, chamfer, polygon, move, copy, rotate, scale, split, stretch, merge-points, repair-sketch, auto-constrain, auto-dimension, make-block,
   * insert-block, explode-block) to sketch data; returns { sketch, created, modified,
   * removed, points, constraints } (and dof, definition, kinds for the automatic tools). The document is not changed.
   */
  editSketch(featureId, sketch, tool) {
    return this.#call('docSketchEdit', featureId, sketch, tool);
  }

  /**
   * Adds curves derived from the model to sketch data (docs/modeling/SKETCH.md, "Эскиз уровня
   * 2"): spec = { mode: 'silhouette' | 'section' | 'offset', faces: [face index of the body the
   * sketch is drawn on], distance (offset), construction }. The faces become references of the
   * node's 'derived' slot (changed at once); the curves appear at the next rebuild of the node.
   * Returns { sketch, created, references }.
   */
  deriveSketch(featureId, sketch, spec) {
    return this.#call('docSketchDerive', featureId, sketch, spec);
  }

  /**
   * Projects edges and faces (their edges) of the body the sketch is drawn on (target
   * before:<featureId>) onto the sketch plane: elements [{ kind: 'edge' | 'face', index }]. The
   * edges become references of the node's 'projected' slot (changed at once) and curves of the
   * returned sketch data pinned at the projection; they follow the model at every rebuild.
   * Returns { sketch, created, skipped, references }. options.construction marks the curves as
   * construction geometry.
   */
  projectToSketch(featureId, sketch, elements, options = {}) {
    return this.#call('docSketchProject', featureId, sketch, elements, options);
  }
}

/** The part's material saved next to the v3 document, or null (absent or malformed). */
function savedMaterial(json) {
  try {
    const m = JSON.parse(json).material;
    if (m && typeof m.id === 'string' && Number.isFinite(m.density) && m.density > 0) return { id: m.id, density: m.density };
  } catch {
    // The kernel has already accepted the text as a document; a missing field is no error.
  }
  return null;
}

export class ModelingKernel {
  #module;

  constructor(module) {
    this.#module = module;
  }

  /** { occtVersion, liveDocuments, formatVersion, threads } */
  info() {
    return this.#module.modelingInfo();
  }

  /**
   * Registers a TrueType font (Uint8Array) for the texts of sketches: the module has no file system, the page
   * fetches the font once (docs/modeling/TEXT_WRAP.md). The first font is the default. -> { name, fonts }
   */
  registerTextFont(fontBytes, source = 'font.ttf') {
    if (!(fontBytes instanceof Uint8Array)) throw new KernelError('InvalidInput', 'registerTextFont() expects a Uint8Array');
    return unwrap(this.#module.registerTextFont(fontBytes, source));
  }

  /** Feature types with their parameters, reference slots, options and link slots. */
  catalog() {
    return unwrap(this.#module.featureCatalog());
  }

  /**
   * CSV text to a feature table {columns, rows} (docs/modeling/PATTERNS_LEVEL2.md). `columns`: the
   * fixed columns of the pattern table, or null when the header of the file names them.
   */
  tableFromCsv(text, columns = null, maxRows = null) {
    return unwrap(this.#module.tableFromCsv(text, columns, maxRows));
  }

  /**
   * Standards base of the hole wizard (docs/modeling/HOLES.md): tables with their sources and status,
   * clearance diameters, counterbores, countersinks, pin diameters and thread sizes of every standard.
   */
  holeStandards() {
    return unwrap(this.#module.holeStandards());
  }

  /** Library of frame profiles (docs/modeling/FRAMES.md): { standards: [{ id, title, source, kind, verified, sizes }], anchors }. */
  frameProfiles() {
    return unwrap(this.#module.frameProfiles());
  }

  /** Sketch data from profile templates (rectangle, circle, polygon, polyline, point). */
  sketchTemplate(spec) {
    return unwrap(this.#module.sketchTemplate(spec));
  }

  /**
   * DXF file (Uint8Array or string) as sketch data (docs/ui/SKETCH_EDITOR.md, "Импорт DXF"):
   * lines, arcs, circles and polylines with bulges of the chosen layers, in millimetres by
   * $INSUNITS (or options.units), end points within options.tolerance (mm, default 0.001) merged.
   * options: { layers?, units?, defaultUnits?, tolerance?, fixed?, paperSpace?, into? } - into: sketch data the
   * imported geometry is appended to. Returns the sketch, the layers, counts and diagnostics.
   */
  dxfSketch(bytes, options = {}) {
    return unwrap(this.#module.dxfSketch(bytes, options));
  }

  /**
   * Project variables (docs/modeling/EXPRESSIONS.md): sets shared by several parts, kept in the
   * module. publish(set) validates the set {name, variables: [{name, expression, comment}]},
   * raises its revision when the content changed and updates and rebuilds the parts connected to
   * it; returns { revision, updated: [handle], failed: [{ handle, message }] }.
   */
  publishProjectVariables(set) {
    return unwrap(this.#module.projectVariablesPublish(set));
  }

  /** A published set with the values of its variables, or null. */
  projectVariables(name) {
    return unwrap(this.#module.projectVariablesGet(name));
  }

  projectVariableSets() {
    return unwrap(this.#module.projectVariablesNames());
  }

  removeProjectVariables(name) {
    unwrap(this.#module.projectVariablesRemove(name));
  }

  /** Text of a set as a file ("bendcore-variables"). */
  projectVariablesToFile(set) {
    return unwrap(this.#module.projectVariablesToFile(set));
  }

  /** Reads a variables file: the set with the values of its variables (not published). */
  projectVariablesFromFile(text) {
    return unwrap(this.#module.projectVariablesFromFile(text));
  }

  createDocument() {
    return new PartDocumentHandle(this.#module, unwrap(this.#module.docCreate()));
  }

  /** Built-in material library: [{ id, name, category, density (kg/m3), color, source, verified, ... }]. */
  materials() {
    return unwrap(this.#module.materialLibrary());
  }

  /** Materials of the user or project level ('bendcore-materials' text; '' clears the level). */
  loadMaterials(level, text) {
    return unwrap(this.#module.loadMaterials(level, text));
  }

  /**
   * Loads (and migrates) a document file; returns { document, report, material } where material is
   * the { id, density } saved with save({ material }) or null.
   */
  loadDocument(json) {
    if (typeof json !== 'string') throw new KernelError('InvalidInput', 'loadDocument expects a JSON string');
    const loaded = unwrap(this.#module.docLoad(json));
    return { document: new PartDocumentHandle(this.#module, loaded.handle), report: loaded.report, material: savedMaterial(json) };
  }
}

/** Instantiates the Emscripten module (factory = default export of bendcore_modeling.mjs). */
export async function loadModeling(factory, moduleOptions = {}) {
  const module = await factory(moduleOptions);
  return new ModelingKernel(module);
}
