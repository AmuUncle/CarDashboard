const fs=require("fs");
// 与 amap_lane_types.html 同一套 52 单位组合字形
const GW=3.3;
const mrect=(x0,x1,y0,y1)=>[[x0,y0],[x1,y0],[x1,y1],[x0,y1]];
const mtri=(a,b,c)=>[a,b,c];
const mmir=pts=>pts.map(p=>[-p[0],p[1]]);
const SH_SOLO={};
SH_SOLO[1]=[mrect(-GW,GW,-12,26),mtri([-11,-12],[11,-12],[0,-26])];
SH_SOLO[2]=[mrect(-GW,GW,-6,26),mrect(-14,GW,-9,-3),mtri([-14,-16],[-14,4],[-28,-6])];
SH_SOLO[4]=SH_SOLO[2].map(mmir);
SH_SOLO[8]=[mrect(-GW,GW,-8,26),mrect(-16,GW,-13,-7.5),mrect(-16,-11,-13,4),mtri([-18.5,4],[-8.5,4],[-13.5,19])];
SH_SOLO[16]=SH_SOLO[8].map(mmir);
const SH_COMBO={};
SH_COMBO[1|2]=[mrect(-GW,GW,-12,26),mtri([-10.5,-12],[10.5,-12],[0,-26]),mrect(-13,GW,-7,-1),mtri([-13,-13],[-13,5],[-26,-4])];
SH_COMBO[1|4]=SH_COMBO[1|2].map(mmir);

const size=466, cx=233, cy=168;
function render(dir, s, offx=0, offy=0){
  let shapes;
  if(dir==='S') shapes=SH_SOLO[1];
  else if(dir==='L') shapes=SH_SOLO[2];
  else if(dir==='R') shapes=SH_SOLO[4];
  else if(dir==='U') shapes=SH_SOLO[8];
  else if(dir==='SL') shapes=SH_COMBO[1|2];
  else if(dir==='SR') shapes=SH_COMBO[1|4];
  else if(dir==='A') return `<circle cx="233" cy="168" r="42" fill="#fff"/><circle cx="233" cy="168" r="21" fill="#000"/><circle cx="233" cy="168" r="10" fill="#fff"/>`;
  let out='';
  for(const sh of shapes){
    // s = px per unit, center glyph at cx,cy
    const pts=sh.map(([x,y])=>`${(cx+offx+x*s).toFixed(1)},${(cy+offy+y*s).toFixed(1)}`).join(' ');
    out+=`<polygon points="${pts}" fill="#fff"/>`;
  }
  return out;
}
function card(dir, s, offx=0, offy=0){
  const bbox=(()=>{let sh; if(dir==='S')sh=SH_SOLO[1]; else if(dir==='L')sh=SH_SOLO[2]; else if(dir==='R')sh=SH_SOLO[4]; else if(dir==='U')sh=SH_SOLO[8]; else if(dir==='SL')sh=SH_COMBO[3]; else if(dir==='SR')sh=SH_COMBO[5]; else return [-42,42,-42,42];
    let xs=[],ys=[]; for(const p of sh) for(const [x,y] of p){xs.push(x);ys.push(y);} return [Math.min(...xs),Math.max(...xs),Math.min(...ys),Math.max(...ys)];})();
  return `<div class="c"><div class="t">${dir} s=${s} bbox w=${((bbox[1]-bbox[0])*s).toFixed(0)} h=${((bbox[3]-bbox[2])*s).toFixed(0)}</div>
  <svg viewBox="0 40 466 230"><circle cx="233" cy="233" r="222" fill="none" stroke="#a4a2a4" stroke-width="2.5"/><rect x="0" y="0" width="466" height="466" fill="#05070a"/>
  <text x="233" y="74" fill="#fff" font-size="34" text-anchor="middle" font-family="sans-serif">120 m</text>${render(dir,s,offx,offy)}</svg></div>`;
}
const cells=[];
for(const d of ['S','L','R','SL','SR','U','A']) cells.push(card(d, 2.2));
// combo shift test
cells.push(card('SL', 2.2, 7.5*2.2));
cells.push(card('SR', 2.2, -7.5*2.2));
const html=`<!DOCTYPE html><html><head><meta charset="utf-8"><style>body{margin:0;background:#0d1117;color:#9aa5b2;font:12px sans-serif;padding:10px}.g{display:flex;flex-wrap:wrap;gap:10px}.c{width:300px}.t{padding:3px 4px}svg{width:300px;height:150px;background:#000;border:1px solid #30363d;border-radius:8px}</style></head><body><div class="g">${cells.join('')}</div></body></html>`;
fs.writeFileSync("F:/develop/workbench/esp32/S3/CarDashboard/temp/top_arrow_preview.html",html);
