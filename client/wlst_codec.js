// WorldLoom Spec 26 Binary WebSocket Stream Codec ("WLST"), Palette+RLE ("WLC4"),
// and Schema-Driven State Delta Codec ("WLD3").
// Pure ES module (browser + Node.js compatible), byte-identical with C++
// worldloom::external::WorldStreamCodec, ChunkPaletteRleCodec, SchemaDeltaCodec,
// VarintCodec, and worldloom::protocol::Spec26CRC32.

import {
  FrameType, spec26Crc32, bigIntToSafeNumber, ByteWriter,
  ByteReader, beginWlstFrame, finishWlstFrame, unwrapWlstFrame,
  decodeServerHello, decodeClientHelloSubscribe, decodeClientDeliveryAck,
} from "/play/sdk/v1/stream.js";

// Keep the public codec API available to independent stream clients.
export {
  WLST_MAGIC, WLST_VERSION, FrameType, spec26Crc32,
  encodeZigZag32, decodeZigZag32, encodeZigZag64, decodeZigZag64,
  bigIntToSafeNumber, unwrapWlstFrame, encodeServerHello, decodeServerHello,
  encodeClientHelloSubscribe, decodeClientHelloSubscribe, encodeClientDeliveryAck, decodeClientDeliveryAck,
} from "/play/sdk/v1/stream.js";

export const WLC4_MAGIC = 0x574c4334; // "WLC4" (ChunkPaletteRleCodec)
export const WLP4_MAGIC = 0x574c5034; // "WLP4" (PartitionPaletteRleCodec)
export const WLD3_MAGIC = 0x574c4433; // "WLD3"
export const PropertyValueKind = Object.freeze({
  NONE: 0,
  BOOLEAN: 1,
  SIGNED_INTEGER: 2,
  UNSIGNED_INTEGER: 3,
  REAL: 4,
  TEXT: 5,
});

export const MutationOp = Object.freeze({
  SET: 1,
  ADD: 2,
});

export const KinButtons = Object.freeze({
  JUMP: 0x01,
  SPRINT: 0x02,
  DROP_PLATFORM: 0x04,
  GLIDE: 0x08,
  GRAPPLE: 0x10,
  CROUCH: 0x20,
});

export const KinFlags = Object.freeze({
  ON_GROUND: 0x01,
  IN_FLUID: 0x02,
  ON_CLIMBABLE: 0x04,
  GLIDING: 0x08,
  GRAPPLING: 0x10,
  SPRINTING: 0x20,
});

// ---------------------------------------------------------------------------
// Spatial Packing Helpers (matching partitioned_spatial_field.hpp)
// ---------------------------------------------------------------------------

export function linearIndex(lx, ly, lz, sx, sy) {
  return ((lz * sy + ly) * sx + lx) | 0;
}

export function unpackFluid(packed) {
  const u = packed >>> 0;
  return {
    fluidId: (u >>> 8) & 0xffff,
    level: u & 0xff,
  };
}

export function unpackSignalLight(packed) {
  const u = packed >>> 0;
  const colored = (u & 0x8000) !== 0;
  const rgb = colored ? [u & 15, (u >>> 4) & 15, (u >>> 8) & 15] : [u & 15, u & 15, u & 15];
  return {
    wireMask: (u >>> 24) | (colored ? 0 : (u >>> 8) & 7),
    signalPower: (u >>> 16) & 0xff,
    light: Math.max(...rgb),
    rgb,
  };
}

// ---------------------------------------------------------------------------
// WLC4 Palette + Varint RLE Codec
// ---------------------------------------------------------------------------

export function encodeWlc4Chunk(cells) {
  const w = new ByteWriter(Math.max(64, cells.length));
  const palette = [];
  const toIdx = new Map();
  for (let i = 0; i < cells.length; i++) {
    const b = cells[i] >>> 0;
    if (!toIdx.has(b)) {
      toIdx.set(b, palette.length);
      palette.push(b);
    }
  }
  w.putU32(WLC4_MAGIC);
  w.putVarU32(cells.length);
  w.putVarU32(palette.length);
  for (let i = 0; i < palette.length; i++) w.putVarU32(palette[i]);

  let i = 0;
  while (i < cells.length) {
    const v = cells[i] >>> 0;
    const pid = toIdx.get(v);
    let run = 1;
    while (i + run < cells.length && (cells[i + run] >>> 0) === v) run++;
    w.putVarU32(pid);
    w.putVarU32(run);
    i += run;
  }
  const crc = spec26Crc32(w.buf, 0, w.len);
  w.putU32(crc);
  return w.toUint8Array();
}

