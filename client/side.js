import {port,mounted} from "/play/sdk/v1/ports.js";
// WorldLoom Manifest-Driven 2D Tile/Side-Scroller Renderer (Canvas2D).
// Procedural 16x16 pixel-art tile & wall sprite cache, layered parallax atmosphere
// (day/night sky, sun/moon, stars, clouds, mountains), articulated character/NPC/mob/boss
// sprites with walk/swing animations, animated fluids, RGB wires, and minimap —
// 100% driven by GET /api/v1/worlds/{key}/manifest + WLST chunks.

import { KinFlags, linearIndex, unpackFluid, unpackSignalLight } from "./wlst_codec.js";
import { Field } from "./world-state.js";

import { renderProceduralSprite } from "./item-sprites.js";
import { SpatialGame } from "./spatial-game.js";
import { Movement2D } from "./movement2d.js";

export const stylesheet = new URL("./spatial.css", import.meta.url);

export function createGame(context) {
  return new TileGame(context);
}

class TileGame extends SpatialGame {
  constructor(context) {
    super(context, new Movement2D());
    this.wireChannel = 0;
    this.wireMode = false;
    this.mouseScreen = { x: 0, y: 0 };
    this.minimapVisible = true;
    port("display").innerHTML = `
<div id="minimap-frame" class="minimap-frame">
  <canvas id="minimap-canvas" width="196" height="128"></canvas>
  <div class="minimap-caption">小地图 [M]</div>
</div>
<div id="wire-panel"></div>
`;
    this.dom.minimapFrame = mounted("minimap-frame");
    this.dom.wirePanel = mounted("wire-panel");
    if (context.manifest.catalog?.multi_channel_wires_enabled) {
      port("viewport").querySelector(".symbols").insertAdjacentHTML("beforeend", '<symbol id="i-wire" viewBox="0 0 24 24"><path d="m14 2-10 12h7l-1 8 10-12h-7Z"/></symbol>');
      port("controls").insertAdjacentHTML("afterbegin", '<button id="btn-wire-overlay" class="icon-pill" title="切换导线视图 [V]" aria-label="导线"><svg class="icon" aria-hidden="true"><use href="#i-wire"/></svg><span>导线</span></button>');
      mounted("btn-wire-overlay").onclick = () => this.toggleWires();
    }
    this.renderWirePanel(context.manifest);
    this.engine = new Engine2D(this.dom.canvas, mounted("minimap-canvas"), context.manifest);
    this.dom.playHint.textContent = context.manifest.hud_schema.hint||"";
  }

  get hideHint() { return this.hasMovedInSession; }

  toggleWires() {
    this.engine.wireOverlay = !this.engine.wireOverlay;
  }

  keyDown(e) {
    if (e.code === this.bindings.map) {
      this.minimapVisible = !this.minimapVisible;
      this.dom.minimapFrame.hidden = !this.minimapVisible;
    } else if (e.code === this.bindings.wire_overlay) this.toggleWires();
    else super.keyDown(e);
  }

  renderWirePanel(manifest) {
    const channels = manifest?.hud_schema?.wire_channels;
    if (!Array.isArray(channels) || channels.length === 0) {
      this.dom.wirePanel.classList.remove("visible");
      this.dom.wirePanel.innerHTML = "";
      return;
    }
    this.dom.wirePanel.classList.add("visible");
    this.dom.wirePanel.innerHTML = "";
    const toggle = document.createElement("button");
    toggle.className = `wire-btn ${this.wireMode ? "active" : ""}`;
    toggle.textContent = this.wireMode ? "布线:开" : "布线:关";
    toggle.onclick = () => { this.wireMode = !this.wireMode; this.renderWirePanel(manifest); };
    this.dom.wirePanel.appendChild(toggle);
    for (const ch of channels) {
      const b = document.createElement("button");
      b.className = `wire-btn ${this.wireChannel === ch.index ? "active" : ""}`;
      b.style.borderColor = ch.color || "#94a3b8";
      b.textContent = ch.label || `CH${ch.index}`;
      b.onclick = () => {
        this.wireChannel = Number(ch.index || 0);
        this.wireMode = true;
        this.renderWirePanel(manifest);
      };
      this.dom.wirePanel.appendChild(b);
    }
  }

