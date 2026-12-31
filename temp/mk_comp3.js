const fs=require("fs");
let js=fs.readFileSync("F:/develop/workbench/esp32/S3/CarDashboard/HYC/docs/mockups/amap_lane_types.html","utf8").match(/<script>([\s\S]*?)<\/script>/)[1].replace(/render\(\);\s*$/,"");
const stub="const document={getElementById:()=>({set innerHTML(v){},set textContent(v){},appendChild(){}}),querySelectorAll:()=>[]};";
const m=new Function(stub+js+"\nreturn {renderLane};")();
const list=[[8,"8"],[9,"1|8"],[10,"2|8"],[11,"1|2|8"],[14,"2|4|8"],[18,"2|16"]];
const cells=list.map(([f,t])=>{
  let svg=m.renderLane(3,3,{flags:f}).replace("<svg ","<svg style=\"width:100%;height:100%\" ");
  svg=svg.replace(/viewBox="[^"]+"/,'viewBox="193 266 62 84"');
  return `<div class="c"><div class="t">${t}</div><div class="s">${svg}</div></div>`;
}).join("");
fs.writeFileSync("F:/develop/workbench/esp32/S3/CarDashboard/temp/comp_new3.html",
`<body style="margin:0;background:#0b0e12;color:#9aa5b2;font:13px sans-serif;padding:10px"><style>.g{display:flex;flex-wrap:wrap;gap:10px}.c{background:#141920;border:1px solid #28313c;border-radius:8px;width:370px;padding:6px}.t{padding:2px 4px 4px}.s{height:370px;background:#070a0e;border-radius:5px;overflow:hidden}</style><div class="g">${cells}</div></body>`);