export function decodeWlc4Chunk(encoded, expectedCells = 0) {
  const u8 = encoded instanceof Uint8Array ? encoded : new Uint8Array(encoded);
  if (u8.length < 8) throw new Error("WLC4 frame too short");
  const payloadEnd = u8.length - 4;
  const view = new DataView(u8.buffer, u8.byteOffset, u8.byteLength);
  const expectedCrc = view.getUint32(payloadEnd, true);
  if (spec26Crc32(u8, 0, payloadEnd) !== expectedCrc) {
    throw new Error("WLC4 CRC32 mismatch");
  }
  const r = new ByteReader(u8, 0, payloadEnd);
  const magic = r.readU32();
  if (magic !== WLC4_MAGIC && magic !== WLP4_MAGIC) throw new Error("WLC4/WLP4 invalid magic");
  const blockCount = r.readVarU32();
  if (expectedCells !== 0 && blockCount !== expectedCells) {
    throw new Error(`WLC4 blockCount mismatch: ${blockCount} != ${expectedCells}`);
  }
  const paletteSize = r.readVarU32();
  if (paletteSize > blockCount + 1) throw new Error("WLC4 invalid palette size");
  const palette = new Uint32Array(paletteSize);
  for (let p = 0; p < paletteSize; p++) {
    palette[p] = r.readVarU32();
  }
  const out = new Uint32Array(blockCount);
  let cursor = 0;
  while (r.remaining() > 0) {
    const pid = r.readVarU32();
    if (pid >= paletteSize) throw new Error("WLC4 palette index OOB");
    const run = r.readVarU32();
    if (run === 0 || cursor + run > blockCount) throw new Error("WLC4 RLE run overflow");
    out.fill(palette[pid], cursor, cursor + run);
    cursor += run;
  }
  if (cursor !== blockCount) throw new Error("WLC4 incomplete RLE stream");
  return out;
}

// ---------------------------------------------------------------------------
// WLD3 Schema-Driven State Delta Codec
// ---------------------------------------------------------------------------

export function encodeWld3(revision, mutations) {
  const w = new ByteWriter(128);
  w.putU32(WLD3_MAGIC);
  w.putVarU64(revision);
  w.putVarU32(mutations.length);
  for (const m of mutations) {
    w.putVarU64(m.entity);
    w.putVarU32(m.fieldId);
    w.putU8(m.op ?? MutationOp.SET);
    w.putU8(m.kind);
    switch (m.kind) {
      case PropertyValueKind.BOOLEAN:
        w.putU8(m.value ? 1 : 0);
        break;
      case PropertyValueKind.SIGNED_INTEGER:
        w.putVarI64(m.value);
        break;
      case PropertyValueKind.UNSIGNED_INTEGER:
        w.putVarU64(m.value);
        break;
      case PropertyValueKind.REAL:
        w.putF64(m.value);
        break;
      case PropertyValueKind.TEXT:
        w.putStr(m.value);
        break;
      default:
        throw new Error(`WLD3 unsupported PropertyValueKind: ${m.kind}`);
    }
  }
  const crc = spec26Crc32(w.buf, 0, w.len);
  w.putU32(crc);
  return w.toUint8Array();
}

