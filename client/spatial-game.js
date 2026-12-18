import {submit} from "/play/sdk/v1/ports.js";
import { FrameType, decodeWlstFrame, encodeClientContainerAction, encodeClientInputCmd, encodeClientSpatialAction } from "./wlst_codec.js";
import { Field, Relation, WorldClientState } from "./world-state.js";
import { clamp } from "./movement.js";
import { SpatialAgent } from "./spatial-agent.js";
import { ManifestAudioSynth } from "./spatial-audio.js";
import { mountSpatial } from "./spatial-view.js";
import { renderHud, renderHotbar, escapeHtml } from "./spatial-hud.js";
import { renderInventory, renderInventoryTabs } from "./spatial-inventory.js";

// Tile and voxel games share authoritative state, inventory and fixed ticks.
// Each renderer supplies its own movement, targeting and interaction rules.
export class SpatialGame {
  constructor({player, manifest, title, signal, toast, closeMenu}, predictor) {
    this.player = player;
    this.signal = signal;
    this.toast = toast;
    this.closeMenu = closeMenu;
    this.key = manifest.world_key;
    this.bindings=manifest.controls_schema;
    this.shortcuts={agent:this.bindings.agent,debug:this.bindings.diagnostics};
    this.held=new Set();
    this.state = new WorldClientState();
    this.state.loadManifest(manifest);
    this.subscription = {viewRadiusXz:this.state.is3d ? 2 : 3,viewRadiusY:2,capabilityFlags:0x07};
    this.predictor = predictor;
    this.audio = new ManifestAudioSynth();
    this.audio.configure(manifest.audio_cues);
    this.dom = mountSpatial(this.bindings);
    this.dom.hudWorldTitle.textContent = title;
    this.dom.btnMenuF3.hidden = !player.library;
    this.agent = new SpatialAgent(this);

    this.keys = new Set();
    this.selectedSlot = 0;
    this.hoverTarget = null;
    this.modalOpen = false;
    this.modalTab = "inventory";
    this.menuOpen = false;
    this.debugOpen = false;
    this.hasMovedInSession = false;
    this.chatFadeTimer = null;
    this.itemIconCache = new Map();

    // Lightweight live diagnostics (rendered only when F3 overlay is enabled)
    this.fpsSmoothed = 60;
    this.poseCountWindow = 0;
    this.poseRateHz = 0;
    this.lastRateTs = performance.now();

  }

  get revision() { return this.state.worldRevision; }
  get connected() { return this.stream?.connected; }
  get canOpenAgent() { return !this.modalOpen && !this.dom.deathOverlay.classList.contains("visible"); }

  start() {
    this.bindEvents();
    renderHud(this);
    this.startLoops();
  }

  dispose() {
    cancelAnimationFrame(this.frameId);
    clearTimeout(this.chatFadeTimer);
    this.suspend();
    this.engine.dispose();
    this.audio.ctx?.close().catch(() => {});
  }

  suspend() {
    this.keys.clear();this.held.clear();
    if (document.pointerLockElement === this.dom.canvas) document.exitPointerLock();
  }

  offline() {
    this.suspend();
    this.updatePlayHint();
  }

  agentViewChanged() {
    if (this.agent.open) {
      this.suspend();
      if (document.activeElement === this.dom.chatInput) this.dom.chatInput.blur();
    }
    this.updatePlayHint();
  }

  controlChanged() {
    this.suspend();
    this.predictor.pendingInputs.length = 0;
    this.dom.hotbar.inert = this.agent.controlling;
    this.dom.chatForm.inert = this.agent.controlling;
    this.updatePlayHint();
  }

  menuChanged(open) {
    this.menuOpen = open;
    if (open) {
      this.closeModal();
      this.suspend();
    }
    this.updatePlayHint();
  }

  updatePlayHint() {
    this.dom.playHint.classList.toggle("hidden", !this.connected || this.menuOpen || this.modalOpen ||
      this.agent.open || this.agent.controlling || this.hideHint);
  }

