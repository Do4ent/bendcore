/**
 * Video export of the assembly view in the browser (docs/assembly/MOTION.md): the canvas of the viewport is
 * recorded with MediaRecorder, one frame per step of the animation (the stream is driven by requestFrame, so the
 * video has exactly the frames asked for). WebM everywhere MediaRecorder exists; MP4 where the browser records it.
 * WebCodecs is not used: it delivers encoded chunks and a container (muxer) would be needed.
 */

import { availableVideoFormats, type VideoFormat } from './motion';

export interface VideoExportOptions {
  canvas: HTMLCanvasElement;
  format: VideoFormat;
  fps: number;
  /** Times of the frames (see frameTimes). */
  times: readonly number[];
  /** Draws the state at `time` (must leave the canvas holding the frame when it returns). */
  draw: (time: number, index: number) => void | Promise<void>;
  /** Called after every frame with the number of frames done. */
  progress?: (done: number, total: number) => void;
  /** An aborted export ends with an AbortError. */
  signal?: AbortSignal;
  videoBitsPerSecond?: number;
}

type CaptureCanvas = HTMLCanvasElement & { captureStream(frameRate?: number): MediaStream };

/** Whether this browser can record the canvas at all. */
export function canRecordVideo(): boolean {
  return typeof MediaRecorder !== 'undefined' && typeof HTMLCanvasElement !== 'undefined' && 'captureStream' in HTMLCanvasElement.prototype;
}

/** The formats of this browser (empty when it cannot record). */
export function browserVideoFormats(): VideoFormat[] {
  return canRecordVideo() ? availableVideoFormats((mime) => MediaRecorder.isTypeSupported(mime)) : [];
}

const nextTick = () => new Promise<void>((resolve) => setTimeout(resolve, 0));

/** Records the frames and returns the file. */
export async function recordVideo(options: VideoExportOptions): Promise<Blob> {
  const { canvas, format, fps, times, draw, progress, signal } = options;
  if (!canRecordVideo()) throw new Error('video recording is not available in this browser');
  if (times.length === 0) throw new Error('no frames to record');
  const stream = (canvas as CaptureCanvas).captureStream(0);
  const track = stream.getVideoTracks()[0] as MediaStreamTrack & { requestFrame?: () => void };
  const recorder = new MediaRecorder(stream, { mimeType: format.mime, videoBitsPerSecond: options.videoBitsPerSecond ?? 8_000_000 });
  const chunks: Blob[] = [];
  recorder.ondataavailable = (e) => {
    if (e.data.size > 0) chunks.push(e.data);
  };
  const stopped = new Promise<void>((resolve, reject) => {
    recorder.onstop = () => resolve();
    recorder.onerror = () => reject(new Error('the recorder failed'));
  });
  recorder.start();
  const frameMs = 1000 / fps;
  try {
    for (let i = 0; i < times.length; ++i) {
      if (signal?.aborted) throw new DOMException('video export aborted', 'AbortError');
      await draw(times[i], i);
      track.requestFrame?.();
      // The recorder stamps the frames with the wall clock: keep the pace of the video.
      await new Promise<void>((resolve) => setTimeout(resolve, frameMs));
      progress?.(i + 1, times.length);
    }
  } finally {
    if (recorder.state !== 'inactive') recorder.stop();
    await nextTick();
  }
  await stopped;
  stream.getTracks().forEach((t) => t.stop());
  return new Blob(chunks, { type: format.mime.split(';')[0] });
}
