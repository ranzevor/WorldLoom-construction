import {port,mounted} from "/play/sdk/v1/ports.js";
import { ActionInputs } from "/play/sdk/v1/participant.js";
import { PlayAgent } from "/play/sdk/v1/participant.js";

const $ = id => mounted(id);

export class SpatialAgent extends PlayAgent {
  constructor(game) {
    super(game);
    port("introduction").textContent = "邀请一名队友加入当前世界。队友有自己的角色和背包，你继续操控自己。";
    port("consent").textContent = "AI 将以你的角色执行任务，使用你的背包，行动会在当前世界生效。按 Esc 或点击「收回控制」可随时停止接管。";
    $("agent-plan-route").onclick=()=>this.planRoute();
    $("agent-perform").onclick=()=>this.perform();
    this.survey=[];
    $("agent-outcome").onchange=$("agent-outcome-item-id").oninput=()=>this.outcomeOptions(this.currentActor);
    $("agent-route-form").oninput=event=>{
      if (event.target.closest("#agent-travel")) return;
      if (event.target.closest("#agent-cell-query") && event.target.id!=="agent-cell-choice") this.clearSurvey();
      else this.clearRoute();
    };
    $("agent-goal-type").onchange=()=>this.changeDestination();
    $("agent-survey").onclick=()=>this.observeCells();
    $("agent-arrival").onchange=()=>this.commandFields();
    $("agent-action-form").oninput=()=>this.clearRoute();
    $("agent-command-name").onchange=()=>this.commandFields(false);
    $("agent-operation").onchange=()=>this.operationInfo();
    $("btn-agent-join").onclick = () => this.execute("join");
    $("btn-agent-follow").onclick = () => this.follow(!this.following);
    for (const btn of this.panel.querySelectorAll("[data-task]"))
      btn.onclick = () => btn.dataset.task==="approach"?
        this.act({strategy:"goal",goal:{follow:{radius:2}},max_actions:16,max_replans:3}):
        this.act({actions:[{op:btn.dataset.task}]});
  }

  actorId(result) { return result.player?.id; }
  canTakeover() { return true; }
  get companionTitle() { return this.following ? "队友跟随中" : "AI 队友"; }

  disconnect() {
    super.disconnect();
    this.trigger.classList.remove("following");
    this.currentActor=this.measurementKey=null;
    this.bag=[];
    this.readings={};
    this.actionKey=this.locationActor=null;
    this.clearSurvey();
    $("agent-target-id").value=$("agent-operation-payload").value="";
    $("agent-items").replaceChildren();
    $("agent-inventory").open = false;
  }

  get following() {
    const task=this.session?.data?.delegation;
    return Boolean(task?.active && task.following && task.mode==="companion");
  }

  escape() {
    if (this.following) {
      this.follow(false);
      return true;
    }
    return super.escape();
  }

  distance(actor) {
    const {x,z} = this.game.predictor.visualPose();
    return Math.hypot(actor.x-x, actor.z-(this.game.state.is3d ? z : 0));
  }

  follow(enabled) {
    if (!this.session || this.following===enabled) return;
    if (!enabled) return this.assignment("cancel");
    if (this.job || this.controlling || !this.session.data?.companion?.alive) return;
    const ongoing=this.session.data?.delegation;
    if (ongoing?.active || ongoing?.resumable) return this.notice("请先暂停并结束原委托，或继续原任务。",true);
    if (this.session.queue?.length) return this.notice("请先处理已选的委托目标。",true);
    const radius=$("agent-follow-radius"),rounds=$("agent-follow-limit"),interval=$("agent-follow-interval");
    if (![radius,rounds,interval].every(field=>field.reportValidity()&&Number.isFinite(field.valueAsNumber))) return;
    this.execute("delegate",{mode:"companion",turn_limit:rounds.valueAsNumber,
      interval_ms:Math.round(interval.valueAsNumber*1000),goals:[{follow:{radius:radius.valueAsNumber,maintain:true}}]});
  }

