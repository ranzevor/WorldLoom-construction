// Project exactly the cells in the current window. Keep picking in the same painter's order.
const clamp = (n, a, b) => Math.max(a, Math.min(b, n));

function shade(hex, value) {
  const rgb = Number.parseInt(hex.slice(1), 16);
  const channel = n => clamp(Math.round(((rgb >> n) & 255) * value), 0, 255);
  return `rgb(${channel(16)}, ${channel(8)}, ${channel(0)})`;
}

// Deterministic texture coordinates keep surfaces stable when panning and slicing.
function grainAt(x,y,z) {
  const key = Math.imul(x,73856093) ^ Math.imul(y,19349663) ^ Math.imul(z,83492791);
  return Math.imul(key ^ (key >>> 15), 0x45d9f3b) >>> 0;
}

// All marks stay inside a 12 × 12 material face. Project that same face onto
// the diamond, its two sides, or the side-view square.
function texture(ctx,type,seed,pixels,top = false) {
  if (!type || pixels < 8) return;
  const u = seed % 5, v = (seed >>> 9) % 5;
  const mark = (color,x,y,w,h) => {
    ctx.fillStyle = color;
    ctx.fillRect(x,y,w,h);
  };
  if (type === "bark") {
    if (top) {
      mark("#2e1c1652",2,2,8,8);
      mark("#efc08b69",3,3,6,6);
      mark("#35221d4f",5,5,2,2);
    } else {
      mark("#23142640",2,0,1,12);
      mark("#ffddaa30",5,0,2,12);
      mark("#2517274a",8,u,1,7);
    }
  } else if (type === "wood" || type==="planks") {
    mark("#27151544",0,5,12,1);
    mark("#fff5ce35",0,6,12,1);
    mark("#2e1b1529",u,9,5,1);
  } else if (type === "smooth" || type==="light") {
    mark("#e2ffff40",u+1,2,5,0.8);
    mark("#eefbff22",v+3,8,4,0.8);
  } else if (type === "leaf" || type==="grass") {
    mark("#aafa652c",1+u,1+v,2,2);
    mark("#dafc971f",7+v%3,2+u,2,1);
    mark("#002b213d",5+v,7+u%3,2,2);
    mark("#07331b2b",u,7,2,1);
  } else if (type === "ore") {
    mark("#111a2a44",u,4,4,4);
    mark("#fff7c94d",u,3,3,2);
    mark("#e6ffff73",7,6+v,3,2);
  } else {
    const width = type === "stone" ? 3 : 1.5;
    mark("#13223532",u+1,5+v,width,1.5);
    mark("#fff5d51e",5+v,1+u,width,1);
    if (pixels > 16) mark("#05122126",6+u,7+v,1,1);
  }
}

function polygon(points) {
  const path = new Path2D();
  points.forEach(([x,y], i) => i ? path.lineTo(x,y) : path.moveTo(x,y));
  path.closePath();
  return path;
}

function face(ctx, points, color, edge = color) {
  const path = polygon(points);
  ctx.fillStyle = color;
  ctx.fill(path);
  ctx.strokeStyle = edge;
  ctx.lineWidth = 0.65;
  ctx.stroke(path);
  return path;
}

function marker(ctx, path, selected, hover) {
  if (!selected && !hover) return;
  ctx.save();
  ctx.lineJoin = "round";
  ctx.strokeStyle = "#09202dda";
  ctx.lineWidth = selected ? 4.5 : 3;
  ctx.stroke(path);
  ctx.fillStyle = selected ? "#fff4b544" : "#ffffff42";
  ctx.fill(path);
  ctx.strokeStyle = selected ? "#ffe6a0" : "#feffff";
  ctx.lineWidth = selected ? 2.3 : 1.3;
  ctx.stroke(path);
  ctx.restore();
}

function columnLevels(s,i,y) {
  const levels = new Uint16Array(y+1);
  const runs = s.columns?.[i];
  if (runs) {
    for (let j=0; j+2<runs.length; j+=3) levels.fill(runs[j+2],runs[j],runs[j+1]+1);
  } else if (y >= 0) {
    levels[y] = s.cells[i];
    if (y > 0) levels[y-1] = s.side_cells?.[i] || 0;
  }
  return levels;
}

