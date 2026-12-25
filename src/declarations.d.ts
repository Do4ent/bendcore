// CSS Modules
declare module '*.module.css' {
  const classes: { [key: string]: string };
  export default classes;
}

declare module '*.css' {
  const classes: { [key: string]: string };
  export default classes;
}

// Minimal Three.js type declarations (for builds without @types/three)
declare module 'three' {
  export class Vector3 {
    setFromMatrixPosition(m: Matrix4): this;
    x: number;
    y: number;
    z: number;
    constructor(x?: number, y?: number, z?: number);
    set(x: number, y: number, z: number): this;
    clone(): Vector3;
    copy(v: Vector3): this;
    add(v: Vector3): this;
    sub(v: Vector3): this;
    multiplyScalar(s: number): this;
    normalize(): this;
    length(): number;
    dot(v: Vector3): number;
    cross(v: Vector3): this;
    crossVectors(a: Vector3, b: Vector3): this;
    applyMatrix4(m: Matrix4): this;
    distanceTo(v: Vector3): number;
    divideScalar(s: number): this;
    project(camera: Camera): this;
    unproject(camera: Camera): this;
    addScaledVector(v: Vector3, s: number): this;
    negate(): this;
    lerp(v: Vector3, alpha: number): this;
    setFromMatrixColumn(matrix: Matrix4, index: number): this;
    applyQuaternion(q: Quaternion): this;
    angleTo(v: Vector3): number;
    fromArray(array: ArrayLike<number>, offset?: number): this;
  }

  export class InstancedMesh extends Mesh {
    constructor(geometry: BufferGeometry, material: Material, count: number);
    count: number;
    instanceMatrix: BufferAttribute;
    instanceColor: BufferAttribute | null;
    boundingSphere: Sphere | null;
    setMatrixAt(index: number, matrix: Matrix4): void;
    setColorAt(index: number, color: Color): void;
    frustumCulled: boolean;
    dispose(): void;
  }

  export class Frustum {
    setFromProjectionMatrix(m: Matrix4): this;
    intersectsSphere(sphere: Sphere): boolean;
  }

  export class Matrix4 {
    elements: number[];
    constructor();
    multiplyMatrices(a: Matrix4, b: Matrix4): this;
    makeScale(x: number, y: number, z: number): this;
    identity(): this;
    multiply(m: Matrix4): this;
    makeBasis(x: Vector3, y: Vector3, z: Vector3): this;
    setPosition(v: Vector3): this;
    copy(m: Matrix4): this;
    invert(): this;
    fromArray(array: ArrayLike<number>, offset?: number): this;
    makeTranslation(x: number, y: number, z: number): this;
    toArray(): number[];
    toArray<T extends { [index: number]: number }>(array: T, offset?: number): T;
  }

  export class BufferGeometry {
    constructor();
    attributes: Record<string, BufferAttribute>;
    boundingBox: Box3 | null;
    setAttribute(name: string, attribute: BufferAttribute): this;
    getAttribute(name: string): BufferAttribute;
    getIndex(): BufferAttribute | null;
    setIndex(index: number[] | BufferAttribute): this;
    index: BufferAttribute | null;
    groups: Array<{ start: number; count: number; materialIndex?: number }>;
    boundingSphere: Sphere | null;
    addGroup(start: number, count: number, materialIndex?: number): void;
    clearGroups(): void;
    computeBoundingSphere(): void;
    setFromPoints(points: Vector3[]): this;
    computeBoundingBox(): void;
    computeVertexNormals(): void;
    clone(): BufferGeometry;
    dispose(): void;
  }

  export class BufferAttribute {
    needsUpdate: boolean;
    array: ArrayLike<number>;
    itemSize: number;
    count: number;
    constructor(array: ArrayLike<number>, itemSize: number);
    getX(index: number): number;
    getY(index: number): number;
    getZ(index: number): number;
    setUsage(usage: number): this;
  }

  /** Attribute read once per instance of an instanced geometry (itemSize 16: a mat4). */
  export class InstancedBufferAttribute extends BufferAttribute {
    constructor(array: ArrayLike<number>, itemSize: number);
  }

  /** Geometry drawn `instanceCount` times with its instanced attributes. */
  export class InstancedBufferGeometry extends BufferGeometry {
    instanceCount: number;
  }

  export const DynamicDrawUsage: number;

  /** The shader of a material while it is compiled (Material.onBeforeCompile). */
  export interface ShaderSource {
    vertexShader: string;
    fragmentShader: string;
    uniforms: Record<string, { value: unknown }>;
  }

  export const ShaderLib: Record<string, { vertexShader: string; fragmentShader: string }>;

  export class Float32BufferAttribute extends BufferAttribute {
    constructor(array: ArrayLike<number> | number, itemSize: number);
  }

  export class Material {
    userData: Record<string, any>;
    transparent: boolean;
    opacity: number;
    depthWrite: boolean;
    needsUpdate: boolean;
    /** Changes the shader source before the program is built. */
    onBeforeCompile: (shader: ShaderSource, renderer: unknown) => void;
    /** Key that tells programs of materials with different onBeforeCompile apart. */
    customProgramCacheKey: () => string;
    dispose(): void;
  }

