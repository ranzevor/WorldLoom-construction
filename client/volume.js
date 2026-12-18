import {port,mounted} from "/play/sdk/v1/ports.js";
// WorldLoom Manifest-Driven 3D Voxel Renderer (WebGL2 with procedural pixel-art texture atlas,
// sky dome + sun/moon + clouds, per-vertex AO, atmospheric distance fog, wireframe block outline,
// and articulated voxel entities — driven 100% by GET /api/v1/worlds/{key}/manifest).

import { linearIndex, unpackFluid, unpackSignalLight } from "./wlst_codec.js";
import { Field } from "./world-state.js";
import { SpatialGame } from "./spatial-game.js";
import { clamp } from "./movement.js";
import { Movement3D } from "./movement3d.js";

export const stylesheet = new URL("./spatial.css", import.meta.url);

export function createGame(context) {
  return new VoxelGame(context);
}

class VoxelGame extends SpatialGame {
  constructor(context) {
    super(context, new Movement3D());
    port("viewport").insertAdjacentHTML("beforeend", '<div id="crosshair"></div>');
    this.engine = new Engine3D(this.dom.canvas, context.manifest);
    this.dom.playHint.textContent = context.manifest.hud_schema.hint||"";
  }

  get hideHint() { return document.pointerLockElement === this.dom.canvas; }

  mouseMove(e) {
    if (document.pointerLockElement !== this.dom.canvas) return;
    this.predictor.yaw += e.movementX * this.bindings.look_x;
    this.predictor.pitch = clamp(this.predictor.pitch + e.movementY * this.bindings.look_y, -1.52, 1.52);
  }

  handleCanvasClick(button) {
    if (document.pointerLockElement !== this.dom.canvas) {
      this.dom.canvas.requestPointerLock?.();
      return;
    }
    super.handleCanvasClick(button);
  }

  target(cam) {
    const eye = [cam.x, cam.y + 0.65, cam.z];
    return this.engine.raycast(eye, cam.yaw, cam.pitch, 6.0, (x,y,z) => this.state.getCellAt(x,y,z,0));
  }

  direction() {
    const {yaw, pitch} = this.predictor;
    return [Math.sin(yaw) * Math.cos(pitch), Math.sin(pitch), -Math.cos(yaw) * Math.cos(pitch)];
  }

  interact(button, sel, itemId) {
    if (button === 0) {
      if (this.hoverTarget) {
        this.sendSpatialAction(1, this.hoverTarget.x, this.hoverTarget.y, this.hoverTarget.z, this.hoverTarget.face, 0, itemId);
      } else {
        const p = this.predictor.visualPose();
        this.sendSpatialAction(6, Math.floor(p.x), Math.floor(p.y), Math.floor(p.z), 0, 0, itemId);
      }
    } else if (button === 2 && this.hoverTarget) {
      const cellMeta = this.state.cellById.get(this.hoverTarget.cellId);
      if (itemId && itemId === this.state.manifest?.catalog?.flint_item) {
        const { x, y, z } = this.hoverTarget;
        this.dispatchRestAction({ action_type: "spatial_edit", payload: { op: "ignite", x, y, z } });
      } else if (cellMeta?.block_entity_kind === "bed") {
        const { x, y, z } = this.hoverTarget;
        this.dispatchRestAction({ action_type: "spatial_edit", payload: { op: "interact", x, y, z } });
      } else if (cellMeta?.interactive) {
        this.sendSpatialAction(3, this.hoverTarget.x, this.hoverTarget.y, this.hoverTarget.z, this.hoverTarget.face, 0, 0);
      } else if (sel?.meta?.place_cell) {
        this.sendSpatialAction(2, this.hoverTarget.prevX, this.hoverTarget.prevY, this.hoverTarget.prevZ, this.hoverTarget.face, 0, itemId);
      } else if (sel) {
        this.sendContainerAction(6, 0, sel.slot, sel.slot, itemId);
      }
    }
  }
}

function hexToRgb255(hex, fallback = [140, 165, 198]) {
  if (typeof hex !== "string") return fallback;
  const clean = hex.replace("#", "").trim();
  if (clean.length !== 6) return fallback;
  const n = parseInt(clean, 16);
  if (!Number.isFinite(n)) return fallback;
  return [(n >> 16) & 255, (n >> 8) & 255, n & 255];
}

function clamp255(v) {
  return v < 0 ? 0 : (v > 255 ? 255 : (v | 0));
}

function hash2i(x, y, s) {
  let h = Math.imul(x + 37, 374761393) ^ Math.imul(y + 91, 668265263) ^ Math.imul(s + 17, 2147483647);
  h = Math.imul(h ^ (h >>> 13), 1274126177);
  return ((h ^ (h >>> 16)) >>> 0) / 4294967295;
}

function mat4Perspective(fovRad, aspect, near, far) {
  const f = 1.0 / Math.tan(fovRad * 0.5);
  const nf = 1.0 / (near - far);
  const out = new Float32Array(16);
  out[0] = f / Math.max(aspect, 0.01);
  out[5] = f;
  out[10] = (far + near) * nf;
  out[11] = -1;
  out[14] = 2 * far * near * nf;
  return out;
}

function mat4LookAt(eye, center, up) {
  let zx = eye[0] - center[0], zy = eye[1] - center[1], zz = eye[2] - center[2];
  let len = Math.hypot(zx, zy, zz) || 1;
  zx /= len; zy /= len; zz /= len;
  let xx = up[1] * zz - up[2] * zy;
  let xy = up[2] * zx - up[0] * zz;
  let xz = up[0] * zy - up[1] * zx;
  len = Math.hypot(xx, xy, xz) || 1;
  xx /= len; xy /= len; xz /= len;
  const yx = zy * xz - zz * xy;
  const yy = zz * xx - zx * xz;
  const yz = zx * xy - zy * xx;
  const out = new Float32Array(16);
  out[0] = xx; out[1] = yx; out[2] = zx; out[3] = 0;
  out[4] = xy; out[5] = yy; out[6] = zy; out[7] = 0;
  out[8] = xz; out[9] = yz; out[10] = zz; out[11] = 0;
  out[12] = -(xx * eye[0] + xy * eye[1] + xz * eye[2]);
  out[13] = -(yx * eye[0] + yy * eye[1] + yz * eye[2]);
  out[14] = -(zx * eye[0] + zy * eye[1] + zz * eye[2]);
  out[15] = 1;
  return out;
}

