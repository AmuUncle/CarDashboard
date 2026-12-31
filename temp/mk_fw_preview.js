const fs=require('fs');
// 读取 C 表 JSON 化（从 lane3_shapes.inc 粗解析）
const inc=fs.readFileSync('lane3_shapes.inc','utf8');
const shapes={}; let mm; const re=/static const nl_part_t NL_P_(\d+)\[\] = \{([\s\S]*?)\n\};/g;
const num=s=>Number(s.replace(/f$/,''));
while((mm=re.exec(inc))){
  const flags=Number(mm[1]); const parts=[];
  for(const line of mm[2].split('\n')){
    const l=line.trim();
    if(l.startsWith('NL_RECT')){
      const [x0,x1,y0,y1,d]=l.match(/NL_RECT\(([^)]*)\)/)[1].split(',').map(s=>num(s.trim()));
      parts.push({n:4,dir:d,pts:[[x0,y0],[x1,y0],[x1,y1],[x0,y1]]});
    }else if(l.startsWith('NL_TRI')){
      const a=l.match(/NL_TRI\(([^)]*)\)/)[1].split(',').map(s=>num(s.trim()));
      parts.push({n:3,dir:a[6],pts:[[a[0],a[1]],[a[2],a[3]],[a[4],a[5]]]});
    }
  }
  let ext=0; for(const p of parts) for(const [x] of p.pts) ext=Math.max(ext,Math.abs(x));
  shapes[flags]=parts; shapes[flags].ext=ext;
}
const TOP=256,BOT=346,XT0=141,XT1=325,XB0=65,XB1=401,CY=305,DEPTH=0.14;
const yv=TOP-(XT1-XT0)*(BOT-TOP)/(XB1-XB0);
const COL={ROAD:'#1c222c',GREEN:'#149e64',ARROW:'#3ceea4',DIM:'#9ca2ac',ARROWDIM:'#29b77a',BLOCK:'#ff6b74',SEP:'#e4eaf4',EDGE:'#d4dae4',EMPTY:'#7c8284'};
const FLAGS={0:1,1:2,2:3,3:4,4:5,5:8,6:6,7:7,8:16,9:9,10:17,11:10,12:20,13:1,14:10,16:11,17:12,18:14,19:13,20:18};
const norm=c=>c===15?255:c;
function poly(pts,fill){ return `<polygon points="${pts.map(p=>p.join(',')).join(' ')}" fill="${fill}"/>`; }
function lanePart(geo,lane,part,sh,scale,dx,flip,col){
  const pts=part.pts.map(([lx,ly0])=>{
    const ly=flip?-ly0:ly0;
    const y=yv+(CY-yv)/(1-(ly/26)*DEPTH);
    const t=(y-TOP)/(BOT-TOP);
    const w=geo.wTop+(geo.wBot-geo.wTop)*t;
    const cx=XT0+(XB0-XT0)*t+(lane+0.5)*w;
    const s=Math.min((46/52)*(w/geo.wBot),0.44*w/sh.ext)*scale;
    return [cx+dx*w+lx*s,y];
  });
  return poly(pts,col);
}
function drawShape(geo,lane,flags,scale,dx,flip,on,off,hot){
  const sh=shapes[flags]||shapes[1];
  sh.ext=sh.ext||11; let out='';
  for(const p of sh){
    const c=(p.dir===0)?(hot?on:off):((p.dir&hot)?on:off);
    out+=lanePart(geo,lane,p,sh,scale,dx,flip,c);
  }
  return out;
}
function laneRect(geo,lane,xf0,xf1,ly0,ly1,col){
  const lx=[xf0,xf1,xf1,xf0], lys=[ly0,ly0,ly1,ly1];
  const pts=lx.map((x,i)=>{
    const ly=lys[i];
    const y=yv+(CY-yv)/(1-(ly/26)*DEPTH);
    const t=(y-TOP)/(BOT-TOP);
    const w=geo.wTop+(geo.wBot-geo.wTop)*t;
    const cx=XT0+(XB0-XT0)*t+(lane+0.5)*w;
    return [cx+x*w,y];
  });
  return poly(pts,col);
}
function bus(geo,lane,col,road){
  return [
    laneRect(geo,lane,-.34,-.28,16,24,road),laneRect(geo,lane,.28,.34,16,24,road),
    laneRect(geo,lane,-.34,.34,-24,18,col),laneRect(geo,lane,-.27,.27,-29,-24,COL.ARROWDIM),
    laneRect(geo,lane,-.20,.20,-21,-15,road),laneRect(geo,lane,-.26,.26,-12,1,road),
    laneRect(geo,lane,-.29,-.21,6,11,road),laneRect(geo,lane,.21,.29,6,11,road),
    laneRect(geo,lane,-.14,.14,5,14,road),
  ].join('');
}
function block(geo,lane){
  return [
    laneRect(geo,lane,-.30,-.22,-22,-14,COL.BLOCK),laneRect(geo,lane,.22,.30,14,22,COL.BLOCK),
    laneRect(geo,lane,.22,.30,-22,-14,COL.BLOCK),laneRect(geo,lane,-.30,-.22,14,22,COL.BLOCK),
    laneRect(geo,lane,-.24,.24,-4,4,COL.BLOCK),
  ].join('');
}
function line(x0,y0,x1,y1,w,c,dash){ return dash?`<line x1="${x0}" y1="${y0}" x2="${x1}" y2="${y1}" stroke="${c}" stroke-width="${w}" stroke-dasharray="${dash}"/>`:`<line x1="${x0}" y1="${y0}" x2="${x1}" y2="${y1}" stroke="${c}" stroke-width="${w}"/>`; }
function dashLine(x0,y0,x1,y1,w,c){
  const dx=x1-x0,dy=y1-y0,len=Math.hypot(dx,dy); let out='';
  for(let pos=0;pos<len;pos+=15){
    const e=Math.min(pos+9,len); const t0=pos/len,t1=e/len;
    out+=line(x0+dx*t0,y0+dy*t0,x0+dx*t1,y0+dy*t1,w,c);
  }
  return out;
}
function laneBand(bg,fr){
  const n=Math.min(bg.length,8); const geo={wTop:(XT1-XT0)/n,wBot:(XB1-XB0)/n};
  let body=poly([[XT0,TOP],[XT1,TOP],[XB1,BOT],[XB0,BOT]],COL.ROAD);
  const varLane=Array(8).fill(false); let widen0=false,xbotw=XB0;
  for(let i=0;i<n;i++){
    const b=norm(bg[i]),f=norm(fr[i]);
    const blocked=b===255, rec=!blocked&&f!==255;
    const widen=!blocked&&(b===13||b===14||(rec&&(f===13||f===14)));
    const busL=!blocked&&b===21, varL=!blocked&&b===23;
    varLane[i]=varL;
    const all=blocked?0:(FLAGS[b]===undefined?1:FLAGS[b]);
    const hot=rec?(FLAGS[f]===undefined?1:FLAGS[f]):0;
    const road=rec?COL.GREEN:COL.ROAD, on=rec?COL.ARROW:COL.DIM, off=COL.DIM;
    const xt0=XT0+i*geo.wTop,xt1=xt0+geo.wTop,xb0=XB0+i*geo.wBot,xb1=xb0+geo.wBot;
    let xtn=xt0,xbn=xb0;
    if(widen){
      const dxTop=4*(geo.wTop/(XT1-XT0)), dxBot=54*(geo.wBot/(XB1-XB0));
      xtn=xt0-dxTop; xbn=xb0-dxBot;
      body+=poly([[xtn,TOP],[xt0,TOP],[xb0,BOT],[xbn,BOT]],road);
      if(i===0){widen0=true;xbotw=xbn;}
    }
    if(rec||widen) body+=poly([[xt0,TOP],[xt1,TOP],[xb1,BOT],[xb0,BOT]],road);
    if(blocked) body+=block(geo,i);
    else if(busL) body+=bus(geo,i,on,road);
    else if(varL){ body+=drawShape(geo,i,1,0.62,-0.18,false,on,on,255); body+=drawShape(geo,i,1,0.62,0.18,true,on,on,255); }
    else body+=drawShape(geo,i,all,1,0,false,on,off,rec?hot:0);
    if(widen){
      for(let k=0;k<5;k++){ const t0=0.04+k*0.19,t1=t0+0.11; body+=line(xt0+(xb0-xt0)*t0,TOP+(BOT-TOP)*t0,xt0+(xb0-xt0)*t1,TOP+(BOT-TOP)*t1,2,COL.SEP); }
      body+=line(xtn,TOP,xbn,BOT,2.2,COL.EDGE);
    }
  }
  for(let i=1;i<n;i++){
    const xt=XT0+i*geo.wTop,xb=XB0+i*geo.wBot;
    if(varLane[i-1]||varLane[i]) body+=dashLine(xt,TOP,xb,BOT,2.2,COL.EDGE);
    else for(let k=0;k<5;k++){ const t0=0.04+k*0.19,t1=t0+0.11; body+=line(xt+(xb-xt)*t0,TOP+(BOT-TOP)*t0,xt+(xb-xt)*t1,TOP+(BOT-TOP)*t1,2,COL.SEP); }
  }
  if(!widen0){ if(varLane[0]) body+=dashLine(XT0,TOP,XB0,BOT,2.2,COL.EDGE); else body+=line(XT0,TOP,XB0,BOT,2.2,COL.EDGE); }
  if(varLane[n-1]) body+=dashLine(XT1,TOP,XB1,BOT,2.2,COL.EDGE); else body+=line(XT1,TOP,XB1,BOT,2.2,COL.EDGE);
  body+=line((widen0?xbotw:XB0)-3,BOT,XB1+3,BOT,2,COL.EDGE);
  return body;
}
const BIG={S:[1,0],L:[2,0],R:[4,0],U:[8,7.6],SL:[3,7.75],SR:[5,-7.75]};
function bigArrow(dir,col){
  if(dir==='A') return `<circle cx="233" cy="168" r="42" fill="${col}"/><circle cx="233" cy="168" r="21" fill="#000"/><circle cx="233" cy="168" r="10" fill="${col}"/>`;
  const [fl,off]=BIG[dir]||BIG.S;
  let out='';
  for(const p of shapes[fl]) out+=poly(p.pts.map(([lx,ly])=>[233+(off+lx)*2.2,168+ly*2.2]),col);
  return out;
}
function card(title,dir,bg,fr){
  return `<div class="c"><div class="t">${title}</div><svg viewBox="0 0 466 466"><circle cx="233" cy="233" r="233" fill="#000"/>
  <circle cx="233" cy="233" r="222" fill="none" stroke="#a4a2a4" stroke-width="2.5"/>
  <text x="233" y="78" fill="#fff" font-size="30" text-anchor="middle" font-family="sans-serif">120 m</text>
  ${bigArrow(dir,'#ffffff')}${laneBand(bg,fr)}</svg></div>`;
}
const cases=[
 ['S · 13 直行左侧变宽(rec)','S',[13],[13]],
 ['L · 14 左转+左掉头左侧变宽','L',[14],[14]],
 ['S · 16 直行+左转+左掉头','S',[16],[16]],
 ['R · 17 右转+左掉头','R',[17],[17]],
 ['R · 18 左转+右转+左掉头','R',[18],[18]],
 ['S · 19 直行+右转+左掉头','S',[19],[19]],
 ['R · 20 左转+右掉头','R',[20],[20]],
 ['S · 21 公交车道','S',[21],[21]],
 ['S · 23 可变车道','S',[23],[23]],
 ['S · 255 不可走','S',[255],[255]],
 ['直行+左转，推荐直行(bg2/fr0)','S',[2],[0]],
 ['直行+左转，推荐左转(bg2/fr1)','S',[2],[1]],
 ['3车道：左转 | 直+左(推荐直) | 右转','L',[1,2,3],[1,0,15]],
 ['4车道：直+左 | 直 | 直+右 | 公交','S',[2,0,4,21],[2,0,15,21]],
];
const html=`<!DOCTYPE html><html><head><meta charset="utf-8"><style>body{margin:0;background:#0d1117;color:#9aa5b2;font:12px sans-serif;padding:10px}.g{display:flex;flex-wrap:wrap;gap:12px}.c{width:340px}.t{padding:4px 6px;font-size:13px}svg{width:340px;height:340px;background:#000;border-radius:50%;border:1px solid #30363d}</style></head><body><div class="g">${cases.map(([t,d,bg,fr])=>card(t,d,bg,fr)).join('')}</div></body></html>`;
fs.writeFileSync('F:/develop/workbench/esp32/S3/CarDashboard/temp/lane3_fw_preview.html',html);
console.log('preview written');