// Ambient exposure for the visible section only. Open air receives light
// from above, then disperses it horizontally into nearby cavities.
function sectionLight(cells,width) {
  const light = new Uint8Array(cells.length);
  const queue = [];
  for (let x=0; x<width; x++) {
    for (let i=x; i<cells.length; i+=width) {
      light[i] = 8;
      if (cells[i].id && cells[i].material?.solid) break;
      queue.push(i);
    }
  }
  const spread = (i,n) => {
    if (i < 0 || i >= cells.length || n <= light[i]) return;
    light[i] = n;
    if (!cells[i].id || !cells[i].material?.solid) queue.push(i);
  };
  for (let i=0; i<queue.length; i++) {
    const index = queue[i], next = light[index]-1;
    if (index%width) spread(index-1,next);
    if (index%width+1<width) spread(index+1,next);
    spread(index-width,next);
    spread(index+width,next);
  }
  return light;
}

export class SpatialPainter {
  constructor(model) {
    this.model = model;
    const s = model.doc.spatial;
    this.textures = new Map(s.materials.map(m => [m.id,m.texture]));
    if (s.dimensions === 2) {
      this.exposure = sectionLight(model.cells,s.width);
      for (const c of model.cells) c.grain = grainAt(c.x,c.y,c.z);
    } else {
      for (const [i,c] of model.cells.entries()) c.levels = columnLevels(s,i,c.y);
    }
  }

  render(ctx,view) {
    if (this.model.doc.spatial.dimensions === 3) this.drawRelief(ctx,view);
    else this.drawSection(ctx,view);
    this.drawWeather(ctx,view.w,view.h);
    this.drawOverlay(ctx,view);
  }

  drawRelief(ctx,view) {
    const {w,h,cx,cy} = view;
    const s = this.model.doc.spatial;
    const floor = s.floor_y ?? Math.max(0,Math.min(...s.heights)-1);
    const depth = 0.88;
    let bottom = -Infinity, top = Infinity;
    for (const c of this.model.cells) {
      const [u,v] = this.model.turn(c.col-(s.width-1)/2, c.row-(s.height-1)/2, view.quarter);
      c.u = u-v;
      c.v = (u+v)*0.5;
      c.level = c.v - c.y*depth;
      bottom = Math.max(bottom,c.v-(floor-1)*depth+0.5);
      top = Math.min(top,c.level-0.5);
    }
    const size = Math.max(.1,Math.min((w-24)/(s.width+s.height),Math.max(h-96,h*.66)/(bottom-top)))*view.scale;
    const mid = cy-(bottom+top)*size/2;
    const step = size*depth, half = size/2;
    const directions = [[0,1],[1,0]].map(([x,y]) => this.model.turn(x,y,(4-view.quarter)%4));
    const [[lx,lz],[rx,rz]] = directions;
    const ordered = [...this.model.cells].sort((a,b) => a.v-b.v);
    for (const c of ordered) {
      const x = cx+c.u*size, peak = mid+c.level*size;
      c.screen = [x,peak];
      if (x+size < 0 || x-size > w || peak-half > h) continue;
      if (!c.id) {
        const path = face(ctx,[[x,peak-half],[x+size,peak],[x,peak+half],[x-size,peak]],"#142834","#26434d");
        view.hits.push({item:c,path,bounds:[x-size,peak-half,x+size,peak+half]});
        this.markCell(ctx,view,path,c);
        continue;
      }
      const left = this.model.cellAt(c.x+lx,c.z+lz)?.levels;
      const right = this.model.cellAt(c.x+rx,c.z+rz)?.levels;
      const backLeft = this.model.cellAt(c.x-rx,c.z-rz)?.levels;
      const backRight = this.model.cellAt(c.x-lx,c.z-lz)?.levels;
      // Far to near, bottom to top. An opaque neighbour hides only its own
      // altitude, so a gap in a canopy never closes off the trunk below it.
      for (let level=floor; level<=c.y; level++) {
        const id = c.levels[level];
        if (!id) continue;
        const roof = !c.levels[level+1];
        if (!roof && left?.[level] && right?.[level]) continue;
        const y = peak+(c.y-level)*step;
        if (y-half > h || y+half+step < 0) continue;
        const color = this.model.materials.get(id)?.color || c.color;
        const type = this.textures.get(id);
        const seed = grainAt(c.x,level,c.z);
        const variation = ((seed & 63)-31)/660;
        // Lower faces occlude whatever is behind them but cannot redirect a
        // surface edit to a different height. A slice exposes that height.
        const item = level === c.y ? c : null;
        const side = (sign,neighbor) => {
          if (neighbor?.[level]) return;
          const outerX = x+sign*size;
          const light = (sign < 0 ? .82 : .63) + variation - (neighbor?.[level+1] ? .12 : 0);
          const wall = face(ctx,[[outerX,y],[x,y+half],[x,y+half+step],[outerX,y+step]],
            shade(color,light),shade(color,light*.94));
          view.hits.push({item,path:wall,bounds:[Math.min(x,outerX),y,Math.max(x,outerX),y+half+step]});
          ctx.save();
          ctx.transform(-sign*size/12,half/12,0,step/12,outerX,y);
          texture(ctx,type,seed,size);
          if (roof) {
            ctx.fillStyle = "#fff9cf2a";
            ctx.fillRect(0,0,12,.8);
          }
          if (neighbor?.[level-1]) {
            ctx.fillStyle = "#0b1d3140";
            ctx.fillRect(0,9.5,12,2.5);
          }
          ctx.restore();
        };
        side(-1,left);
        side(1,right);
        if (!roof) continue;
        const next = level+1;
        const shaded = backLeft?.[next] || backRight?.[next];
        const light = (item ? 1.055 : .78) + variation - (shaded ? .11 : 0);
        const path = face(ctx,[[x,y-half],[x+size,y],[x,y+half],[x-size,y]],
          shade(color,light),shade(color,light*.94));
        view.hits.push({item,path,bounds:[x-size,y-half,x+size,y+half]});
        ctx.save();
        ctx.transform(size/12,half/12,-size/12,half/12,x,y-half);
        texture(ctx,type,seed,size,true);
        ctx.fillStyle = backLeft?.[next] ? "#0a192833" : "#fff8cb26";
        ctx.fillRect(0,0,backLeft?.[next] ? 2.4 : .7,12);
        ctx.fillStyle = backRight?.[next] ? "#0a192830" : "#fffee420";
        ctx.fillRect(0,0,12,backRight?.[next] ? 2.4 : .6);
        ctx.fillStyle = "#0b1c3330";
        if (left?.[next]) ctx.fillRect(0,10,12,2);
        if (right?.[next]) ctx.fillRect(10,0,2,12);
        ctx.restore();
        if (item) this.markCell(ctx,view,path,item);
      }
    }
  }

