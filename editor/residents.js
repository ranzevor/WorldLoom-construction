const observations = {time:"当前时刻",trust:"信任",health:"生命",day:"日内时间",housed:"已有居所",awakened:"世界已觉醒",weather:"天气"};
const equals = [["eq","等于"],["ne","不等于"]];
const comparisons = [...equals,["lt","小于"],["lte","至多"],["gt","大于"],["gte","至少"]];
const operations = [["set","设为"],["add","增加"]];
const statuses = {idle:"暂无待办目标",budget:"搜索额度用尽",blocked:"当前无可行计划",acting:"行动中",reached:"目标达成"};

function el(tag,text,css) {
  const node=document.createElement(tag);
  if(text!==undefined) node.textContent=text;
  if(css) node.className=css;
  return node;
}
function button(text,fn,css="btn") {
  const node=el("button",text,css);
  node.type="button";
  node.onclick=fn;
  return node;
}
function field(parent,title,value,save,options={}) {
  const wrap=el("label",title,options.wide?"resident-wide":"");
  const input=el(options.choices?"select":options.multiline?"textarea":"input");
  if(options.choices) {
    for(const [key,text] of options.choices) input.add(new Option(text,key));
    if(!options.choices.some(([key])=>String(key)===String(value))) input.add(new Option(value || "请选择",value ?? ""));
  } else if(options.numeric) {
    input.type="number";
    input.step=options.integer?1:"any";
    if(options.min!=null) input.min=options.min;
    if(options.max!=null) input.max=options.max;
  } else if(options.multiline) input.rows=3;
  input.required=true;
  input.value=value ?? "";
  input.oninput=()=>{
    input.setCustomValidity("");
    const next=options.numeric ? (input.value===""?null:input.valueAsNumber) : input.value;
    save(next);
  };
  wrap.append(input);
  parent.append(wrap);
  return input;
}
function row(parent) {
  const node=el("div",undefined,"resident-row");
  parent.append(node);
  return node;
}

export function decisionSummary(actor) {
  const d=actor.decision;
  return !d?"": [actor.name || actor.role, d.goal, d.action, statuses[d.status], "时刻 "+d.last]
    .filter(Boolean).join(" · ");
}
export function decisionDetails(parent,entities) {
  for(const actor of entities || []) {
    if(!actor.decision) continue;
    const d=actor.decision, card=el("details",undefined,"resident-reading");
    card.append(el("summary",decisionSummary(actor)));
    const data=Object.entries(d.values || {}).map(([key,v])=>key+" "+v);
    if(data.length) card.append(el("p",data.join("　")));
    const plan=(d.steps || []).join(" → ");
    if(plan) card.append(el("p",plan));
    card.append(el("small","展开 "+d.expanded+" 个状态","muted"));
    parent.append(card);
  }
}

