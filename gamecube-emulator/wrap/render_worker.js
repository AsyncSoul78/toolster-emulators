/*
 * Worker that draws the picture. GPL-2.0-or-later. The renderer itself (shaders.js, gpu.js) is joined in front of this file by pack.py.
 * In:  {t: 'start', canvas, buffer, shared} {t: 'grab', id, w, h, type}      Out: {t: 'ready', info} {t: 'nogpu', s} {t: 'lost'} {t: 'grab', id, blob}
 */
let R = null;
self.onmessage = async (e) => {
  const m = e.data;
  if (m.t === 'start') {
    try {
      const gpu = await initGPU();
      gpu.device.lost.then((x) => { if (x.reason !== 'destroyed') postMessage({ t: 'lost', s: x.message }); });
      new Uint32Array(m.buffer)[(m.shared + S.GPU_CAPS) >> 2] = gpu.dualSrc ? 1 : 0;
      R = new GpuRenderer(gpu, m.canvas, m.buffer, m.shared, (s) => postMessage({ t: 'log', s }));
      postMessage({ t: 'ready', info: gpu.info });
    } catch (x) { postMessage({ t: 'nogpu', s: String((x && x.message) || x) }); }
  } else if (m.t === 'grab') {
    let blob = null;
    try {
      // The browser clears the canvas after showing it: the last picture is drawn again and copied within the same task.
      if (R && R.again()) {
        const shot = createImageBitmap(R.canvas), w = m.w || R.canvas.width, h = m.h || Math.round(w * 3 / 4);
        const bmp = await shot, c = new OffscreenCanvas(w, h);
        c.getContext('2d').drawImage(bmp, 0, 0, w, h);
        blob = await c.convertToBlob({ type: m.type || 'image/png', quality: 0.85 });
      }
    } catch (x) { blob = null; }
    postMessage({ t: 'grab', id: m.id, blob });
  } else if (m.t === 'stats') postMessage({ t: 'stats', id: m.id, stats: R ? { ...R.stats } : null });
};