  mouseMove(e) {
    const rect = this.dom.canvas.getBoundingClientRect();
    this.mouseScreen.x = e.clientX - rect.left;
    this.mouseScreen.y = e.clientY - rect.top;
    const pose = this.predictor.visualPose();
    const t = this.engine.screenToTile(this.mouseScreen.x, this.mouseScreen.y, pose);
    this.predictor.yaw = Math.atan2(t.wy - pose.y, t.wx - pose.x);
  }

  target(cam) {
    return this.engine.screenToTile(this.mouseScreen.x, this.mouseScreen.y, cam);
  }

  direction() {
    if (!this.hoverTarget) return null;
    const pose = this.predictor.visualPose();
    return [this.hoverTarget.x + 0.5 - pose.x, this.hoverTarget.y + 0.5 - pose.y, 0];
  }

  interact(button, sel, itemId) {
    if (!this.hoverTarget) return;
    this.engine.triggerSwing();
    const tx = this.hoverTarget.x;
    const ty = this.hoverTarget.y;
    if (this.wireMode) {
      this.sendSpatialAction(button === 2 ? 5 : 4, tx, ty, 0, 0, this.wireChannel, 0);
      return;
    }
    if (button === 0) {
      const cid = this.state.getCellAt(tx, ty, 0, 0);
      if (cid !== 0) {
        this.sendSpatialAction(1, tx, ty, 0, 0, 0, itemId);
      } else if (this.state.getCellAt(tx, ty, 0, 1) && (sel?.meta?.pick_power || sel?.meta?.place_wall)) {
        this.sendSpatialAction(1, tx, ty, 0, 0, 1, itemId);
      } else {
        this.sendSpatialAction(6, tx, ty, 0, 0, 0, itemId);
      }
    } else if (button === 2) {
      const cid = this.state.getCellAt(tx, ty, 0, 0);
      const cm = this.state.cellById.get(cid);
      if (cm?.block_entity_kind === "bed") {
        this.dispatchRestAction({ action_type: "spatial_edit", payload: { op: "interact", x: tx, y: ty, z: 0 } });
      } else if (cm?.interactive) {
        this.sendSpatialAction(3, tx, ty, 0, 0, this.wireChannel, 0);
      } else if (sel?.meta?.place_wall) {
        this.sendSpatialAction(2, tx, ty, 0, 0, 1, sel.meta.place_wall);
      } else if (sel?.meta?.place_cell) {
        this.sendSpatialAction(2, tx, ty, 0, 0, 0, itemId);
      } else if (sel) {
        this.sendContainerAction(6, 0, sel.slot, sel.slot, itemId);
      }
    }
  }
}
const WIRE_CHANNEL_COLORS = ["#ef4444", "#3b82f6", "#22c55e"];

export class Engine2D {
  constructor(canvas, minimapCanvas, manifest) {
    this.canvas = canvas;
    this.minimapCanvas = minimapCanvas;
    this.ctx = canvas.getContext("2d");
    this.mctx = minimapCanvas ? minimapCanvas.getContext("2d") : null;
    this.manifest = manifest;
    this.tilePx = 30;
    this.wireOverlay = false;
    this.cellPalette = new Map();
    this.wallPalette = new Map();
    this.cellSprites = new Map();
    this.wallSprites = new Map();
    this.exploredChunks = new Set();
    this.particles = [];
    this.floatingTexts = [];
    this.elapsed = 0;
    this.swingTimer = 0;
    this.buildPalette(manifest);
  }

