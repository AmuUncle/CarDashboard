const fs=require("fs");
const H=JSON.parse(fs.readFileSync("F:/develop/workbench/esp32/S3/CarDashboard/temp/halden_glyphs.json","utf8"));
function norm(pts){
  const xs=pts.map(p=>p[0]), ys=pts.map(p=>p[1]);
  const x0=Math.min(...xs),x1=Math.max(...xs),y0=Math.min(...ys),y1=Math.max(...ys);
  const s=52/(y1-y0), xc=(x0+x1)/2, yc=(y0+y1)/2;
  return pts.map(([x,y])=>[(x-xc)*s, -((y-yc)*s)]);
}
const T={
  "21AA rotCW": p=>p.map(([x,y])=>[-y,x]),
  "21AA rotCCW": p=>p.map(([x,y])=>[y,-x]),
  "21AA mirrorX_rotCW": p=>p.map(([x,y])=>[-y,-x]),
  "21A9 rotCW": p=>p.map(([x,y])=>[-y,x]),
  "21A9 rotCCW": p=>p.map(([x,y])=>[y,-x]),
};
const cell=(n,pts)=>`<div class="c"><div>${n}</div><svg viewBox="-40 -34 80 68">${`<polygon points="${pts.map(p=>p.join(",")).join(" ")}" fill="#3ceea4"/>`}</svg></div>`;
const cells=Object.entries(T).map(([n,f])=>cell(n, norm(f(n.startsWith("21AA")?H.uturnR21aa:H.uturnL21a9))));
fs.writeFileSync("F:/develop/workbench/esp32/S3/CarDashboard/temp/uturn_big.html",
`<body style="margin:0;background:#0b0e12;color:#9aa5b2;font:12px sans-serif;padding:10px;display:flex;gap:10px">${cells.join("")}<style>.c{width:220px;text-align:center}svg{width:220px;height:190px;background:#161b22;border-radius:8px}</style></body>`);