  setLease(session,lease) {
    super.setLease(session,lease);
    this.clearSurvey();
    $("agent-inventory").open = false;
  }

  clearRoute() {
    this.path=null;
    $("agent-travel").replaceChildren();
  }

  control() {
    const session=this.session;
    return session?.lease?{mode:"takeover",lease_id:session.lease}:{mode:"companion"};
  }

  clearSurvey() {
    this.survey=[];
    $("agent-cell-choice").replaceChildren(new Option("沿可达路线选择",""));
    $("agent-cell-count").textContent="";
    this.clearRoute();
  }

  changeDestination() {
    const cell=$("agent-goal-type").value==="cell";
    $("agent-cell-query").hidden=!cell;
    $("agent-position-query").hidden=cell;
    $("agent-goal-radius").value=cell?"2.25":"0.8";
    this.clearSurvey();
    this.commandFields();
  }

  cellFilter(includeTarget=false) {
    const extent=$("agent-cell-distance"),kind=$("agent-cell-kind").value;
    const product=$("agent-cell-product"),key=$("agent-cell-key").value.trim();
    if (!extent.reportValidity() || !Number.isInteger(extent.valueAsNumber) || !product.reportValidity())
      throw Error("请填写有效的距离和物品编号。");
    const match={within:extent.valueAsNumber};
    if (kind) match[kind]=true;
    if (product.value) match.product=product.valueAsNumber;
    if (key) match.key=key;
    if ($("agent-cell-usable").checked) match.usable=true;
    const option=$("agent-cell-choice").value;
    if (includeTarget && option) {
      const row=this.survey[Number(option)];
      if (!row) throw Error("请重新观察地块。");
      match.at={x:row.x,y:row.y,...(this.game.state.is3d?{z:row.z}:{})};
      match.id=row.id;
    }
    return match;
  }

  observeCells() {
    if (!this.session || this.job) return;
    try {
      const query={cells:this.cellFilter()};
      this.execute("status",{...this.control(),query});
    } catch(error) {this.notice(error.message,true);}
  }

  showCells(result) {
    this.clearSurvey();
    this.survey=result.cells;
    $("agent-cell-count").textContent="r"+result.revision+" · "+result.cells.length+" 处可见"+
      (result.truncated?" · 已列出最近的匹配项":"");
    const select=$("agent-cell-choice");
    for (const [i,row] of result.cells.entries()) {
      const pos=[row.x,row.y,row.z].filter(Number.isFinite).join(", ");
      const summary=(row.name||row.key||"#"+row.id)+" · "+pos+" · "+Number(row.distance).toFixed(1);
      select.append(new Option(summary+(row.product_name?" · "+row.product_name:""),String(i)));
    }
  }

  outcomeOptions(actor) {
    this.readings=actor?.measurements||{};
    this.bag=actor?.inventory||[];
    const keys=Object.keys(this.readings);
    const signature=JSON.stringify([actor?.id,keys]);
    const choices=$("agent-outcome");
    if (signature!==this.measurementKey) {
      this.measurementKey=signature;
      const titles={hp:"生命值",max_hp:"生命上限",mana:"能量",max_mana:"能量上限",hunger:"饥饿",
        breath:"呼吸",experience:"经验",level:"等级",currency:"货币",tool_power:"工具能力"};
      choices.replaceChildren(new Option("完成路线与选定行动",""),new Option("持有物品数量","item"),
        ...keys.map(key=>new Option(titles[key]||key,key)));
      $("agent-outcome-item-id").value="";
    }
    const field=choices.value;
    const id=$("agent-outcome-item-id").valueAsNumber;
    $("agent-outcome-item").hidden=field!=="item";
    $("agent-outcome-args").hidden=!field;
    $("agent-outcome-value").step=field==="item"?"1":"any";
    const matching=this.bag.filter(item=>Number(item.item_id)===id);
    const now=field==="item"?Number.isInteger(id)?matching.reduce((amount,item)=>amount+Number(item.count),0):null:this.readings[field];
    $("agent-outcome-now").textContent=now==null?"":"当前 · "+(matching[0]?.name&&field==="item"?matching[0].name+" × ":"")+now;
  }