  markCell(ctx,view,path,item) {
    if (item.inRange) {
      ctx.fillStyle = "#10eab848";
      ctx.fill(path);
      ctx.strokeStyle = "#26aa92a3";
      ctx.lineWidth = 1;
      ctx.stroke(path);
    }
    if (item.edited && item !== view.selected) {
      ctx.strokeStyle = "#75ffe0";
      ctx.lineWidth = 1.8;
      ctx.stroke(path);
    }
    marker(ctx,path,item === view.selected,item === view.hover);
  }

  drawSection(ctx,view) {
    const {w,h,cx,cy} = view;
    const s = this.model.doc.spatial;
    const size = Math.max(.1,Math.min((w-28)/s.width,Math.max(h-88,h*.68)/s.height))*view.scale;
    const x0 = cx-s.width*size/2, y0 = cy-s.height*size/2;
    const air = ctx.createLinearGradient(0,y0,0,y0+size*s.height);
    air.addColorStop(0,"#265879");
    air.addColorStop(.58,"#75b0ba");
    air.addColorStop(1,"#37596a");
    ctx.fillStyle = air;
    ctx.fillRect(x0,y0,s.width*size,s.height*size);
    ctx.strokeStyle = "#bdd7e633";
    ctx.lineWidth = 1;
    ctx.strokeRect(x0,y0,s.width*size,s.height*size);
    for (const [index,c] of this.model.cells.entries()) {
      const x = x0+c.col*size, y = y0+c.row*size;
      c.screen = [x+size/2,y+size/2];
      if (x+size < 0 || y+size < 0 || x > w || y > h) continue;
      const path = new Path2D();
      path.rect(x,y,size,size);
      const daylight = this.exposure[index]/8;
      const above = this.model.cellAt(c.x,c.y-1);
      const left = this.model.cellAt(c.x-1,c.y);
      if (c.id) {
        const exposed = above?.id === 0;
        const light = .79+daylight*.23+((c.grain & 63)-31)/675;
        ctx.fillStyle = shade(c.color,light);
        ctx.fillRect(x,y,size+.35,size+.35);
        ctx.save();
        ctx.transform(size/12,0,0,size/12,x,y);
        texture(ctx,this.textures.get(c.id),c.grain,size);
        if (left?.id === 0) {
          ctx.fillStyle = "#fffbe525";
          ctx.fillRect(0,0,1.1,12);
        }
        ctx.fillStyle = exposed ? "#fff5be63" : above?.id === c.id ? "#ffffff09" : "#10142022";
        ctx.fillRect(0,0,12,exposed ? 1.7 : .7);
        ctx.fillStyle = "#0a152330";
        if (this.model.cellAt(c.x+1,c.y)?.id === 0) ctx.fillRect(10.6,0,1.4,12);
        ctx.fillRect(0,11,12,1);
        ctx.restore();
      } else {
        if (daylight < 1) {
          ctx.fillStyle = `rgba(6,19,33,${.92*(1-daylight)})`;
          ctx.fillRect(x,y,size+.35,size+.35);
        }
        ctx.fillStyle = "#05172736";
        if (above?.id) ctx.fillRect(x,y,size,size*.22);
        if (left?.id) ctx.fillRect(x,y,size*.14,size);
        ctx.lineWidth = .65;
        ctx.strokeStyle = "#ffffff13";
        ctx.stroke(path);
      }
      view.hits.push({item:c,path,bounds:[x,y,x+size,y+size]});
    }
    for (const {path,item} of view.hits) this.markCell(ctx,view,path,item);
  }