  revealChat(keepOpen = false) {
    this.dom.chatBox.classList.remove("chat-idle");
    if (this.chatFadeTimer) clearTimeout(this.chatFadeTimer);
    if (!keepOpen) {
      this.chatFadeTimer = setTimeout(() => {
        if (document.activeElement !== this.dom.chatInput) {
          this.dom.chatBox.classList.add("chat-idle");
        }
      }, 6000);
    }
  }

  appendChat(line) {
    const p = document.createElement("div");
    p.textContent = line;
    this.dom.chatLog.appendChild(p);
    while (this.dom.chatLog.children.length > 40) this.dom.chatLog.firstChild.remove();
    this.dom.chatLog.scrollTop = this.dom.chatLog.scrollHeight;
    this.revealChat(false);
  }

  toggleDebug() {
    this.debugOpen = !this.debugOpen;
    this.dom.debugOverlay.classList.toggle("visible", this.debugOpen);
    this.dom.debugOverlay.setAttribute("aria-hidden", this.debugOpen ? "false" : "true");
  }

  decode(bytes) { return decodeWlstFrame(bytes); }

  frame(msg) {
    // High-frequency 60 Hz pose snapshots skip redundant ACK round-trips to keep movement ultra-low-latency.
    if (msg.type === FrameType.SERVER_POSE_SNAPSHOT) {
      this.poseCountWindow += 1;
      if (BigInt(msg.worldRevision) > BigInt(this.state.worldRevision)) this.state.worldRevision = msg.worldRevision;
      for (const p of msg.poses) {
        if (p.entityId === this.state.localActorId) {
          this.predictor.reconcile(this.state, p, this.agent.controlling);
        } else {
          this.state.remotePoses.set(p.entityId, p);
        }
      }
      return;
    }

    switch (msg.type) {
      case FrameType.SERVER_HELLO:
        this.state.applyHello(msg);
        if (this.state.localActorId) this.agent.connect(this.state.localActorId);
        this.updatePlayHint();
        return "hello-applied";

      case FrameType.PARTITION_FULL_BATCH:
        for (const partition of msg.partitions) {
          const key = this.state.loadPartition(partition);
          this.engine?.markChunkDirty?.(key);
        }
        return "chunks-applied";

      case FrameType.PARTITION_CELL_PATCH:
        for (const patch of msg.patches) {
          const key = this.state.patchPartition(patch);
          if (key !== null) this.engine?.markChunkDirty?.(key);
        }
        return "patch-applied";

      case FrameType.PARTITION_UNLOAD_BATCH:
        for (const partition of msg.keys) {
          const key = this.state.unloadPartition(partition);
          this.engine?.removeChunk?.(key);
        }
        return "unload-applied";

      case FrameType.ENTITY_DELTA_BATCH:
        this.applyEntityDelta(msg);
        return `rev-${msg.worldRevision}`;

      case FrameType.WORLD_EVENT_BATCH:
        this.handleWorldEvents(msg.events);
        break;
    }
  }

  applyEntityDelta(msg) {
    this.state.worldRevision = msg.worldRevision;
    this.state.worldTime = msg.worldTime;

    const { prevHpByEntity, chat } = this.state.applyEntityDelta(msg);
    if (chat) for (const line of chat) this.appendChat(line);

    // Floating damage numbers derived strictly from authoritative HP deltas
    for (const [eid, prevHp] of prevHpByEntity.entries()) {
      const ent = this.state.entities.get(eid);
      if (!ent) continue;
      const curHp = Number(ent[Field.HP] ?? prevHp);
      const diff = Math.round(curHp - prevHp);
      if (diff !== 0) {
        const pose = eid === this.state.localActorId ? this.predictor.visualPose() : this.state.remotePoses.get(eid);
        const x = pose ? pose.x : Number(ent[Field.POS_X] ?? 0);
        const y = (pose ? pose.y : Number(ent[Field.POS_Y] ?? 0)) + (this.state.is3d ? 1.2 : -1.2);
        const z = pose ? pose.z : Number(ent[Field.POS_Z] ?? 0);
        this.engine?.spawnFloatingText?.(x, y, z, diff < 0 ? `${diff}` : `+${diff}`, diff < 0 ? "#f87171" : "#4ade80");
      }
    }

    this.predictor.seedFromState(this.state);
    renderHud(this);
    renderHotbar(this);
    if (this.modalOpen) renderInventory(this);
  }