  buildPalette(manifest) {
    this.cellPalette.clear();
    this.wallPalette.clear();
    this.cellSprites.clear();
    this.wallSprites.clear();
    for (const c of manifest?.catalog?.cells ?? []) {
      const id = c.id >>> 0;
      this.cellPalette.set(id, {
        color: c.color_hex || "#64748b",
        key: c.key || "",
        solid: !!c.solid,
        platform: !!c.platform,
        climbable: !!c.climbable,
        transparent: !!c.transparent,
        emissive: ((c.light_r || 0) + (c.light_g || 0) + (c.light_b || 0)) > 0,
        name: c.name || c.key || String(id),
      });
      if (id !== 0 && typeof document !== "undefined") {
        const sp = document.createElement("canvas");
        sp.width = 16; sp.height = 16;
        renderProceduralSprite(sp, c.color_hex || "#64748b",manifest.hud_schema.textures?.cells?.[id],{
          id, platform: !!c.platform, climbable: !!c.climbable,
          emissive: ((c.light_r || 0) + (c.light_g || 0) + (c.light_b || 0)) > 0,
        });
        this.cellSprites.set(id, sp);
      }
    }
    for (const w of manifest?.catalog?.walls ?? []) {
      const id = w.id >>> 0;
      this.wallPalette.set(id, { color: w.color_hex || "#334155", name: w.name || w.key || String(id) });
      if (id !== 0 && typeof document !== "undefined") {
        const sp = document.createElement("canvas");
        sp.width = 16; sp.height = 16;
        renderProceduralSprite(sp, w.color_hex || "#334155",manifest.hud_schema.textures?.walls?.[id],{ id, isWall: true });
        this.wallSprites.set(id, sp);
      }
    }
  }

  markChunkDirty(key) { this.exploredChunks.add(key); }
  removeChunk() {}
  triggerSwing() { this.swingTimer = 0.22; }

  spawnParticles(x, y, _z, color = "#cbd5e1", count = 8) {
    for (let i = 0; i < count; i++) {
      this.particles.push({
        x: x + 0.5, y: y + 0.5,
        vx: (Math.random() - 0.5) * 4.5,
        vy: -(Math.random() * 4.0 + 1.0),
        color,
        ttl: 0.42 + Math.random() * 0.25,
      });
    }
  }

  spawnFloatingText(x, y, _z, text, color = "#fca5a5") {
    this.floatingTexts.push({ x, y, text, color, ttl: 1.05 });
  }

  screenToTile(screenX, screenY, camera) {
    const w = this.canvas.width, h = this.canvas.height;
    const wx = camera.x + (screenX - w * 0.5) / this.tilePx;
    const wy = camera.y + (screenY - h * 0.5) / this.tilePx;
    return { x: Math.floor(wx), y: Math.floor(wy), wx, wy };
  }

