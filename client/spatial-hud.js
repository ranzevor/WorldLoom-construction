import { Field, Relation } from "./world-state.js";
import { renderProceduralSprite } from "./item-sprites.js";
import { clamp } from "./movement.js";

export function escapeHtml(val) {
  return String(val ?? "").replace(/[&<>"']/g, (ch) => ({
    "&": "&amp;",
    "<": "&lt;",
    ">": "&gt;",
    "\"": "&quot;",
    "'": "&#39;",
  }[ch]));
}

function safeCssColor(val, fallback = "#38bdf8") {
  const s = String(val ?? "").trim();
  return /^#[0-9a-fA-F]{3,8}$|^rgba?\(\s*[\d.,\s%]+\)$|^hsla?\(\s*[\d.,\s%deg]+\)$|^[a-zA-Z]{3,24}$/.test(s)
    ? s
    : fallback;
}

function getProceduralItemIconUrl(game, itemId, meta) {
  if (game.itemIconCache.has(itemId)) return game.itemIconCache.get(itemId);
  const c = document.createElement("canvas");
  c.width = 16;
  c.height = 16;
  const placeCellMeta = meta?.place_cell ? game.state.cellById.get(meta.place_cell) : null;
  const placeWallMeta = meta?.place_wall ? game.state.wallById.get(meta.place_wall) : null;
  const color = meta?.icon_color || placeCellMeta?.color || placeWallMeta?.color || "#64748b";
  const textures=game.state.manifest.hud_schema.textures;
  const texture=textures?.items?.[itemId]??textures?.cells?.[meta?.place_cell]??textures?.walls?.[meta?.place_wall];
  renderProceduralSprite(c,color,texture,{
    id: itemId,
    isWall: Boolean(meta?.place_wall && !meta?.place_cell),
    platform: Boolean(placeCellMeta?.platform),
    climbable: Boolean(placeCellMeta?.climbable),
    emissive: Boolean(placeCellMeta?.emissive),
  });
  const url = c.toDataURL();
  game.itemIconCache.set(itemId, url);
  return url;
}