  export interface MaterialParameters {
    color?: number | string;
    side?: number;
    transparent?: boolean;
    opacity?: number;
    polygonOffset?: boolean;
    polygonOffsetFactor?: number;
    polygonOffsetUnits?: number;
    depthTest?: boolean;
  }

  export class Sphere {
    center: Vector3;
    radius: number;
    constructor(center?: Vector3, radius?: number);
    set(center: Vector3, radius: number): this;
  }

  export interface Intersection {
    instanceId?: number;
    distance: number;
    point: Vector3;
    object: Object3D;
    faceIndex?: number;
  }

  export class LineBasicMaterial extends Material {
    constructor(params?: { color?: number | string; linewidth?: number; depthTest?: boolean });
  }

  export class LineDashedMaterial extends Material {
    constructor(params?: { color?: number | string; dashSize?: number; gapSize?: number; depthTest?: boolean });
  }

  export class MeshPhongMaterial extends Material {
    color: Color;
    emissive: Color;
    shininess: number;
    constructor(params?: MaterialParameters & { emissive?: number | string; shininess?: number; depthWrite?: boolean; vertexColors?: boolean });
  }

  export class ShaderMaterial extends Material {
    constructor(params?: MaterialParameters & {
      vertexShader?: string;
      fragmentShader?: string;
      uniforms?: Record<string, { value: unknown }>;
    });
  }

  export class MeshBasicMaterial extends Material {
    constructor(params?: MaterialParameters & { map?: Texture; depthWrite?: boolean });
  }

  export class Texture {
    needsUpdate: boolean;
    dispose(): void;
  }

  export class CanvasTexture extends Texture {
    constructor(canvas: HTMLCanvasElement);
  }

  export class Object3D {
    getObjectByName(name: string): Object3D | undefined;
    name: string;
    renderOrder: number;
    visible: boolean;
    position: Vector3;
    rotation: { x: number; y: number; z: number };
    up: Vector3;
    scale: Vector3;
    children: Object3D[];
    matrix: Matrix4;
    matrixAutoUpdate: boolean;
    userData: Record<string, any>;
    matrix: Matrix4;
    matrixWorld: Matrix4;
    matrixAutoUpdate: boolean;
    matrixWorldNeedsUpdate: boolean;
    frustumCulled: boolean;
    raycast: (raycaster: Raycaster, intersects: Intersection[]) => void;
    updateMatrixWorld(force?: boolean): void;
    add(...objects: Object3D[]): this;
    remove(...objects: Object3D[]): this;
    traverse(callback: (obj: Object3D) => void): void;
    lookAt(vector: Vector3): void;
    lookAt(x: number, y: number, z: number): void;
    rotateX(angle: number): this;
    rotateY(angle: number): this;
    rotateZ(angle: number): this;
    clone(): this;
    copy(source: Object3D): this;
    clear(): this;
  }

  export class Group extends Object3D {
    constructor();
  }

  export class Mesh extends Object3D {
    constructor(geometry?: BufferGeometry, material?: Material | Material[]);
    geometry: BufferGeometry;
    material: Material | Material[];
    matrixWorld: Matrix4;
    castShadow: boolean;
    receiveShadow: boolean;
  }

  export class LineSegments extends Object3D {
    constructor(geometry?: BufferGeometry, material?: Material);
    geometry: BufferGeometry;
    material: Material;
  }

  export class Line extends Object3D {
    constructor(geometry?: BufferGeometry, material?: Material);
    geometry: BufferGeometry;
    material: Material;
    computeLineDistances(): this;
  }

  export class PointsMaterial extends Material {
    constructor(params?: { color?: number | string; size?: number; sizeAttenuation?: boolean; depthTest?: boolean });
  }

  export class Points extends Object3D {
    constructor(geometry?: BufferGeometry, material?: Material);
    geometry: BufferGeometry;
    material: Material;
  }

  export class Scene extends Object3D {
    constructor();
    background: Color | null;
  }

  export const LinearSRGBColorSpace: string;
  export const ColorManagement: { enabled: boolean };

  export class Color {
    constructor(color?: number | string);
    constructor(r: number, g: number, b: number);
    getHex(): number;
    r: number;
    g: number;
    b: number;
    setHex(hex: number): this;
    set(color: number | string): this;
    clone(): Color;
  }

  export class Camera extends Object3D {
    quaternion: Quaternion;
    matrixWorld: Matrix4;
    matrixWorldInverse: Matrix4;
    projectionMatrix: Matrix4;
    projectionMatrixInverse: Matrix4;
  }

  export class PerspectiveCamera extends Camera {
    constructor(fov?: number, aspect?: number, near?: number, far?: number);
    fov: number;
    aspect: number;
    near: number;
    far: number;
    updateProjectionMatrix(): void;
    getWorldDirection(target: Vector3): Vector3;
    updateMatrixWorld(force?: boolean): void;
  }