export function decodeWld3(encoded) {
  const u8 = encoded instanceof Uint8Array ? encoded : new Uint8Array(encoded);
  if (u8.length < 8) throw new Error("WLD3 frame too short");
  const payloadEnd = u8.length - 4;
  const view = new DataView(u8.buffer, u8.byteOffset, u8.byteLength);
  const expectedCrc = view.getUint32(payloadEnd, true);
  if (spec26Crc32(u8, 0, payloadEnd) !== expectedCrc) {
    throw new Error("WLD3 CRC32 mismatch");
  }
  const r = new ByteReader(u8, 0, payloadEnd);
  const magic = r.readU32();
  if (magic !== WLD3_MAGIC) throw new Error("WLD3 invalid magic");
  const revision = r.readVarU64();
  const count = r.readVarU32();
  const mutations = new Array(count);
  for (let i = 0; i < count; i++) {
    const entity = r.readVarU64();
    const fieldId = r.readVarU32();
    const op = r.readU8();
    const kind = r.readU8();
    if (op !== MutationOp.SET && op !== MutationOp.ADD) {
      throw new Error(`WLD3 invalid mutation op: ${op}`);
    }
    let value;
    switch (kind) {
      case PropertyValueKind.BOOLEAN: {
        const b = r.readU8();
        if (b > 1) throw new Error("WLD3 invalid boolean");
        value = b !== 0;
        break;
      }
      case PropertyValueKind.SIGNED_INTEGER:
        value = bigIntToSafeNumber(r.readVarI64());
        break;
      case PropertyValueKind.UNSIGNED_INTEGER:
        value = bigIntToSafeNumber(r.readVarU64());
        break;
      case PropertyValueKind.REAL:
        value = r.readF64();
        break;
      case PropertyValueKind.TEXT:
        value = r.readStr();
        break;
      default:
        throw new Error(`WLD3 unknown kind: ${kind}`);
    }
    mutations[i] = {
      entity: bigIntToSafeNumber(entity),
      entityBigInt: entity,
      fieldId,
      op,
      kind,
      value,
    };
  }
  if (r.remaining() !== 0) throw new Error("WLD3 trailing bytes");
  return {
    revision: bigIntToSafeNumber(revision),
    revisionBigInt: revision,
    mutations,
  };
}

export function encodePartitionFullBatch(partitions) {
  const w = beginWlstFrame(FrameType.PARTITION_FULL_BATCH, 512);
  w.putVarU32(partitions.length);
  for (const p of partitions) {
    w.putVarI32(p.cx);
    w.putVarI32(p.cy);
    w.putVarI32(p.cz);
    w.putVarU64(p.partitionRevision ?? 1);
    const mask = p.layerMask ?? 0;
    w.putU8(mask);
    for (let l = 0; l < 4; l++) {
      if ((mask & (1 << l)) !== 0) {
        w.putBytes(p.encodedLayers[l]);
      }
    }
  }
  return finishWlstFrame(w);
}

export function decodePartitionFullBatch(r) {
  const count = r.readVarU32();
  const partitions = new Array(count);
  for (let i = 0; i < count; i++) {
    const cx = r.readVarI32();
    const cy = r.readVarI32();
    const cz = r.readVarI32();
    const partitionRevision = bigIntToSafeNumber(r.readVarU64());
    const layerMask = r.readU8();
    const encodedLayers = [null, null, null, null];
    for (let l = 0; l < 4; l++) {
      if ((layerMask & (1 << l)) !== 0) {
        encodedLayers[l] = r.readBytes().slice();
      }
    }
    partitions[i] = { cx, cy, cz, partitionRevision, layerMask, encodedLayers };
  }
  if (r.remaining() !== 0) throw new Error("PARTITION_FULL_BATCH trailing bytes");
  return { type: FrameType.PARTITION_FULL_BATCH, partitions };
}

export function encodePartitionCellPatch(patches) {
  const w = beginWlstFrame(FrameType.PARTITION_CELL_PATCH, 256);
  w.putVarU32(patches.length);
  for (const b of patches) {
    w.putVarI32(b.cx);
    w.putVarI32(b.cy);
    w.putVarI32(b.cz);
    w.putVarU64(b.partitionRevision ?? 1);
    w.putVarU32(b.edits.length);
    for (const e of b.edits) {
      w.putU16(e.linearIndex);
      w.putU8(e.layer);
      w.putVarU32(e.value);
    }
  }
  return finishWlstFrame(w);
}

export function decodePartitionCellPatch(r) {
  const count = r.readVarU32();
  const patches = new Array(count);
  for (let i = 0; i < count; i++) {
    const cx = r.readVarI32();
    const cy = r.readVarI32();
    const cz = r.readVarI32();
    const partitionRevision = bigIntToSafeNumber(r.readVarU64());
    const nEdits = r.readVarU32();
    const edits = new Array(nEdits);
    for (let j = 0; j < nEdits; j++) {
      edits[j] = {
        linearIndex: r.readU16(),
        layer: r.readU8(),
        value: r.readVarU32(),
      };
    }
    patches[i] = { cx, cy, cz, partitionRevision, edits };
  }
  if (r.remaining() !== 0) throw new Error("PARTITION_CELL_PATCH trailing bytes");
  return { type: FrameType.PARTITION_CELL_PATCH, patches };
}

