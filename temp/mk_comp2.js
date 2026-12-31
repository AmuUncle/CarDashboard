const fs=require("fs");
let js=fs.readFileSync("F:/develop/workbench/esp32/S3/CarDashboard/HYC/docs/mockups/amap_lane_types.html","utf8").match(/<script>([\s\S]*?)<\/script>/)[1].replace(/render\(\);\s*$/,"");
const stub="const document={getElementById:()=>({set innerHTML(v){},set textContent(v){},appendChild(){}}),querySelectorAll:()=>[]};";
const m=new Function(stub+js+"\nreturn {renderLane};")();
const list=[[1,"1 直行"],[2,"2 左转"],[4,"4 右转"],[8,"8 左掉头"],[16,"16 右掉头"],
 [3,"1|2 直+左"],[5,"1|4 直+右"],[6,"2|4 左+右"],[9,"1|8 直+左掉"],[17,"1|16 直+右掉"],
 [10,"2|8 左+左掉"],[18,"2|16 左+右掉"],[12,"4|8 右+左掉"],[20,"4|16 右+右掉"],
 [7,"1|2|4 直+左+右"],[11,"1|2|8 直+左+左掉"],[14,"2|4|8 左+右+左掉"],[13,"1|4|8 直+右+左掉"]];
const cells=list.map(([f,t])=>{
  let svg=m.renderLane(3,3,{flags:f}).replace("<svg ","<svg style=\"width:100%;height:100%\" ");
  svg=svg.replace(/viewBox="[^"]+"/,'viewBox="120 248 220 102"');
  return `<div class="c"><div class="t">${t}</div><div class="s">${svg}</div></div>`;
}).join("");
fs.writeFileSync("F:/develop/workbench/esp32/S3/CarDashboard/temp/comp_new2.html",
`<body style="margin:0;background:#0b0e12;color:#9aa5b2;font:13px sans-serif;padding:10px"><style>.g{display:flex;flex-wrap:wrap;gap:10px}.c{background:#141920;border:1px solid #28313c;border-radius:8px;width:330px;padding:6px}.t{padding:2px 4px 4px}.s{height:150px;background:#070a0e;border-radius:5px;overflow:hidden}</style><div class="g">${cells}</div></body>`);
