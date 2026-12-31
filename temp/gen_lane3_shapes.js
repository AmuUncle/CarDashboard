// 生成 navigate_lane3.c 用的 52 单位组合字形 C 表（与 amap_lane_types.html 一致）
const GW=3.3;
const rect=(x0,x1,y0,y1,d)=>({n:4,dir:d,pts:[[x0,y0],[x1,y0],[x1,y1],[x0,y1]]});
const tri=(a,b,c,d)=>({n:3,dir:d,pts:[a,b,c]});
const mirDir=d=>{let r=0;if(d&1)r|=1;if(d&2)r|=4;if(d&4)r|=2;if(d&8)r|=16;if(d&16)r|=8;return r;};
const mirPart=p=>({n:p.n,dir:mirDir(p.dir),pts:p.pts.map(([x,y])=>[-x,y])});
const mir=arr=>arr.map(mirPart);

const S={};
S[1]=[rect(-GW,GW,-12,26,0), tri([-11,-12],[11,-12],[0,-26],1)];
S[2]=[rect(-GW,GW,-6,26,0), rect(-14,GW,-9,-3,2), tri([-14,-16],[-14,4],[-28,-6],2)];
S[4]=mir(S[2]);
S[8]=[rect(-GW,GW,-8,26,0), rect(-16,GW,-13,-7.5,8), rect(-16,-11,-13,4,8), tri([-18.5,4],[-8.5,4],[-13.5,19],8)];
S[16]=mir(S[8]);
const C={};
C[1|2]=[rect(-GW,GW,-12,26,0), tri([-10.5,-12],[10.5,-12],[0,-26],1), rect(-13,GW,-7,-1,2), tri([-13,-13],[-13,5],[-26,-4],2)];
C[1|4]=mir(C[1|2]);
C[2|4]=[rect(-GW,GW,-6,26,0), rect(-13,GW,-7,-1,2), tri([-13,-13],[-13,5],[-26,-4],2), rect(-GW,13,-7,-1,4), tri([13,-13],[13,5],[26,-4],4)];
C[1|8]=[rect(-GW,GW,-12,26,0), tri([-10.5,-12],[10.5,-12],[0,-26],1), rect(-16,GW,-8,-2.5,8), rect(-16,-11,-8,8,8), tri([-18.5,8],[-8.5,8],[-13.5,22],8)];
C[1|16]=mir(C[1|8]);
C[2|8]=[rect(-GW,GW,-16,26,0), rect(-13,GW,-16,-10,2), tri([-13,-22],[-13,-4],[-26,-13],2), rect(-16,GW,-3,2.5,8), rect(-16,-11,-3,10,8), tri([-18.5,10],[-8.5,10],[-13.5,24],8)];
C[4|16]=mir(C[2|8]);
C[4|8]=[rect(-GW,GW,-13,26,0), rect(-GW,13,-13,-7,4), tri([13,-19],[13,-1],[26,-10],4), rect(-16,GW,-2,3.5,8), rect(-16,-11,-2,11,8), tri([-18.5,11],[-8.5,11],[-13.5,25],8)];
C[2|16]=mir(C[4|8]);
C[1|2|4]=[rect(-GW,GW,-14,26,0), tri([-9.5,-14],[9.5,-14],[0,-26],1), rect(-13,GW,-9,-3,2), tri([-13,-15],[-13,3],[-26,-6],2), rect(-GW,13,-9,-3,4), tri([13,-15],[13,3],[26,-6],4)];
C[1|2|8]=[rect(-GW,GW,-14,26,0), tri([-9,-16],[9,-16],[0,-26],1), rect(-13,GW,-14,-8,2), tri([-13,-20],[-13,-2],[-26,-11],2), rect(-16,GW,-1,4.5,8), rect(-16,-11,-1,10,8), tri([-18.5,10],[-8.5,10],[-13.5,24],8)];
C[2|4|8]=[rect(-GW,GW,-11,26,0), rect(-13,GW,-17,-11,2), tri([-13,-23],[-13,-5],[-26,-14],2), rect(-GW,13,-17,-11,4), tri([13,-23],[13,-5],[26,-14],4), rect(-16,GW,-4,1.5,8), rect(-16,-11,-4,10,8), tri([-18.5,10],[-8.5,10],[-13.5,24],8)];
C[1|4|8]=[rect(-GW,GW,-14,26,0), tri([-9,-16],[9,-16],[0,-26],1), rect(-GW,13,-14,-8,4), tri([13,-20],[13,-2],[26,-11],4), rect(-16,GW,-1,4.5,8), rect(-16,-11,-1,10,8), tri([-18.5,10],[-8.5,10],[-13.5,24],8)];