  outcome() {
    const field=$("agent-outcome").value;
    if (!field) return;
    const control=$("agent-outcome-value");
    if (!control.reportValidity() || !Number.isFinite(control.valueAsNumber)) throw Error("请填写有效的完成目标。");
    const condition={op:$("agent-outcome-op").value,value:control.valueAsNumber};
    if (field==="item") {
      const item=$("agent-outcome-item-id");
      if (!item.reportValidity() || !Number.isInteger(item.valueAsNumber)) throw Error("请填写目标物品编号。");
      condition.item_id=item.valueAsNumber;
    } else condition.field=field;
    return condition;
  }

  planRoute() {
    if (!this.session || this.job) return;
    this.clearRoute();
    try {
      const depth=$("agent-route-depth"),budget=port("routeLimit"),retry=port("planCount");
      const radius=$("agent-goal-radius");
      if (![depth,budget,retry,radius].every(field=>field.reportValidity()&&Number.isFinite(field.valueAsNumber))) return;
      this.replans=retry.valueAsNumber;
      const goal={max_depth:depth.valueAsNumber,max_evaluations:budget.valueAsNumber};
      if ($("agent-goal-type").value==="cell") {
        goal.cell={...this.cellFilter(true),radius:radius.valueAsNumber};
      } else {
        const position={radius:radius.valueAsNumber};
        for (const key of ["x","y","z"]) {
          if (!this.game.state.is3d && key==="z") continue;
          const field=$("agent-goal-"+key);
          if (!field.reportValidity() || !Number.isFinite(field.valueAsNumber)) return;
          position[key]=field.valueAsNumber;
        }
        goal.position=position;
      }
      if ($("agent-arrival").checked) goal.then=this.command(Boolean(goal.cell));
      const until=this.outcome();
      if (until) goal.until=until;
      this.destination=goal;
      this.execute("plan",{...this.control(),goal});
    } catch(error){this.notice(error.message,true);}
  }

  showRoute(plan) {
    this.clearRoute();
    if (!plan || !this.destination) return;
    const panel=$("agent-travel");
    const goal=structuredClone(this.destination);
    const fixed=plan.cell||goal.position||goal.cell.at;
    const where=fixed?[fixed.x,fixed.y,fixed.z].filter(n=>n!=null).join(" · "):"按可见条件选择";
    const name=plan.cell?.name||plan.cell?.key||goal.cell?.key||"";
    const verb=goal.then?plan.actions?.at(-1)?.title||goal.then.payload.op||"作品行动":"";
    const end=goal.until?" · "+$("agent-outcome").selectedOptions[0].text+
      (goal.until.item_id?" #"+goal.until.item_id:"")+" "+$("agent-outcome-op").selectedOptions[0].text+" "+goal.until.value:"";
    const title=(name?name+" · ":"")+where+(verb?" → "+verb:"")+end;
    const label=document.createElement("p");
    label.textContent=title;
    panel.append(label);
    if (goal.cell && !goal.cell.at && plan.cell) {
      const pin=document.createElement("label"),check=document.createElement("input");
      pin.className="agent-inline";
      check.type="checkbox";
      check.checked=true;
      const {x,y,z,id}=plan.cell;
      const original=structuredClone(goal.cell);
      check.onchange=()=>{
        goal.cell=check.checked?{...original,id,at:{x,y,...(Number.isFinite(z)?{z}:{})}}:original;
      };
      check.onchange();
      pin.append(check,"只使用本次选定的位置与地块类型");
      panel.append(pin);
    }
    const enqueue=document.createElement("button");
    enqueue.type="button";
    enqueue.textContent="加入持续委托";
    enqueue.onclick=()=>this.queueGoal(structuredClone(goal),goal.cell&&!goal.cell.at?"按可见条件选择"+(verb?" → "+verb:"")+end:title);
    panel.append(enqueue);
    if (!plan.actions?.length) return;
    this.path=plan;
    const nodes=plan.actions.map(move=>{
      const li=document.createElement("li");
      li.textContent=move.title+" · "+(this.game.state.is3d?[move.x,move.y,move.z]:[move.x,move.y]).map(n=>Number(n).toFixed(1)).join(", ");
      return li;
    });
    const list=document.createElement("ol");
    list.append(...nodes);
    const hints=document.createElement("p");
    hints.textContent=(plan.matches!=null?plan.matches+" 处候选 · ":"")+plan.evaluated+" 次推演 · "+plan.states+" 个位置"+
      (this.replans?" · 可重新规划 "+this.replans+" 次":"");
    panel.append(hints,list);
    for (const size of new Set([1,nodes.length])) {
      const button=document.createElement("button");
      button.type="button";
      button.textContent=size===1?"执行下一步":"执行至多 "+size+" 步";
      button.onclick=()=>this.act({strategy:"goal",goal:structuredClone(goal),max_actions:size,max_replans:this.replans});
      panel.append(button);
    }
  }

