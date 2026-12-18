import { Field, Relation } from "./world-state.js";
import { bigIntToSafeNumber } from "./wlst_codec.js";
import { escapeHtml } from "./spatial-hud.js";

export function renderInventoryTabs(game) {
  const cat = game.state.manifest?.catalog || {};
  const tabs = [
    { id: "inventory", label: "背包与装备" },
    { id: "craft", label: `合成 (${(cat.recipes || []).length})` },
  ];
  if (game.state.getLocalActor()?.[Field.GAME_MODE] === "creative") tabs.push({ id: "creative", label: "自由取物" });
  if ((cat.smelt_recipes || []).length > 0) tabs.push({ id: "station", label: "加工站 / 熔炉" });
  if (cat.shimmer_transmutations?.length) tabs.push({ id: "shimmer", label: "微光转化" });
  tabs.push({ id: "container", label: "附近容器" });
  if ((cat.npc_archetypes || []).length > 0) tabs.push({ id: "shop", label: "NPC 交易与对话" });
  if (game.player.library && game.state.manifest?.portal_targets?.length) tabs.push({ id: "portal", label: "跨界传送门" });
  if ((cat.bosses || []).length > 0) tabs.push({ id: "boss", label: "首领挑战" });

  game.dom.modalTabs.innerHTML = "";
  for (const t of tabs) {
    const b = document.createElement("button");
    b.className = `small modal-tab ${game.modalTab === t.id ? "active" : ""}`;
    b.textContent = t.label;
    b.onclick = () => { game.modalTab = t.id; renderInventoryTabs(game); renderInventory(game); };
    game.dom.modalTabs.appendChild(b);
  }
}