  drawBackdrop(ctx, w, h, camera, dayTime, awakened) {
    const sunAngle = dayTime * Math.PI * 2;
    const sunY = Math.sin(sunAngle);
    const sun = Math.max(0.16, sunY * 0.5 + 0.56);
    const depthFactor = Math.max(0, Math.min(1, (camera.y - 46) / 40));

    const grad = ctx.createLinearGradient(0, 0, 0, h);
    if (depthFactor > 0.85) {
      grad.addColorStop(0, "#120d16");
      grad.addColorStop(1, "#09070d");
    } else if (awakened) {
      grad.addColorStop(0, `rgb(${Math.round(58 * sun)}, ${Math.round(22 * sun)}, ${Math.round(98 * sun)})`);
      grad.addColorStop(0.65, `rgb(${Math.round(92 * sun)}, ${Math.round(36 * sun)}, ${Math.round(114 * sun)})`);
      grad.addColorStop(1, "#120e24");
    } else {
      grad.addColorStop(0, `rgb(${Math.round(26 * sun)}, ${Math.round(108 * sun)}, ${Math.round(212 * sun)})`);
      grad.addColorStop(0.62, `rgb(${Math.round(108 * sun)}, ${Math.round(178 * sun)}, ${Math.round(238 * sun)})`);
      grad.addColorStop(1, `rgb(${Math.round(44 * sun)}, ${Math.round(74 * sun)}, ${Math.round(112 * sun)})`);
    }
    ctx.fillStyle = grad;
    ctx.fillRect(0, 0, w, h);

    if (depthFactor < 0.8) {
      const alpha = 1 - depthFactor;
      ctx.save();
      ctx.globalAlpha = alpha;

      // Twinkling stars at night
      if (sun < 0.45) {
        const starAlpha = (0.45 - sun) * 2.1;
        ctx.fillStyle = `rgba(241,245,249,${Math.min(0.9, starAlpha).toFixed(2)})`;
        for (let i = 0; i < 48; i++) {
          const sx = ((i * 193) % w);
          const sy = ((i * 89) % Math.floor(h * 0.55));
          const sz = (i % 3 === 0) ? 2 : 1.3;
          ctx.fillRect(sx, sy, sz, sz);
        }
      }

      // Sun & Moon arc
      const celestialX = w * 0.5 - Math.cos(sunAngle) * w * 0.42;
      const celestialY = h * 0.52 - Math.sin(sunAngle) * h * 0.42;
      if (sunY > -0.15) {
        const sg = ctx.createRadialGradient(celestialX, celestialY, 6, celestialX, celestialY, 56);
        sg.addColorStop(0, "rgba(255,250,210,0.98)");
        sg.addColorStop(0.35, "rgba(253,224,71,0.55)");
        sg.addColorStop(1, "rgba(253,224,71,0)");
        ctx.fillStyle = sg;
        ctx.beginPath(); ctx.arc(celestialX, celestialY, 56, 0, Math.PI * 2); ctx.fill();
      } else {
        const mx = w - celestialX, my = h * 0.52 + Math.sin(sunAngle) * h * 0.42;
        ctx.fillStyle = "rgba(226,232,240,0.9)";
        ctx.beginPath(); ctx.arc(mx, my, 18, 0, Math.PI * 2); ctx.fill();
      }

      // Drifting soft clouds
      ctx.fillStyle = `rgba(255,255,255,${(0.24 * sun + 0.06).toFixed(2)})`;
      for (let i = 0; i < 6; i++) {
        const cx = ((i * 270 - camera.x * 3.5 + this.elapsed * (6 + i * 1.4)) % (w + 260) + (w + 260)) % (w + 260) - 130;
        const cy = 58 + (i % 3) * 44;
        ctx.beginPath();
        ctx.ellipse(cx, cy, 52 + (i % 3) * 14, 16, 0, 0, Math.PI * 2);
        ctx.ellipse(cx + 28, cy - 8, 34, 14, 0, 0, Math.PI * 2);
        ctx.fill();
      }

      // 2-layer parallax mountain silhouettes
      const drawMountains = (parallax, baseH, amp, freq, col) => {
        ctx.fillStyle = col;
        ctx.beginPath();
        ctx.moveTo(0, h);
        for (let sx = 0; sx <= w + 24; sx += 24) {
          const wx = sx + camera.x * parallax;
          const ridge = Math.sin(wx * freq) * amp + Math.sin(wx * freq * 2.3 + 1.4) * (amp * 0.45);
          ctx.lineTo(sx, h * baseH + ridge);
        }
        ctx.lineTo(w, h);
        ctx.closePath();
        ctx.fill();
      };
      drawMountains(4.5, 0.64, 34, 0.0042, `rgba(${Math.round(30 * sun)},${Math.round(52 * sun)},${Math.round(86 * sun)},0.58)`);
      drawMountains(9.0, 0.72, 24, 0.0068, `rgba(${Math.round(22 * sun)},${Math.round(62 * sun)},${Math.round(58 * sun)},0.68)`);
      ctx.restore();
    }
  }