export function encodePartitionUnloadBatch(keys) {
  const w = beginWlstFrame(FrameType.PARTITION_UNLOAD_BATCH, 64);
  w.putVarU32(keys.length);
  for (const k of keys) {
    w.putVarI32(k.cx);
    w.putVarI32(k.cy);
    w.putVarI32(k.cz);
  }
  return finishWlstFrame(w);
}

export function decodePartitionUnloadBatch(r) {
  const count = r.readVarU32();
  const keys = new Array(count);
  for (let i = 0; i < count; i++) {
    keys[i] = { cx: r.readVarI32(), cy: r.readVarI32(), cz: r.readVarI32() };
  }
  if (r.remaining() !== 0) throw new Error("PARTITION_UNLOAD_BATCH trailing bytes");
  return { type: FrameType.PARTITION_UNLOAD_BATCH, keys };
}

export function encodeEntityDeltaBatch(delta) {
  const w = beginWlstFrame(FrameType.ENTITY_DELTA_BATCH, 256);
  w.putVarU64(delta.worldRevision ?? 0);
  w.putVarI64(delta.worldTime ?? 0);
  w.putVarU32(delta.ackedInputSeq ?? 0);
  const enters = delta.enterEntities ?? [];
  w.putVarU32(enters.length);
  for (const id of enters) w.putVarU64(id);
  const leaves = delta.leaveEntities ?? [];
  w.putVarU32(leaves.length);
  for (const id of leaves) w.putVarU64(id);
  const wld3 = delta.mutations && delta.mutations.length > 0
    ? encodeWld3(delta.worldRevision ?? 0, delta.mutations)
    : new Uint8Array(0);
  w.putBytes(wld3);
  const rels = delta.activeRelations ?? [];
  w.putVarU32(rels.length);
  for (const rel of rels) {
    w.putVarU64(rel.relationId);
    w.putVarU64(rel.typeId);
    w.putVarU64(rel.srcEntity);
    w.putVarU64(rel.dstEntity);
    w.putVarI64(rel.slotOrChannel ?? 0);
    w.putF64(rel.weight ?? 0);
  }
  return finishWlstFrame(w);
}

export function decodeEntityDeltaBatch(r) {
  const worldRevision = bigIntToSafeNumber(r.readVarU64());
  const worldTime = bigIntToSafeNumber(r.readVarI64());
  const ackedInputSeq = r.readVarU32();
  const nEnter = r.readVarU32();
  const enterEntities = new Array(nEnter);
  for (let i = 0; i < nEnter; i++) enterEntities[i] = bigIntToSafeNumber(r.readVarU64());
  const nLeave = r.readVarU32();
  const leaveEntities = new Array(nLeave);
  for (let i = 0; i < nLeave; i++) leaveEntities[i] = bigIntToSafeNumber(r.readVarU64());
  const wld3Bytes = r.readBytes();
  const mutations = wld3Bytes.length > 0 ? decodeWld3(wld3Bytes).mutations : [];
  const nRel = r.readVarU32();
  const activeRelations = new Array(nRel);
  for (let i = 0; i < nRel; i++) {
    activeRelations[i] = {
      relationId: bigIntToSafeNumber(r.readVarU64()),
      typeId: bigIntToSafeNumber(r.readVarU64()),
      srcEntity: bigIntToSafeNumber(r.readVarU64()),
      dstEntity: bigIntToSafeNumber(r.readVarU64()),
      slotOrChannel: bigIntToSafeNumber(r.readVarI64()),
      weight: r.readF64(),
    };
  }
  if (r.remaining() !== 0) throw new Error("ENTITY_DELTA_BATCH trailing bytes");
  return {
    type: FrameType.ENTITY_DELTA_BATCH,
    worldRevision,
    worldTime,
    ackedInputSeq,
    enterEntities,
    leaveEntities,
    mutations,
    activeRelations,
  };
}

