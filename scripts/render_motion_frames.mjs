#!/usr/bin/env node
// PNG frames of the keyframe animation (or of the motion run) of an assembly file, outside the browser UI:
// Playwright opens the assembly page, loads the file, and for every frame time draws the state into the canvas and
// reads the canvas in the same task (window.bendcoreAssembly.motionFrames; docs/assembly/MOTION.md, section 7).
//
//   node scripts/render_motion_frames.mjs --assembly model.bcasm.json --out frames [--fps 30]
//        [--source animation|run] [--url http://127.0.0.1:3120/ | --serve] [--width 1280 --height 720]
//
// The page is the one of web/assembly: --url names a running page (webpack serve of web/assembly/webpack.config.js,
// or a built copy served by any web server), --serve starts that dev server on ASSEMBLY_PAGE_PORT (default 3120)
// and stops it at the end. The parts are taken from the assembly file (embedded geometry); BENDCORE_ASSEMBLY_WASM_DIR
// selects the WASM build the dev server uses, PLAYWRIGHT_CHROMIUM_EXECUTABLE the Chromium binary.
// Files: frame_0001.png, frame_0002.png, ... (one per frame time, ceil(T * fps) + 1 of them), the size of the canvas.
// The last line of the output is a JSON summary {frames, width, height, fps, duration, source, out}.

import { spawn } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import process from 'node:process';
import { fileURLToPath } from 'node:url';
import { chromium } from '@playwright/test';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

function parseArgs(argv) {
  const opts = { source: 'animation', serve: false };
  for (let i = 0; i < argv.length; ++i) {
    const key = argv[i];
    const value = () => {
      if (i + 1 >= argv.length) throw new Error(`${key} needs a value`);
      return argv[++i];
    };
    switch (key) {
      case '--assembly': opts.assembly = value(); break;
      case '--out': opts.out = value(); break;
      case '--fps': opts.fps = Number(value()); break;
      case '--source': opts.source = value(); break;
      case '--url': opts.url = value(); break;
      case '--serve': opts.serve = true; break;
      case '--width': opts.width = Number(value()); break;
      case '--height': opts.height = Number(value()); break;
      case '--help': case '-h': opts.help = true; break;
      default: throw new Error(`unknown argument ${key}`);
    }
  }
  return opts;
}

const usage = 'usage: render_motion_frames.mjs --assembly <file> --out <dir> [--fps N] [--source animation|run] [--url URL | --serve] [--width W --height H]';

async function waitForServer(url, timeoutMs) {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    try {
      const r = await fetch(url);
      if (r.ok) return;
    } catch {
      // not up yet
    }
    if (Date.now() > deadline) throw new Error(`the page server did not answer at ${url}`);
    await new Promise((resolve) => setTimeout(resolve, 500));
  }
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  if (opts.help) {
    console.log(usage);
    return;
  }
  if (!opts.assembly || !opts.out) throw new Error(usage);
  if (opts.source !== 'animation' && opts.source !== 'run') throw new Error("--source is 'animation' or 'run'");
  if (opts.fps !== undefined && !(opts.fps > 0)) throw new Error('--fps must be positive');
  const file = path.resolve(opts.assembly);
  if (!fs.existsSync(file)) throw new Error(`no such file: ${file}`);
  fs.mkdirSync(opts.out, { recursive: true });

  const port = Number(process.env.ASSEMBLY_PAGE_PORT || 3120);
  let url = opts.url || `http://127.0.0.1:${port}/`;
  let server = null;
  if (opts.serve) {
    server = spawn('npx', ['webpack', 'serve', '--config', 'web/assembly/webpack.config.js', '--mode', 'development', '--port', String(port)], {
      cwd: root,
      stdio: ['ignore', 'ignore', 'inherit'],
    });
    url = `http://127.0.0.1:${port}/`;
  }
  let browser = null;
  try {
    await waitForServer(url, server ? 180_000 : 10_000);
    browser = await chromium.launch({
      executablePath: process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE || undefined,
      // WebGL without a GPU: the software rasteriser; a UTF-8 locale for the names of files.
      args: ['--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist'],
      env: { ...process.env, LANG: 'C.UTF-8', LC_ALL: 'C.UTF-8' },
    });
    const page = await browser.newPage({
      viewport: { width: opts.width ?? 1440, height: opts.height ?? 860 },
      deviceScaleFactor: 1,
    });
    page.on('pageerror', (e) => console.error(`page error: ${e.message}`));
    await page.goto(url);
    await page.waitForFunction(() => window.bendcoreAssembly?.getState().status === 'ready', undefined, { timeout: 180_000 });
    await page.getByTestId('open-input').setInputFiles(file);
    await page.waitForFunction(
      () => {
        const s = window.bendcoreAssembly.getState();
        return s.status === 'ready' && s.state !== null;
      },
      undefined,
      { timeout: 180_000 },
    );
    await page.evaluate(() => window.bendcoreAssembly.idle());
    const loaded = await page.evaluate(() => {
      const s = window.bendcoreAssembly.getState();
      return { error: s.error, name: s.state?.name ?? null, fps: s.state?.animation.fps ?? 0, keyframes: s.state?.animation.keyframes.length ?? 0 };
    });
    if (loaded.error) throw new Error(`the page could not open the file: ${loaded.error}`);
    if (opts.source === 'animation' && loaded.keyframes < 2) {
      throw new Error(`the animation of '${loaded.name}' has ${loaded.keyframes} keyframes: capture at least two`);
    }
    const fps = opts.fps ?? loaded.fps;
    const plan = await page.evaluate(([f, s]) => window.bendcoreAssembly.motionFrames.plan(f, s), [fps, opts.source]);
    if (plan.times.length < 2) throw new Error(`nothing to draw: the ${opts.source} has no duration`);
    const digits = Math.max(4, String(plan.times.length).length);
    let size = { width: 0, height: 0 };
    for (let i = 0; i < plan.times.length; ++i) {
      // Seek, draw and read the canvas in one task of the page: the drawing buffer is not kept between tasks.
      const frame = await page.evaluate(([t, s]) => window.bendcoreAssembly.motionFrames.frame(t, s), [plan.times[i], opts.source]);
      const prefix = 'data:image/png;base64,';
      if (!frame.png.startsWith(prefix)) throw new Error('the canvas did not give a PNG');
      fs.writeFileSync(path.join(opts.out, `frame_${String(i + 1).padStart(digits, '0')}.png`), Buffer.from(frame.png.slice(prefix.length), 'base64'));
      size = { width: frame.width, height: frame.height };
    }
    console.log(JSON.stringify({ frames: plan.times.length, ...size, fps, duration: plan.duration, source: opts.source, out: path.resolve(opts.out) }));
  } finally {
    await browser?.close();
    server?.kill();
  }
}

main().catch((e) => {
  console.error(e instanceof Error ? e.message : String(e));
  process.exit(1);
});
