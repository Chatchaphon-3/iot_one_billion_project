import { config } from './config.js';

/**
 * The vision service (Python/FastAPI) owns the camera. The dashboard plays its
 * MJPEG stream directly, so the server is not in the live-view path.
 *
 * What the server does need is a still frame at the moment an event happens
 * (parking, intrusion, door, alert) because snapshots are stored as files for
 * the dashboard history and for Gemini. Instead of reading a file written by the
 * vision service, we pull /snapshot.jpg into memory once a second and copy that
 * buffer to data/snapshots/ when an event needs it.
 */
const frame = { jpeg: null, ts: 0, ok: false };

export const visionFrame = {
  jpeg: () => frame.jpeg,
  ageMs: () => (frame.ts ? Date.now() - frame.ts : Infinity),
  online: () => frame.ok,
};

async function pull() {
  try {
    const res = await fetch(`${config.vision.url}/snapshot.jpg`, { signal: AbortSignal.timeout(3000) });
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    const jpeg = Buffer.from(await res.arrayBuffer());
    if (jpeg.length < 512) throw new Error('frame too small');
    frame.jpeg = jpeg;
    frame.ts = Date.now();
    frame.ok = true;
  } catch (err) {
    if (frame.ok) console.error('[vision] still frame unavailable:', err.message);
    frame.ok = false;
  }
}

export function startFramePoller() {
  pull();
  const timer = setInterval(pull, Math.max(250, config.vision.frameMs));
  timer.unref?.();
  console.log(`[vision] pulling stills from ${config.vision.url} every ${Math.max(250, config.vision.frameMs)} ms`);
}
