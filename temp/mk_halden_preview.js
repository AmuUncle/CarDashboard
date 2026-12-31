const fs=require("fs");
const H=JSON.parse(fs.readFileSync("F:/develop/workbench/esp32/S3/CarDashboard/temp/halden_glyphs.json","utf8"));
const TOP=256,BOT=346,XT0=141,XT1=325,XB0=65,XB1=401,CY=305,DEPTH=0.14;
const YV=TOP-(XT1-XT0)*(BOT-TOP)/(XB1-XB0);
function proj(pts, combo=1, dx=0, mir=false){
  const wB=XB1-XB0;
  let o=[];
  for(const [lx0,ly] of pts){
    const lx=mir?-lx0:lx0;
    const y=YV+(CY-YV)/(1-(ly/26)*DEPTH);
    const t=(y-TOP)/(BOT-TOP), w=(XT1-XT0)+((XB1-XB0)-(XT1-XT0))*t;
    const cx=XT0+(XB0-XT0)*t+0.5*w;
    const s=(46/52)*(w/wB)*combo;
    o.push(`${(cx+dx*w+lx*s).toFixed(1)},${y.toFixed(1)}`);
  }
  return o.join(" ");
}
function road(extra=""){
  return `<polygon points="${XT0},${TOP} ${XT1},${TOP} ${XB1},${BOT} ${XB0},${BOT}" fill="#149e64"/>`+extra+
   `<line x1="${XT0}" y1="${TOP}" x2="${XB0}" y2="${BOT}" stroke="#d4dae4" stroke-width="2.2"/>`+
   `<line x1="${XT1}" y1="${TOP}" x2="${XB1}" y2="${BOT}" stroke="#d4dae4" stroke-width="2.2"/>`+
   `<line x1="${XB0-3}" y1="${BOT}" x2="${XB1+3}" y2="${BOT}" stroke="#d4dae4" stroke-width="2"/>`;
}
function cell(title, svgs){
  return `<div class="c"><div class="t">${title}</div>${svgs.map(p=>`<svg viewBox="40 246 386 114">${road(p)}</svg>`).join("")}</div>`;
}
const up=(pts,c=1)=>`<polygon points="${proj(pts,c)}" fill="#3ceea4"/>`;
const html=`<!DOCTYPE html><html><head><meta charset="utf-8"><style>
body{margin:0;background:#0b0e12;color:#e8eef5;font:13px/1.5 "Segoe UI","Microsoft YaHei",sans-serif;padding:14px}
.g{display:flex;flex-wrap:wrap;gap:12px}
.c{background:#141920;border:1px solid #28313c;border-radius:10px;padding:8px 8px 4px;width:372px}
.t{font-size:12px;color:#9aa5b2;margin-bottom:4px}
svg{display:block;width:100%;height:120px;background:#070a0e;border-radius:6px;margin-bottom:4px}
.note{color:#6f7b88;font-size:11px;margin:8px 0}
</style></head><body>
<div class="note">左侧 = 现有 NL_GLYPH；右侧 = Halden 字形。每格依次纵向排列。</div>
<div class="g">
${cell("直行：现有 / 2191 / 2B06", [up([[0,-26],[13,-11],[5,-11],[5,26],[-5,26],[-5,-11],[-13,-11]]), up(H.up2191), up(H.up2b06)])}
${cell("左转：现有 / 21B0", [up([[-6,26],[-6,2],[-6.2,-0.3],[-6.7,-2.3],[-7.5,-3.9],[-8.7,-5],[-10.2,-5.8],[-12,-6],[-22,-6],[-22,4],[-38,-12],[-22,-28],[-22,-18],[-10,-18],[-7.1,-17.8],[-4.4,-17.2],[-2.1,-16.3],[0,-15],[1.7,-13.3],[2.9,-11.2],[3.7,-8.8],[4,-6],[4,26]]), up(H.left21b0)])}
${cell("右转：现有 / 21B1", [up([[-4,26],[-4,-6],[-3.7,-8.8],[-2.9,-11.2],[-1.7,-13.3],[0,-15],[2.1,-16.3],[4.4,-17.2],[7.1,-17.8],[10,-18],[22,-18],[22,-28],[38,-12],[22,4],[22,-6],[12,-6],[10.2,-5.8],[8.7,-5],[7.5,-3.9],[6.7,-2.3],[6.2,-0.3],[6,2],[6,26]]), up(H.right21b1)])}
${cell("左掉头：现有 / 21AA 镜像", [up([[-10,26],[-10,-4],[-11.7,-7.9],[-11.9,-12.2],[-10.6,-16.3],[-7.9,-19.7],[-4.2,-21.9],[0,-22.6],[4.2,-21.9],[7.9,-19.7],[10.6,-16.3],[11.9,-12.2],[11.7,-7.9],[10,-4],[10,14],[3,14],[3,-4],[4.8,-6.5],[4.7,-9.6],[2.9,-12.1],[0,-13],[-2.9,-12.1],[-4.7,-9.6],[-4.8,-6.5],[-3,-4],[-3,26]],1,0,true), up(H.uturnR21aa,1,0,true)])}
${cell("直行+左转：现有分槽 / 2B06+21B0 / 2191+21B0", [
  up([[0,-26],[13,-11],[5,-11],[5,26],[-5,26],[-5,-11],[-13,-11]],0.82,0.11)+up([[-6,26],[-6,2],[-6.2,-0.3],[-6.7,-2.3],[-7.5,-3.9],[-8.7,-5],[-10.2,-5.8],[-12,-6],[-22,-6],[-22,4],[-38,-12],[-22,-28],[-22,-18],[-10,-18],[-7.1,-17.8],[-4.4,-17.2],[-2.1,-16.3],[0,-15],[1.7,-13.3],[2.9,-11.2],[3.7,-8.8],[4,-6],[4,26]],0.82,-0.11),
  up(H.up2b06,0.82,0.11)+up(H.left21b0,0.82,-0.11),
  up(H.up2191,0.82,0.11)+up(H.left21b0,0.82,-0.11)])}
</div></body></html>`;
fs.writeFileSync("F:/develop/workbench/esp32/S3/CarDashboard/temp/halden_lane_try.html", html);
