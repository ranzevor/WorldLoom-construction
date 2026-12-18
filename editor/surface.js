import {decisionSummary} from "./residents.js";
import {SpatialPainter} from "./painter.js";
const $ = id => document.getElementById(id);

function position(item, dimensions) {
  return (dimensions === 3 ? [item.x,item.y,item.z] : [item.x,item.y]).join(", ");
}

function inSelection(start, end, cell, outline) {
  const x = (cell.col-start.col)*(cell.col-end.col);
  const y = (cell.row-start.row)*(cell.row-end.row);
  return x <= 0 && y <= 0 && (!outline || x === 0 || y === 0);
}

function materialPalette(palette,swatches,materials,changed) {
  const options = materials.filter(m => m.id !== 0);
  const previous = palette.value;
  palette.replaceChildren(...options.map(m => new Option(m.name || m.key,m.id)));
  if (options.some(m => String(m.id) === previous)) palette.value = previous;
  const select = () => {
    for (const el of swatches.children)
      el.setAttribute("aria-pressed",String(el.dataset.material === palette.value));
  };
  palette.onchange = () => {
    select();
    changed?.();
  };
  swatches.replaceChildren(...options.slice(0,6).map(m => {
    const button = document.createElement("button");
    button.type = "button";
    button.title = m.name || m.key;
    button.setAttribute("aria-label",button.title);
    button.style.setProperty("--material",m.color);
    button.dataset.material = m.id;
    button.onclick = () => {
      palette.value = String(m.id);
      palette.onchange();
    };
    return button;
  }));
  select();
}

function terrainEdits(canvas,action,material,anchor,outline) {
  const {selected,projection:{cells},doc:{spatial}} = canvas;
  const iso = spatial.dimensions === 3;
  if (!selected || (action === "paint" && iso && (anchor || selected).y >= (spatial.ceiling ?? spatial.max_y))) return [];
  const region = anchor ? cells.filter(c => inSelection(anchor,selected,c,outline)) : [selected];
  const cell_id = action === "erase" ? 0 : material;
  const edits = [];
  for (const cell of region) {
    const y = iso ? (anchor || cell).y + Number(action === "paint") : cell.y;
    if (action === "paint") {
      if (iso ? cell.y >= y : cell.id) continue;
    } else if (cell.y !== y || !cell.id || cell.id === cell_id) continue;
    edits.push({kind:"cell",x:cell.x,y,z:cell.z,cell_id});
  }
  return edits;
}

function windowCells(s,colors) {
  return s.cells.map((id, i) => {
    const col = i % s.width, row = Math.floor(i / s.width);
    const x = s.origin_x + col;
    const y = s.dimensions === 3 ? s.heights[i] : s.origin_y + row;
    const z = s.dimensions === 3 ? s.origin_z + row : 0;
    return {
      col, row, x, y, z, id, material: colors.get(id),
      color: colors.get(id)?.color || "#647782",
      side: colors.get(s.side_cells?.[i])?.color,
    };
  });
}

class SurfaceGrid {
  constructor(doc) {
    this.doc = doc;
    const s = doc.spatial;
    this.materials = new Map(s.materials.map(m => [m.id,m]));
    this.cells = windowCells(s,this.materials);
    for (const change of doc.changes || []) {
      if (change.kind !== "cell") continue;
      const cell = this.cellAt(change.x,this.row(change));
      if (cell && (s.dimensions === 2 || change.y <= (s.ceiling ?? s.max_y))) cell.edited = true;
    }
    this.painter=new SpatialPainter(this);
  }

  turn(x,y,quarter) {
    return [[x,y], [-y,x], [-x,-y], [y,-x]][quarter];
  }

  row(item) {
    return this.doc.spatial.dimensions === 3 ? item.z : item.y;
  }

  cellAt(x, row) {
    const s = this.doc.spatial;
    const i = x - s.origin_x, j = row - (s.dimensions === 3 ? s.origin_z : s.origin_y);
    return i >= 0 && i < s.width && j >= 0 && j < s.height ? this.cells[j*s.width+i] : null;
  }

  contains(item) {
    return this.cellAt(item.x,this.row(item)) === item;
  }

  selection(previous) {
    const center = this.doc.spatial;
    if (previous) {
      const item = this.cellAt(previous.x,this.row(previous));
      if (item) return item;
    }
    return this.cellAt(center.x,this.row(center));
  }

  step(item, direction, quarter) {
    const [dx,dy] = this.turn(...direction,(4-quarter)%4);
    const x = item.x+dx, row = this.row(item)+dy;
    return {x,row,item:this.cellAt(x,row)};
  }

  render(ctx, viewport) {
    this.painter.render(ctx,viewport);
  }
}


export const editKinds=["cell"];

