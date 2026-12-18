import { MutationOp, bigIntToSafeNumber, decodeWlc4Chunk, linearIndex, unpackFluid } from "./wlst_codec.js";

// Field bindings for this extension’s entity classes.
export const Field = Object.freeze({
  CLASS_TAG: 1,
  ALIVE: 2,
  NAME: 3,
  SUB_KIND: 4,
  WORLD_TICK: 15,
  DAY_TIME: 16,
  WEATHER: 17,
  GRAVITY_SCALE: 18,
  AWAKENED_MODE: 23,
  RECENT_CHAT: 26,
  RECENT_AUDIO_CUE: 27,
  POS_X: 30,
  POS_Y: 31,
  POS_Z: 32,
  GAME_MODE: 45,
  HP: 50,
  MAX_HP: 51,
  MANA: 52,
  MAX_MANA: 53,
  HUNGER: 54,
  MAX_HUNGER: 55,
  BREATH: 56,
  DEFENSE: 58,
  WING_TICKS: 61,
  XP: 62,
  LEVEL: 63,
  STATUS_EFFECTS: 65,
  ARMOR_SET_BONUS: 66,
  CURRENCY_COPPER: 73,
  ITEM_ID: 80,
  ITEM_COUNT: 81,
  ITEM_DURABILITY: 82,
  ITEM_PREFIX: 83,
  CELL_X: 90,
  CELL_Y: 91,
  CELL_Z: 92,
  SMELT_PROGRESS: 93,
  FUEL_TICKS: 94,
  FUEL_MAX: 95,
  BOSS_PHASE: 112,
  HAPPINESS: 129,
});

export const Relation = Object.freeze({
  CONTAINS: 1001,
  EQUIPPED: 1002,
});

function chunkKey(cx, cy, cz) {
  return `${cx},${cy},${cz}`;
}

function divFloor(a, b) {
  return Math.floor(a / b);
}

export class WorldClientState {
  constructor() {
    this.reset();
  }

  reset() {
    this.worldKey = "";
    this.worldId = "";
    this.branchId = "main";
    this.manifest = null;
    this.dimensions = 0;
    this.is3d = false;
    this.partitionSx = 16;
    this.partitionSy = 16;
    this.partitionSz = 16;
    this.worldRevision = 0;
    this.worldTime = 0;
    this.localActorId = 0;
    this.chunks = new Map();
    this.entities = new Map();
    this.relations = [];
    this.remotePoses = new Map();
    this.authority = {
      dayTime: 0.25,
      weather: "clear",
      gravityScale: 1.0,
      awakenedMode: false,
      worldTick: 0,
      recentChat: "",
      recentAudioCue: "",
    };
    this.cellById = new Map();
    this.itemById = new Map();
    this.wallById = new Map();
  }

  loadManifest(manifest) {
    this.manifest = manifest;
    this.worldKey = manifest.world_key || this.worldKey;
    this.worldId = manifest.world_id || "";
    this.branchId = manifest.branch_id || "main";
    this.dimensions = Number(manifest.dimensions ?? 0);
    this.is3d = this.dimensions === 3;
    const cs = Array.isArray(manifest.chunk_size) ? manifest.chunk_size : [16, 16, 16];
    this.partitionSx = Number(cs[0] || 16);
    this.partitionSy = Number(cs[1] || 16);
    this.partitionSz = Number(cs[2] || (this.is3d ? 16 : 1));
    this.worldRevision = bigIntToSafeNumber(manifest.revision ?? 0);
    this.worldTime = bigIntToSafeNumber(manifest.world_time ?? 0);
    if (manifest.rules) {
      this.authority.gravityScale = Number(manifest.rules.gravity_scale ?? 1.0);
      this.authority.dayTime = Number(manifest.rules.day_time ?? 0.25);
      this.authority.weather = String(manifest.rules.weather ?? "clear");
      this.authority.awakenedMode = Boolean(manifest.rules.awakened_mode);
    }
    this.cellById.clear();
    for (const c of manifest?.catalog?.cells ?? []) this.cellById.set(c.id >>> 0, c);
    this.itemById.clear();
    for (const it of manifest?.catalog?.items ?? []) this.itemById.set(it.id >>> 0, it);
    this.wallById.clear();
    for (const w of manifest?.catalog?.walls ?? []) this.wallById.set(w.id >>> 0, w);
  }

  getCellAt(wx, wy, wz, layer = 0) {
    if (this.dimensions === 0) return 0;
    const sx = this.partitionSx;
    const sy = this.partitionSy;
    const sz = this.is3d ? this.partitionSz : 1;
    const cx = divFloor(wx, sx);
    const cy = divFloor(wy, sy);
    const cz = this.is3d ? divFloor(wz, sz) : 0;
    const ch = this.chunks.get(chunkKey(cx, cy, cz));
    if (!ch || !ch.layers[layer]) return 0;
    const lx = wx - cx * sx;
    const ly = wy - cy * sy;
    const lz = this.is3d ? (wz - cz * sz) : 0;
    if (lx < 0 || lx >= sx || ly < 0 || ly >= sy || lz < 0 || lz >= sz) return 0;
    return ch.layers[layer][linearIndex(lx, ly, lz, sx, sy)] >>> 0;
  }

  queryCollisionCell(wx, wy, wz = 0) {
    const cid = this.getCellAt(wx, wy, wz, 0);
    const meta = this.cellById.get(cid);
    const fluidPacked = this.getCellAt(wx, wy, wz, 2);
    const fl = fluidPacked ? unpackFluid(fluidPacked) : { fluidId: 0, level: 0 };
    return {
      solid: Boolean(meta?.solid),
      platform: Boolean(meta?.platform),
      climbable: Boolean(meta?.climbable),
      fluid: Boolean(meta?.liquid || fl.level > 0),
    };
  }

