// Draw the same sample desktop at every window size. All captures stay local.
function paintLandscape(canvas) {
  const w = canvas.width = 2160, h = canvas.height = 1280;
  const ctx = canvas.getContext('2d');
  let seed = 75011;
  const random = () => ((seed = (Math.imul(1664525, seed) + 1013904223) >>> 0) / 4294967296);
  function gradient(y, end, stops) {
    const g = ctx.createLinearGradient(0, y, 0, end);
    for (const [pos, hex] of stops) g.addColorStop(pos, hex);
    return g;
  }
  function stroke(x,y,xx,yy,color,size=1) {
    ctx.beginPath(); ctx.moveTo(x,y); ctx.lineTo(xx,yy);
    ctx.lineWidth=size; ctx.strokeStyle=color; ctx.stroke();
  }
  const sun = w*.578, sy = h*.318;
  ctx.fillStyle=gradient(0,h*.53,[[0,'#567394'],[.3,'#b5b3c7'],[.57,'#ffc7ac'],[.9,'#ffddae'],[1,'#ffbd98']]);
  ctx.fillRect(0,0,w,h);
  const glow=ctx.createRadialGradient(sun,sy,50,sun,sy,550);
  glow.addColorStop(0,'#ffefbb'); glow.addColorStop(.35,'#ffca9188'); glow.addColorStop(1,'#ffb18000');
  ctx.fillStyle=glow; ctx.fillRect(0,0,w,h);
  ctx.fillStyle='#fff8d8'; ctx.beginPath(); ctx.arc(sun,sy,57,0,Math.PI*2); ctx.fill();
  for(let i=0;i<360;i++) {
    const x=random()*w,y=100+random()*400;
    stroke(x,y,x+random()*250,y-random()*6,'#ffe9ca20',random()*3);
  }
  function pine(x,y,size,c) {
    stroke(x,y,x,y-size,c,Math.max(1,size/35));
    for(let j=0;j<15;j++){
      const dy=size*(.07+.055*j), yy=y-size+dy;
      const spread=dy*(.09+random()*.13);
      ctx.fillStyle=c; ctx.beginPath();ctx.moveTo(x,yy-size*.105);
      ctx.lineTo(x-spread,yy+size*.05);ctx.lineTo(x,yy);ctx.lineTo(x+spread,yy+size*.07);ctx.fill();
    }
  }
  // Subdivided ridgelines keep the silhouette crisp at high DPI.
  function ridge(points,rough,top,bottom,trees=0) {
    const ys = [];
    function segment(x,y,b,z,r) {
      if (b-x<=1) {ys[x]=y;return;}
      const mid=(x+b)>>1, v=(y+z)/2+(random()-.5)*r;
      segment(x,y,mid,v,r*.60); segment(mid,v,b,z,r*.60);
    }
    for(let i=1;i<points.length;i++) {
      const [a,y]=points[i-1],[b,z]=points[i];
      segment(Math.round(a*w),y*h,Math.round(b*w),z*h,rough*(b-a)*w);
    }
    ctx.fillStyle=gradient(Math.min(...ys),Math.max(...ys)+110,[[0,top],[1,bottom]]);
    ctx.beginPath(); ctx.moveTo(0,h);
    ys.forEach((y,x)=>ctx.lineTo(x,y));ctx.lineTo(w,h);ctx.fill();
    if(trees) for(let i=0;i<w;i+=1+Math.floor(trees/25)){
      const size=trees*(.12+random()*.92);
      pine(i,ys[i]+size*.25,size,top);
    }
  }
  ridge([[0,.33],[.16,.28],[.28,.36],[.38,.29],[.48,.38],[.55,.366],[.59,.39],[.69,.31],[.73,.335],[.88,.23],[1,.28]],.27,'#b08699','#ffd1ac');
  ridge([[0,.34],[.12,.255],[.24,.39],[.39,.35],[.49,.411],[.61,.447],[.76,.35],[.86,.377],[1,.28]],.21,'#877797','#edaaaa');
  ridge([[0,.29],[.14,.35],[.245,.32],[.36,.415],[.54,.49],[.68,.48],[.795,.416],[.95,.342],[1,.376]],.20,'#555c83','#ca91a1');
  ridge([[0,.358],[.15,.417],[.23,.447],[.37,.469],[.46,.512],[.57,.553],[.74,.458],[.86,.438],[1,.355]],.136,'#474d74','#b498ab',6);
  const shoreline=h*.555;
  ctx.fillStyle=gradient(shoreline,h,[[0,'#ffc1a1'],[.15,'#d9979a'],[.38,'#947d99'],[.82,'#475a80'],[1,'#1f405c']]);
  ctx.fillRect(0,shoreline,w,h);
  for(let i=0;i<6600;i++) {
    const x=w*random(), y=random()**1.6, level=shoreline+y*(h-shoreline);
    const bright=Math.abs(x-sun)<(24+180*y)*random()*1.9;
    stroke(x,level,x+(1+random()*62)*(.35+y),level,bright?'#ffeba9ad':random()<.5?'#ffe2bc2e':'#493d781e',.35+random()*2);
  }
  // Reflect the headlands in short, horizontally displaced strips.
  const water=Math.round(h*.581);
  ctx.save();ctx.beginPath();ctx.rect(0,0,w,water);ctx.clip();
  ridge([[0,.305],[.1,.389],[.17,.43],[.286,.497],[.428,.566],[.5,.61],[.55,.63],[.63,.575],[.75,.511],[.85,.46],[1,.42]],.13,'#273d62','#62618a',14);
  ctx.restore();
  for(let i=0;i<205;i++){
    ctx.globalAlpha=.67-random()*.3;
    ctx.drawImage(canvas,0,water-1-i,w,1,(random()-.5)*(9+i*.5),water+i,w,1);
  }
  ctx.globalAlpha=1;
  ridge([[0,.426],[.13,.53],[.27,.615],[.365,.68],[.54,.74],[.71,.645],[.83,.57],[1,.48]],.32,'#1b3450','#455072',32);
  ridge([[0,.5],[.11,.58],[.31,.754],[.5,.816],[.75,.729],[.94,.58],[1,.56]],.27,'#13293e','#1b3148',69);
  ridge([[0,.53],[.14,.72],[.29,.81],[.52,.953],[.72,.80],[.89,.76],[1,.6]],.28,'#0d2133','#081829',153);
  for(const [x,y,k] of [[.404,.273,12],[.422,.254,8],[.437,.276,6],[.395,.239,5],[.456,.262,4]]){
    ctx.beginPath();ctx.moveTo(x*w-k,y*h);ctx.quadraticCurveTo(x*w-4,y*h-1,x*w,y*h+4);
    ctx.quadraticCurveTo(x*w+3,y*h-2,x*w+k,y*h-3);ctx.strokeStyle='#37394e';ctx.lineWidth=1.8;ctx.stroke();
  }
  const frame=ctx.getImageData(0,0,w,h),data=frame.data;
  for(let i=0;i<data.length;i+=4) {
    const grain=(random()-.5)*11;
    data[i]+=grain;data[i+1]+=grain;data[i+2]+=grain;
  }
  ctx.putImageData(frame,0,0);
}