export function renderInventory(game) {
  const body = game.dom.modalBody;
  const cat = game.state.manifest?.catalog || {};
  const stacks = game.state.localActorId ? game.state.getInventoryStacks(game.state.localActorId) : [];

  if (game.modalTab === "creative") {
    body.innerHTML = '<div class="grid-cards">' + (cat.items || []).filter(item => item.id).map(item =>
      `<button class="small" data-pick="${Number(item.id)}">${escapeHtml(item.name)}</button>`).join("") + "</div>";
    for (const button of body.querySelectorAll("button[data-pick]")) {
      button.onclick = () => game.dispatchRestAction({ action_type: "container_craft",
        payload: { op: "creative_pick", item_id: Number(button.dataset.pick) } });
    }
    return;
  }

  if (game.modalTab === "inventory") {
    const equipment = new Set(["armor", "accessory", "tool", "utility", "weapon", "melee", "ranged", "magic", "summon"]);
    const cards = stacks.map((s) => `
      <div class="item-card">
        <div class="item-card-head">
          <span>${escapeHtml(s.meta?.name || `#${s.itemId}`)} ×${Number(s.count)}</span>
          <span class="badge">${s.relationType === Relation.EQUIPPED ? "已装备" : `槽位 ${Number(s.slot) + 1}`}</span>
        </div>
        <div class="muted">${escapeHtml(s.meta?.category || "")} ${s.prefix ? `· 词缀:${escapeHtml(s.prefix)}` : ""} ${s.durability ? `· 耐久:${Number(s.durability)}` : ""}</div>
        <div class="form-row">
          ${s.relationType === Relation.EQUIPPED || equipment.has(s.meta?.category) ? `<button class="small" data-act="equip" data-item="${Number(s.itemId)}" data-slot="${Number(s.slot)}">${s.relationType === Relation.EQUIPPED ? "卸下" : "装备"}</button>` : ""}
          <button class="small" data-act="consume" data-item="${Number(s.itemId)}" data-slot="${Number(s.slot)}">使用</button>
          <button class="small" data-act="sell" data-item="${Number(s.itemId)}" data-slot="${Number(s.slot)}">出售</button>
          <button class="small" data-act="drop" data-item="${Number(s.itemId)}" data-slot="${Number(s.slot)}">丢弃</button>
        </div>
      </div>
    `).join("");
    body.innerHTML = `<div class="grid-cards">${cards || '<span class="muted">背包为空</span>'}</div>`;
    body.querySelectorAll("button[data-act]").forEach((btn) => {
      btn.onclick = () => {
        const act = btn.dataset.act;
        const itemId = Number(btn.dataset.item);
        const slot = Number(btn.dataset.slot);
        if (act === "equip") {
          const st = stacks.find((x) => x.itemId === itemId && x.slot === slot);
          const kind = st?.relationType === Relation.EQUIPPED ? 3 : 2;
          game.sendContainerAction(kind, 0, slot, -1, itemId);
        } else if (act === "consume") {
          game.sendContainerAction(6, 0, slot, slot, itemId);
        } else if (act === "sell") {
          game.dispatchRestAction({
            action_type: "sell",
            actor_id: game.state.localActorId,
            payload: { op: "sell", player: game.player.name, item_id: itemId, count: 1 },
          });
        } else if (act === "drop") {
          game.sendContainerAction(4, 0, slot, slot, itemId);
        }
      };
    });
    return;
  }

  if (game.modalTab === "craft") {
    const recipes = cat.recipes || [];
    body.innerHTML = `<div class="grid-cards">${recipes.map((r, idx) => {
      const outItem = game.state.itemById.get(r.output_item);
      const ins = (r.inputs || []).map((i) => `${game.state.itemById.get(i.item)?.name || `#${i.item}`}×${Number(i.count)}`).join(" + ");
      const station = game.state.cellById.get(r.station_cell);
      let stCell = r.station_cell ? (station?.name || `站台#${r.station_cell}`) : "徒手";
      const stationStyle=game.state.manifest.hud_schema.workstations?.[r.station_cell||0];
      const units=(r.inputs||[]).reduce((sum,i)=>sum+Number(i.count),0);
      if (stationStyle && units<=stationStyle.capacity)
        stCell=(stationStyle.name||stCell)+(stationStyle.suffix||"");
      return `
        <div class="item-card">
          <div class="item-card-head">
            <span>${escapeHtml(outItem?.name || r.id)} ×${Number(r.output_count)}</span>
            <span class="badge">${escapeHtml(stCell)}</span>
          </div>
          <div class="muted">材料: ${escapeHtml(ins)}</div>
          <button class="primary small" data-craft-idx="${idx}">合成</button>
        </div>
      `;
    }).join("")}</div>`;
    body.querySelectorAll("button[data-craft-idx]").forEach((btn) => {
      btn.onclick = () => game.sendContainerAction(5, 0, -1, -1, Number(btn.dataset.craftIdx));
    });
    return;
  }

  if (game.modalTab === "station") {
    const smelts = cat.smelt_recipes || [];
    const fuels = cat.fuels || [];
    const blockEntities = Array.from(game.state.entities.entries())
      .filter(([, e]) => e[Field.CLASS_TAG] === "block_entity");
    body.innerHTML = `
      <div class="form-col">
        <div class="muted">活跃加工站实例: ${blockEntities.length}</div>
        <div class="grid-cards">
          ${blockEntities.map(([eid, e]) => `
            <div class="item-card">
              <div class="item-card-head"><span>${escapeHtml(e[Field.NAME] || e[Field.SUB_KIND] || `站台#${eid}`)}</span><span class="badge">(${Number(e[Field.CELL_X] ?? 0)},${Number(e[Field.CELL_Y] ?? 0)},${Number(e[Field.CELL_Z] ?? 0)})</span></div>
              <div class="muted">进度: ${Number(e[Field.SMELT_PROGRESS] ?? 0)} · 燃料: ${Number(e[Field.FUEL_TICKS] ?? 0)}/${Number(e[Field.FUEL_MAX] ?? 0)}</div>
            </div>
          `).join("")}
        </div>
        <h4>可用配方</h4>
        <div class="grid-cards">
          ${smelts.map((sr) => `
            <div class="item-card">
              <div class="item-card-head"><span>${escapeHtml(game.state.itemById.get(sr.input_item)?.name || sr.input_item)} → ${escapeHtml(game.state.itemById.get(sr.output_item)?.name || sr.output_item)}</span></div>
              <div class="muted">耗时 ${Number(sr.cook_ticks)} ticks</div>
              <button class="primary small" data-smelt="${escapeHtml(sr.id)}">启动加工</button>
            </div>
          `).join("")}
        </div>
        <div class="muted">支持燃料: ${escapeHtml(fuels.map((fl) => `${game.state.itemById.get(fl.item_id)?.name || fl.item_id}(${Number(fl.burn_ticks)}t)`).join(", "))}</div>
      </div>
    `;
    body.querySelectorAll("button[data-smelt]").forEach((btn) => {
      btn.onclick = () => game.dispatchRestAction({
        action_type: "smelt",
        actor_id: game.state.localActorId,
        payload: { op: "smelt", player: game.player.name, recipe_id: btn.dataset.smelt },
      });
    });
    return;
  }

  if (game.modalTab === "shimmer") {
    const items = game.state.itemById;
    body.innerHTML = '<p>站在微光池边，选择背包中要转化的物品。</p><div class="grid-cards">' +
      cat.shimmer_transmutations.map(recipe => {
        const available = stacks.some(stack => stack.itemId === recipe.input_item && stack.relationType !== Relation.EQUIPPED);
        return `<div class="item-card"><div class="item-card-head">
          ${escapeHtml(items.get(recipe.input_item)?.name || recipe.input_item)} → ${escapeHtml(items.get(recipe.output_item)?.name || recipe.output_item)} ×${Number(recipe.output_count)}
          </div><button class="small" data-transmute="${Number(recipe.input_item)}" ${available ? "" : "disabled"}>转化</button></div>`;
      }).join("") + "</div>";
    for (const button of body.querySelectorAll("button[data-transmute]")) {
      button.onclick = () => game.dispatchRestAction({ action_type: "shimmer_transmute",
        payload: { op: "shimmer_transmute", item_id: Number(button.dataset.transmute) } });
    }
    return;
  }

  if (game.modalTab === "container") {
    const chests = Array.from(game.state.entities.entries())
      .filter(([, e]) => e[Field.CLASS_TAG] === "block_entity" && ["chest", "furnace"].includes(e[Field.SUB_KIND]));
    body.innerHTML = `<div class="grid-cards">${chests.map(([cid, e]) => {
      const cStacks = game.state.getInventoryStacks(cid);
      return `
        <div class="item-card">
          <div class="item-card-head"><span>${escapeHtml(e[Field.NAME] || `容器#${cid}`)}</span><span class="badge">ID ${escapeHtml(cid)}</span></div>
          <div class="muted">位置 (${Number(e[Field.CELL_X] ?? 0)},${Number(e[Field.CELL_Y] ?? 0)},${Number(e[Field.CELL_Z] ?? 0)}) · 物品 ${cStacks.length}</div>
          <div class="form-row">
            ${e[Field.SUB_KIND] === "chest" ? `<button class="small primary" data-store="${escapeHtml(cid)}">存入当前快捷栏物品</button>` : ""}
            ${cStacks.map((cs) => `<button class="small" data-take="${escapeHtml(cid)}" data-item="${Number(cs.itemId)}">取出 ${escapeHtml(cs.meta?.name || cs.itemId)}</button>`).join("")}
          </div>
        </div>
      `;
    }).join("") || '<span class="muted">当前视域内无容器实体</span>'}</div>`;
    body.querySelectorAll("button[data-store]").forEach((btn) => {
      btn.onclick = () => {
        const sel = game.getSelectedItemStack();
        if (!sel) { game.toast("请先在快捷栏选中要存入的物品", true); return; }
        game.sendContainerAction(1, bigIntToSafeNumber(btn.dataset.store), sel.slot, 0, sel.itemId);
      };
    });
    body.querySelectorAll("button[data-take]").forEach((btn) => {
      btn.onclick = () => game.sendContainerAction(1, bigIntToSafeNumber(btn.dataset.take), -1, 0, Number(btn.dataset.item));
    });
    return;
  }

  if (game.modalTab === "shop") {
    const npcs = Array.from(game.state.entities.entries()).filter(([, e]) => e[Field.CLASS_TAG] === "npc");
    const archetypes = cat.npc_archetypes || [];
    const sellCards = stacks
      .filter((s) => s.relationType === Relation.CONTAINS)
      .slice(0, 12)
      .map((s) => {
        const unitSell = Math.max(1, Math.floor(Number(s.meta?.price_copper ?? 10) / 2));
        return `<button class="small" data-sell-item="${Number(s.itemId)}">出售 ${escapeHtml(s.meta?.name || `#${s.itemId}`)} ×1 (+${unitSell}铜)</button>`;
      })
      .join("");
    body.innerHTML = `<div class="form-col"><div class="grid-cards">${archetypes.map((a) => {
      const matchedNpc = npcs.find(([, e]) => e[Field.SUB_KIND] === a.role || e[Field.NAME] === a.name);
      const items = [...(a.shop_items || []), ...(game.state.authority.awakenedMode ? (a.awakened_shop_items || []) : [])];
      return `
        <div class="item-card">
          <div class="item-card-head"><span>${escapeHtml(a.name)}</span><span class="badge">${escapeHtml(a.role)}</span></div>
          <div class="muted">偏好群系: ${escapeHtml(a.preferred_biome || "-")} ${matchedNpc ? `· 幸福度 ${Number(matchedNpc[1][Field.HAPPINESS] ?? 1).toFixed(2)}` : ""}</div>
          ${matchedNpc ? `<button class="small" data-talk="${escapeHtml(matchedNpc[0])}">交谈</button>` : ""}
          <div class="form-col" style="margin-top:4px">
            ${items.map((si) => `
              <button class="small" data-buy="${Number(si.item_id)}" data-npc="${matchedNpc ? escapeHtml(matchedNpc[0]) : 0}">
                购买 ${escapeHtml(game.state.itemById.get(si.item_id)?.name || `#${si.item_id}`)} (${Number(si.price_copper)}铜)
              </button>
            `).join("")}
          </div>
        </div>
      `;
    }).join("")}</div>${sellCards ? `<h4>快速出售背包物品</h4><div class="form-row" style="flex-wrap:wrap;gap:6px">${sellCards}</div>` : ""}</div>`;
    body.querySelectorAll("button[data-talk]").forEach((btn) => {
      btn.onclick = () => game.dispatchRestAction({
        action_type: "social",
        actor_id: game.state.localActorId,
        target_id: bigIntToSafeNumber(btn.dataset.talk),
        payload: { op: "npc_talk", player: game.player.name, target_entity_id: bigIntToSafeNumber(btn.dataset.talk) },
      });
    });
    body.querySelectorAll("button[data-buy]").forEach((btn) => {
      btn.onclick = () => game.dispatchRestAction({
        action_type: "buy",
        actor_id: game.state.localActorId,
        target_id: bigIntToSafeNumber(btn.dataset.npc),
        payload: { op: "buy", player: game.player.name, item_id: Number(btn.dataset.buy), count: 1 },
      });
    });
    body.querySelectorAll("button[data-sell-item]").forEach((btn) => {
      btn.onclick = () => game.dispatchRestAction({
        action_type: "sell",
        actor_id: game.state.localActorId,
        payload: { op: "sell", player: game.player.name, item_id: Number(btn.dataset.sellItem), count: 1 },
      });
    });
    return;
  }

  if (game.player.library && game.modalTab === "portal") {
    const portals = game.state.manifest?.portal_targets || [];
    body.innerHTML = `<div class="grid-cards">${portals.map((pt) => {
      const destWorld = game.player.worlds.find((w) => w.package_id === pt.target_package || w.world_id === pt.target_package);
      return `
        <div class="item-card">
          <div class="item-card-head"><span>${escapeHtml(pt.label || pt.target_package)}</span></div>
          <div class="muted">目标世界: ${escapeHtml(destWorld ? (destWorld.title || destWorld.world_key) : "暂未开放")}</div>
          <button class="primary small" data-portal-pkg="${escapeHtml(pt.target_package)}" data-portal-key="${escapeHtml(destWorld?.world_key || "")}">
            前往目标世界
          </button>
        </div>
      `;
    }).join("")}</div>`;
    body.querySelectorAll("button[data-portal-pkg]").forEach((btn) => {
      btn.onclick = async () => {
        const targetKey = btn.dataset.portalKey;
        if (!targetKey) { game.toast("目标世界尚未开放", true); return; }
        const res = await game.dispatchRestAction({
          action_type: "portal",
          actor_id: game.state.localActorId,
          payload: { op: "portal_transfer", player: game.player.name, target_world: targetKey },
        });
        if (res?.ok) {
          game.closeModal();
          await game.player.enter(targetKey);
        }
      };
    });
    return;
  }

  if (game.modalTab === "boss") {
    const bosses = cat.bosses || [];
    body.innerHTML = `<div class="grid-cards">${bosses.map((b) => `
      <div class="item-card">
        <div class="item-card-head"><span>${escapeHtml(b.name)}</span><span class="badge">HP ${Number(b.max_hp)}</span></div>
        <div class="muted">奖励: ${escapeHtml(game.state.itemById.get(b.reward_item)?.name || b.reward_item)}</div>
        <button class="danger small" data-summon="${escapeHtml(b.key)}">召唤首领</button>
      </div>
    `).join("")}</div>`;
    body.querySelectorAll("button[data-summon]").forEach((btn) => {
      btn.onclick = () => game.dispatchRestAction({
        action_type: "summon_boss",
        actor_id: game.state.localActorId,
        payload: { op: "summon_boss", player: game.player.name, boss_key: btn.dataset.summon },
      });
    });
  }
}
