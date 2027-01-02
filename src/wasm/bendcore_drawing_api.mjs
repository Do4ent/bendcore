// JS API of the bendcore_drawing_wasm module: the drawing document in the browser and in node
// (docs/ui/DRAWING_UI.md).
//
//   import createBendcoreDrawing from './bendcore_drawing.mjs';
//   import { loadDrawingKernel } from './bendcore_drawing_api.mjs';
//   const kernel = await loadDrawingKernel(createBendcoreDrawing);
//   kernel.setFont(fontBytes, 'DejaVuSans.ttf');        // Uint8Array of a TrueType font
//   const drawing = kernel.createFromPart(partJson, { properties: { designation: 'РД.10.001' } });
//   try {
//     drawing.addView('S1', { kind: 'base', standard: 'front' });
//     drawing.addView('S1', { kind: 'projected', standard: 'top' });
//     const picture = drawing.sheetPicture('S1');       // SVG text + view edges for picking
//     const pdf = drawing.exportPdf();                   // Uint8Array, starts with %PDF
//   } finally { drawing.dispose(); }
//
// The module exchanges JSON text; this wrapper parses it. Every failure is thrown as
// KernelError { code, detail } (bendcore_kernel_api.mjs): code is the kernel ErrorCode
// (InvalidInput, InvalidShape, OperationFailed, ParseError, IoError, Unsupported, Fault) or "Disposed"
// for a call on a disposed drawing.

import { KernelError } from './bendcore_kernel_api.mjs';

export { KernelError };

function parse(text) {
  const result = JSON.parse(text);
  if (!result.ok) throw new KernelError(result.code, result.message);
  return result.value;
}

function bytes(result) {
  if (!result.ok) throw new KernelError(result.code, result.message);
  return result.value;
}

const text = (value) => (value === undefined ? '' : JSON.stringify(value));

export class DrawingHandle {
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

  #check(name) {
    if (this.#handle === 0) throw new KernelError('Disposed', `${name}() called on a disposed drawing`);
  }

  #call(name, ...args) {
    this.#check(name);
    return parse(this.#module[name](this.#handle, ...args));
  }

