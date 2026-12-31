const fs=require("fs");
const H=JSON.parse(fs.readFileSync("F:/develop/workbench/esp32/S3/CarDashboard/temp/halden_glyphs.json","utf8"));
const TOP=256,BOT=346,XT0=141,XT1=325,XB0=65,XB1=401,CY=305,DEPTH=0.14;
const YV=TOP-(XT1-XT0)*(BOT-TOP)/(XB1-XB0);
function proj(pts, combo=1, dx=0){
  const wB=XB1-XB0; let o=[];
  for(const [lx,ly] of pts){
    const y=YV+(CY-YV)/(1-(ly/26)*DEPTH);
    const t=(y-TOP)/(BOT-TOP), w=(XT1-XT0)+((XB1-XB0)-(XT1-XT0))*t;
    const cx=XT0+(XB0-XT0)*t+0.5*w;
    const s=(46/52)*(w/wB)*combo;
    o.push(`${(cx+dx*w+lx*s).toFixed(1)},${y.toFixed(1)}`);
  }
  return o.join(" ");
}
// 变换：归一化后旋转/镜像，再按 bbox 重居中并缩放到高 52
function norm(pts){
  const xs=pts.map(p=>p[0]), ys=pts.map(p=>p[1]);
  const x0=Math.min(...xs),x1=Math.max(...xs),y0=Math.min(...ys),y1=Math.max(...ys);
  const s=52/(y1-y0), xc=(x0+x1)/2, yc=(y0+y1)/2;
  return pts.map(([x,y])=>[(x-xc)*s, -(y-yc)*s]);
}
const T={
  raw: p=>p,
  mirrorX: p=>p.map(([x,y])=>[-x,y]),
  rotCW: p=>p.map(([x,y])=>[-y,x]),     // 屏幕坐标 y 向下：顺时针
  rotCCW: p=>p.map(([x,y])=>[y,-x]),
  mirrorX_rotCW: p=>p.map(([x,y])=>[-y,-x]),
  rot180: p=>p.map(([x,y])=>[-x,-y]),
};
const road=`<polygon points="${XT0},${TOP} ${XT1},${TOP} ${XB1},${BOT} ${XB0},${BOT}" fill="#149e64"/><line x1="${XT0}" y1="${TOP}" x2="${XB0}" y2="${BOT}" stroke="#d4dae4" stroke-width="2.2"/><line x1="${XT1}" y1="${TOP}" x2="${XB1}" y2="${BOT}" stroke="#d4dae4" stroke-width="2.2"/><line x1="${XB0-3}" y1="${BOT}" x2="${XB1+3}" y2="${BOT}" stroke="#d4dae4" stroke-width="2"/>`;
function cell(title, pts){
  return `<div class="c"><div class="t">${title}</div><svg viewBox="40 246 386 114">${road}<polygon points="${proj(pts)}" fill="#3ceea4"/></svg></div>`;
}
const cells=[];
for(const [name,fn] of Object.entries(T)){
  cells.push(cell("21AA "+name, norm(fn(H.uturnR21aa))));
  cells.push(cell("21A9 "+name, norm(fn(H.uturnL21a9))));
}
const html=`<!DOCTYPE html><html><head><meta charset="utf-8"><style>body{margin:0;background:#0b0e12;color:#e8eef5;font:12px/1.4 sans-serif;padding:12px}.g{display:flex;flex-wrap:wrap;gap:10px}.c{background:#141920;border:1px solid #28313c;border-radius:8px;width:300px;padding:6px}.t{color:#9aa5b2;margin-bottom:4px}svg{display:block;width:100%;height:100px;background:#070a0e;border-radius:5px}</style></head><body><div class="g">${cells.join("")}</div></body></html>`;
fs.writeFileSync("F:/develop/workbench/esp32/S3/CarDashboard/temp/uturn_test.html", html);