export function describeEdit(change,doc) {
  if (change.kind === "cell") {
    const name = doc.spatial?.materials.find(m => m.id === change.cell_id)?.name;
    return `(${position(change,doc.spatial?.dimensions ?? 3)}) → ${change.cell_id ? name || "#" + change.cell_id : "移除"}`;
  }
}

export function viewport(spatial) {
  const axis=spatial.dimensions===3?"z":"y";
  return {x:spatial.x,[axis]:spatial[axis],width:spatial.width,height:spatial.height,ceiling:spatial.ceiling};
}

export function openingChanges(proposal) {return proposal.cells;}
export function appendEdits(definition,edits,profile,pending) {
  const maximum=profile?.authoring?.cells?.maxItems??0;
  if ((definition.cells?.length||0)+pending.length+edits.length>maximum)
    throw Error("本世界的开局最多可编辑 "+maximum+" 个格子。");
  pending.push(...edits);
}
export function applyEdits(proposal,edits) {
  proposal.cells=[...(proposal.cells||[]),...edits];
}

export class EditorSurface {
  constructor(owner,mount,signal) {
    this.owner=owner;
    this.canvas=owner.canvas;
    this.signal=signal;
    this.outline=false;
    mount("locator",`<div id="world-locator" class="wl-locator" hidden>
            <span class="wl-view-name" id="world-view-name"></span>
            <form id="world-jump" class="wl-glass">
              <label>X<input type="number" id="world-x" step="1" required aria-label="中心横坐标"></label>
              <label><span id="world-axis">Z</span><input type="number" id="world-axis-value" step="1" required aria-label="中心纵坐标"></label>
              <button type="submit" title="定位坐标" aria-label="定位坐标"><svg class="wl-icon" viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="7"/><path d="M12 2v6m0 8v6M2 12h6m8 0h6"/></svg></button>
            </form>
          </div>`);
    mount("camera",`<button id="world-turn" title="旋转视角" aria-label="旋转视角" type="button"><svg class="wl-icon" viewBox="0 0 24 24" aria-hidden="true"><path d="M21 4v6h-6m5.6 0A9 9 0 1 0 20 17"/></svg></button>
            <button id="world-home" title="回到初始视野" aria-label="回到初始视野" type="button"><svg class="wl-icon" viewBox="0 0 24 24" aria-hidden="true"><path d="M3 10 12 3l9 7v10h-7v-7h-4v7H3z"/></svg></button>`);
    mount("overlay",`<div id="world-slice" class="wl-glass" hidden>
            <label for="world-ceiling">显示至 <output id="world-slice-label" for="world-ceiling"></output></label>
            <input type="range" id="world-ceiling" aria-label="可见的最高层" step="1">
            <button id="world-all-layers" type="button" title="显示全部高度" aria-label="显示全部高度">全部</button>
          </div>`);
    mount("symbol",`<span class="wl-color" id="world-color"></span>`);
    mount("selection",`<button id="world-center" class="wl-text-btn" type="button">居中</button>
            <button id="world-range" class="wl-text-btn" type="button" aria-pressed="false" title="以当前格为起点，再点选另一角">框选</button>
            <button id="world-outline" class="wl-text-btn" type="button" aria-pressed="false" title="仅修改矩形最外圈，保留内部" hidden>仅边缘</button>
            <span id="world-range-size" role="status" hidden></span>`);
    mount("tools",`<fieldset id="world-terrain" class="wl-tool-row" hidden>
            <div id="world-swatches" class="material-swatches" role="group" aria-label="常用材料"></div>
            <select id="world-material" aria-label="材料"></select>
            <button class="btn btn-primary" type="button" id="world-paint">放置</button>
            <button class="btn" type="button" id="world-replace">替换</button>
            <button class="btn" type="button" id="world-erase">移除</button>
          </fieldset>`);
    this.bindControls();
  }