export function renderHud(game) {
  const actor = game.state.getLocalActor();
  const hudSchema = game.state.manifest?.hud_schema || {};
  const barsDef = Array.isArray(hudSchema.bars) ? hudSchema.bars : [];

  // World clock & weather chip
  const dayFrac = ((Number(game.state.authority.dayTime ?? 0.25) % 1) + 1) % 1;
  const totalMins = Math.floor(dayFrac * 24 * 60);
  const hh = String(Math.floor(totalMins / 60)).padStart(2, "0");
  const mm = String(totalMins % 60).padStart(2, "0");
  const weather = String(game.state.authority.weather || "clear");
  const isNight = dayFrac < 0.22 || dayFrac > 0.78;
  const weatherIcon = weather === "rain" ? "🌧" : (weather === "storm" ? "⛈" : (isNight ? "🌙" : "☀"));
  game.dom.hudClockChip.textContent = `${weatherIcon} ${hh}:${mm}`;

  const readFieldByName = (name) => {
    if (!actor) return undefined;
    switch (name) {
      case "hp": return Number(actor[Field.HP] ?? 0);
      case "max_hp": return Number(actor[Field.MAX_HP] ?? 100);
      case "mana": return Number(actor[Field.MANA] ?? 0);
      case "max_mana": return Number(actor[Field.MAX_MANA] ?? 100);
      case "hunger": return Number(actor[Field.HUNGER] ?? 0);
      case "max_hunger": return Number(actor[Field.MAX_HUNGER] ?? 20);
      case "breath": return Number(actor[Field.BREATH] ?? 10);
      case "max_breath": return 10;
      case "xp": return Number(actor[Field.XP] ?? 0);
      case "xp_next": return Math.max(100, (Number(actor[Field.LEVEL] ?? 1) + 1) * 100);
      default: return actor[name];
    }
  };

  const barsHtml = [];
  for (const b of barsDef) {
    const cur = Number(readFieldByName(b.field) ?? 0);
    const max = Math.max(1, Number(readFieldByName(b.max_field) ?? 100));
    const pct = clamp((cur / max) * 100, 0, 100);
    barsHtml.push(`
      <div class="bar-row">
        <div class="bar-head"><span>${escapeHtml(b.label || b.id)}</span><span>${Math.round(cur)} / ${Math.round(max)}</span></div>
        <div class="bar-track"><div class="bar-fill" style="width:${pct.toFixed(1)}%;background:${safeCssColor(b.color, "#38bdf8")}"></div></div>
      </div>
    `);
  }
  if (actor && actor[Field.BREATH] !== undefined && Number(actor[Field.BREATH]) < 10) {
    const br = clamp(Number(actor[Field.BREATH]), 0, 10);
    const brPct = clamp((br / 10) * 100, 0, 100);
    barsHtml.push(`
      <div class="bar-row">
        <div class="bar-head"><span>氧气</span><span>${Math.round(br)} / 10</span></div>
        <div class="bar-track"><div class="bar-fill" style="width:${brPct.toFixed(1)}%;background:#06b6d4"></div></div>
      </div>
    `);
  }
  game.dom.hudBars.innerHTML = barsHtml.join("") || '<span class="muted">同步角色状态中...</span>';

  const pills = [];
  const badgeList = Array.isArray(hudSchema.badges) ? hudSchema.badges : [];
  for (const key of badgeList) {
    if (key === "defense") pills.push(`🛡 ${Number(actor?.[Field.DEFENSE] ?? 0)}`);
    else if (key === "coins") pills.push(`🪙 ${Number(actor?.[Field.CURRENCY_COPPER] ?? 0)}`);
    else if (key === "awakened" && game.state.authority.awakenedMode) pills.push("✦ 觉醒阶位");
    else if (key === "wire_channel" && game.wireMode) pills.push(`⚡ 通道 #${game.wireChannel}`);
  }
  if (actor?.[Field.STATUS_EFFECTS]) {
    pills.push(`✨ ${String(actor[Field.STATUS_EFFECTS])}`);
  }
  game.dom.hudBadges.innerHTML = pills.map((t) => `<span class="stat-pill">${escapeHtml(t)}</span>`).join("");

  // Boss bar (any alive entity with class_tag === "boss")
  let activeBoss = null;
  for (const ent of game.state.entities.values()) {
    if (ent[Field.CLASS_TAG] === "boss" && ent[Field.ALIVE] !== false && Number(ent[Field.HP] ?? 0) > 0) {
      activeBoss = ent;
      break;
    }
  }
  if (activeBoss) {
    const hp = Number(activeBoss[Field.HP] ?? 0);
    const mhp = Math.max(1, Number(activeBoss[Field.MAX_HP] ?? 100));
    const phase = Number(activeBoss[Field.BOSS_PHASE] ?? 1);
    game.dom.bossBar.classList.add("visible");
    game.dom.bossName.textContent = `${activeBoss[Field.NAME] || "Boss"} · 阶段 ${phase}`;
    game.dom.bossHpText.textContent = `${Math.round(hp)} / ${Math.round(mhp)}`;
    game.dom.bossHpFill.style.width = `${clamp((hp / mhp) * 100, 0, 100).toFixed(1)}%`;
  } else {
    game.dom.bossBar.classList.remove("visible");
  }

  // Death overlay (only when authoritative actor state reports dead)
  const isDead = actor && (actor[Field.ALIVE] === false || (actor[Field.HP] !== undefined && Number(actor[Field.HP]) <= 0));
  if (isDead && !game.dom.deathOverlay.classList.contains("visible")) game.agent.suspend();
  game.dom.deathOverlay.classList.toggle("visible", Boolean(isDead));
}

export function renderHotbar(game) {
  const stacks = game.state.localActorId ? game.state.getInventoryStacks(game.state.localActorId) : [];
  const bySlot = new Map();
  for (const s of stacks) {
    if (s.relationType === Relation.CONTAINS && s.slot >= 0 && s.slot < 9) bySlot.set(s.slot, s);
  }
  game.dom.hotbar.innerHTML = "";
  const selStack = bySlot.get(game.selectedSlot);
  if (selStack) {
    const prefix = selStack.prefix ? `[${selStack.prefix}] ` : "";
    game.dom.hotbarItemLabel.textContent = `${prefix}${selStack.meta?.name || `#${selStack.itemId}`}`;
  } else {
    game.dom.hotbarItemLabel.textContent = "";
  }

  for (let i = 0; i < 9; i++) {
    const st = bySlot.get(i);
    const div = document.createElement("div");
    div.className = `hotbar-slot ${game.selectedSlot === i ? "selected" : ""}`;
    div.title = st ? (st.meta?.name || `#${st.itemId}`) : `空槽位 ${i + 1}`;
    div.onclick = () => { game.selectedSlot = i; renderHotbar(game); };

    const keySpan = document.createElement("span");
    keySpan.className = "slot-key";
    keySpan.textContent = String(i + 1);
    div.appendChild(keySpan);

    if (st) {
      const img = document.createElement("img");
      img.className = "slot-icon";
      img.alt = st.meta?.name || "";
      img.src = getProceduralItemIconUrl(game, st.itemId, st.meta);
      div.appendChild(img);

      if (st.count > 1) {
        const cnt = document.createElement("span");
        cnt.className = "slot-count";
        cnt.textContent = String(st.count);
        div.appendChild(cnt);
      }
    }
    game.dom.hotbar.appendChild(div);
  }
}
