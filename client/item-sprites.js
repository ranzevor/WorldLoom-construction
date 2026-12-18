function hexToRgb(hex, fallback = [140, 160, 185]) {
  if (typeof hex !== "string") return fallback;
  const clean = hex.replace("#", "").trim();
  if (clean.length !== 6) return fallback;
  const n = parseInt(clean, 16);
  if (!Number.isFinite(n)) return fallback;
  return [(n >> 16) & 255, (n >> 8) & 255, n & 255];
}

function clamp255(v) { return v < 0 ? 0 : (v > 255 ? 255 : (v | 0)); }

function hash2(x, y, s) {
  let h = Math.imul(x + 31, 374761393) ^ Math.imul(y + 73, 668265263) ^ Math.imul(s + 11, 1442695041);
  h = Math.imul(h ^ (h >>> 13), 1274126177);
  return ((h ^ (h >>> 16)) >>> 0) / 4294967295;
}

// Used for 2D tiles and for item icons in both spatial views.
export function renderProceduralSprite(targetCanvas, colorHex, texture="", opts = {}) {
  const ctx = targetCanvas.getContext("2d");
  const w = targetCanvas.width, h = targetCanvas.height;
  const rgb = hexToRgb(colorHex);
  const seed = (opts.id || 1) * 97 + (opts.isWall ? 500 : 0);
  const img = ctx.createImageData(w, h);
  const d = img.data;

  const isGrass=texture==="grass",isWood=["wood","bark","planks"].includes(texture);
  const isBrick=texture==="stone",isOre=texture==="ore",isLeaf=texture==="leaf";
  const isLight=Boolean(opts.emissive) || texture==="light";
  const dim = opts.isWall ? 0.56 : 1.0;

  for (let py = 0; py < h; py++) {
    for (let px = 0; px < w; px++) {
      let r = rgb[0], g = rgb[1], b = rgb[2], a = 255;
      const n = hash2(px, py, seed);
      let delta = (n - 0.5) * 26;

      if (opts.platform) {
        if (py > Math.floor(h * 0.34)) { a = 0; }
        else { delta = (py === 0 ? 22 : (py === Math.floor(h * 0.34) ? -28 : (px % 4 === 0 ? -12 : 6))); }
      } else if (opts.climbable) {
        const cx = Math.abs(px - w * 0.5);
        if (cx > w * 0.18) { a = 0; }
        else { delta = ((py + px) % 3 === 0 ? 18 : -16); }
      } else if (isGrass && !opts.isWall) {
        const cap = 3 + Math.floor(hash2(px, 0, seed) * 3);
        if (py < cap) {
          delta = (py === 0 ? 24 : 0) + (n - 0.5) * 24;
        } else {
          r = 138; g = 88; b = 46;
          delta = (n - 0.5) * 30;
        }
      } else if (isWood) {
        delta = (py % 4 === 0 ? -24 : (px % 5 === 0 ? -10 : 8)) + (n - 0.5) * 14;
      } else if (isBrick) {
        const mortar = (py % 4 === 0) || ((px + (Math.floor(py / 4) % 2) * 4) % 8 === 0);
        delta = mortar ? -36 : (n - 0.5) * 22;
      } else if (isOre) {
        const fl = hash2(Math.floor(px / 2), Math.floor(py / 2), seed + 41);
        if (fl > 0.76) {
          r = clamp255(rgb[0] * 1.35 + 48);
          g = clamp255(rgb[1] * 1.35 + 48);
          b = clamp255(rgb[2] * 1.35 + 48);
          delta = 0;
        } else {
          r = 104; g = 110; b = 122;
          delta = (n - 0.5) * 26;
        }
      } else if (isLeaf) {
        delta = (n - 0.5) * 44;
        if (n < 0.14) a = 185;
      } else if (isLight) {
        const dist = Math.hypot(px - w * 0.5, py - h * 0.5) / (w * 0.55);
        delta = (1 - dist) * 65 - 10;
      } else {
        if (!opts.isWall) {
          if (px === 0 || py === 0) delta += 10;
          else if (px === w - 1 || py === h - 1) delta -= 14;
        }
      }

      const off = (py * w + px) * 4;
      d[off] = clamp255((r + delta) * dim);
      d[off + 1] = clamp255((g + delta) * dim);
      d[off + 2] = clamp255((b + delta) * dim);
      d[off + 3] = a;
    }
  }
  ctx.putImageData(img, 0, 0);
}