  handleWorldEvents(events) {
    let idx = 0;
    for (const ev of events) {
      idx += 1;
      const gain = ev.paramB > 0 ? clamp(ev.paramB / 95.0, 0.2, 1.4) : 0.7;
      const posSnap = this.stream.ack.netSeq + idx;
      this.engine?.spawnParticles?.(ev.x, ev.y, ev.z, "#fbbf24", 6);
      // Stage 2 ACK (PLAYBACK): fires strictly after WebAudio cue completes
      this.audio.playCueByNameOrHash(ev.paramA, gain, () => {
        if (!this.signal.aborted) this.stream.receipt(2, 1, posSnap, `audio-${posSnap}`);
      });
    }
  }

  async dispatchRestAction(body) {
    if (this.agent.controlling) return { ok:false, error:"请先收回控制。" };
    if (!this.state.worldKey) return { ok: false, error: "not connected" };
    const { status, data } = await submit(this.player,this.state.worldKey,body,{signal:this.signal}).catch(() => ({status:0,data:{ok:false,error:"连接中断，请重试。"}}));
    if (this.signal.aborted) return {ok:false,error:"已离开该世界。"};
    if (status !== 200 || !data.ok) {
      this.toast(`动作被拒绝: ${data.error || data.reason || status}`, true);
    }
    return data;
  }

  sendSpatialAction(actionKind, cellX, cellY, cellZ, face = 0, layer = 0, materialOrItemId = 0) {
    if (this.agent.controlling) return;
    if (!this.connected) return;
    const frame = encodeClientSpatialAction({
      actionKind, cellX, cellY, cellZ, face, layer, materialOrItemId,
    });
    this.stream.socket.send(frame);
    if (actionKind === 1) this.engine.showMiningHit?.({ x:cellX, y:cellY, z:cellZ, face });
  }

  sendContainerAction(actionKind, containerEntityId, srcSlot, dstSlot, countOrRecipeId) {
    if (this.agent.controlling) return;
    if (!this.connected) return;
    const frame = encodeClientContainerAction({
      actionKind, containerEntityId, srcSlot, dstSlot, countOrRecipeId,
    });
    this.stream.socket.send(frame);
  }

  getSelectedItemStack() {
    const stacks = this.state.localActorId ? this.state.getInventoryStacks(this.state.localActorId) : [];
    return stacks.find((s) => s.relationType === Relation.CONTAINS && s.slot === this.selectedSlot) || null;
  }

  openModal(tab = "inventory") {
    this.agent.suspend();
    this.closeMenu();
    this.modalTab = tab;
    this.modalOpen = true;
    this.keys.clear();this.held.clear();
    if (document.pointerLockElement) document.exitPointerLock();
    this.dom.actionModal.classList.add("visible");
    renderInventoryTabs(this);
    renderInventory(this);
    this.updatePlayHint();
  }

  closeModal() {
    this.modalOpen = false;
    this.dom.actionModal.classList.remove("visible");
    this.updatePlayHint();
  }