  get document() {return this.owner.document;}
  summary(item) {return item?.decision?decisionSummary(item):"";}
  time(doc) {
    if (!Number.isFinite(doc.day_time)) return "";
    const minutes=Math.floor(doc.day_time*1440)%1440;
    return [Math.floor(minutes/60),minutes%60].map(n=>String(n).padStart(2,"0")).join(":");
  }
  get editing() {return !!this.rangeStart || document.activeElement?.matches("#world-jump input,#world-ceiling");}
  notice(text) {this.owner.notice(text);}
  show(doc,editSpace) {
    const s=doc.spatial;
    this.spatial=s;
    this.rangeStart=null;
    this.hasBrush=!!(editSpace && s.materials?.length && s.authoring?.cells?.maxItems>0);
    const canLocate=!!this.document.locate;
    $("world-turn").hidden=s.dimensions!==3;
    $("world-home").hidden=$("world-locator").hidden=!canLocate;
    $("world-terrain").hidden=!this.hasBrush;
    if (canLocate) this.locator(s);
    if (this.hasBrush) materialPalette($("world-material"),$("world-swatches"),s.materials,()=>{
      if (this.rangeStart) this.owner.select(this.canvas.selected);
    });
    this.renderSlice(canLocate?s:null);
    return new SurfaceGrid(doc);
  }
  enabled(blocked) {
    for (const id of ["world-terrain","world-center","world-home","world-ceiling","world-range","world-outline"])
      $(id).disabled=blocked;
    $("world-all-layers").disabled=blocked || this.spatial.ceiling===this.spatial.max_y;
  }
  restore() {this.renderSlice(this.document.locate?this.spatial:null);}
  entities(doc) {
    return this.document.locate?doc.entities.filter(e=>Number.isFinite(e.x)):[];
  }
  reveal(entity) {
    this.document.locate?.(Math.floor(entity.x),Math.floor(this.spatial.dimensions===3?entity.z:entity.y));
  }
  focusChange(change) {
    const s=this.spatial;
    const row=s.dimensions===3?change.z:change.y;
    const item=this.canvas.projection?.cellAt(change.x,row);
    if (s.dimensions===3 && (s.ceiling<change.y || item?.y>change.y))
      return this.document.request("open",{view:{...this.document.view,x:change.x,z:row,ceiling:change.y}});
    if (!item) return this.document.locate(change.x,row);
    this.canvas.fit();
    this.canvas.select(item);
    this.canvas.canvas.focus();
  }
  locate(x,row) {
    const s=this.spatial,axis=s.dimensions===3?"z":"y";
    if (x<s.min_x || x>s.max_x || row<s["min_"+axis] || row>s["max_"+axis])
      return this.notice("已到达世界边界。");
    return this.document.request("open",{view:{...this.document.view,x,[axis]:row}});
  }
  changeLayer(ceiling) {
    if (this.document.busy || ceiling===this.spatial.ceiling) return;
    return this.document.request("open",{view:{...this.document.view,ceiling}},{keepSelection:true});
  }
  pointWindow(selected) {
    return selected?{x:selected.x,y:selected.y,z:selected.z,width:1,height:1}:undefined;
  }
  readSelection(doc) {return doc.observed_cells?.[0];}
  context(doc,item) {
    const s=doc.spatial;
    return {
      selection:s && item ? {x:item.x,y:item.y,z:item.z,cell_id:item.cell_id ?? item.id} : item,
      selection_area:s && this.rangeStart && item ? {
        start:{x:this.rangeStart.x,y:this.rangeStart.y,z:this.rangeStart.z},
        end:{x:item.x,y:item.y,z:item.z}, outline:this.outline, material:Number($("world-material").value),
      } : undefined,
      observed_cells:doc.observed_cells,policy_schema:s?.authoring?.policy,
      dimensions:s?.dimensions,materials:s?.materials?.map(({id,name}) => ({id,name})),
    };
  }
  tools(body,{section,row,append,close}) {
    const doc=this.canvas.doc,owner=this.document,canvas=this.canvas;
    const area=section(body,doc.spatial.dimensions+"D · 空间范围");
    const data=doc.spatial;
    row(area,"当前视区",data.width+" × "+data.height);
    if (data.dimensions===3 && owner.locate) {
      const height=append(area,"input");
      height.setAttribute("aria-label","最高可见层");
      height.type="number";
      height.step=1;
      if (data.min_y!=null) height.min=data.min_y;
      height.max=data.max_y;
      height.value=data.ceiling;
      const choose=append(area,"button","显示至指定层","btn");
      choose.onclick=()=>{
        if (!height.reportValidity() || !Number.isSafeInteger(height.valueAsNumber)) return;
        close();
        this.changeLayer(height.valueAsNumber);
      };
    }
    const go=append(area,"button","查看空间画布","btn");
    go.onclick=()=>{close();canvas.fit();canvas.invalidate();};
  }
  locator(s) {
    const iso = s.dimensions === 3;
    $("world-view-name").textContent = iso ? "3D · 等距" : "2D · 侧视";
    $("world-axis").textContent = iso ? "Z" : "Y";
    for (const [axis,input] of [["x",$("world-x")],[iso ? "z" : "y",$("world-axis-value")]]) {
      if (document.activeElement !== input) input.value = s[axis];
      input.min = s["min_"+axis];
      input.max = s["max_"+axis];
    }
  }