export function encodeWorldEventBatch(events) {
  const w = beginWlstFrame(FrameType.WORLD_EVENT_BATCH, 128);
  w.putVarU32(events.length);
  for (const ev of events) {
    w.putU16(ev.eventKind ?? 0);
    w.putF32(ev.x ?? 0);
    w.putF32(ev.y ?? 0);
    w.putF32(ev.z ?? 0);
    w.putVarU64(ev.sourceEntity ?? 0);
    w.putVarU32(ev.paramA ?? 0);
    w.putVarI32(ev.paramB ?? 0);
  }
  return finishWlstFrame(w);
}

export function decodeWorldEventBatch(r) {
  const count = r.readVarU32();
  const events = new Array(count);
  for (let i = 0; i < count; i++) {
    events[i] = {
      eventKind: r.readU16(),
      x: r.readF32(),
      y: r.readF32(),
      z: r.readF32(),
      sourceEntity: bigIntToSafeNumber(r.readVarU64()),
      paramA: r.readVarU32(),
      paramB: r.readVarI32(),
    };
  }
  if (r.remaining() !== 0) throw new Error("WORLD_EVENT_BATCH trailing bytes");
  return { type: FrameType.WORLD_EVENT_BATCH, events };
}

export function encodeServerPoseSnapshot(snap) {
  const w = beginWlstFrame(FrameType.SERVER_POSE_SNAPSHOT, 128);
  w.putVarU64(snap.serverTick ?? 0);
  w.putVarU64(snap.worldRevision ?? 0);
  const poses = snap.poses ?? [];
  w.putVarU32(poses.length);
  for (const p of poses) {
    w.putVarU64(p.entityId);
    w.putVarU32(p.ackedInputSeq ?? 0);
    w.putF32(p.x ?? 0);
    w.putF32(p.y ?? 0);
    w.putF32(p.z ?? 0);
    w.putF32(p.vx ?? 0);
    w.putF32(p.vy ?? 0);
    w.putF32(p.vz ?? 0);
    w.putF32(p.yaw ?? 0);
    w.putF32(p.pitch ?? 0);
    w.putVarU32(p.stateFlags ?? 0);
  }
  return finishWlstFrame(w);
}

export function decodeServerPoseSnapshot(r) {
  const serverTick = bigIntToSafeNumber(r.readVarU64());
  const worldRevision = bigIntToSafeNumber(r.readVarU64());
  const count = r.readVarU32();
  const poses = new Array(count);
  for (let i = 0; i < count; i++) {
    poses[i] = {
      entityId: bigIntToSafeNumber(r.readVarU64()),
      ackedInputSeq: r.readVarU32(),
      x: r.readF32(),
      y: r.readF32(),
      z: r.readF32(),
      vx: r.readF32(),
      vy: r.readF32(),
      vz: r.readF32(),
      yaw: r.readF32(),
      pitch: r.readF32(),
      stateFlags: r.readVarU32(),
    };
  }
  if (r.remaining() !== 0) throw new Error("SERVER_POSE_SNAPSHOT trailing bytes");
  return { type: FrameType.SERVER_POSE_SNAPSHOT, serverTick, worldRevision, poses };
}

export function encodeClientInputCmd(cmd) {
  const w = beginWlstFrame(FrameType.CLIENT_INPUT_CMD, 64);
  w.putVarU32(cmd.inputSeq >>> 0);
  w.putVarU32((cmd.clientTick ?? 0) >>> 0);
  w.putF32(cmd.moveX ?? 0);
  w.putF32(cmd.moveY ?? 0);
  w.putF32(cmd.moveZ ?? 0);
  w.putF32(cmd.yaw ?? 0);
  w.putF32(cmd.pitch ?? 0);
  w.putU32((cmd.buttonsMask ?? 0) >>> 0);
  w.putU16((cmd.selectedSlot ?? 0) & 0xffff);
  return finishWlstFrame(w);
}