  bindEvents() {
    this.dom.btnMenuInv.onclick = () => this.openModal("inventory");
    this.dom.btnMenuCraft.onclick = () => this.openModal("craft");
    this.dom.btnMenuShop.onclick = () => this.openModal("shop");
    this.dom.btnMenuF3.onclick = () => { this.toggleDebug(); this.closeMenu(); };
    this.dom.btnOpenModal.onclick = () => this.openModal("inventory");
    this.dom.btnCloseModal.onclick = () => this.closeModal();
    this.dom.btnRespawn.onclick = () => this.requestRespawn();

    this.dom.chatForm.onsubmit = async (e) => {
      e.preventDefault();
      const text = this.dom.chatInput.value.trim();
      this.dom.chatInput.value = "";
      this.dom.chatInput.blur();
      this.revealChat(false);
      if (!text) return;
      await this.dispatchRestAction({
        action_type: "chat",
        actor_id: this.state.localActorId,
        payload: { op: "chat", player: this.player.name, text },
      });
    };
    this.dom.chatInput.addEventListener("keydown", (e) => {
      if (e.code === "Escape") {
        e.preventDefault();
        this.dom.chatInput.blur();
        this.dom.chatBox.classList.add("chat-idle");
      }
    });

    document.addEventListener("pointerlockchange", () => this.updatePlayHint(), {signal:this.signal});
    window.addEventListener("keyup", e => {this.held.delete(e.code);this.updateKeys();}, {signal:this.signal});
    this.bindCanvasEvents();
  }

  updateKeys() {
    this.keys.clear();
    for (const [action,value] of Object.entries({...this.bindings,...this.bindings.move})) {
      const keys=Array.isArray(value)?value:[value];
      if (keys.some(code=>this.held.has(code))) this.keys.add(action);
    }
  }

  keyDown(e) {
    if (e.code === this.bindings.chat && !this.modalOpen) {
      e.preventDefault();
      this.keys.clear();this.held.clear();
      this.revealChat(true);
      this.dom.chatInput.focus();
      return;
    }
    if (e.code === this.bindings.inventory) { this.modalOpen ? this.closeModal() : this.openModal("inventory"); return; }
    if (e.code === this.bindings.craft) { this.openModal("craft"); return; }
    if (e.code === this.bindings.shop) { this.openModal("shop"); return; }
    if (e.code === this.bindings.respawn) { this.requestRespawn(); return; }
    const index=this.bindings.hotbar?.indexOf(e.code)??-1;
    if (index>=0) {this.selectedSlot=index;renderHotbar(this);return;}
    this.held.add(e.code);
    this.updateKeys();
    if (["forward","back","left","right","jump"].some(action=>this.keys.has(action))) {
      if (!this.hasMovedInSession) {
        this.hasMovedInSession = true;
        this.updatePlayHint();
      }
    }
  }

  bindCanvasEvents() {
    this.dom.canvas.addEventListener("wheel", (e) => {
      if (this.agent.open || this.agent.controlling || this.modalOpen || this.menuOpen) return;
      const dir = e.deltaY > 0 ? 1 : -1;
      this.selectedSlot = (this.selectedSlot + dir + 9) % 9;
      renderHotbar(this);
    }, { passive: true });

    this.dom.canvas.addEventListener("contextmenu", (e) => e.preventDefault());

    this.dom.canvas.addEventListener("mousemove", (e) => {
      if (this.agent.open || this.agent.controlling) return;
      this.mouseMove(e);
    });

    this.dom.canvas.addEventListener("mousedown", (e) => {
      if (this.modalOpen || this.menuOpen || !this.connected) return;
      if (this.agent.open) return this.agent.close();
      if (this.agent.controlling) return;
      if (!this.hasMovedInSession) {
        this.hasMovedInSession = true;
        this.updatePlayHint();
      }
      const code="Mouse"+e.button;
      if (this.bindings.primary_action===code) this.handleCanvasClick(0);
      else if (this.bindings.secondary_action===code) this.handleCanvasClick(2);
    });
  }

  requestRespawn() {
    this.dispatchRestAction({
      action_type: "respawn",
      actor_id: this.state.localActorId,
      payload: { op: "respawn", player: this.player.name },
    });
  }