  /** Releases the drawing, its model and caches. Idempotent. */
  dispose() {
    if (this.#handle === 0) return;
    const handle = this.#handle;
    this.#handle = 0;
    parse(this.#module.dispose(handle));
  }

  /** Model link, sheets with their views, annotations and computed values. */
  describe() {
    return this.#call('describe');
  }

  /** Drawing document JSON ("bendcore-drawing", version 2). */
  save() {
    return this.#call('save');
  }

  /** JSON of the model document the drawing is made from (with the current variable values). */
  saveModel() {
    return this.#call('modelSave');
  }

  /** Part variables (a part model only). */
  variables() {
    return this.#call('modelVariables');
  }

  /** Sets a part variable and rebuilds the part; returns what an update would change. */
  setVariable(name, expression) {
    return this.#call('modelSetVariable', name, String(expression));
  }

  /**
   * Elements of the model the drawing can dimension (W2-5, docs/drawing/ANNOTATIONS.md, "Элементы модели"): dimensions of the
   * sketches, parameters of the operations and variables of the part as the drawing shows it, and the operations of the tree.
   */
  modelItems() {
    return this.#call('modelItems');
  }

  /**
   * Puts model items on the views of a sheet: options {views?, items?, offset?, arrange?}; each item goes to the first view
   * that shows it at its true size. Returns {transferred, skipped (with the reason), warnings, dangling}.
   */
  transferModelItems(sheet, options = {}) {
    return this.#call('transferModelItems', sheet, text(options));
  }

  /** Changes the value of a model item in the part and updates the drawing (one history step). */
  setModelItemValue(item, value) {
    return this.#call('setModelItemValue', item, String(value));
  }

  /**
   * Basic automatic dimensioning of a view: options {overall?, holes?, holeNotes?, positions?: 'none' | 'ordinate' | 'table',
   * offset?, arrange?}. Returns {dimensions, items, skipped}.
   */
  autoDimension(sheet, view, options = {}) {
    return this.#call('autoDimension', sheet, view, text(options));
  }

  /** Operations with no dimension on the sheet and dimensions that stand behind no element of the model. */
  completenessReport(sheet) {
    return this.#call('completenessReport', sheet);
  }

  /** Operations that need no dimension on the sheet (feature ids). */
  setCompletenessIgnored(sheet, features) {
    return this.#call('setCompletenessIgnored', sheet, text(features));
  }

  /** Configuration table of the part (columns, rows with cells, active): the source of a group drawing. */
  configurations() {
    return this.#call('modelConfigurations');
  }

  /** Sets one cell of the part's configuration table and rebuilds the part; returns what an update would change. */
  setConfigurationCell(row, column, value) {
    return this.#call('modelSetConfigurationCell', row, column, String(value));
  }

  /** Part properties for the title block: designation, name, material, density (kg/m³). */
  setModelProperties(properties) {
    return this.#call('setModelProperties', text(properties));
  }

  /** Whether the model changed since the last update; views and dimensions to recompute. */
  checkModel() {
    return this.#call('checkModel');
  }

  /**
   * Draws an assembly exploded: {view: index | null, progress?} (null: assembled; no progress: the full course).
   * The views get the explode lines, thin dash-dot (GOST 2.303), when the view has them on. Returns the update report.
   */
  setAssemblyExplode(options) {
    return this.#call('setAssemblyExplode', text(options));
  }

  /** Updates the drawing from the current model: report of changed and dangling dimensions. */
  updateFromModel() {
    return this.#call('updateFromModel');
  }

  addSheet(options = {}) {
    return this.#call('addSheet', text(options)).id;
  }

  removeSheet(sheet) {
    return this.#call('removeSheet', sheet);
  }

  /**
   * Document settings: textFont 'gost2304' (single-stroke GOST 2.304 type B, default) or 'truetype'
   * (the font given to setFont); dissolvedAssemblies - component keys (designation or name) of
   * sub-assemblies whose parts are listed and numbered instead of them (GOST 2.106);
   * group {enabled, mass, material, headers} - group drawing of a part (GOST 2.113);
   * groupSpecification {enabled, layout, columnHeaders} - group specification of an assembly.
   */
  setSettings(changes) {
    return this.#call('setSettings', text(changes));
  }

  /** Format, orientation, scale, title fields, technical requirements, roughness remainder, parts list. */
  setSheet(sheet, changes) {
    return this.#call('setSheet', sheet, text(changes));
  }

  /** Adds a view; returns its id. */
  addView(sheet, spec) {
    return this.#call('addView', sheet, text(spec)).id;
  }

  /** Removes the view with the views and annotations that depend on it; returns removed ids. */
  removeView(sheet, view) {
    return this.#call('removeView', sheet, view).removed;
  }

  /** Puts the centre of the view at (x, y) sheet mm; a view in projection relation moves its group. */
  moveView(sheet, view, x, y) {
    return this.#call('moveView', sheet, view, x, y);
  }

  setView(sheet, view, changes) {
    return this.#call('setView', sheet, view, text(changes));
  }

  /** Dimension from one or two picked view edges (indices of sheetPicture().views[].edges). */
  addDimension(sheet, view, picks, options = {}) {
    return this.#call('addDimension', sheet, view, text(picks), text(options)).id;
  }

  /** Reference dimension (GOST 2.307 «*», ISO 129-1 parentheses) from a saved model measurement. */
  addReferenceDimension(sheet, view, measurement, options = {}) {
    return this.#call('addReferenceDimension', sheet, view, measurement, text(options)).id;
  }

  setDimension(sheet, id, changes) {
    return this.#call('setDimension', sheet, id, text(changes));
  }

  /** Roughness sign on a picked straight edge. */
  addRoughness(sheet, view, pick, spec = {}) {
    return this.#call('addSymbol', sheet, view, 'roughness', text(pick), text(spec)).id;
  }

  /** Form or location tolerance frame on a picked straight edge. */
  addTolerance(sheet, view, pick, spec) {
    return this.#call('addSymbol', sheet, view, 'tolerance', text(pick), text(spec)).id;
  }

  /** Datum symbol on a picked straight edge. */
  addDatum(sheet, view, pick, letter, spec = {}) {
    return this.#call('addSymbol', sheet, view, 'datum', text(pick), text({ ...spec, letter })).id;
  }

  /**
   * Manual position (ГОСТ 2.109) with a leader to a picked model edge of an assembly view; the
   * number is the specification position of the edge's part. spec: { id?, at?: [x, y] } — the
   * shelf point on the sheet (default 12 mm right and 8 mm above the leader point).
   */
  addBalloon(sheet, view, pick, spec = {}) {
    return this.#call('addBalloon', sheet, view, text(pick), text(spec)).id;
  }

  /**
   * Arranges the positions (ГОСТ 2.109) of a sheet, or of one view: manual positions join the
   * automatic ones on one line of shelves, leaders not crossing, numbers in order. Returns
   * { arranged: manual positions, views: [{ view, line, ordered, crossings }] }.
   */
  arrangeBalloons(sheet, view = '') {
    return this.#call('arrangeBalloons', sheet, view);
  }

  /** Moves the shelf of a manual position: { at: [x, y] | null }; a moved shelf is no longer arranged. */
  setBalloon(sheet, id, changes) {
    return this.#call('setBalloon', sheet, id, text(changes));
  }

  /**
   * Moves the shelf of an automatic position (part definition on view, from describe().balloons):
   * { at: [x, y] } — the shelf leaves the line of shelves and stays there; { at: null } — back
   * on the line. arrangeBalloons puts all moved shelves of the sheet back.
   */
  setAutoBalloon(sheet, view, definition, changes) {
    return this.#call('setAutoBalloon', sheet, view, definition, text(changes));
  }

  removeAnnotation(sheet, id) {
    return this.#call('removeAnnotation', sheet, id);
  }

  /**
   * Local section (ГОСТ 2.305) on a base or projected view: spec { points: [[x, y], ...] sheet mm,
   * spline?: boolean, depth: mm from the nearest point of the model }. Returns { view, index }.
   */
  addLocalSection(sheet, view, spec) {
    return this.#call('addLocalSection', sheet, view, text(spec));
  }

  removeLocalSection(sheet, view, index) {
    return this.#call('removeLocalSection', sheet, view, index);
  }

  /**
   * DXF underlay of a sheet (docs/drawing/DXF_IMPORT.md): bytes - Uint8Array of the DXF file;
   * options {id, source, unitMm, layers, tolerance, position: [x, y], scale}.
   */
  addUnderlay(sheet, bytes, options = {}) {
    if (!(bytes instanceof Uint8Array)) throw new KernelError('InvalidInput', 'addUnderlay() expects a Uint8Array');
    return this.#call('addUnderlay', sheet, bytes, text(options));
  }

  /** Moves or rescales an underlay: {position: [x, y], scale, source}. */
  setUnderlay(sheet, id, changes) {
    return this.#call('setUnderlay', sheet, id, text(changes));
  }

  removeUnderlay(sheet, id) {
    return this.#call('removeUnderlay', sheet, id);
  }

  /** Drags the dimension text to the sheet point (x, y): new offset / text shift / leader angle. */
  moveDimension(sheet, id, x, y) {
    return this.#call('moveDimension', sheet, id, x, y);
  }

  /**
   * Arranges the dimensions of a view (ГОСТ 2.307: 10 mm from the contour, 7 mm between parallel
   * dimension lines, texts not overlapping each other and the view lines).
   */
  arrangeDimensions(sheet, view) {
    return this.#call('arrangeDimensions', sheet, view);
  }

  /**
   * Chain or baseline dimensions (ГОСТ 2.307) from picked edges of one view; options
   * { mode: 'chain' | 'baseline', direction?, offset?, spacing? }. Returns the new ids.
   */
  addDimensionGroup(sheet, view, picks, options = {}) {
    return this.#call('addDimensionGroup', sheet, view, text(picks), text(options)).ids;
  }

  /**
   * Thread dimension (ГОСТ 2.311) of the thread nearest to spec.at ([x, y] sheet mm) on the view;
   * spec { at, toleranceField?, offset?, leaderAngle?, textShift?, id? }. Returns { id, thread }.
   */
  addThreadNote(sheet, view, spec) {
    return this.#call('addThreadNote', sheet, view, text(spec));
  }

  setThreadNote(sheet, id, changes) {
    return this.#call('setThreadNote', sheet, id, text(changes));
  }

  /**
   * A free table of a sheet: arbitrary cells (or CSV text), merged areas, column widths, transfer to columns and
   * following sheets. Returns { id }. removeAnnotation(sheet, id) removes it.
   */
  addFreeTable(sheet, spec) {
    return this.#call('addFreeTable', sheet, text(spec));
  }

  setFreeTable(sheet, id, changes) {
    return this.#call('setFreeTable', sheet, id, text(changes));
  }

  setFreeTableCell(sheet, id, row, col, value) {
    return this.#call('setFreeTableCell', sheet, id, row, col, value);
  }

  mergeFreeTableCells(sheet, id, area) {
    return this.#call('mergeFreeTableCells', sheet, id, text(area));
  }

  unmergeFreeTableCells(sheet, id, row, col) {
    return this.#call('unmergeFreeTableCells', sheet, id, row, col);
  }

  insertFreeTableRows(sheet, id, at, count = 1) {
    return this.#call('insertFreeTableRows', sheet, id, at, count);
  }

  insertFreeTableColumns(sheet, id, at, count = 1) {
    return this.#call('insertFreeTableColumns', sheet, id, at, count);
  }

  removeFreeTableRows(sheet, id, at, count = 1) {
    return this.#call('removeFreeTableRows', sheet, id, at, count);
  }

  removeFreeTableColumns(sheet, id, at, count = 1) {
    return this.#call('removeFreeTableColumns', sheet, id, at, count);
  }

  setBendTable(sheet, view) {
    return this.#call('setBendTable', sheet, view ?? '');
  }

  addHoleTable(sheet, view, spec = {}) {
    return this.#call('addHoleTable', sheet, view, text(spec));
  }

  /**
   * Coordinate table (ISO 129-1): picks are view edges, the first is the origin, the others are the
   * numbered points; options { id?, caption?, decimals? }. Returns { id }.
   */
  addCoordinateTable(sheet, view, picks, options = {}) {
    return this.#call('addCoordinateTable', sheet, view, text(picks), text(options));
  }

  /** Simplified notes of identical holes (ГОСТ 2.318): spec { id?, faceEdge?, decimals?, threadTolerance? }. Returns { id }. */
  addHoleNotes(sheet, view, spec = {}) {
    return this.#call('addHoleNotes', sheet, view, text(spec));
  }

  /**
   * Manual centre line of a view (format v8). spec { id?, kind: 'mark' | 'axisEdges' | 'axisPoints' | 'pitchCircle' | 'free',
   * picks: view edge indices, points: [[x, y], [x, y]] (free, sheet mm), radius?, layer? }. Returns { id }.
   */
  addCenterItem(sheet, view, spec) {
    return this.#call('addCenterItem', sheet, view, text(spec));
  }

  /** Changes a manual centre line: { radius: number | null, layer, points | point: { index, at } (free axis, sheet mm) }. */
  setCenterItem(sheet, id, changes) {
    return this.#call('setCenterItem', sheet, id, text(changes));
  }

  /** Hides the automatic centre mark or axis nearest to the sheet point { at: [x, y] }; returns { hidden: 'mark' | 'axis' }. */
  hideCenter(sheet, view, spec) {
    return this.#call('hideCenter', sheet, view, text(spec));
  }

  /** Brings back the hidden automatic centre lines of a view (no view: of the whole sheet); returns { restored }. */
  showCenters(sheet, view = '') {
    return this.#call('showCenters', sheet, view);
  }

  /**
   * Hatching of a closed area of a view (format v8): spec { id?, at: [x, y] (a sheet point inside the area) | loop: [[x, y], ...]
   * (a free contour, sheet mm), angle?, spacing?, material?, layer? }. Returns { id }.
   */
  addAreaHatch(sheet, view, spec) {
    return this.#call('addAreaHatch', sheet, view, text(spec));
  }

  /** Changes a hatching: { angle, spacing: number | null, material: name | null, layer, point: { index, at } (free contour) }. */
  setAreaHatch(sheet, id, changes) {
    return this.#call('setAreaHatch', sheet, id, text(changes));
  }

  /**
   * Free geometry of the sheet (format v10): spec { id?, kind: 'line' | 'circle' | 'arc' | 'polyline', view?, points: PointSpec[], closed?,
   * lineType?, layer? }. A point is { at: [x, y] } (sheet mm; with a view the shape keeps it in the plane of the view) or { edge, end:
   * 'start' | 'end' | 'center', offset?: [dx, dy] } (a picture edge index; bound to the model, offset in mm of the model; needs a view).
   * circle: the centre and a point of the circle; arc: the centre, the start and a point on the ray of the end (counter-clockwise);
   * polyline: two points or more (three when closed). Returns { id }.
   */
  addSheetShape(sheet, spec) {
    return this.#call('addSheetShape', sheet, text(spec));
  }

  /** Changes a shape: { lineType?, layer?, closed?, point?: { index, at: [x, y] } } (only a free point moves; sheet mm). */
  setSheetShape(sheet, id, changes) {
    return this.#call('setSheetShape', sheet, id, text(changes));
  }

  /**
   * Manual hatching of the figure of a section (format v9): spec { id?, target?: 'view' | 'seed' | 'part', at?: [x, y] (seed: a sheet
   * point inside a figure), part?, angle?, spacing?, shift?, material?, hatched?, layer? }. Returns { id }.
   */
  addSectionHatch(sheet, view, spec) {
    return this.#call('addSectionHatch', sheet, view, text(spec));
  }

  /** Side faces of thin walls left unhatched in a longitudinal section (format v9): faces - model face indices; [] clears. */
  setRibFaces(sheet, view, faces) {
    return this.#call('setRibFaces', sheet, view, text({ faces }));
  }

  /** Changes a section hatching: { angle, spacing, shift, material, hatched, layer } (null - automatic). Removal: removeAnnotation. */
  setSectionHatch(sheet, id, changes) {
    return this.#call('setSectionHatch', sheet, id, text(changes));
  }

  setHoleTable(sheet, id, changes) {
    return this.#call('setHoleTable', sheet, id, text(changes));
  }

  /** Undoes the last drawing edit; returns { label, history, warnings, dangling }. */
  undo() {
    return this.#call('undo');
  }

  redo() {
    return this.#call('redo');
  }

  /** Sheet as SVG text (1 unit = 1 mm, y down) and the view edges in sheet mm (y up) for picking. */
  sheetPicture(sheet) {
    return this.#call('sheetPicture', sheet);
  }

  /** Specification (GOST 2.106) of an assembly drawing. */
  specification() {
    return this.#call('specification');
  }

  /** PDF of all sheets (and the specification sheets of an assembly). */
  exportPdf(options = {}) {
    this.#check('exportPdf');
    return bytes(this.#module.exportPdf(this.#handle, text(options)));
  }

  /** One sheet as 'pdf', 'dxf' or 'svg' bytes. */
  exportSheet(sheet, format) {
    this.#check('exportSheet');
    return bytes(this.#module.exportSheet(this.#handle, sheet, format));
  }
}

export class DrawingKernel {
  #module;

  constructor(module) {
    this.#module = module;
  }

  info() {
    return parse(this.#module.drawingInfo());
  }

  /** Built-in material library: [{ id, name, category, density (kg/m3), color, source, verified }]. */
  materials() {
    return parse(this.#module.drawMaterialLibrary());
  }

  /** Materials of the user or project level ('bendcore-materials' text; '' clears the level). */
  loadMaterials(level, text) {
    return parse(this.#module.drawLoadMaterials(level, text));
  }

  /** TrueType font for all text (metrics, PDF embedding); bytes of the .ttf file. */
  setFont(fontBytes, source = 'font.ttf') {
    if (!(fontBytes instanceof Uint8Array)) throw new KernelError('InvalidInput', 'setFont() expects a Uint8Array');
    return parse(this.#module.setFont(fontBytes, source));
  }

  #create(kind, modelJson, options) {
    return new DrawingHandle(this.#module, parse(this.#module.createDrawing(kind, modelJson, text(options))).handle);
  }

  /** New drawing (one empty sheet) of a part document JSON. */
  createFromPart(partJson, options = {}) {
    return this.#create('part', partJson, options);
  }

  /** New drawing of an assembly document JSON with embedded part geometry. */
  createFromAssembly(assemblyJson, options = {}) {
    return this.#create('assembly', assemblyJson, options);
  }

  /** Opens a saved drawing with the JSON of its model; returns the drawing and the update report. */
  load(drawingJson, modelJson) {
    const value = parse(this.#module.loadDrawing(drawingJson, modelJson));
    return { drawing: new DrawingHandle(this.#module, value.handle), report: value.report };
  }
}

export async function loadDrawingKernel(factory, moduleOptions = {}) {
  const module = await factory(moduleOptions);
  return new DrawingKernel(module);
}