  drawWeather(ctx,w,h) {
    if (Number.isFinite(this.model.doc.day_time)) {
      // The package owns the day clock. Keep the same night interval as the player view.
      const distance = Math.abs(this.model.doc.day_time - .5);
      const twilight = clamp((distance-.22)/.16,0,1);
      if (twilight) {
        ctx.save();
        ctx.globalCompositeOperation = "source-atop";
        ctx.fillStyle = `rgba(26,40,92,${twilight*.45})`;
        ctx.fillRect(0,0,w,h);
        ctx.restore();
      }
    }
    const state = this.model.doc.policy?.weather;
    if (state !== "rain" && state !== "storm") return;
    const storm = state === "storm";
    ctx.save();
    ctx.fillStyle = storm ? "#14182952" : "#1528432b";
    ctx.fillRect(0,0,w,h);
    ctx.strokeStyle = storm ? "#b9d7f15c" : "#b5dcee47";
    ctx.lineWidth = 1;
    ctx.beginPath();
    const drift = Number(this.model.doc.world_time) % 120;
    for (let i = 1; i < w*h/(storm ? 1500 : 3000); ++i) {
      const x = ((i*293 + i*i*7 + drift) % 1181) * w/1181;
      const y = ((i*977 + drift*11) % 1031) * h/1031;
      const len = 4+i%8;
      ctx.moveTo(x,y);
      ctx.lineTo(x-len*(storm ? .62 : .28),y+len);
    }
    ctx.stroke();
    ctx.restore();
  }

  drawOverlay(ctx,view) {
    const labels = [];
    const s = this.model.doc.spatial;
    for (const entity of this.model.doc.entities) {
      if (!Number.isFinite(entity.x)) continue;
      if (s.dimensions === 3 && entity.y > s.ceiling + 1) continue;
      const cell = this.model.cellAt(Math.floor(entity.x), Math.floor(s.dimensions === 3 ? entity.z : entity.y));
      if (!cell) continue;
      const [x,y] = cell.screen;
      const pin = new Path2D();
      pin.arc(x,y,4,0,Math.PI*2);
      ctx.fillStyle = "#7affe0";
      ctx.fill(pin);
      ctx.lineWidth = 2;
      ctx.strokeStyle = "#102a32";
      ctx.stroke(pin);
      view.hits.push({item:cell,path:pin});
      const label = entity.name || "#" + entity.id;
      ctx.font = "bold 11px system-ui";
      const width = Math.min(112,ctx.measureText(label).width)+16;
      if (labels.some(l => Math.abs(l.x-x) < (l.width+width)/2+4 && Math.abs(l.y-y) < 32)) continue;
      labels.push({x,y,width});
      ctx.fillStyle = "#0b212bef";
      const badge = new Path2D();
      badge.roundRect(x-width/2,y-36,width,21,5);
      ctx.fill(badge);
      view.hits.push({item:cell,path:badge});
      ctx.fillRect(x-1,y-15,2,12);
      ctx.textAlign = "center";
      ctx.fillStyle = "#c5ffe9";
      ctx.fillText(label,x,y-22,112);
    }
  }
}