  handleCanvasClick(button) {
    const sel = this.getSelectedItemStack();
    const itemId = sel ? sel.itemId : 0;
    if ((button === 0 || button === 2) && sel?.meta?.category === "summon") {
      this.dispatchRestAction({ action_type: "combat", actor_id: this.state.localActorId,
        payload: { op: "summon", player: this.player.name, item_id: itemId } });
      return;
    }
    if (button === 0 && (sel?.meta?.ammo_item_id || sel?.meta?.category === "ranged" || sel?.meta?.category === "magic")) {
      const direction = this.direction();
      if (!direction) return;
      const length = Math.hypot(...direction);
      if (length === 0) return;
      const [vx, vy, vz] = direction.map(component => 12 * component / length);
      this.dispatchRestAction({ action_type: "combat", actor_id: this.state.localActorId,
        payload: { op: sel.meta.category === "magic" ? "cast" : "shoot", player: this.player.name, item_id: itemId, vx, vy, vz } });
      return;
    }

    this.interact(button, sel, itemId);
  }

  stepInputTick(fixedDt) {
    if (!this.connected || this.modalOpen || this.menuOpen ||
        this.agent.open || this.agent.controlling) return;
    const localActor = this.state.getLocalActor();
    if (localActor && localActor[Field.ALIVE] === false) return;

    const cmd = this.predictor.stepInput(this.state, this.keys, this.selectedSlot, fixedDt);
    this.stream.socket.send(encodeClientInputCmd(cmd));
  }

  startLoops() {
    const fixedDt = 1 / 60;
    let accumulator = 0;
    let lastTs = performance.now();

    const frame = (ts) => {
      const dt = Math.min(0.05, Math.max(0.001, (ts - lastTs) / 1000));
      lastTs = ts;
      this.fpsSmoothed = this.fpsSmoothed * 0.92 + (1 / dt) * 0.08;

      if (ts - this.lastRateTs >= 1000) {
        this.poseRateHz = Math.round((this.poseCountWindow * 1000) / (ts - this.lastRateTs));
        this.poseCountWindow = 0;
        this.lastRateTs = ts;
      }

      // Fixed 60 Hz kinematic tick aligned to VSync (eliminates Windows setInterval 15.6ms jitter)
      accumulator += dt;
      let steps = 0;
      while (accumulator >= fixedDt && steps < 3) {
        this.stepInputTick(fixedDt);
        accumulator -= fixedDt;
        steps += 1;
      }
      if (steps === 3 && accumulator > fixedDt) accumulator = 0;

      this.predictor.decayVisualOffset(dt);
      const cam = this.predictor.visualPose();

      this.hoverTarget = this.target(cam);
      this.engine.render(dt, this.state, cam, this.hoverTarget);

      if (this.debugOpen && this.dom.debugLines) {
        const hoverDesc = this.hoverTarget
          ? `${this.state.cellById.get(this.hoverTarget.cellId ?? this.state.getCellAt(this.hoverTarget.x, this.hoverTarget.y, this.hoverTarget.z || 0, 0))?.name || "Air"} (${this.hoverTarget.x},${this.hoverTarget.y}${this.state.is3d ? `,${this.hoverTarget.z}` : ""})`
          : "-";
        this.dom.debugLines.innerHTML = [
          `World: ${escapeHtml(this.state.worldKey || "-")} (${Number(this.state.dimensions)}D) rev ${escapeHtml(this.state.worldRevision)}`,
          `FPS: ${Math.round(this.fpsSmoothed)} | Pose Rx: ${this.poseRateHz} Hz | ${escapeHtml(this.stream.status)}`,
          `XYZ: (${cam.x.toFixed(2)}, ${cam.y.toFixed(2)}, ${cam.z.toFixed(2)})`,
          `Pending Inputs: ${this.predictor.pendingInputs.length} (seq ${this.predictor.inputSeq} / ack ${this.predictor.lastAckedSeq})`,
          `Chunks: ${this.state.chunks.size} | Entities: ${this.state.entities.size}`,
          `Target: ${escapeHtml(hoverDesc)}`,
          `ACK T:${this.stream.ack.transport} A:${this.stream.ack.applied} P:${this.stream.ack.playback}`,
        ].join("<br/>");
      }

      this.frameId = requestAnimationFrame(frame);
    };
    this.frameId = requestAnimationFrame(frame);
  }
}