  select(item,scope) {
    const s=this.spatial;
    $("world-range").hidden=!this.hasBrush;
    $("world-center").hidden=!this.document.locate;
    $("world-range-size").hidden=$("world-outline").hidden=!this.rangeStart;
    scope.textContent="选区 · "+(item.material?.name||"空气")+" ("+position(item,s.dimensions)+")";
    $("world-color").style.backgroundColor = item.color;
    this.owner.selection.textContent = `${item.material?.name || (item.id ? "#"+item.id : "空气")}  ( ${position(item,s.dimensions)} )`;
    const anchor = this.rangeStart;
    const iso = s.dimensions === 3;
    $("world-outline").hidden = !anchor;
    $("world-outline").setAttribute("aria-pressed",String(!!anchor && this.outline));
    $("world-range").setAttribute("aria-pressed",String(!!anchor));
    $("world-range").textContent = anchor ? "取消框选" : "框选";
    if (anchor) {
      const width = Math.abs(item.col-anchor.col)+1, height = Math.abs(item.row-anchor.row)+1;
      $("world-range-size").textContent = width*height === 1 ? "点选另一角" :
        `${width} × ${height} 格` + (iso ? ` · 在 Y ${anchor.y+1} 铺设` : "");
      scope.textContent = `框选 · ${width} × ${height} 格${this.outline ? " · 仅边缘" : ""} · ${$("world-material").selectedOptions[0]?.text || "当前材料"}`;
    }
    for (const c of this.canvas.projection.cells) {
      c.inRange = !!anchor && inSelection(anchor,item,c,this.outline);
    }
    $("world-paint").textContent = iso ? (anchor ? "铺设" : "叠放") : "填充";
    $("world-paint").hidden = !anchor && !iso && Boolean(item.id);
    $("world-paint").disabled = iso && (anchor || item).y >= (s.ceiling ?? s.max_y);
    $("world-paint").title = $("world-paint").disabled ? "上方超出可见高度，请先调整切层" : "只填入空格";
    $("world-replace").hidden = !anchor && !item.id;
    $("world-erase").disabled = !anchor && !item.id;
    for (const id of ["world-replace","world-erase"])
      $(id).title = anchor && iso ? `仅处理 Y ${anchor.y} 的可见方块` : "";
  }

  renderSlice(s) {
    $("world-slice").hidden = s?.dimensions !== 3 || s.ceiling == null;
    if ($("world-slice").hidden) return;
    const slider = $("world-ceiling");
    slider.min = s.min_y;
    slider.max = s.max_y;
    slider.value = s.ceiling;
    this.sliceLabel();
  }

  sliceLabel() {
    const slider = $("world-ceiling");
    $("world-slice-label").value = slider.value === slider.max ? "顶部" : "Y " + slider.value;
  }

  paint(action) {
    if (!this.hasBrush || $("world-terrain").disabled) return;
    const edits = terrainEdits(this.canvas,action,Number($("world-material").value),this.rangeStart,this.outline);
    if (!edits.length) return this.notice("所选区域没有可修改的格子。请调整选区、高度或材料。");
    try { this.document.editPackage(edits);this.rangeStart=null; }
    catch (error) { this.notice(error.message); }
  }

  bindControls() {
    $("world-turn").onclick = () => this.canvas.rotate();
    $("world-ceiling").oninput = () => this.sliceLabel();
    $("world-ceiling").onchange = e => this.changeLayer(e.target.valueAsNumber);
    $("world-all-layers").onclick = () => this.changeLayer(this.canvas.doc.spatial.max_y);
    $("world-home").onclick = () => {
      this.canvas.quarter = 0;
      this.document.home?.();
    };
    $("world-center").onclick = () => {
      const c = this.canvas.selected;
      if (c) this.document.locate?.(c.x,this.canvas.doc.spatial.dimensions === 3 ? c.z : c.y);
    };
    $("world-jump").onsubmit = e => {
      e.preventDefault();
      this.document.locate?.($("world-x").valueAsNumber,$("world-axis-value").valueAsNumber);
    };
    $("world-range").onclick = () => {
      this.outline = false;
      this.rangeStart = this.rangeStart ? null : this.canvas.selected;
      this.canvas.select(this.canvas.selected);
      this.owner.viewport.focus({preventScroll:true});
      if (!this.rangeStart) this.document.sync?.();
    };
    $("world-outline").onclick = () => {
      if (!this.rangeStart || $("world-terrain").disabled) return;
      this.outline = !this.outline;
      this.canvas.select(this.canvas.selected);
      this.owner.viewport.focus({preventScroll:true});
    };
    this.owner.viewport.addEventListener("keydown",e => {
      if (e.key === "Escape" && this.rangeStart) {
        e.stopPropagation();
        $("world-range").click();
      }
    },{signal:this.signal});
    for (const action of ["paint","replace","erase"]) $("world-"+action).onclick = () => this.paint(action);
  }
}
