/** @jest-environment jsdom */
import { browserVideoFormats, canRecordVideo, recordVideo } from '../videoExport';

// A recorder that keeps the frames asked for with requestFrame: the video has the frames of the animation, not more.
class FakeRecorder {
  static supported = new Set(['video/webm']);
  static isTypeSupported = (m: string) => FakeRecorder.supported.has(m);
  static instances: FakeRecorder[] = [];
  state: 'inactive' | 'recording' = 'inactive';
  ondataavailable: ((e: { data: Blob }) => void) | null = null;
  onstop: (() => void) | null = null;
  onerror: (() => void) | null = null;
  constructor(public stream: unknown, public options: { mimeType: string }) {
    FakeRecorder.instances.push(this);
  }
  start() {
    this.state = 'recording';
  }
  stop() {
    this.state = 'inactive';
    this.ondataavailable?.({ data: new Blob(['frames']) });
    this.onstop?.();
  }
}

describe('video export', () => {
  const frames: number[] = [];
  beforeEach(() => {
    frames.length = 0;
    FakeRecorder.instances.length = 0;
    (globalThis as unknown as { MediaRecorder: unknown }).MediaRecorder = FakeRecorder;
    (HTMLCanvasElement.prototype as unknown as { captureStream: unknown }).captureStream = () => ({
      getVideoTracks: () => [{ requestFrame: () => frames.push(frames.length) }],
      getTracks: () => [{ stop: () => undefined }],
    });
  });

  it('knows what the browser can record', () => {
    expect(canRecordVideo()).toBe(true);
    expect(browserVideoFormats().map((f) => f.extension)).toEqual(['webm']);
    FakeRecorder.supported = new Set(['video/webm', 'video/mp4']);
    expect(browserVideoFormats().map((f) => f.extension)).toEqual(['webm', 'mp4']);
    FakeRecorder.supported = new Set(['video/webm']);
  });

  it('draws and captures one frame per time and returns a file of the container type', async () => {
    const drawn: number[] = [];
    const done: number[] = [];
    const blob = await recordVideo({
      canvas: document.createElement('canvas'),
      format: { mime: 'video/webm;codecs=vp9', extension: 'webm' },
      fps: 1000,
      times: [0, 0.5, 1],
      draw: (t) => void drawn.push(t),
      progress: (n) => void done.push(n),
    });
    expect(drawn).toEqual([0, 0.5, 1]);
    expect(frames.length).toBe(3);
    expect(done).toEqual([1, 2, 3]);
    expect(blob.type).toBe('video/webm');
    expect(blob.size).toBeGreaterThan(0);
    expect(FakeRecorder.instances[0].options.mimeType).toBe('video/webm;codecs=vp9');
  });

  it('stops at an abort and refuses an empty clip', async () => {
    const controller = new AbortController();
    const format = { mime: 'video/webm', extension: 'webm' as const };
    await expect(
      recordVideo({ canvas: document.createElement('canvas'), format, fps: 1000, times: [0, 1, 2], signal: controller.signal, draw: (_t, i) => { if (i === 0) controller.abort(); } }),
    ).rejects.toMatchObject({ name: 'AbortError' });
    expect(FakeRecorder.instances[0].state).toBe('inactive');
    await expect(recordVideo({ canvas: document.createElement('canvas'), format, fps: 30, times: [], draw: () => undefined })).rejects.toThrow('no frames');
  });
});