export function residentEditor(parent,profile,value,entities,set) {
  const roles=profile.resident_roles || [];
  const source=profile.resident_observations || {};
  const holder=el("div",undefined,"resident-launch");
  const edit=button("编辑居民行为 · "+value.length+" 个职业",open);
  edit.dataset.policy="residents";
  holder.append(edit);
  parent.append(holder);

  function open() {
    const rules=structuredClone(value);
    const dialog=el("dialog",undefined,"resident-dialog");dialog.dataset.workEditor="";
    dialog.dataset.workEditor="";
    dialog.setAttribute("aria-label","居民行为");
    const top=el("header"), body=el("section"), bottom=el("footer");
    const title=el("h2","居民行为");
    const error=el("p","","resident-error");
    error.setAttribute("role","alert");
    let selected=rules[0]?.role || roles[0]?.id;
    const tabs=["个人变量","目标顺序","行动","回应"];
    let tab=0;
    const cancel=button("取消",()=>dialog.close());
    const commit=button("放入试运行",apply,"btn primary");
    top.append(title,cancel);
    bottom.append(error,commit);
    dialog.append(top,body,bottom);
    document.body.append(dialog);
    dialog.onclose=()=>dialog.remove();
    draw();
    dialog.showModal();

    function problems(rule) {
      const variables=rule.variables || [];
      const goals=rule.goals || [], actions=rule.actions || [], replies=rule.replies || [];
      const validName=s=>typeof s==="string" && s.trim()!=="";
      const keys=new Map(Object.entries(source));
      const wrong=message=>({message,role:rule.role,tab:0});
      if(rule.interval===null || rule.budget===null || !Number.isSafeInteger(rule.interval??1) || (rule.interval??1)<=0 ||
         !Number.isInteger(rule.budget??256) || (rule.budget??256)<1 || (rule.budget??256)>8192)
        return wrong("请设置有效的决策间隔和搜索上限");
      if(!variables.length && !goals.length && !replies.length) return wrong("请添加行为内容，或者移除这项职业设置");
      for(const v of variables) {
        if(!validName(v.name) || keys.has(v.name)) return wrong("个人变量需要独立名称");
        if(v.change===null || ![v.min,v.max,v.initial,v.change??0].every(Number.isFinite) || v.min>=v.max || v.initial<v.min || v.initial>v.max)
          return wrong(v.name+" 的初始值需在取值范围内");
        keys.set(v.name,"number");
      }
      const valid=c=>{
        const type=keys.get(c.field);
        return type==="boolean"? typeof c.value==="boolean" : type==="string"?validName(c.value) :
          type==="integer"? Number.isSafeInteger(c.value) : type==="number" && Number.isFinite(c.value);
      };
      const titles=new Set();
      const badGoal=message=>({...wrong(message),tab:1});
      if(actions.length && !goals.length) return badGoal("请为这组行动指定目标");
      for(const g of goals) {
        if(!validName(g.title) || titles.has(g.title)) return badGoal("每项目标需要独立名称");
        titles.add(g.title);
        if(!g.require?.length || ![...g.require,...(g.when || [])].every(valid)) return badGoal("请补全目标条件和达成条件");
      }
      titles.clear();
      const badAction=message=>({...wrong(message),tab:2});
      if(!actions.length && goals.length) return badAction("目标需要有可执行的行动");
      for(const a of actions) {
        if(!validName(a.name) || titles.has(a.name) || a.name.includes(",")) return badAction("每项行动需要独立名称，名称中不能含英文逗号");
        titles.add(a.name);
        if(!Number.isFinite(a.cost) || a.cost<=0 || !a.changes?.length || !a.changes.every(c=>valid(c) && !Object.hasOwn(source,c.field)) ||
            new Set(a.changes.map(c=>c.field)).size!==a.changes.length || !(a.when || []).every(valid))
          return badAction("请设置正成本、可用前提和互不重复的变量变化");
      }
      for(const r of replies) if(!validName(r.text) || !(r.when || []).every(valid))
        return {...wrong("请补全回应和对应条件"),tab:3};
    }
    async function apply() {
      for(const role of rules) {
        const issue=problems(role);
        if(issue) {
          selected=issue.role;
          tab=issue.tab;
          draw();
          error.textContent=issue.message;
          return;
        }
      }
      if([...body.querySelectorAll(":invalid")].some(x=>!x.reportValidity())) return;
      commit.disabled=true;
      try {
        const response=await set({residents:structuredClone(rules)});
        if(response===false || response===null) throw new Error("试运行没有接收这次修改，请查看当前世界的反馈。");
        dialog.close();
      } catch(e) { error.textContent=e.message; }
      finally { commit.disabled=false; }
    }

    function draw(keep=false) {
      const scroll=keep?body.scrollTop:0;
      error.textContent="";
      body.replaceChildren();
      const rule=rules.find(r=>r.role===selected);
      const head=row(body);
      field(head,"职业",selected,key=>{selected=key;draw();},{choices:roles.map(r=>[r.id,
        (r.name && r.name!==r.id?r.name+" · ":"")+r.id+(rules.some(a=>a.role===r.id)?"　✓":"")])});
      if(rule) {
        field(head,"每隔多少刻决策",rule.interval??1,n=>rule.interval=n,{numeric:true,integer:true,min:1});
        field(head,"搜索状态上限",rule.budget??256,n=>rule.budget=n,{numeric:true,integer:true,min:1,max:8192});
        head.append(button("移除这项设置",()=>{
          rules.splice(rules.indexOf(rule),1);
          draw();
        },"btn resident-delete"));
      }
      decisionDetails(body,entities?.filter(a=>a.role===selected));
      if(!rule) {
        body.append(el("p","当前职业可读取世界与自身状态，按条件选择行动和对话。","muted"),
          button("为这个职业添加行为",()=>{
            rules.push({role:selected,interval:1,budget:256,variables:[],goals:[],actions:[],replies:[]});
            tab=0;
            draw();
          }));
        return;
      }
      const bar=el("nav");
      tabs.forEach((title,i)=>{
        const node=button(title,()=>{tab=i;draw();});
        node.setAttribute("aria-pressed",String(tab===i));
        bar.append(node);
      });
      body.append(bar);
      const types=new Map(Object.entries(source));
      const names=(rule.variables||[]).map(v=>v.name).filter(Boolean);
      names.forEach(name=>types.set(name,"number"));
      const controls=(parent,list,i,sort)=>{
        const buttons=el("div",undefined,"resident-order");
        function move(to) {
          const item=list.splice(i,1)[0];
          list.splice(to,0,item);
          draw(true);
        }
        if(sort && i>0) buttons.append(button("上移",()=>move(i-1)));
        if(sort && i+1<list.length) buttons.append(button("下移",()=>move(i+1)));
        buttons.append(button("移除",()=>{list.splice(i,1);draw(true);},"btn resident-delete"));
        parent.append(buttons);
      };
      function conditions(parent,item,property,caption) {
        const changes=property==="changes";
        const list=item[property] || [];
        const options=changes?names.map(s=>[s,s]):Array.from(types.keys(),key=>[key,
            Object.hasOwn(source,key)?observations[key] || key:key]);
        const section=el("section",undefined,"resident-criteria");
        const title=el("div");
        const initial=key=>types.get(key)==="boolean"?true:types.get(key)==="string"?"":0;
        const add=button(changes?"增加变化":"增加条件",()=>{
          const key=options[0][0];
          (item[property]??=[]).push({field:key,op:changes?"set":"eq",value:initial(key)});
          draw(true);
        });
        add.disabled=!options.length || list.length>=(changes?48:32);
        title.append(el("strong",caption),add);
        section.append(title);
        if(changes && !options.length) section.append(el("p","请在个人变量中先定义可改变的值。","muted"));
        list.forEach((c,i)=>{
          const line=row(section);
          field(line,changes?"变量":"属性",c.field,key=>{
            c.field=key;
            c.op=changes?"set":"eq";
            c.value=initial(key);
            draw(true);
          },{choices:options});
          const type=types.get(c.field), numeric=type==="integer" || type==="number";
          field(line,changes?"操作":"判据",c.op,v=>c.op=v,{choices:changes?operations:numeric?comparisons:equals});
          if(type==="boolean") field(line,"值",String(c.value),v=>c.value=v==="true",{choices:[["true","是"],["false","否"]]});
          else if(c.field==="weather" && profile.policy?.weather?.enum)
            field(line,"值",c.value,v=>c.value=v,{choices:profile.policy.weather.enum.map(v=>[v,profile.policy.weather.enum_labels?.[v]||v])});
          else field(line,"值",c.value,v=>c.value=v,{numeric,integer:type==="integer"});
          controls(line,list,i,false);
        });
        parent.append(section);
      }
      const property=["variables","goals","actions","replies"][tab];
      const entries=rule[property] || [];
      const labels=["个人变量","目标","行动","回应"];
      body.append(el("p",[
        "同职业的居民各自记录变量。每次决策前叠加变化量，结果限制在设定范围内。",
        "从上到下选取第一个条件满足又尚未达成的目标。每组条件须全部满足。",
        "根据成本选择可行行动序列。每轮只执行第一项，下一轮根据新状态重新决策。",
        "对话时按顺序选择第一条符合条件的原文。无条件的回应会覆盖排在后面的内容。"
      ][tab],"muted"));
      entries.forEach((entry,i)=>{
        const card=el("article");
        const heading=el("header");
        heading.append(el("strong",labels[tab]+" "+(i+1)));
        controls(heading,entries,i,tab!==0);
        card.append(heading);
        const main=row(card);
        if(tab===0) {
          let before=entry.name;
          const input=field(main,"名称",before,value=>entry.name=value);
          input.onchange=()=>{
            if(before && !Object.hasOwn(source,before) && entry.name && !types.has(entry.name)) {
              for(const item of [...(rule.goals||[]),...(rule.actions||[]),...(rule.replies||[])])
                for(const ref of [...(item.when||[]),...(item.require||[]),...(item.changes||[])])
                  if(ref.field===before) ref.field=entry.name;
              types.delete(before);
              types.set(entry.name,"number");
              before=entry.name;
            }
          };
          for(const [key,label] of [["initial","初始值"],["change","每轮变化"],["min","下限"],["max","上限"]])
            field(main,label,entry[key]??0,v=>entry[key]=v,{numeric:true});
        } else if(tab===1) {
          field(main,"目标名称",entry.title,v=>entry.title=v,{wide:true});
          conditions(card,entry,"when","何时考虑");
          conditions(card,entry,"require","达成条件");
        } else if(tab===2) {
          field(main,"行动名称",entry.name,v=>entry.name=v);
          field(main,"成本",entry.cost,v=>entry.cost=v,{numeric:true,min:0,max:1e9});
          conditions(card,entry,"when","行动前提");
          conditions(card,entry,"changes","行动效果");
        } else {
          field(main,"回应原文",entry.text,v=>entry.text=v,{multiline:true,wide:true});
          conditions(card,entry,"when","回应条件");
        }
        body.append(card);
      });
      const add=button("添加"+labels[tab],()=>{
        const item=[{name:"",initial:0,min:0,max:1,change:0},{title:"",require:[]},{name:"",cost:1,changes:[]},{text:""}][tab];
        (rule[property]??=[]).push(item);
        draw(true);
        body.querySelector("article:last-of-type :is(input,textarea)")?.focus();
      });
      add.disabled=entries.length>=[48,32,64,128][tab];
      body.append(add);
      body.scrollTop=scroll;
    }
  }
}