  operationInfo() {
    const item=this.session?.data?.operations?.find(op=>op.rule_id===$("agent-operation").value);
    this.operation=item;
    $("agent-operation-info").textContent=item?[item.capability,item.model].filter(Boolean).join(" · "):"";
    $("agent-command-contract").textContent=item?JSON.stringify(item.contract,null,2):"";
    const commands=item?.commands||[],control=$("agent-command-name");
    control.replaceChildren(...commands.map(command=>new Option(command.title,command.op)),new Option("自定义操作参数",""));
    $("agent-operation-payload").value="";
    this.commandFields(false);
    this.clearRoute();
  }

  commandFields(preserve=true) {
    const action=this.operation?.commands?.find(c=>c.op===$("agent-command-name").value);
    const fill=$("agent-goal-type").value==="cell" && $("agent-arrival").checked;
    const region=$("agent-command-parameters");
    if (!this.parameters) {
      this.parameters=new ActionInputs();
      this.coordinates=new ActionInputs();
      region.replaceChildren(this.parameters.root,this.coordinates.root);
    }
    this.parameters.show(action?.arguments||[],preserve);
    const names=this.game.state.is3d?["x","y","z"]:["x","y"];
    this.coordinates.show(action?.cell&&!fill?names.map(key=>({id:key,kind:"int",label:key.toUpperCase(),min:-2147483520,max:2147483519})):[],preserve);
    $("agent-operation-json").hidden=Boolean(action);
    $("agent-command-source").textContent=fill?
      (action&&!action.cell?"此操作不使用地块，请改选指定坐标或另一操作。":"坐标由终点提供，请在规划行动中执行。"):
      action?.cell?"直接操作使用上方填写的地块坐标。":"";
    $("agent-perform").hidden=fill;
  }

  command(viaCell=false) {
    const id=$("agent-operation").value;
    if (!id || !this.operation) throw Error("当前角色没有可选的作品行动。");
    const action=this.operation.commands?.find(c=>c.op===$("agent-command-name").value);
    if (viaCell && action && !action.cell) throw Error("请为地块选择使用坐标的交互操作。");
    const payload=action?{op:action.op,...this.parameters.read(),
      ...(action.cell&&!viaCell?this.coordinates.read():{})}:JSON.parse($("agent-operation-payload").value||"{}");
    if (!payload || Array.isArray(payload) || typeof payload!=="object") throw Error("请填写行动参数对象。");
    if (viaCell && ["x","y","z"].some(key=>Object.hasOwn(payload,key)))
      throw Error("抵达地块后会自动填入坐标，请移除手写坐标。");
    const command={op:"perform",rule_id:id,payload};
    const target=$("agent-target-id").value.trim();
    if (target && !/^[1-9][0-9]*$/.test(target)) throw Error("目标编号应为正整数。");
    if (target) command.target_id=target;
    return command;
  }