function mat4Mul(a, b) {
  const out = new Float32Array(16);
  for (let c = 0; c < 4; c++) {
    for (let r = 0; r < 4; r++) {
      out[c * 4 + r] =
        a[0 * 4 + r] * b[c * 4 + 0] +
        a[1 * 4 + r] * b[c * 4 + 1] +
        a[2 * 4 + r] * b[c * 4 + 2] +
        a[3 * 4 + r] * b[c * 4 + 3];
    }
  }
  return out;
}

// Each face defines 4 CCW vertices, UVs, shade factor, and tangent axes for AO sampling
const FACE_DEFS = [
  // +X (0)
  { dx: 1, dy: 0, dz: 0, shade: 0.86, isTop: false,
    verts: [[1,0,0],[1,1,0],[1,1,1],[1,0,1]], uvs: [[1,1],[1,0],[0,0],[0,1]] },
  // -X (1)
  { dx: -1, dy: 0, dz: 0, shade: 0.78, isTop: false,
    verts: [[0,0,1],[0,1,1],[0,1,0],[0,0,0]], uvs: [[1,1],[1,0],[0,0],[0,1]] },
  // +Y (2) Top
  { dx: 0, dy: 1, dz: 0, shade: 1.0, isTop: true,
    verts: [[0,1,1],[1,1,1],[1,1,0],[0,1,0]], uvs: [[0,1],[1,1],[1,0],[0,0]] },
  // -Y (3) Bottom
  { dx: 0, dy: -1, dz: 0, shade: 0.56, isTop: false,
    verts: [[0,0,0],[1,0,0],[1,0,1],[0,0,1]], uvs: [[0,0],[1,0],[1,1],[0,1]] },
  // +Z (4)
  { dx: 0, dy: 0, dz: 1, shade: 0.92, isTop: false,
    verts: [[1,0,1],[1,1,1],[0,1,1],[0,0,1]], uvs: [[1,1],[1,0],[0,0],[0,1]] },
  // -Z (5)
  { dx: 0, dy: 0, dz: -1, shade: 0.74, isTop: false,
    verts: [[0,0,0],[0,1,0],[1,1,0],[1,0,0]], uvs: [[1,1],[1,0],[0,0],[0,1]] },
];

for (const face of FACE_DEFS) {
  const normal = [face.dx, face.dy, face.dz];
  const [u, v] = [0, 1, 2].filter(axis => normal[axis] === 0);
  face.aoSamples = face.verts.map(corner => {
    const sideU = [...normal], sideV = [...normal], diagonal = [...normal];
    sideU[u] = diagonal[u] = corner[u] * 2 - 1;
    sideV[v] = diagonal[v] = corner[v] * 2 - 1;
    return [sideU, sideV, diagonal];
  });
}

const CHUNK_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in float a_shade;
layout(location = 3) in vec3 a_light;
uniform mat4 u_mvp;
uniform vec3 u_cam_pos;
uniform float u_ambient;
out vec2 v_uv;
out vec3 v_lit;
out float v_dist;
void main() {
  gl_Position = u_mvp * vec4(a_pos, 1.0);
  v_uv = a_uv;
  v_lit = max(vec3(u_ambient), a_light) * a_shade;
  v_dist = length(a_pos - u_cam_pos);
}`;

const CHUNK_FS = `#version 300 es
precision mediump float;
uniform sampler2D u_atlas;
uniform vec3 u_fog_color;
uniform float u_fog_start;
uniform float u_fog_end;
in vec2 v_uv;
in vec3 v_lit;
in float v_dist;
out vec4 o_color;
void main() {
  vec4 tex = texture(u_atlas, v_uv);
  if (tex.a < 0.08) discard;
  vec3 col = tex.rgb * v_lit;
  float fog = clamp((v_dist - u_fog_start) / max(1.0, u_fog_end - u_fog_start), 0.0, 1.0);
  fog = fog * fog;
  o_color = vec4(mix(col, u_fog_color, fog), tex.a);
}`;

const FLAT_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_col;
uniform mat4 u_mvp;
out vec3 v_col;
void main() {
  gl_Position = u_mvp * vec4(a_pos, 1.0);
  v_col = a_col;
}`;

const FLAT_FS = `#version 300 es
precision mediump float;
in vec3 v_col;
out vec4 o_color;
void main() {
  o_color = vec4(v_col, 1.0);
}`;

const SKY_VS = `#version 300 es
precision highp float;
const vec2 POS[3] = vec2[3](vec2(-1.0,-1.0), vec2(3.0,-1.0), vec2(-1.0,3.0));
out vec2 v_ndc;
void main() {
  v_ndc = POS[gl_VertexID];
  gl_Position = vec4(v_ndc, 0.9999, 1.0);
}`;