export function decodeClientInputCmd(r) {
  const out = {
    type: FrameType.CLIENT_INPUT_CMD,
    inputSeq: r.readVarU32(),
    clientTick: r.readVarU32(),
    moveX: r.readF32(),
    moveY: r.readF32(),
    moveZ: r.readF32(),
    yaw: r.readF32(),
    pitch: r.readF32(),
    buttonsMask: r.readU32(),
    selectedSlot: r.readU16(),
  };
  if (r.remaining() !== 0) throw new Error("CLIENT_INPUT_CMD trailing bytes");
  return out;
}

export function encodeClientSpatialAction(act) {
  const w = beginWlstFrame(FrameType.CLIENT_SPATIAL_ACTION, 48);
  w.putU8(act.actionKind & 0xff);
  w.putVarI32(act.cellX ?? 0);
  w.putVarI32(act.cellY ?? 0);
  w.putVarI32(act.cellZ ?? 0);
  w.putU8((act.face ?? 0) & 0xff);
  w.putU8((act.layer ?? 0) & 0xff);
  w.putVarU32((act.materialOrItemId ?? 0) >>> 0);
  return finishWlstFrame(w);
}

export function decodeClientSpatialAction(r) {
  const actionKind = r.readU8();
  const cellX = r.readVarI32();
  const cellY = r.readVarI32();
  const cellZ = r.readVarI32();
  const rawFace = r.readU8();
  const face = rawFace >= 128 ? rawFace - 256 : rawFace;
  const layer = r.readU8();
  const materialOrItemId = r.readVarU32();
  if (r.remaining() !== 0) throw new Error("CLIENT_SPATIAL_ACTION trailing bytes");
  return {
    type: FrameType.CLIENT_SPATIAL_ACTION,
    actionKind,
    cellX,
    cellY,
    cellZ,
    face,
    layer,
    materialOrItemId,
  };
}

export function encodeClientContainerAction(act) {
  const w = beginWlstFrame(FrameType.CLIENT_CONTAINER_ACTION, 48);
  w.putU8(act.actionKind & 0xff);
  w.putVarU64(act.containerEntityId ?? 0);
  w.putVarI32(act.srcSlot ?? -1);
  w.putVarI32(act.dstSlot ?? -1);
  w.putVarU32((act.countOrRecipeId ?? 0) >>> 0);
  return finishWlstFrame(w);
}

export function decodeClientContainerAction(r) {
  const out = {
    type: FrameType.CLIENT_CONTAINER_ACTION,
    actionKind: r.readU8(),
    containerEntityId: bigIntToSafeNumber(r.readVarU64()),
    srcSlot: r.readVarI32(),
    dstSlot: r.readVarI32(),
    countOrRecipeId: r.readVarU32(),
  };
  if (r.remaining() !== 0) throw new Error("CLIENT_CONTAINER_ACTION trailing bytes");
  return out;
}

// ---------------------------------------------------------------------------
// Unified WLST Frame Decoder (all 12 opcodes)
// ---------------------------------------------------------------------------

export function decodeWlstFrame(buffer) {
  const { frameType, reader } = unwrapWlstFrame(buffer);
  switch (frameType) {
    case FrameType.SERVER_HELLO: return decodeServerHello(reader);
    case FrameType.PARTITION_FULL_BATCH: return decodePartitionFullBatch(reader);
    case FrameType.PARTITION_CELL_PATCH: return decodePartitionCellPatch(reader);
    case FrameType.PARTITION_UNLOAD_BATCH: return decodePartitionUnloadBatch(reader);
    case FrameType.ENTITY_DELTA_BATCH: return decodeEntityDeltaBatch(reader);
    case FrameType.WORLD_EVENT_BATCH: return decodeWorldEventBatch(reader);
    case FrameType.SERVER_POSE_SNAPSHOT: return decodeServerPoseSnapshot(reader);
    case FrameType.CLIENT_HELLO_SUBSCRIBE: return decodeClientHelloSubscribe(reader);
    case FrameType.CLIENT_INPUT_CMD: return decodeClientInputCmd(reader);
    case FrameType.CLIENT_SPATIAL_ACTION: return decodeClientSpatialAction(reader);
    case FrameType.CLIENT_CONTAINER_ACTION: return decodeClientContainerAction(reader);
    case FrameType.CLIENT_DELIVERY_ACK: return decodeClientDeliveryAck(reader);
    default:
      throw new Error(`WLST unknown frame type: 0x${frameType.toString(16)}`);
  }
}