  getLocalActor() {
    return this.entities.get(this.localActorId) || null;
  }

  getInventoryStacks(ownerEid) {
    const out = [];
    for (const rel of this.relations) {
      if (rel.srcEntity !== ownerEid) continue;
      if (rel.typeId !== Relation.CONTAINS && rel.typeId !== Relation.EQUIPPED) continue;
      const st = this.entities.get(rel.dstEntity);
      if (!st) continue;
      const itemId = Number(st[Field.ITEM_ID] ?? 0);
      const count = Number(st[Field.ITEM_COUNT] ?? 0);
      if (itemId <= 0 || count <= 0) continue;
      out.push({
        entityId: rel.dstEntity,
        relationType: rel.typeId,
        slot: rel.slotOrChannel,
        itemId,
        count,
        durability: Number(st[Field.ITEM_DURABILITY] ?? 0),
        prefix: String(st[Field.ITEM_PREFIX] ?? ""),
        meta: this.itemById.get(itemId) || null,
      });
    }
    out.sort((a, b) => a.slot - b.slot);
    return out;
  }

  applyHello(msg) {
    this.is3d = msg.is3d;
    if (msg.partitionSx > 0) this.partitionSx = msg.partitionSx;
    if (msg.partitionSy > 0) this.partitionSy = msg.partitionSy;
    if (msg.partitionSz > 0) this.partitionSz = msg.partitionSz;
    this.localActorId = msg.participantEntityId;
    this.worldRevision = msg.worldRevision;
    this.worldTime = msg.worldTime;
  }

  get cellsPerChunk() {
    return this.partitionSx * this.partitionSy * (this.is3d ? this.partitionSz : 1);
  }

  loadPartition(p) {
    const layers = [null, null, null, null];
    const size = this.cellsPerChunk;
    for (let i = 0; i < layers.length; i++) {
      if (p.encodedLayers[i]) layers[i] = decodeWlc4Chunk(p.encodedLayers[i], size);
    }
    const key = chunkKey(p.cx, p.cy, p.cz);
    this.chunks.set(key, { cx:p.cx, cy:p.cy, cz:p.cz, revision:p.partitionRevision, layers });
    return key;
  }

  patchPartition(p) {
    const key = chunkKey(p.cx, p.cy, p.cz);
    const chunk = this.chunks.get(key);
    if (!chunk) return null;
    for (const edit of p.edits) {
      if (edit.layer >= chunk.layers.length) continue;
      const layer = chunk.layers[edit.layer] ??= new Uint32Array(this.cellsPerChunk);
      if (edit.linearIndex < layer.length) layer[edit.linearIndex] = edit.value >>> 0;
    }
    chunk.revision = p.partitionRevision;
    return key;
  }

  unloadPartition({cx,cy,cz}) {
    const key = chunkKey(cx,cy,cz);
    this.chunks.delete(key);
    return key;
  }

  applyEntityDelta(msg) {
    let chat = null;
    for (const eid of msg.leaveEntities) {
      this.entities.delete(eid);
      this.remotePoses.delete(eid);
    }
    for (const eid of msg.enterEntities) {
      if (!this.entities.has(eid)) this.entities.set(eid, {});
    }

    const prevHpByEntity = new Map();
    for (const m of msg.mutations) {
      let ent = this.entities.get(m.entity);
      if (!ent) { ent = {}; this.entities.set(m.entity, ent); }
      if (m.fieldId === Field.HP && !prevHpByEntity.has(m.entity) && ent[Field.HP] !== undefined) {
        prevHpByEntity.set(m.entity, Number(ent[Field.HP]));
      }
      if (m.op === MutationOp.ADD && typeof ent[m.fieldId] === "number" && typeof m.value === "number") {
        ent[m.fieldId] += m.value;
      } else {
        ent[m.fieldId] = m.value;
      }

      if (m.entity === 10 || ent[Field.CLASS_TAG] === "world_authority") {
        if (m.fieldId === Field.DAY_TIME) this.authority.dayTime = Number(ent[Field.DAY_TIME]);
        if (m.fieldId === Field.WEATHER) this.authority.weather = String(ent[Field.WEATHER]);
        if (m.fieldId === Field.GRAVITY_SCALE) this.authority.gravityScale = Number(ent[Field.GRAVITY_SCALE]);
        if (m.fieldId === Field.AWAKENED_MODE) this.authority.awakenedMode = Boolean(ent[Field.AWAKENED_MODE]);
        if (m.fieldId === Field.WORLD_TICK) this.authority.worldTick = Number(ent[Field.WORLD_TICK]);
        if (m.fieldId === Field.RECENT_CHAT && ent[Field.RECENT_CHAT] && ent[Field.RECENT_CHAT] !== this.authority.recentChat) {
          this.authority.recentChat = String(ent[Field.RECENT_CHAT]);
          (chat ??= []).push(this.authority.recentChat);
        }
        if (m.fieldId === Field.RECENT_AUDIO_CUE && ent[Field.RECENT_AUDIO_CUE] && ent[Field.RECENT_AUDIO_CUE] !== this.authority.recentAudioCue) {
          this.authority.recentAudioCue = String(ent[Field.RECENT_AUDIO_CUE]);
        }
      }
    }

    if (msg.activeRelations) this.relations = msg.activeRelations;
    return { prevHpByEntity, chat };
  }
}