const SKY_FS = `#version 300 es
precision mediump float;
uniform vec3 u_zenith;
uniform vec3 u_horizon;
uniform vec3 u_ground_haze;
uniform vec3 u_sun_dir;
uniform float u_pitch;
uniform float u_yaw;
uniform float u_aspect;
uniform float u_sun_vis;
in vec2 v_ndc;
out vec4 o_color;
void main() {
  float tanFov = 0.7002;
  vec3 fwd = vec3(cos(u_pitch)*sin(u_yaw), sin(u_pitch), -cos(u_pitch)*cos(u_yaw));
  vec3 right = normalize(cross(fwd, vec3(0.0, 1.0, 0.0)));
  vec3 up = cross(right, fwd);
  vec3 dir = normalize(fwd + right * (v_ndc.x * tanFov * u_aspect) + up * (v_ndc.y * tanFov));
  float elev = clamp(dir.y, -1.0, 1.0);
  vec3 col = elev >= 0.0
    ? mix(u_horizon, u_zenith, pow(elev, 0.55))
    : mix(u_horizon, u_ground_haze, clamp(-elev * 2.5, 0.0, 1.0));
  float sdot = dot(dir, normalize(u_sun_dir));
  if (sdot > 0.994 && u_sun_vis > 0.1) {
    col = mix(col, vec3(1.0, 0.96, 0.82), smoothstep(0.994, 0.9985, sdot) * u_sun_vis);
  } else if (sdot > 0.85 && u_sun_vis > 0.1) {
    col += vec3(0.28, 0.18, 0.08) * pow((sdot - 0.85) / 0.15, 2.0) * u_sun_vis;
  }
  o_color = vec4(col, 1.0);
}`;

const ATLAS_GRID = 16; // 16x16 tiles = 256 tile slots
const TILE_PX = 16;

function paintProceduralTile(data, atlasW, tileIdx, rgb, cellMeta, isSideGrass = false) {
  const tx = (tileIdx % ATLAS_GRID) * TILE_PX;
  const ty = Math.floor(tileIdx / ATLAS_GRID) * TILE_PX;
  const texture=cellMeta?.texture;
  const seed=(cellMeta?.id||tileIdx)*131+(isSideGrass?777:0);
  const isWood=["bark","wood","planks"].includes(texture);
  const isBrick=texture==="stone",isOre=texture==="ore",isLeaf=texture==="leaf";
  const isLight=texture==="light" || (cellMeta?.light_r||0)+(cellMeta?.light_g||0)+(cellMeta?.light_b||0)>0;
  const isLiquid=Boolean(cellMeta?.liquid);
  const isGlass=texture==="smooth" && !isLiquid;

  for (let py = 0; py < TILE_PX; py++) {
    for (let px = 0; px < TILE_PX; px++) {
      let r = rgb[0], g = rgb[1], b = rgb[2], a = isLiquid ? 198 : (isGlass ? 175 : 255);
      const n = hash2i(px, py, seed);
      let delta = (n - 0.5) * 28;

      if (isSideGrass) {
        const drip = 3 + Math.floor(hash2i(px, 0, seed) * 4);
        if (py < drip) {
          delta = (n - 0.5) * 24;
        } else {
          // Earthy dirt side below grass cap
          r = 132; g = 88; b = 52;
          delta = (n - 0.5) * 32;
        }
      } else if (isWood) {
        const grain = texture==="planks"
          ? (((py % 4 === 0) ? -28 : ((px + py * 3) % 7 === 0 ? -10 : 8)) + (n - 0.5) * 14)
          : (((px % 3 === 0) ? -18 : 6) + (n - 0.5) * 16);
        delta = grain;
      } else if (isBrick) {
        const mortar = (py % 4 === 0) || ((px + (Math.floor(py / 4) % 2) * 4) % 8 === 0);
        delta = mortar ? -36 : (n - 0.5) * 22;
      } else if (isOre) {
        const fleck = hash2i(Math.floor(px / 2), Math.floor(py / 2), seed + 55);
        if (fleck > 0.78) {
          r = clamp255(rgb[0] * 1.35 + 45);
          g = clamp255(rgb[1] * 1.35 + 45);
          b = clamp255(rgb[2] * 1.35 + 45);
          delta = 0;
        } else {
          r = 118; g = 122; b = 130;
          delta = (n - 0.5) * 28;
        }
      } else if (isLeaf) {
        delta = (n - 0.5) * 44;
        if (n < 0.16) delta -= 28;
      } else if (isLiquid) {
        const wave = Math.sin((px * 0.75) + (py * 0.45)) * 18;
        delta = wave + (n - 0.5) * 12;
      } else if (isLight) {
        const dist = Math.hypot(px - 7.5, py - 7.5) / 10.5;
        delta = (1 - dist) * 58 - 12;
      } else if (isGlass) {
        const rim = px === 0 || py === 0 || px === 15 || py === 15;
        const streak = (px + py === 8 || px + py === 9) && px > 2 && px < 11;
        delta = rim ? 35 : (streak ? 55 : -10);
      } else {
        // Subtle bevel on edges for crisp voxel readability
        if (px === 0 || py === 0) delta += 10;
        else if (px === 15 || py === 15) delta -= 12;
      }

      const off = ((ty + py) * atlasW + (tx + px)) * 4;
      data[off] = clamp255(r + delta);
      data[off + 1] = clamp255(g + delta);
      data[off + 2] = clamp255(b + delta);
      data[off + 3] = a;
    }
  }
}

export class Engine3D {
  constructor(canvas, manifest) {
    this.canvas = canvas;
    this.manifest = manifest;
    this.cellPalette = new Map();
    this.tileIndexMap = new Map(); // cellId -> { topTile, sideTile, bottomTile }
    this.chunkMeshes = new Map();
    this.dirtyChunks = new Set();
    this.particles = [];
    this.miningHit = null;
    this.floatingTexts = [];
    this.gl = null;
    this.ctx2d = null;
    this.chunkProg = null;
    this.flatProg = null;
    this.skyProg = null;
    this.atlasTex = null;
    this.dynVao = null;
    this.dynVbo = null;
    this.lineVao = null;
    this.lineVbo = null;
    this.skyVao = null;
    this.elapsed = 0;

    this.buildPalette(manifest);
    this.initContext();
  }