  drawArticulatedCharacter(ctx, sx, sy, wPx, hPx, opts) {
    const { isLocal, tag, facing, walkPhase, swinging, label } = opts;
    const legSwing = Math.sin(walkPhase) * (hPx * 0.14);
    const armSwing = swinging ? -1.1 : Math.sin(walkPhase + Math.PI) * 0.45;

    if (tag === "boss") {
      // Glowing boss aura + horned silhouette
      ctx.save();
      const gr = ctx.createRadialGradient(sx, sy, wPx * 0.2, sx, sy, wPx * 0.95);
      gr.addColorStop(0, "rgba(239,68,68,0.48)");
      gr.addColorStop(1, "rgba(239,68,68,0)");
      ctx.fillStyle = gr;
      ctx.beginPath(); ctx.arc(sx, sy, wPx * 0.95, 0, Math.PI * 2); ctx.fill();
      ctx.fillStyle = "#991b1b";
      ctx.fillRect(sx - wPx * 0.42, sy - hPx * 0.42, wPx * 0.84, hPx * 0.84);
      ctx.fillStyle = "#ef4444";
      ctx.fillRect(sx - wPx * 0.34, sy - hPx * 0.34, wPx * 0.68, hPx * 0.62);
      // Glowing eyes
      ctx.fillStyle = "#fde047";
      ctx.fillRect(sx - wPx * 0.2, sy - hPx * 0.14, wPx * 0.14, hPx * 0.1);
      ctx.fillRect(sx + wPx * 0.06, sy - hPx * 0.14, wPx * 0.14, hPx * 0.1);
      ctx.restore();
    } else if (tag === "mob" || tag === "fauna") {
      const bounce = Math.abs(Math.sin(this.elapsed * 5 + sx)) * 3;
      const bodyCol = tag === "fauna" ? "#e2e8f0" : "#f97316";
      ctx.fillStyle = bodyCol;
      ctx.beginPath();
      ctx.roundRect(sx - wPx * 0.48, sy - hPx * 0.36 - bounce, wPx * 0.96, hPx * 0.72, 8);
      ctx.fill();
      ctx.fillStyle = "#0f172a";
      const ex = sx + (facing >= 0 ? wPx * 0.14 : -wPx * 0.24);
      ctx.fillRect(ex, sy - hPx * 0.14 - bounce, 4, 4);
    } else {
      // Humanoid (Player / NPC)
      const top = sy - hPx * 0.5;
      const headH = hPx * 0.32;
      const torsoH = hPx * 0.36;
      const legH = hPx * 0.32;
      const headW = wPx * 0.82;
      const torsoW = wPx * 0.76;

      // Legs
      ctx.fillStyle = isLocal ? "#1e3a8a" : (tag === "npc" ? "#14532d" : "#334155");
      ctx.fillRect(sx - torsoW * 0.44 + legSwing * 0.4, top + headH + torsoH, torsoW * 0.38, legH);
      ctx.fillRect(sx + torsoW * 0.06 - legSwing * 0.4, top + headH + torsoH, torsoW * 0.38, legH);

      // Torso tunic
      ctx.fillStyle = isLocal ? "#0284c7" : (tag === "npc" ? "#16a34a" : "#6366f1");
      ctx.fillRect(sx - torsoW * 0.5, top + headH, torsoW, torsoH);
      ctx.fillStyle = "rgba(255,255,255,0.22)";
      ctx.fillRect(sx - torsoW * 0.5, top + headH, torsoW, 3);

      // Head + Hair + Eye
      ctx.fillStyle = "#f5d0b5";
      ctx.fillRect(sx - headW * 0.5, top, headW, headH);
      ctx.fillStyle = isLocal ? "#78350f" : (tag === "npc" ? "#f59e0b" : "#334155");
      ctx.fillRect(sx - headW * 0.52, top - 2, headW * 1.04, headH * 0.34);
      ctx.fillStyle = "#0f172a";
      const eyeX = facing >= 0 ? (sx + headW * 0.12) : (sx - headW * 0.28);
      ctx.fillRect(eyeX, top + headH * 0.44, 3, 4);

      // Animated Arm + Held tool indicator
      ctx.save();
      ctx.translate(sx, top + headH + 4);
      ctx.rotate(facing >= 0 ? armSwing : -armSwing);
      ctx.fillStyle = isLocal ? "#38bdf8" : "#86efac";
      ctx.fillRect(-3, 0, 6, torsoH * 0.85);
      if (isLocal) {
        ctx.fillStyle = "#e2e8f0";
        ctx.fillRect(facing >= 0 ? 1 : -11, torsoH * 0.55, 10, 4);
      }
      ctx.restore();
    }

    if (label && tag !== "projectile" && tag !== "dropped_item") {
      ctx.fillStyle = "rgba(10,15,28,0.62)";
      ctx.font = "600 11px sans-serif";
      const tw = ctx.measureText(String(label)).width + 10;
      const ly = sy - hPx * 0.5 - 16;
      ctx.fillRect(sx - tw * 0.5, ly - 10, tw, 14);
      ctx.fillStyle = "#f8fafc";
      ctx.textAlign = "center";
      ctx.fillText(String(label), sx, ly + 1);
    }
  }

