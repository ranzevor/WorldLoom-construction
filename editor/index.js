import {residentEditor,decisionDetails} from "./residents.js";
export {EditorSurface,viewport,editKinds,describeEdit,appendEdits,openingChanges,applyEdits} from "./surface.js";
const sheet=document.createElement("link");
sheet.rel="stylesheet";
sheet.href=new URL("./style.css",import.meta.url);
document.head.append(sheet);

export function setting(key,root,document,value,set) {
  if (key!=="residents") return false;
  residentEditor(root,document.spatial.authoring,value,document.entities,set);
  return true;
}
export function plan(root,authoring,current,proposal,apply) {
  if (root.querySelector(".resident-launch") || !authoring.resident_roles?.length) return;
  residentEditor(root,authoring,current?.policy?.residents || proposal.policy?.residents || [],current?.entities||[],
    changes=>apply([{op:"set",path:["policy","residents"],value:changes.residents}]));
}
export function details(view,preview,proposal,detail) {
  decisionDetails(view,preview.entities);
  if (detail && proposal.policy?.residents) view.append(detail("居民行为",proposal.policy.residents));
}

export function settings(box,proposal,profile,{input,group,formatOption}) {
  const declarations = profile.authoring?.structures;
  const fields = declarations?.items?.properties;
  if (!fields) return;
  (proposal.structures || []).forEach((structure,i) => {
    const settings = declarations.constraints?.[structure.shape] || {};
    const row = group(box,formatOption(fields.shape,structure.shape)+" · "+(i+1));
    for (const [key,spec] of Object.entries(fields)) {
      if (key === "shape" || !Object.hasOwn(structure,key)) continue;
      const min = settings["minimum_"+key] ?? spec.minimum;
      const max = key === "height" && settings.height_at_most_width ? structure.width : spec.maximum;
      if (min != null && min === max && structure[key] === min) continue;
      const options = key === "material" ? (profile.materials || []).filter(m => m.id !== 0)
        .map(m => [m.key,m.name || m.key]) : spec.enum?.map(v => [v,formatOption(spec,v)]);
      input(row,spec.title || key,structure[key],(p,v) => p.structures[i][key] = v,
        {id:"compose-structure-"+(i+1)+"-"+key,options,min,max});
    }
  });
}