  buildPalette(manifest) {
    this.cellPalette.clear();
    this.tileIndexMap.clear();
    this.fluids=manifest.hud_schema.fluids||[];
    const cells = manifest?.catalog?.cells ?? [];
    for (const c of cells) {
      this.cellPalette.set(c.id >>> 0, {
        id: c.id >>> 0,
        texture:manifest.hud_schema.textures?.cells?.[c.id],
        key: c.key || "",
        rgb: hexToRgb255(c.color_hex),
        solid: !!c.solid,
        transparent: !!c.transparent,
        liquid: !!c.liquid,
        flammable: !!c.flammable,
        interactive: !!c.interactive,
        light_r: c.light_r || 0,
        light_g: c.light_g || 0,
        light_b: c.light_b || 0,
        name: c.name || c.key || String(c.id),
      });
    }
  }

  buildAtlasTexture(gl) {
    const atlasW = ATLAS_GRID * TILE_PX;
    const pixels = new Uint8Array(atlasW * atlasW * 4);
    let nextSlot = 1;
    // Slot 0 = fallback neutral stone
    paintProceduralTile(pixels, atlasW, 0, [148, 163, 184], { id: 0, key: "stone" });

    this.fluids.slice(0,4).forEach((color,i)=>
      paintProceduralTile(pixels,atlasW,248+i,hexToRgb255(color),{id:248+i,liquid:true}));

    for (const [cid, meta] of this.cellPalette.entries()) {
      if (cid === 0 || nextSlot >= 244) continue;
      const topSlot = nextSlot++;
      paintProceduralTile(pixels, atlasW, topSlot, meta.rgb, meta, false);
      let sideSlot = topSlot;
      let bottomSlot = topSlot;
      if (meta.texture==="grass" && nextSlot<244) {
        sideSlot = nextSlot++;
        paintProceduralTile(pixels, atlasW, sideSlot, meta.rgb, meta, true);
        bottomSlot = nextSlot < 244 ? nextSlot++ : sideSlot;
        paintProceduralTile(pixels, atlasW, bottomSlot, [132, 88, 52], { id: cid + 500, key: "dirt" }, false);
      }
      this.tileIndexMap.set(cid, { top: topSlot, side: sideSlot, bottom: bottomSlot });
    }

    const tex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, tex);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, atlasW, atlasW, 0, gl.RGBA, gl.UNSIGNED_BYTE, pixels);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.bindTexture(gl.TEXTURE_2D, null);
    return tex;
  }

  initContext() {
    try {
      const gl = this.canvas.getContext("webgl2", { antialias: true, alpha: false });
      if (!gl) throw new Error("WebGL2 unavailable");
      this.gl = gl;
      const link = (vs, fs) => {
        const comp = (t, src) => {
          const sh = gl.createShader(t);
          gl.shaderSource(sh, src);
          gl.compileShader(sh);
          if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(sh));
          return sh;
        };
        const p = gl.createProgram();
        gl.attachShader(p, comp(gl.VERTEX_SHADER, vs));
        gl.attachShader(p, comp(gl.FRAGMENT_SHADER, fs));
        gl.linkProgram(p);
        if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(p));
        return p;
      };
      this.chunkProg = link(CHUNK_VS, CHUNK_FS);
      this.flatProg = link(FLAT_VS, FLAT_FS);
      this.skyProg = link(SKY_VS, SKY_FS);
      this.atlasTex = this.buildAtlasTexture(gl);

      this.uChunk = {
        mvp: gl.getUniformLocation(this.chunkProg, "u_mvp"),
        cam: gl.getUniformLocation(this.chunkProg, "u_cam_pos"),
        amb: gl.getUniformLocation(this.chunkProg, "u_ambient"),
        atlas: gl.getUniformLocation(this.chunkProg, "u_atlas"),
        fogCol: gl.getUniformLocation(this.chunkProg, "u_fog_color"),
        fogStart: gl.getUniformLocation(this.chunkProg, "u_fog_start"),
        fogEnd: gl.getUniformLocation(this.chunkProg, "u_fog_end"),
      };
      this.uFlatMvp = gl.getUniformLocation(this.flatProg, "u_mvp");
      this.uSky = {
        zenith: gl.getUniformLocation(this.skyProg, "u_zenith"),
        horizon: gl.getUniformLocation(this.skyProg, "u_horizon"),
        ground: gl.getUniformLocation(this.skyProg, "u_ground_haze"),
        sunDir: gl.getUniformLocation(this.skyProg, "u_sun_dir"),
        pitch: gl.getUniformLocation(this.skyProg, "u_pitch"),
        yaw: gl.getUniformLocation(this.skyProg, "u_yaw"),
        aspect: gl.getUniformLocation(this.skyProg, "u_aspect"),
        sunVis: gl.getUniformLocation(this.skyProg, "u_sun_vis"),
      };

      this.skyVao = gl.createVertexArray();
      this.dynVao = gl.createVertexArray();
      this.dynVbo = gl.createBuffer();
      gl.bindVertexArray(this.dynVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.dynVbo);
      gl.enableVertexAttribArray(0);
      gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 6 * 4, 0);
      gl.enableVertexAttribArray(1);
      gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 6 * 4, 3 * 4);

      this.lineVao = gl.createVertexArray();
      this.lineVbo = gl.createBuffer();
      gl.bindVertexArray(this.lineVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.lineVbo);
      gl.enableVertexAttribArray(0);
      gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 6 * 4, 0);
      gl.enableVertexAttribArray(1);
      gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 6 * 4, 3 * 4);
      gl.bindVertexArray(null);

      gl.enable(gl.DEPTH_TEST);
      gl.enable(gl.CULL_FACE);
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
    } catch {
      this.gl = null;
      this.ctx2d = this.canvas.getContext("2d");
    }
  }

  setupChunkAttribs(gl) {
    const stride = 9 * 4;
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, stride, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 2, gl.FLOAT, false, stride, 3 * 4);
    gl.enableVertexAttribArray(2);
    gl.vertexAttribPointer(2, 1, gl.FLOAT, false, stride, 5 * 4);
    gl.enableVertexAttribArray(3);
    gl.vertexAttribPointer(3, 3, gl.FLOAT, false, stride, 6 * 4);
  }

  markChunkDirty(key) {
    this.dirtyChunks.add(key);
    const parts = key.split(",").map(Number);
    if (parts.length === 3 && parts.every(Number.isFinite)) {
      const [cx, cy, cz] = parts;
      for (let dy = -1; dy <= 1; dy++)
        for (let dz = -1; dz <= 1; dz++)
          for (let dx = -1; dx <= 1; dx++) {
            const neighbor = `${cx + dx},${cy + dy},${cz + dz}`;
            if (this.chunkMeshes.has(neighbor)) this.dirtyChunks.add(neighbor);
          }
    }
  }

  removeChunk(key) {
    this.markChunkDirty(key);
    this.dirtyChunks.delete(key);
    const entry = this.chunkMeshes.get(key);
    if (entry && this.gl) {
      this.gl.deleteVertexArray(entry.vao);
      this.gl.deleteBuffer(entry.vbo);
    }
    this.chunkMeshes.delete(key);
  }

  spawnParticles(x, y, z, colorHex = "#cbd5e1", count = 8) {
    const rgb = hexToRgb255(colorHex).map((v) => v / 255);
    for (let i = 0; i < count; i++) {
      this.particles.push({
        x: x + 0.5, y: y + 0.5, z: z + 0.5,
        vx: (Math.random() - 0.5) * 3.8,
        vy: Math.random() * 3.4 + 0.9,
        vz: (Math.random() - 0.5) * 3.8,
        rgb,
        ttl: 0.45 + Math.random() * 0.25,
      });
    }
    if (this.particles.length > 240) this.particles.splice(0, this.particles.length - 240);
  }

  spawnFloatingText(x, y, z, text, color = "#fca5a5") {
    this.floatingTexts.push({ x, y, z, text, color, ttl: 1.0 });
  }

  raycast(eye, yaw, pitch, maxDist, getCellId) {
    const dx = Math.cos(pitch) * Math.sin(yaw);
    const dy = Math.sin(pitch);
    const dz = -Math.cos(pitch) * Math.cos(yaw);
    let x = Math.floor(eye[0]), y = Math.floor(eye[1]), z = Math.floor(eye[2]);
    const stepX = dx >= 0 ? 1 : -1, stepY = dy >= 0 ? 1 : -1, stepZ = dz >= 0 ? 1 : -1;
    const tDeltaX = dx !== 0 ? Math.abs(1 / dx) : 1e9;
    const tDeltaY = dy !== 0 ? Math.abs(1 / dy) : 1e9;
    const tDeltaZ = dz !== 0 ? Math.abs(1 / dz) : 1e9;
    let tMaxX = dx !== 0 ? ((stepX > 0 ? x + 1 - eye[0] : eye[0] - x) * tDeltaX) : 1e9;
    let tMaxY = dy !== 0 ? ((stepY > 0 ? y + 1 - eye[1] : eye[1] - y) * tDeltaY) : 1e9;
    let tMaxZ = dz !== 0 ? ((stepZ > 0 ? z + 1 - eye[2] : eye[2] - z) * tDeltaZ) : 1e9;
    let dist = 0, nx = 0, ny = 0, nz = 0, face = 2;
    while (dist <= maxDist) {
      const cid = getCellId(x, y, z);
      if (cid !== 0) {
        const info = this.cellPalette.get(cid);
        if (!info || !info.liquid) {
          return { x, y, z, prevX: x + nx, prevY: y + ny, prevZ: z + nz, face, cellId: cid };
        }
      }
      if (tMaxX < tMaxY && tMaxX < tMaxZ) { dist = tMaxX; tMaxX += tDeltaX; x += stepX; nx = -stepX; ny = 0; nz = 0; face = stepX > 0 ? 1 : 0; }
      else if (tMaxY < tMaxZ) { dist = tMaxY; tMaxY += tDeltaY; y += stepY; nx = 0; ny = -stepY; nz = 0; face = stepY > 0 ? 3 : 2; }
      else { dist = tMaxZ; tMaxZ += tDeltaZ; z += stepZ; nx = 0; ny = 0; nz = -stepZ; face = stepZ > 0 ? 5 : 4; }
    }
    return null;
  }

  rebuildChunkMesh(key, worldState) {
    const gl = this.gl;
    if (!gl) return;
    const chunk = worldState.chunks.get(key);
    if (!chunk) return;
    const { cx, cy, cz, layers } = chunk;
    const sx = worldState.partitionSx, sy = worldState.partitionSy, sz = worldState.partitionSz;
    const l0 = layers[0], l2 = layers[2], l3 = layers[3];
    if (!l0 && !l2) return;

    const verts = [];
    const baseX = cx * sx, baseY = cy * sy, baseZ = cz * sz;
    const tileStep = 1.0 / ATLAS_GRID;
    const uvPad = 0.0012;

    const isOpaqueAt = (wx, wy, wz) => {
      const x = wx - baseX, y = wy - baseY, z = wz - baseZ;
      const cid = x >= 0 && x < sx && y >= 0 && y < sy && z >= 0 && z < sz
        ? (l0?.[linearIndex(x, y, z, sx, sy)] ?? 0) : worldState.getCellAt(wx, wy, wz, 0);
      if (cid === 0) return false;
      const meta = this.cellPalette.get(cid);
      return meta ? (!meta.transparent && meta.solid) : true;
    };

    for (let lz = 0; lz < sz; lz++) {
      for (let ly = 0; ly < sy; ly++) {
        for (let lx = 0; lx < sx; lx++) {
          const idx = linearIndex(lx, ly, lz, sx, sy);
          const cid = l0 ? l0[idx] : 0;
          let slotInfo = null;
          let isFluid = false;
          if (cid !== 0) {
            slotInfo = this.tileIndexMap.get(cid) || { top: 0, side: 0, bottom: 0 };
          } else if (l2 && l2[idx] !== 0) {
            const fl = unpackFluid(l2[idx]);
            if (fl.level > 0) {
              isFluid = true;
              const fSlot = fl.fluidId === 2 ? 249 : (fl.fluidId === 3 ? 250 : (fl.fluidId === 4 ? 251 : 248));
              slotInfo = { top: fSlot, side: fSlot, bottom: fSlot };
            }
          }
          if (!slotInfo) continue;

          const wx = baseX + lx, wy = baseY + ly, wz = baseZ + lz;
          const ownLight = unpackSignalLight(l3 ? l3[idx] : 0).rgb;

          for (let f = 0; f < 6; f++) {
            const fd = FACE_DEFS[f];
            if (isOpaqueAt(wx + fd.dx, wy + fd.dy, wz + fd.dz)) continue;
            if (isFluid && worldState.getCellAt(wx + fd.dx, wy + fd.dy, wz + fd.dz, 2) !== 0) continue;

            const adjacent = unpackSignalLight(worldState.getCellAt(wx + fd.dx, wy + fd.dy, wz + fd.dz, 3)).rgb;
            const localLight = ownLight.map((c, i) => Math.min(1, Math.max(0.32, Math.max(c, adjacent[i]) / 15 * 0.92 + 0.14)));
            const slot = f === 2 ? slotInfo.top : (f === 3 ? slotInfo.bottom : slotInfo.side);
            const u0 = (slot % ATLAS_GRID) * tileStep + uvPad;
            const v0 = Math.floor(slot / ATLAS_GRID) * tileStep + uvPad;
            const uSpan = tileStep - uvPad * 2;

            const v = fd.verts;
            const uv = fd.uvs;
            const ao = [1, 1, 1, 1];
            if (!isFluid) {
              for (let vi = 0; vi < 4; vi++) {
                const [a, b, d] = fd.aoSamples[vi];
                const sideA = isOpaqueAt(wx + a[0], wy + a[1], wz + a[2]);
                const sideB = isOpaqueAt(wx + b[0], wy + b[1], wz + b[2]);
                const occlusion = sideA && sideB ? 3 : Number(sideA) + Number(sideB) +
                  Number(isOpaqueAt(wx + d[0], wy + d[1], wz + d[2]));
                ao[vi] -= occlusion * 0.16;
              }
            }

            const order = ao[0] + ao[2] > ao[1] + ao[3] ? [0, 1, 3, 1, 2, 3] : [0, 1, 2, 0, 2, 3];
            for (const oi of order) {
              const p = v[oi];
              const yOff = (isFluid && p[1] === 1) ? 0.88 : p[1];
              verts.push(
                wx + p[0], wy + yOff, wz + p[2],
                u0 + uv[oi][0] * uSpan, v0 + uv[oi][1] * uSpan,
                fd.shade * ao[oi],
                ...localLight
              );
            }
          }
        }
      }
    }

    let entry = this.chunkMeshes.get(key);
    if (!entry) {
      entry = { vao: gl.createVertexArray(), vbo: gl.createBuffer(), vertexCount: 0 };
      this.chunkMeshes.set(key, entry);
      gl.bindVertexArray(entry.vao);
      gl.bindBuffer(gl.ARRAY_BUFFER, entry.vbo);
      this.setupChunkAttribs(gl);
    } else {
      gl.bindVertexArray(entry.vao);
      gl.bindBuffer(gl.ARRAY_BUFFER, entry.vbo);
    }
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(verts), gl.STATIC_DRAW);
    entry.vertexCount = verts.length / 9;
    gl.bindVertexArray(null);
  }

  pushFlatBox(out, cx, cy, cz, hx, hy, hz, rgb) {
    const x0 = cx - hx, x1 = cx + hx, y0 = cy - hy, y1 = cy + hy, z0 = cz - hz, z1 = cz + hz;
    const faces = [
      { s: 0.86, p: [[x1,y0,z0],[x1,y1,z0],[x1,y1,z1],[x1,y0,z1]] },
      { s: 0.78, p: [[x0,y0,z1],[x0,y1,z1],[x0,y1,z0],[x0,y0,z0]] },
      { s: 1.00, p: [[x0,y1,z1],[x1,y1,z1],[x1,y1,z0],[x0,y1,z0]] },
      { s: 0.56, p: [[x0,y0,z0],[x1,y0,z0],[x1,y0,z1],[x0,y0,z1]] },
      { s: 0.92, p: [[x1,y0,z1],[x1,y1,z1],[x0,y1,z1],[x0,y0,z1]] },
      { s: 0.72, p: [[x0,y0,z0],[x0,y1,z0],[x1,y1,z0],[x1,y0,z0]] },
    ];
    for (const f of faces) {
      const r = rgb[0] * f.s, g = rgb[1] * f.s, b = rgb[2] * f.s;
      for (const v of [f.p[0], f.p[1], f.p[2], f.p[0], f.p[2], f.p[3]]) {
        out.push(v[0], v[1], v[2], r, g, b);
      }
    }
  }

  pushWireBox(out, x0, y0, z0, x1, y1, z1, rgb) {
    const e = [
      [[x0,y0,z0],[x1,y0,z0]], [[x1,y0,z0],[x1,y0,z1]], [[x1,y0,z1],[x0,y0,z1]], [[x0,y0,z1],[x0,y0,z0]],
      [[x0,y1,z0],[x1,y1,z0]], [[x1,y1,z0],[x1,y1,z1]], [[x1,y1,z1],[x0,y1,z1]], [[x0,y1,z1],[x0,y1,z0]],
      [[x0,y0,z0],[x0,y1,z0]], [[x1,y0,z0],[x1,y1,z0]], [[x1,y0,z1],[x1,y1,z1]], [[x0,y0,z1],[x0,y1,z1]],
    ];
    for (const [a, b] of e) {
      out.push(a[0], a[1], a[2], rgb[0], rgb[1], rgb[2], b[0], b[1], b[2], rgb[0], rgb[1], rgb[2]);
    }
  }

  showMiningHit(hit) {
    this.miningHit = { ...hit, start: this.elapsed };
  }

  render(dt, worldState, camera, targetHit) {
    this.elapsed += dt;
    const w = this.canvas.clientWidth || window.innerWidth;
    const h = this.canvas.clientHeight || window.innerHeight;
    if (this.canvas.width !== w || this.canvas.height !== h) {
      this.canvas.width = w; this.canvas.height = h;
    }

    for (let i = this.particles.length - 1; i >= 0; i--) {
      const p = this.particles[i];
      p.ttl -= dt;
      if (p.ttl <= 0) { this.particles.splice(i, 1); continue; }
      p.vy -= 12 * dt; p.x += p.vx * dt; p.y += p.vy * dt; p.z += p.vz * dt;
    }

    const dayTime = Number(worldState.authority.dayTime ?? 0.25);
    const sunAngle = dayTime * Math.PI * 2;
    const sunY = Math.sin(sunAngle);
    const sunX = Math.cos(sunAngle);
    const sun = Math.max(0.18, sunY * 0.5 + 0.58);
    const storm = worldState.authority.weather === "storm";
    const raining = worldState.authority.weather === "rain" || storm;
    const awakened = !!worldState.authority.awakenedMode;

    const zenith = awakened
      ? [0.16 * sun, 0.08 * sun, 0.28 * sun]
      : [0.13 * sun, 0.42 * sun, 0.82 * sun];
    const horizon = awakened
      ? [0.34 * sun, 0.16 * sun, 0.42 * sun]
      : (raining ? [0.38 * sun, 0.45 * sun, 0.54 * sun] : [0.55 * sun, 0.78 * sun, 0.96 * sun]);
    const groundHaze = [horizon[0] * 0.55, horizon[1] * 0.62, horizon[2] * 0.68];

    if (!this.gl) {
      if (this.ctx2d) {
        const ctx = this.ctx2d;
        ctx.fillStyle = `rgb(${Math.round(horizon[0]*255)},${Math.round(horizon[1]*255)},${Math.round(horizon[2]*255)})`;
        ctx.fillRect(0, 0, w, h);
      }
      return;
    }

    const gl = this.gl;
    let rebuilt = 0;
    for (const key of this.dirtyChunks) {
      this.rebuildChunkMesh(key, worldState);
      this.dirtyChunks.delete(key);
      if (++rebuilt >= 6) break;
    }

    gl.viewport(0, 0, w, h);
    gl.clear(gl.DEPTH_BUFFER_BIT);

    // 1. Sky dome pass (depth off)
    gl.disable(gl.DEPTH_TEST);
    gl.useProgram(this.skyProg);
    gl.uniform3fv(this.uSky.zenith, zenith);
    gl.uniform3fv(this.uSky.horizon, horizon);
    gl.uniform3fv(this.uSky.ground, groundHaze);
    gl.uniform3f(this.uSky.sunDir, sunX, sunY, -0.35);
    gl.uniform1f(this.uSky.pitch, camera.pitch);
    gl.uniform1f(this.uSky.yaw, camera.yaw);
    gl.uniform1f(this.uSky.aspect, w / Math.max(h, 1));
    gl.uniform1f(this.uSky.sunVis, Math.max(0, sunY + 0.15));
    gl.bindVertexArray(this.skyVao);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    gl.enable(gl.DEPTH_TEST);

    // 2. Textured voxel chunks pass
    const eye = [camera.x, camera.y + 0.65, camera.z];
    const fwd = [
      Math.cos(camera.pitch) * Math.sin(camera.yaw),
      Math.sin(camera.pitch),
      -Math.cos(camera.pitch) * Math.cos(camera.yaw),
    ];
    const center = [eye[0] + fwd[0], eye[1] + fwd[1], eye[2] + fwd[2]];
    const proj = mat4Perspective((70 * Math.PI) / 180, w / Math.max(h, 1), 0.1, 180.0);
    const view = mat4LookAt(eye, center, [0, 1, 0]);
    const vp = mat4Mul(proj, view);

    gl.useProgram(this.chunkProg);
    gl.uniformMatrix4fv(this.uChunk.mvp, false, vp);
    gl.uniform3fv(this.uChunk.cam, eye);
    gl.uniform1f(this.uChunk.amb, Math.max(0.32, sun * (raining ? 0.76 : 1.0)));
    gl.uniform3fv(this.uChunk.fogCol, horizon);
    gl.uniform1f(this.uChunk.fogStart, 24.0);
    gl.uniform1f(this.uChunk.fogEnd, 64.0);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, this.atlasTex);
    gl.uniform1i(this.uChunk.atlas, 0);

    for (const entry of this.chunkMeshes.values()) {
      if (entry.vertexCount <= 0) continue;
      gl.bindVertexArray(entry.vao);
      gl.drawArrays(gl.TRIANGLES, 0, entry.vertexCount);
    }

    // 3. Articulated voxel entities + particles
    const dyn = [];
    for (const [eid, ent] of worldState.entities.entries()) {
      if (eid === worldState.localActorId) continue;
      const tag = ent[Field.CLASS_TAG];
      if (!tag || tag === "world_authority" || tag === "chunk" || tag === "item_stack" || tag === "block_entity") continue;
      const pose = worldState.remotePoses.get(eid);
      const ex = pose ? pose.x : Number(ent[Field.POS_X] ?? 0);
      const ey = pose ? pose.y : Number(ent[Field.POS_Y] ?? 0);
      const ez = pose ? pose.z : Number(ent[Field.POS_Z] ?? 0);
      if (!Number.isFinite(ex) || !Number.isFinite(ey) || !Number.isFinite(ez)) continue;
      const bob = Math.sin(this.elapsed * 4.0 + eid) * 0.05;
      if (tag === "boss") {
        this.pushFlatBox(dyn, ex, ey + 0.1 + bob, ez, 0.9, 1.1, 0.9, [0.85, 0.18, 0.28]);
        this.pushFlatBox(dyn, ex, ey + 1.45 + bob, ez, 0.55, 0.55, 0.55, [0.98, 0.76, 0.22]);
      } else if (tag === "npc" || tag === "player") {
        const bodyCol = tag === "npc" ? [0.22, 0.78, 0.48] : [0.22, 0.68, 0.96];
        this.pushFlatBox(dyn, ex, ey - 0.5, ez, 0.24, 0.4, 0.2, [0.24, 0.32, 0.48]);
        this.pushFlatBox(dyn, ex, ey + 0.12, ez, 0.28, 0.34, 0.22, bodyCol);
        this.pushFlatBox(dyn, ex, ey + 0.64, ez, 0.24, 0.24, 0.24, [0.95, 0.80, 0.66]);
      } else if (tag === "mob" || tag === "fauna") {
        const col = tag === "fauna" ? [0.86, 0.82, 0.72] : [0.94, 0.38, 0.16];
        this.pushFlatBox(dyn, ex, ey - 0.2, ez, 0.36, 0.4, 0.44, col);
        this.pushFlatBox(dyn, ex, ey + 0.32, ez + 0.28, 0.22, 0.22, 0.22, [0.98, 0.9, 0.78]);
      } else if (tag === "projectile") {
        this.pushFlatBox(dyn, ex, ey, ez, 0.14, 0.14, 0.14, [0.99, 0.90, 0.28]);
      } else if (tag === "dropped_item") {
        this.pushFlatBox(dyn, ex, ey + 0.2 + bob * 2, ez, 0.18, 0.18, 0.18, [0.86, 0.94, 1.0]);
      }
    }
    for (const p of this.particles) {
      this.pushFlatBox(dyn, p.x, p.y, p.z, 0.06, 0.06, 0.06, p.rgb);
    }

    if (dyn.length > 0) {
      gl.useProgram(this.flatProg);
      gl.uniformMatrix4fv(this.uFlatMvp, false, vp);
      gl.bindVertexArray(this.dynVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.dynVbo);
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(dyn), gl.DYNAMIC_DRAW);
      gl.drawArrays(gl.TRIANGLES, 0, dyn.length / 6);
    }

    const lines = [];
    if (raining) {
      const count = storm ? 96 : 48;
      for (let i = 0; i < count; i++) {
        const x = Math.floor(eye[0]) + (i * 7.19 % 16) - 8;
        const z = Math.floor(eye[2]) + (i * 11.73 % 16) - 8;
        const y = eye[1] + 7 - (this.elapsed * (storm ? 16 : 10) + i * 2.37) % 12;
        if (worldState.getCellAt(Math.floor(x), Math.floor(y), Math.floor(z), 0)) continue;
        lines.push(x, y, z, 0.46, 0.62, 0.84,
                   x + (storm ? 0.21 : 0.04), y - 0.42, z, 0.68, 0.80, 0.91);
      }
    }
    const hit = this.miningHit;
    if (hit && this.elapsed - hit.start < 0.24) {
      const f = FACE_DEFS[hit.face];
      const [p, u, , v] = f.verts;
      const paths = [[0.04,0.80,0.37,0.59], [0.37,0.59,0.49,0.43], [0.49,0.43,0.84,0.10],
                     [0.37,0.59,0.32,0.26], [0.49,0.43,0.68,0.55], [0.68,0.55,0.95,0.49]];
      for (const [a, b, c, d] of paths) {
        for (const [s, t] of [[a, b], [c, d]]) {
          lines.push(hit.x + p[0] + s*(u[0]-p[0]) + t*(v[0]-p[0]) + f.dx*0.012,
                     hit.y + p[1] + s*(u[1]-p[1]) + t*(v[1]-p[1]) + f.dy*0.012,
                     hit.z + p[2] + s*(u[2]-p[2]) + t*(v[2]-p[2]) + f.dz*0.012,
                     0.09, 0.07, 0.06);
        }
      }
    } else {
      this.miningHit = null;
    }
    if (targetHit) {
      const pad = 0.008;
      this.pushWireBox(
        lines,
        targetHit.x - pad, targetHit.y - pad, targetHit.z - pad,
        targetHit.x + 1 + pad, targetHit.y + 1 + pad, targetHit.z + 1 + pad,
        [1.0, 0.96, 0.85]
      );
    }
    if (lines.length) {
      gl.useProgram(this.flatProg);
      gl.uniformMatrix4fv(this.uFlatMvp, false, vp);
      gl.bindVertexArray(this.lineVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.lineVbo);
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(lines), gl.DYNAMIC_DRAW);
      gl.drawArrays(gl.LINES, 0, lines.length / 6);
    }
    gl.bindVertexArray(null);
  }

  dispose() {
    if (this.gl) {
      for (const e of this.chunkMeshes.values()) {
        this.gl.deleteVertexArray(e.vao);
        this.gl.deleteBuffer(e.vbo);
      }
      if (this.atlasTex) this.gl.deleteTexture(this.atlasTex);
      if (this.dynVao) this.gl.deleteVertexArray(this.dynVao);
      if (this.dynVbo) this.gl.deleteBuffer(this.dynVbo);
      if (this.lineVao) this.gl.deleteVertexArray(this.lineVao);
      if (this.lineVbo) this.gl.deleteBuffer(this.lineVbo);
      if (this.skyVao) this.gl.deleteVertexArray(this.skyVao);
      if (this.chunkProg) this.gl.deleteProgram(this.chunkProg);
      if (this.flatProg) this.gl.deleteProgram(this.flatProg);
      if (this.skyProg) this.gl.deleteProgram(this.skyProg);
    }
    this.chunkMeshes.clear();
  }
}