  render(dt, worldState, camera, hoverTile) {
    this.elapsed += dt;
    if (this.swingTimer > 0) this.swingTimer = Math.max(0, this.swingTimer - dt);

    const w = this.canvas.clientWidth || window.innerWidth;
    const h = this.canvas.clientHeight || window.innerHeight;
    if (this.canvas.width !== w || this.canvas.height !== h) {
      this.canvas.width = w; this.canvas.height = h;
    }
    const ctx = this.ctx;
    if (!ctx) return;
    ctx.imageSmoothingEnabled = false;

    for (let i = this.particles.length - 1; i >= 0; i--) {
      const p = this.particles[i];
      p.ttl -= dt;
      if (p.ttl <= 0) { this.particles.splice(i, 1); continue; }
      p.vy += 14 * dt; p.x += p.vx * dt; p.y += p.vy * dt;
    }
    for (let i = this.floatingTexts.length - 1; i >= 0; i--) {
      const ft = this.floatingTexts[i];
      ft.ttl -= dt;
      ft.y -= 1.4 * dt;
      if (ft.ttl <= 0) this.floatingTexts.splice(i, 1);
    }

    const dayTime = Number(worldState.authority.dayTime ?? 0.25);
    const sun = Math.max(0.18, Math.sin(dayTime * Math.PI * 2) * 0.5 + 0.55);
    const awakened = !!worldState.authority.awakenedMode;

    this.drawBackdrop(ctx, w, h, camera, dayTime, awakened);

    const tp = this.tilePx;
    const toScreenX = (wx) => w * 0.5 + (wx - camera.x) * tp;
    const toScreenY = (wy) => h * 0.5 + (wy - camera.y) * tp;

    const minX = Math.floor(camera.x - w / (2 * tp)) - 1;
    const maxX = Math.ceil(camera.x + w / (2 * tp)) + 1;
    const minY = Math.floor(camera.y - h / (2 * tp)) - 1;
    const maxY = Math.ceil(camera.y + h / (2 * tp)) + 1;

    const sx = worldState.partitionSx || 16;
    const sy = worldState.partitionSy || 16;

    for (const chunk of worldState.chunks.values()) {
      const baseX = chunk.cx * sx, baseY = chunk.cy * sy;
      if (baseX + sx < minX || baseX > maxX || baseY + sy < minY || baseY > maxY) continue;
      const l0 = chunk.layers[0], l1 = chunk.layers[1], l2 = chunk.layers[2], l3 = chunk.layers[3];
      const lx0 = Math.max(0, minX - baseX), lx1 = Math.min(sx - 1, maxX - baseX);
      const ly0 = Math.max(0, minY - baseY), ly1 = Math.min(sy - 1, maxY - baseY);

      for (let ly = ly0; ly <= ly1; ly++) {
        const wy = baseY + ly;
        const py = Math.floor(toScreenY(wy));
        for (let lx = lx0; lx <= lx1; lx++) {
          const wx = baseX + lx;
          const px = Math.floor(toScreenX(wx));
          const idx = linearIndex(lx, ly, 0, sx, sy);

          // Layer 1: Textured Background Wall
          const wallId = l1 ? l1[idx] : 0;
          if (wallId !== 0) {
            const wsp = this.wallSprites.get(wallId);
            if (wsp) ctx.drawImage(wsp, px, py, tp + 1, tp + 1);
            else {
              ctx.fillStyle = this.wallPalette.get(wallId)?.color || "#334155";
              ctx.globalAlpha = 0.52;
              ctx.fillRect(px, py, tp + 1, tp + 1);
              ctx.globalAlpha = 1.0;
            }
          }

          // Layer 0: Textured Foreground Tile
          const cid = l0 ? l0[idx] : 0;
          if (cid !== 0) {
            const sp = this.cellSprites.get(cid);
            if (sp) ctx.drawImage(sp, px, py, tp + 1, tp + 1);
            else {
              ctx.fillStyle = this.cellPalette.get(cid)?.color || "#94a3b8";
              ctx.fillRect(px, py, tp + 1, tp + 1);
            }
          }

          // Layer 2: Animated Fluid
          if (l2 && l2[idx] !== 0) {
            const fl = unpackFluid(l2[idx]);
            if (fl.level > 0) {
              const frac = Math.min(1, fl.level / 255);
              const fh = Math.max(4, tp * frac);
              ctx.fillStyle = fl.fluidId === 2 ? "rgba(249,115,22,0.82)"
                : (fl.fluidId === 3 ? "rgba(234,179,8,0.82)"
                : (fl.fluidId === 4 ? "rgba(192,132,252,0.82)" : "rgba(56,189,248,0.72)"));
              ctx.fillRect(px, py + (tp - fh), tp + 1, fh);
              // Animated surface crest
              const waveY = py + (tp - fh) + Math.sin(this.elapsed * 4 + wx * 0.9) * 1.2;
              ctx.fillStyle = "rgba(255,255,255,0.32)";
              ctx.fillRect(px, waveY, tp, 2);
            }
          }

          // Layer 3: Lighting & RGB Wires
          if (l3 && l3[idx] !== 0) {
            const sl = unpackSignalLight(l3[idx]);
            const lv = Math.min(15, sl.light & 0xf);
            if (lv < 12 && (cid !== 0 || wallId !== 0)) {
              const shade = (1 - Math.max(sun * 0.88, lv / 15)) * 0.56;
              if (shade > 0.04) {
                ctx.fillStyle = `rgba(4,8,20,${shade.toFixed(2)})`;
                ctx.fillRect(px, py, tp + 1, tp + 1);
              }
            }
            if (sl.rgb[0] !== sl.rgb[1] || sl.rgb[1] !== sl.rgb[2]) {
              ctx.save();
              ctx.globalCompositeOperation = "screen";
              ctx.fillStyle = `rgba(${17*sl.rgb[0]},${17*sl.rgb[1]},${17*sl.rgb[2]},${0.45*lv/15})`;
              ctx.fillRect(px, py, tp + 1, tp + 1);
              ctx.restore();
            }
            if (this.wireOverlay && sl.wireMask !== 0) {
              for (let ch = 0; ch < 3; ch++) {
                if ((sl.wireMask & (1 << ch)) === 0) continue;
                ctx.strokeStyle = WIRE_CHANNEL_COLORS[ch];
                ctx.lineWidth = 2.5;
                const off = (ch - 1) * 4;
                ctx.strokeRect(px + 5 + off * 0.5, py + 5 + off * 0.5, tp - 10, tp - 10);
              }
              ctx.lineWidth = 1;
            }
          }
        }
      }
    }

    // Entities (articulated sprites)
    for (const [eid, ent] of worldState.entities.entries()) {
      const tag = ent[Field.CLASS_TAG];
      if (!tag || tag === "world_authority" || tag === "chunk" || tag === "item_stack" || tag === "block_entity") continue;
      const isLocal = eid === worldState.localActorId;
      const pose = isLocal ? camera : worldState.remotePoses.get(eid);
      const ex = pose ? pose.x : Number(ent[Field.POS_X] ?? 0);
      const ey = pose ? pose.y : Number(ent[Field.POS_Y] ?? 0);
      if (!Number.isFinite(ex) || !Number.isFinite(ey)) continue;

      const scrX = toScreenX(ex), scrY = toScreenY(ey);
      if (tag === "projectile") {
        ctx.fillStyle = "#fde047";
        ctx.beginPath(); ctx.arc(scrX, scrY, 5, 0, Math.PI * 2); ctx.fill();
        continue;
      }
      if (tag === "dropped_item") {
        const bob = Math.sin(this.elapsed * 5 + eid) * 3;
        ctx.fillStyle = "#f8fafc";
        ctx.fillRect(scrX - 6, scrY - 6 + bob, 12, 12);
        ctx.strokeStyle = "#38bdf8";
        ctx.strokeRect(scrX - 6, scrY - 6 + bob, 12, 12);
        continue;
      }

      let hw = 0.35, hh = 0.9;
      if (tag === "boss") { hw = 1.4; hh = 1.6; }
      else if (tag === "mob" || tag === "fauna") { hw = 0.45; hh = 0.65; }

      if (isLocal && (camera.stateFlags & KinFlags.GRAPPLING) !== 0 && camera.grappleAnchor) {
        ctx.strokeStyle = "#facc15";
        ctx.lineWidth = 2.5;
        ctx.beginPath();
        ctx.moveTo(scrX, scrY);
        ctx.lineTo(toScreenX(camera.grappleAnchor.x), toScreenY(camera.grappleAnchor.y));
        ctx.stroke();
      }

      const speed = isLocal ? Math.abs(camera.vx || 0) : Math.abs(pose?.vx || 0);
      const facing = isLocal ? Math.cos(camera.yaw || 0) : ((pose?.vx || 1) >= 0 ? 1 : -1);
      this.drawArticulatedCharacter(ctx, scrX, scrY, hw * 2 * tp, hh * 2 * tp, {
        isLocal, tag, facing,
        walkPhase: speed > 0.3 ? this.elapsed * 12 : 0,
        swinging: isLocal && this.swingTimer > 0,
        label: ent[Field.NAME] || tag,
      });
    }

    // Subtle crisp hover tile frame
    if (hoverTile) {
      const px = toScreenX(hoverTile.x), py = toScreenY(hoverTile.y);
      ctx.strokeStyle = "rgba(255,255,255,0.85)";
      ctx.lineWidth = 2;
      ctx.strokeRect(px + 1, py + 1, tp - 2, tp - 2);
    }

    // Particles
    for (const p of this.particles) {
      ctx.fillStyle = p.color;
      ctx.fillRect(toScreenX(p.x) - 2.5, toScreenY(p.y) - 2.5, 5, 5);
    }

    // Floating damage / heal numbers
    ctx.font = "800 14px sans-serif";
    ctx.textAlign = "center";
    for (const ft of this.floatingTexts) {
      ctx.fillStyle = "rgba(0,0,0,0.75)";
      ctx.fillText(ft.text, toScreenX(ft.x) + 1, toScreenY(ft.y) + 1);
      ctx.fillStyle = ft.color;
      ctx.fillText(ft.text, toScreenX(ft.x), toScreenY(ft.y));
    }

    this.renderMinimap(worldState, camera);
  }