  export class OrthographicCamera extends Camera {
    constructor(left?: number, right?: number, top?: number, bottom?: number, near?: number, far?: number);
    left: number;
    right: number;
    top: number;
    bottom: number;
    near: number;
    far: number;
    updateProjectionMatrix(): void;
  }

  export class Box3 {
    min: Vector3;
    max: Vector3;
    constructor(min?: Vector3, max?: Vector3);
    applyMatrix4(m: Matrix4): this;
    copy(box: Box3): this;
    setFromObject(object: Object3D): this;
    getCenter(target: Vector3): Vector3;
    getSize(target: Vector3): Vector3;
    isEmpty(): boolean;
    union(box: Box3): this;
    expandByObject(object: Object3D): this;
    getBoundingSphere(target: Sphere): Sphere;
  }

  export class WebGLRenderer {
    constructor(params?: { canvas?: HTMLCanvasElement; antialias?: boolean; alpha?: boolean });
    domElement: HTMLCanvasElement;
    /** Global clipping planes: the side with normal . p + constant >= 0 is kept. */
    clippingPlanes: Plane[];
    localClippingEnabled: boolean;
    shadowMap: { enabled: boolean; type: number };
    outputColorSpace: string;
    setSize(width: number, height: number): void;
    setPixelRatio(ratio: number): void;
    setClearColor(color: number | string, alpha?: number): void;
    render(scene: Scene, camera: Camera): void;
    dispose(): void;
  }

  export class GridHelper extends Object3D {
    constructor(size?: number, divisions?: number, colorCenterLine?: number | string, colorGrid?: number | string);
  }

  export class AxesHelper extends Object3D {
    constructor(size?: number);
  }

  export class Plane {
    constructor(normal?: Vector3, constant?: number);
    normal: Vector3;
    constant: number;
    /** Signed distance: positive on the side the normal points to. */
    distanceToPoint(point: Vector3): number;
  }

  export class Ray {
    origin: Vector3;
    direction: Vector3;
    intersectPlane(plane: Plane, target: Vector3): Vector3 | null;
  }

  export class BoxGeometry extends BufferGeometry {
    constructor(width?: number, height?: number, depth?: number);
  }

  export class PlaneGeometry extends BufferGeometry {
    constructor(width?: number, height?: number);
  }

  export class SphereGeometry extends BufferGeometry {
    constructor(radius?: number, widthSegments?: number, heightSegments?: number);
  }

  export class CylinderGeometry extends BufferGeometry {
    constructor(radiusTop?: number, radiusBottom?: number, height?: number, radialSegments?: number);
  }

  export class AmbientLight extends Object3D {
    constructor(color?: number | string, intensity?: number);
  }

  export class DirectionalLight extends Object3D {
    constructor(color?: number | string, intensity?: number);
    castShadow: boolean;
    shadow: { mapSize: { width: number; height: number }; camera: { near: number; far: number } };
  }

  export class Raycaster {
    constructor();
    ray: Ray;
    params: { Line: { threshold: number }; Points: { threshold: number } };
    setFromCamera(coords: { x: number; y: number }, camera: Camera): void;
    intersectObjects(objects: Object3D[], recursive?: boolean): Intersection[];
    intersectObject(object: Object3D, recursive?: boolean): Intersection[];
  }

  export class Vector2 {
    x: number;
    y: number;
    constructor(x?: number, y?: number);
  }

  export const FrontSide: number;
  export const BackSide: number;
  export const DoubleSide: number;
  export const PCFSoftShadowMap: number;

  export class Quaternion {
    x: number;
    y: number;
    z: number;
    w: number;
    constructor(x?: number, y?: number, z?: number, w?: number);
    setFromEuler(euler: { x: number; y: number; z: number }): this;
    setFromAxisAngle(axis: Vector3, angle: number): this;
    setFromRotationMatrix(m: Matrix4): this;
    multiply(q: Quaternion): this;
    premultiply(q: Quaternion): this;
    invert(): this;
    normalize(): this;
    clone(): Quaternion;
    copy(q: Quaternion): this;
  }

  export class LOD extends Object3D {
    constructor();
    addLevel(object: Object3D, distance: number): this;
    update(camera: Camera): void;
  }
}

// OrbitControls from the three.js examples (three/addons/controls/OrbitControls.js).
declare module 'three/addons/controls/OrbitControls.js' {
  import { Camera, Vector3 } from 'three';
  export class OrbitControls {
    constructor(camera: Camera, domElement: HTMLElement);
    target: Vector3;
    enableDamping: boolean;
    screenSpacePanning: boolean;
    enabled: boolean;
    /** Mouse button actions (three.js MOUSE values; -1 disables the button). */
    mouseButtons: { LEFT: number; MIDDLE: number; RIGHT: number };
    update(): boolean;
    addEventListener(type: 'change' | 'start' | 'end', listener: () => void): void;
    removeEventListener(type: 'change' | 'start' | 'end', listener: () => void): void;
    dispose(): void;
  }
}