  perform() {
    try {this.act({actions:[this.command()]});}
    catch (error) {this.notice(error.message,true);}
  }

  afterResult(result,op) {
    if (result.progress_metric) {
      const reading=result.progress_metric;
      result.summary=(result.summary||"当前结果")+" · 实际 "+reading.actual+" · 目标 "+reading.condition.value;
    }
    if (op==="plan") this.showRoute(result.plan);
    else if (op==="status" && result.cells) this.showCells(result);
    else if (op==="act" || op==="takeover" || op==="join") this.clearSurvey();
    else this.clearRoute();
  }

  renderActor({session,state,actor,controlled,granting,busy}) {
    this.trigger.classList.toggle("following",this.following);
    this.currentActor=actor;
    this.outcomeOptions(actor);
    $("btn-agent-join").hidden = Boolean(actor || !state);
    $("btn-agent-join").disabled = busy;
    $("agent-quick").hidden = !actor;
    $("agent-spatial-tools").hidden=!actor;
    $("agent-navigation").hidden=!actor?.alive;
    $("agent-route-form").disabled=$("agent-action-form").disabled=busy || granting;
    $("agent-cell-distance").max=this.game.state.is3d?"24":"48";
    $("agent-goal-z").parentElement.hidden=!this.game.state.is3d;
    $("agent-goal-z").required=Boolean(this.game.state.is3d);
    if (actor && this.locationActor!==String(actor.id)) {
      this.locationActor=String(actor.id);
      for (const key of ["x","y","z"]) $("agent-goal-"+key).value=Number(actor[key]||0).toFixed(2);
      this.clearRoute();
    }
    const operations=state?.operations||[];
    $("agent-package-action").hidden=$("agent-arrival-row").hidden=!operations.length;
    if (!operations.length) $("agent-arrival").checked=false;
    const choices=JSON.stringify(operations);
    if (choices!==this.actionKey) {
      this.actionKey=choices;
      $("agent-operation").replaceChildren(...operations.map(op=>new Option(op.action_type+" · "+op.rule_id,op.rule_id)));
      this.operationInfo();
    }
    $("agent-escort").hidden = Boolean(!actor || controlled || granting);
    const follow = $("btn-agent-follow");
    follow.disabled = this.following?Boolean(this.adjusting||this.job):busy||!actor?.alive;
    $("agent-follow-settings").hidden=$("agent-escort").hidden;
    $("agent-follow-options").disabled=busy||!actor?.alive;
    follow.setAttribute("aria-pressed", String(this.following));
    follow.textContent = this.following ? "停止跟随" : "跟随我";
    for (const btn of this.panel.querySelectorAll("[data-task]")) {
      const op = btn.dataset.task;
      btn.hidden = (controlled && op === "approach") ||
        (!this.game.state.is3d && (op === "forward" || op === "back"));
      btn.disabled = busy || (!actor?.alive && op!=="stop");
    }
    if (!actor) return;
    if (!controlled) {
      const distance = this.distance(actor);
      $("agent-distance").textContent = !actor.alive ? "队友已倒地" :
        distance <= 2 ? "在你身边" : `相距 ${distance.toFixed(1)} 格`;
    }
    port("participant").textContent = controlled ? actor.name + " · 我" : actor.name;
    const xyz = [actor.x,actor.y,actor.z].filter(Number.isFinite).map(Math.floor);
    port("position").textContent = xyz.join(", ");
    const items = actor.inventory || [];
    $("agent-items-title").textContent = (controlled ? "我的背包" : "队友背包") + " · " + items.length + " 项";
    $("agent-items").replaceChildren(...items.map(item => {
      const row = document.createElement("li");
      const count = document.createElement("span");
      count.textContent = "× " + item.count;
      row.append((item.name?item.name+" · ":"")+"#"+item.item_id,count);
      return row;
    }));
  }

  act(command) {
    const session = this.session;
    if (!session || (!session.lease && !session.data?.companion)) return;
    super.act(command);
  }
}