  renderMinimap(worldState, camera) {
    if (!this.mctx || !this.minimapCanvas) return;
    const mc = this.mctx;
    const mw = this.minimapCanvas.width, mh = this.minimapCanvas.height;
    mc.fillStyle = "#080d1a";
    mc.fillRect(0, 0, mw, mh);

    const sx = worldState.partitionSx || 16, sy = worldState.partitionSy || 16;
    const scale = 1.5;
    const ox = mw * 0.5 - camera.x * scale;
    const oy = mh * 0.5 - camera.y * scale;

    for (const chunk of worldState.chunks.values()) {
      const l0 = chunk.layers[0];
      if (!l0) continue;
      const bx = chunk.cx * sx, by = chunk.cy * sy;
      for (let ly = 0; ly < sy; ly += 2) {
        for (let lx = 0; lx < sx; lx += 2) {
          const cid = l0[linearIndex(lx, ly, 0, sx, sy)];
          if (cid === 0) continue;
          mc.fillStyle = this.cellPalette.get(cid)?.color || "#64748b";
          mc.fillRect(ox + (bx + lx) * scale, oy + (by + ly) * scale, 2.6, 2.6);
        }
      }
    }
    mc.fillStyle = "#fbbf24";
    mc.fillRect(mw * 0.5 - 2.5, mh * 0.5 - 2.5, 5, 5);
  }

  dispose() {}
}