// 校验所有组合键对应高德码
const codeFlags={0:1,1:2,2:3,3:4,4:5,5:8,6:6,7:7,8:16,9:9,10:17,11:10,12:20,13:1,14:10,16:11,17:12,18:14,19:13,20:18};
for(const [c,f] of Object.entries(codeFlags)){ if(!S[f]&&!C[f]) throw new Error("missing shape for code "+c+" flags "+f); }

function f(v){ let s=Number(v.toFixed(2)).toString(); if(!s.includes('.')) s+='.0'; return s+'f'; }
let out='';
out+='// ----- 组合箭头字形（52 单位局部坐标，与 docs/mockups/amap_lane_types.html 逐点一致）-----\n';
out+='// 每个方向由若干「矩形条 + 三角头」组成；多方向共用同一根竖杆原位叠加成单个图标。\n';
out+='// part.dir：该图元所属的方向位；0 表示共用主干（有任意推荐方向即高亮）。\n';
out+='typedef struct {\n    uint8_t n;\n    uint8_t dir;\n    float p[8];\n} nl_part_t;\n\n';
out+='typedef struct {\n    const nl_part_t *parts;\n    float ext;\n} nl_shape_t;\n\n';
out+='#define NL_END { 0, 0, { 0.0f } }\n';
out+='#define NL_RECT(x0, x1, y0, y1, d) { 4, (d), { (x0), (y0), (x1), (y0), (x1), (y1), (x0), (y1) } }\n';
out+='#define NL_TRI(x0, y0, x1, y1, x2, y2, d) { 3, (d), { (x0), (y0), (x1), (y1), (x2), (y2), 0.0f, 0.0f } }\n\n';

const all=[];
for(const k of Object.keys(S).sort((a,b)=>a-b)) all.push({flags:Number(k),parts:S[k],name:'S'});
for(const k of Object.keys(C).sort((a,b)=>a-b)) all.push({flags:Number(k),parts:C[k],name:'C'});
for(const sh of all){
  let ext=0; for(const p of sh.parts) for(const [x] of p.pts) ext=Math.max(ext,Math.abs(x));
  sh.ext=ext;
  out+=`static const nl_part_t NL_P_${sh.flags}[] = {\n`;
  for(const p of sh.parts){
    if(p.n===4){
      const [[x0,y0],[x1,y1],[x2,y2],[x3,y3]]=p.pts;
      // 输出为 NL_RECT(x0,x1,y0,y1,d) 需要 x0/x1 对应 left/right; 从点反推
      out+=`    NL_RECT(${f(Math.min(x0,x1))}, ${f(Math.max(x0,x1))}, ${f(Math.min(y0,y2))}, ${f(Math.max(y0,y2))}, ${p.dir}),\n`;
    }else{
      out+=`    NL_TRI(${p.pts.map(([x,y])=>`${f(x)}, ${f(y)}`).join(', ')}, ${p.dir}),\n`;
    }
  }
  out+='    NL_END\n};\n';
  out+=`static const nl_shape_t NL_SH_${sh.flags} = { NL_P_${sh.flags}, ${f(sh.ext)} };\n\n`;
}
out+='static const nl_shape_t *nl_shape_for(uint8_t flags)\n{\n    switch (flags) {\n';
const sorted=[...all].sort((a,b)=>a.flags-b.flags);
for(const sh of sorted) out+=`        case ${sh.flags}: return &NL_SH_${sh.flags};\n`;
out+='        default: return &NL_SH_1;                        // 未知组合兜底直行\n    }\n}\n';
require('fs').writeFileSync('F:/develop/workbench/esp32/S3/CarDashboard/temp/lane3_shapes.inc', out);
console.log(out.slice(0,1600));
console.log('... total bytes', out.length, 'shapes', sorted.length);
