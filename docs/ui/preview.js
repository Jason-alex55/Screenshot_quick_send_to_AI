"use strict";
// The preview contains no screenshots of the user's desktop and sends no requests.
const $ = selector => document.querySelector(selector);
const desktop = $('#desktop'), wallpaper = $('#wallpaper'), menu = $('#menu'), editor = $('#editor');
const question = $('#question'), selection = $('#selection'), dock = $('#dock'), marks = $('#marks');
const esc = value => String(value).replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const glyphs = {
  arrow:'M4 20 20 4M8 4h12v12', undo:'M9 4 3 10l6 6M3 10h12a6 6 0 0 1 0 12',
  pin:'m15 3 6 6-3 1-5 5-1 5-8-8 5-1 5-5zM8 16l-5 5',
  hang:'M2 4q10 6 20 0M12 5v6M5 10h14v11H5zM6 19l4-4 3 3 2-2 4 4',
  x:'m6 6 12 12M6 18 18 6', check:'m4 12 5 5L20 6',
  scroll:'M5 9V4h14v5M5 15v5h14v-5M4 12h16M10 7l2-2 2 2M10 17l2 2 2-2',
  translate:'M2 6h12M8 3v3M4 9l8 8M12 6Q10 14 2 18M12 21l5-12 5 12M14 17h6',
  scan:'M3 8V3h5M16 3h5v5M3 16v5h5M16 21h5v-5M7 9h10m-5 0v7m-2 0h4',
  ai:'M10 4Q11 11 18 12Q11 13 10 20Q9 13 2 12Q9 11 10 4ZM19 2v6m-3-3h6M19 16v4m-2-2h4',
  down:'m6 9 6 6 6-6', up:'m6 15 6-6 6 6', send:'M12 20V4m-7 7 7-7 7 7',
  moon:'M20 15A9 9 0 0 1 9 4 9 9 0 1 0 20 15Z',
  sun:'M17 12a5 5 0 1 0-10 0 5 5 0 1 0 10 0M12 2v2m0 16v2M2 12h2m16 0h2M5 5l1.5 1.5m11 11L19 19M5 19l1.5-1.5m11-11L19 5',
  reset:'M3 5v6h6M3 11a9 9 0 1 1 2 7', copy:'M9 9h12v12H9zM15 6V3H3v12h3',
  add:'M5 12h14M12 5v14', minus:'M5 12h14',
  edit:'M4 16 17 3l4 4L8 20l-5 1zM14 6l4 4',
  trash:'M3 6h18M9 6V3h6v3m-10 0 1 15h12l1-15M10 10v7m4-7v7',
  code:'m7 7-5 5 5 5m10-10 5 5-5 5M14 4l-4 16',
  text:'M4 5h16M4 10h16M4 15h16M4 20h9',
  grid:'M3 4h18v16H3zM3 10h18M3 15h18M10 4v16',
  chat:'M4 4h16v13H9l-5 4zM8 9h8m-8 4h5',
  palette:'M13 21a9 9 0 1 1 8-9c0 5-7 1-7 5 0 1 2 4-1 4zM7 12h.2m2-4h.2m4-1h.2m3 3h.2',
  lock:'M5 10h14v11H5zM8 10V7a4 4 0 0 1 8 0v3',
  warn:'M12 3 2 21h20zM12 10v4m0 3v.5',
  more:'M4 12h.4m7.4 0h.4m7.4 0h.4'
};
function icon(key, size=18) {
  return `<svg width="${size}" height="${size}" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="${key==='more'?4:1.8}" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="${glyphs[key]}"/></svg>`;
}
const btn = (key,name,action=key,extra='',size=18) => `<button type="button" class="icon ${extra}" title="${name}" aria-label="${name}" data-do="${action}">${icon(key,size)}</button>`;
const item = (key,name,action) => `<button data-do="${action}">${icon(key,16)}${esc(name)}</button>`;
const logo = '<img alt="" src="../../data/img/app/flameshot.svg">';
const sites = ['KIMI','DeepSeek','豆包'];
const hosts = ['www.kimi.com','chat.deepseek.com','www.doubao.com'];
const commands = [
  ['ai','解释图片','请解释这张图片的主要内容。'],
  ['code','分析报错','请找出报错原因，并给出可操作的解决步骤。'],
  ['text','提炼要点','请用三条简洁的要点总结截图内容。'],
  ['grid','提取表格','请把图中的数据整理成可复制的表格。'],
  ['chat','帮我回复','根据这段对话，帮我写一条自然、简短的回复。']
].map(([glyph,name,prompt])=>({glyph,name,prompt,target:-1,send:'inherit'}));
const prefs = {entry:true,auto:false,prompt:'',target:0,theme:'light',color:0};
const palettes = [['玫红','#c52960','#de5087'],['靛蓝','#4854bf','#6a77e2'],['松绿','#037663','#138770'],['琥珀','#ac5508','#c77624']];
let scene='', page='ai', currentSite=0, chosen=null, toastTimer, menuOwner;
let state='ready',chatSite=0,snapshot='',draft='',auto=false,stageTimer;
let box={},drag=null,arrows=[],drawing=false;
const tips={
  capture:'拖动选区调整位置 <kbd>Enter</kbd> 确认截图 <kbd>Esc</kbd> 退出选区',
  chat:'切换 AI 标签会携带当前截图，可模拟添加失败和重试',
  rope:'单击编辑备忘录 · 双击复制 · 右键删除',
  settings:'设置仅在本次预览中有效，刷新后恢复默认'
};
function notify(text,undo=false) {
  clearTimeout(toastTimer);
  $('#toast').innerHTML=esc(text)+(undo?'<button data-do="restore">撤销</button>':'');
  $('#toast').hidden=false;
  toastTimer=setTimeout(()=>$('#toast').hidden=true,undo?5500:2600);
}
function closeMenu() {
  menu.hidden=true; menuOwner?.setAttribute('aria-expanded','false'); menuOwner=null;
}
function pop(anchor,body,x,y) {
  if(menuOwner===anchor && !x){closeMenu();return;}
  closeMenu();menuOwner=anchor;anchor.setAttribute('aria-expanded','true');
  menu.innerHTML=body;menu.hidden=false;
  const r=anchor.getBoundingClientRect(),area=desktop.getBoundingClientRect();
  let left=x??r.right-menu.offsetWidth,below=y??r.bottom+7;
  let top=below+menu.offsetHeight>area.bottom-8 ? (y??r.top)-menu.offsetHeight-7:below;
  // On a wide desktop keep the whole selection visible while picking a command.
  if(anchor.dataset.do==='commands' && top<r.top){
    const edge=Math.max(selection.getBoundingClientRect().right,dock.getBoundingClientRect().right);
    if(edge+menu.offsetWidth+22<area.right){left=edge+14;top=r.bottom-menu.offsetHeight;}
  }
  menu.style.left=Math.max(6,Math.min(left-area.left,area.width-menu.offsetWidth-6))+'px';
  menu.style.top=Math.max(6,Math.min(top-area.top,area.height-menu.offsetHeight-6))+'px';
}
function applyTheme(){
  const dark=prefs.theme==='dark'||(prefs.theme==='system'&&matchMedia('(prefers-color-scheme: dark)').matches);
  document.documentElement.classList.toggle('dark',dark);
  document.documentElement.style.setProperty('--accent',palettes[prefs.color][dark?2:1]);
  $('#utilities').innerHTML=btn('palette','更换主色','colors')+btn(dark?'sun':'moon',dark?'切换浅色':'切换深色','theme')+btn('reset','重置预览','reset');
  drawMarks();
}
function show(next){
  clearTimeout(stageTimer);closeMenu();$('#toast').hidden=true;
  scene=next;
  for(const section of document.querySelectorAll('section'))section.hidden=section.id!==next;
  for(const b of document.querySelectorAll('[data-scene]')){
    if(b.dataset.scene===next)b.setAttribute('aria-current','page');else b.removeAttribute('aria-current');
  }
  $('#tips').innerHTML=tips[next];$('#floating').innerHTML='';
  if(next==='capture'){selection.hidden=dock.hidden=false;renderTarget();fitQuestion();}
  if(next==='chat'){
    if(!snapshot)snapshot=sample();
    if(state==='loading')state='ready';
    drawChat();
  }
  if(next==='settings')drawSettings();
  if(next==='rope')drawCards();
}
const baseTools=[['arrow','箭头'],['undo','撤销标注'],['pin','贴图'],['hang','挂到图绳'],['x','退出选区'],['check','复制截图'],['scroll','滚动长截图'],['translate','翻译'],['scan','文字识别']];
function tools(){
  $('#tools').innerHTML=baseTools.map(([key,name],i)=>([2,4,6].includes(i)?'<span class="sep"></span>':'')+btn(key,name)).join('')+
    '<span class="sep"></span><div class="split"><button class="solid" data-do="direct" title="直接发送到 AI">'+icon('ai')+' AI</button><button class="solid" data-do="commands" aria-label="快捷指令" title="快捷指令">'+icon('down',14)+'</button></div>';
}
function renderTarget(){
  $('#entry').hidden=!prefs.entry&&!chosen;
  $('#targets').innerHTML=`<button class="target" title="本次提问的目标" data-do="targets">${sites[currentSite]}${icon('down',14)}</button>`+btn('send','带图提问','submit','solid');
}
function fitQuestion(){
  question.style.height='0';question.style.height=Math.min(question.scrollHeight,66)+'px';layout();
}
function layout(reset=false){
  if(scene!=='capture'||dock.hidden)return;
  const W=desktop.clientWidth,H=desktop.clientHeight;
  const maxH=Math.max(72,H-dock.offsetHeight-84);
  if(reset||!box.w){
    box.w=Math.min(720,W-54,Math.round(H*.98));
    box.h=Math.min(maxH,Math.max(145,Math.round(box.w*.51)));
    box.x=(W-box.w)/2;box.y=(H-box.h-dock.offsetHeight-12)/2;
  }
  box.w=Math.max(78,Math.min(W-24,box.w));
  box.h=Math.max(54,Math.min(maxH,box.h));
  box.x=Math.round(Math.max(12,Math.min(W-box.w-12,box.x)));
  box.y=Math.round(Math.max(43,Math.min(H-box.h-14,box.y)));
  let top=box.y+box.h+14;
  if(top+dock.offsetHeight>H-10) {
    if(box.y-44-dock.offsetHeight>6)top=box.y-44-dock.offsetHeight;
    else {box.y=H-box.h-24-dock.offsetHeight;top=box.y+box.h+14;}
  }
  Object.assign(selection.style,{left:box.x+'px',top:box.y+'px',width:box.w+'px',height:box.h+'px'});
  $('#size').textContent=box.w+' × '+box.h;
  dock.style.left=Math.round(Math.max(8,Math.min(W-dock.offsetWidth-8,box.x+(box.w-dock.offsetWidth)/2)))+'px';
  dock.style.top=top+'px';drawMarks();
}
function drawMarks(){
  if(!box.w)return;
  marks.width=box.w;marks.height=box.h;
  const ctx=marks.getContext('2d');
  ctx.strokeStyle=ctx.fillStyle=getComputedStyle(document.documentElement).getPropertyValue('--accent');
  ctx.lineWidth=4;ctx.lineCap='round';
  for(const [a,b,c,d] of arrows){
    const x=a*box.w,y=b*box.h,u=c*box.w,v=d*box.h;
    ctx.beginPath();ctx.moveTo(x,y);ctx.lineTo(u,v);ctx.stroke();
    ctx.save();ctx.translate(u,v);ctx.rotate(Math.atan2(v-y,u-x));ctx.beginPath();
    ctx.moveTo(4,0);ctx.lineTo(-15,-7);ctx.lineTo(-15,7);ctx.fill();ctx.restore();
  }
}
function sample(){
  const canvas=document.createElement('canvas');
  const W=desktop.clientWidth,H=desktop.clientHeight,scale=Math.max(W/wallpaper.width,H/wallpaper.height);
  canvas.width=box.w;canvas.height=box.h;
  const ctx=canvas.getContext('2d');
  ctx.drawImage(wallpaper,(W-wallpaper.width*scale)/2-box.x,(H-wallpaper.height*scale)/2-box.y,wallpaper.width*scale,wallpaper.height*scale);
  ctx.drawImage(marks,0,0);
  return canvas.toDataURL();
}
selection.querySelectorAll('i').forEach((it,i)=>it.dataset.edge=['nw','n','ne','w','e','sw','s','se'][i]);
selection.onpointerdown=e=>{
  if(e.button!==0)return;
  closeMenu();selection.setPointerCapture(e.pointerId);
  drag={...box,px:e.clientX,py:e.clientY,edge:e.target.dataset.edge||(drawing?'draw':'move')};
  if(drag.edge==='draw')arrows.push([e.offsetX/box.w,e.offsetY/box.h,e.offsetX/box.w,e.offsetY/box.h]);
};
selection.onpointermove=e=>{
  if(!drag)return;
  const dx=e.clientX-drag.px,dy=e.clientY-drag.py,dir=drag.edge;
  if(dir==='draw'){
    const a=arrows.at(-1);a[2]=a[0]+dx/box.w;a[3]=a[1]+dy/box.h;
    drawMarks();return;
  }
  if(dir==='move'){box.x=drag.x+dx;box.y=drag.y+dy;}
  else{
    if(dir.includes('w')){box.w=Math.max(78,drag.w-dx);box.x=drag.x+drag.w-box.w;}
    if(dir.includes('n')){box.h=Math.max(54,drag.h-dy);box.y=drag.y+drag.h-box.h;}
    if(dir.includes('e'))box.w=drag.w+dx;
    if(dir.includes('s'))box.h=drag.h+dy;
  }
  layout();
};
selection.onlostpointercapture=()=>drag=null;
function choose(index){
  chosen=commands[index];question.value=chosen.prompt;currentSite=chosen.target===-1?prefs.target:chosen.target;
  renderTarget();fitQuestion();question.focus();
}
function submit(direct){
  const typed=question.value.trim();
  draft=direct?prefs.prompt:(typed||prefs.prompt);
  auto=direct||!chosen||chosen.send==='inherit'?prefs.auto:chosen.send==='yes';
  chatSite=direct?prefs.target:currentSite;
  snapshot=sample();show('chat');attach();
}
function attach(){
  clearTimeout(stageTimer);state='loading';drawChat();
  stageTimer=setTimeout(()=>{state=auto?'submitted':'ready';drawChat();},850);
}
function frame(name){
  return `<div class="frame-title">${logo}${name}<div class="spacer"></div>${btn('x','返回截图','back')}</div>`;
}
function drawChat(){
  const failed=state==='failed',done=state==='submitted',busy=state==='loading';
  const message=failed?'图片添加失败，问题已保留':busy?'正在添加截图…':done?'已触发提交，等待网页确认':'截图已添加，可在网页中发送';
  const photo=`<img alt="本次截图" src="${snapshot}">`;
  $('#chat').innerHTML=`<div class="window">${frame('AI 对话')}
    <div class="tabs">${sites.map((s,i)=>`<button data-do="tab:${i}" class="${chatSite===i?'active':''}">${s}</button>`).join('')}</div>
    <div class="url">${icon('lock',14)}${hosts[chatSite]}<span class="spacer"></span>模拟网页</div>
    <div role="status" class="status ${failed?'error':''}">${icon(failed?'warn':busy?'reset':'check',16)}${message}
      ${failed?'<span class="spacer"></span><button data-do="retry">重试</button><button data-do="copy">复制问题</button>':''}</div>
    <div class="mock">
      <div class="empty"><strong>${sites[chatSite]}</strong><p class="muted">这里预览图片和问题的放置方式</p></div>
      ${done?`<div class="bubble">${photo}${esc(draft)}</div>`:''}
      <div class="composer">${state==='ready'?photo:''}<div class="chat-input">
      <textarea id="chatText" rows="2" placeholder="输入问题…" aria-label="网页输入框" ${done||busy?'disabled':''}>${done?'':esc(draft)}</textarea>
      <button aria-label="模拟提交" data-do="sendChat" class="icon solid" ${state==='ready'?'':'disabled'}>${icon('send')}</button></div></div>
    </div>
    <div class="chat-test">发送反馈预览<button data-do="fail">模拟添加失败</button><button data-do="retry">重新演示</button></div>
  </div>`;
  $('#chatText').oninput=e=>draft=e.target.value;
}
const options=(list,value)=>list.map(([k,v])=>`<option value="${k}" ${k===value?'selected':''}>${v}</option>`).join('');
const choices=sites.map((s,i)=>[i,s]);
function pref(name,description,content){
  return `<label class="pref"><span>${name}<small>${description}</small></span>${content}</label>`;
}
const toggle=key=>`<input type="checkbox" data-pref="${key}" ${prefs[key]?'checked':''}>`;
const select=(key,list)=>`<select data-pref="${key}">${options(list,prefs[key])}</select>`;
function drawSettings(){
  const scroll=$('article')?.scrollTop||0;
  let body='';
  if(page==='ai')body=`<h2>AI 提问</h2>
    ${pref('默认站点','切换 AI 标签时，当前截图会一起带过去。',select('target',choices))}
    ${pref('显示快捷输入框','框选后显示，点入才接收键盘输入。',toggle('entry'))}
    ${pref('自动发送','附件和问题都就绪后触发提交。',toggle('auto'))}
    <label class="field">默认提示词<input id="fixed" type="text" maxlength="500" placeholder="可选，例如「请解释图片内容」" value="${esc(prefs.prompt)}"></label>
    <div class="actions"><h3>快捷指令</h3><span class="spacer"></span><button data-do="new" class="solid">${icon('add',15)}新建指令</button></div>
    ${commands.map((c,i)=>`<div class="command">${icon(c.glyph)}
    <div class="detail">${esc(c.name)}<small>${esc(c.prompt)}</small></div>
    ${i?btn('up','上移','raise:'+i):''}${i<commands.length-1?btn('down','下移','lower:'+i):''}
    ${btn('edit','编辑指令','edit:'+i)}${btn('trash','删除指令','del:'+i)}</div>`).join('')}`;
  if(page==='style')body=`<h2>外观</h2>${pref('主题','网页内容由各 AI 站点控制。',select('theme',[['light','浅色'],['dark','深色'],['system','跟随系统']]))}
    <div class="pref">主色<div class="row" style="gap:15px">${palettes.map(([name,hex],i)=>`<button title="${name}" aria-label="${name}" class="swatch ${prefs.color===i?'active':''}" data-do="color:${i}" style="background:${hex}"></button>`).join('')}</div></div>
    <div class="actions"><button data-do="back" class="solid">查看截图效果</button></div>`;
  $('#settings').innerHTML=`<div class="window">${frame('设置')}<div class="settings-body">
    <aside>${[['ai','AI 提问','ai'],['style','外观','palette']].map(([id,name,glyph])=>`<button class="${page===id?'active':''}" data-do="page:${id}">${icon(glyph)}${name}</button>`).join('')}</aside>
    <article>${body}</article></div></div>`;
  $('article').scrollTop=scroll;
  if($('#fixed'))$('#fixed').oninput=e=>prefs.prompt=e.target.value;
}
function editCommand(index){
  const c=commands[index]||{name:'',prompt:'',target:-1,send:'inherit',glyph:'ai'};
  dialog(index<0?'新建指令':'编辑指令',`
    <label class="field">名称<input type="text" required maxlength="24" name="title" value="${esc(c.name)}" autofocus></label>
    <label class="field">提示词<textarea name="prompt" required maxlength="500" placeholder="希望 AI 如何处理截图？">${esc(c.prompt)}</textarea></label>
    <label class="field">站点<select name="site">${options([[-1,'跟随默认站点'],...choices],c.target)}</select></label>
    <label class="field">发送方式<select name="policy">${options([['inherit','跟随全局设置'],['no','手动发送'],['yes','自动发送']],c.send)}</select></label>`,
    fd=>{
      if(!fd.get('title').trim()||!fd.get('prompt').trim())return false;
      Object.assign(c,{name:fd.get('title').trim(),prompt:fd.get('prompt').trim(),target:Number(fd.get('site')),send:fd.get('policy')});
      if(index<0)commands.unshift(c);
      if(scene==='settings')drawSettings();else choose(commands.indexOf(c));
    });
}
function dialog(title,fields,accept,button='保存'){
  editor.innerHTML=`<form><h3>${title}</h3>${fields}<p id="invalid" class="muted"></p><div class="actions"><button type="button" data-do="cancel">取消</button><button class="solid">${button}</button></div></form>`;
  editor.showModal();
  editor.querySelector('form').onsubmit=e=>{
    e.preventDefault();
    if(accept(new FormData(e.target))===false){$('#invalid').textContent='请填写有效内容';return;}
    editor.close();
  };
}
let cards=[],removed,clickTimer;
function drawCards(){
  const hasNotes=cards.some(c=>c.text);
  $('#rope').innerHTML=`<svg class="rope-line" viewBox="0 0 1000 85" preserveAspectRatio="none">
    <path d="M0 17 Q500 94 1000 17" stroke="#3a302b55" fill="none" stroke-width="4"/>
    <path d="M0 16 Q500 93 1000 16" stroke="#efe3cf" fill="none" stroke-width="2.5"/></svg>
    <div class="cards">${cards.map((c,i)=>`<button class="card ${c.text?'note':''}" data-card="${i}" style="--tilt:${[-3,2,-1,3][i%4]}deg" title="${c.text?'单击编辑 · 双击复制 · 右键删除':'单击贴图 · 双击复制 · 右键移除'}">${c.text?`<strong>${esc(c.text.split('\n')[0])}</strong><span>${esc(c.text.split('\n').slice(1).join('\n'))}</span>`:`<img src="${c.image}" alt="截图 ${i+1}">`}</button>`).join('')}
    <button class="add-note" title="新建备忘录" aria-label="新建备忘录" data-do="note">${icon('add',22)}</button></div>`;
  const list=$('.cards');
  list.scrollLeft=list.scrollWidth;
  list.onwheel=e=>{list.scrollLeft+=e.deltaY;};
  list.onscroll=alignCards;alignCards();
  if(!hasNotes)$('#tips').textContent='点击绳子末端的加号，新建备忘录';
}
function alignCards(){
  const area=desktop.getBoundingClientRect();
  for(const c of document.querySelectorAll('.card')){
    const r=c.getBoundingClientRect(),offset=(r.left+r.width/2-area.left)/area.width-.5;
    c.style.marginTop=(-154*offset*offset)+'px';
  }
}
function note(index=-1){
  dialog(index<0?'新建备忘录':'编辑备忘录',
    `<label class="field">首行作为标题<textarea name="note" autofocus rows="6" required maxlength="2000" placeholder="记下要做的事…">${esc(cards[index]?.text||'')}</textarea></label><small>本次预览关闭后清空</small>`,
    fd=>{
      const text=fd.get('note').trim();if(!text)return false;
      if(index<0)cards.push({text});else cards[index]={text};
      drawCards();$('#tips').textContent=tips.rope;
    },'挂到图绳');
}
function pin(image){
  if(scene!=='rope')show('rope');
  $('#floating').innerHTML=`<div class="pin"><img src="${image}" alt="贴图"><div class="row">
    <button data-do="unpin">${icon('x',16)}关闭贴图</button><button data-do="copyPin">${icon('copy',15)}复制图片</button></div></div>`;
}
async function copy(value,image=false){
  try{
    if(image){
      const bytes=Uint8Array.from(atob(value.split(',')[1]),c=>c.charCodeAt(0));
      await navigator.clipboard.write([new ClipboardItem({'image/png':new Blob([bytes],{type:'image/png'})})]);
    }else await navigator.clipboard.writeText(value);
    notify(image?'图片已复制':'文字已复制');
  }catch{notify('浏览器未允许写入剪贴板');}
}
function tapCard(el,e){
  clearTimeout(clickTimer);
  const i=Number(el.dataset.card),c=cards[i];
  if(e.detail>=2){copy(c.text||c.image,!c.text);return;}
  clickTimer=setTimeout(()=>{if(scene==='rope')c.text?note(i):pin(c.image);},e.detail===0?0:310);
}
function leaveSelection(){
  selection.hidden=dock.hidden=true;
  $('#floating').innerHTML='<div class="actions" style="justify-content:center"><button class="solid" data-do="back">重新框选</button></div>';
}
function act(action,anchor){
  const [name,arg]=action.split(':'),i=Number(arg);
  if(!['colors','commands','targets','more'].includes(name))closeMenu();
  switch(name){
    case 'colors':pop(anchor,palettes.map(([label,color],n)=>`<button data-do="color:${n}"><span class="dot" style="background:${color}"></span>${label}${prefs.color===n?icon('check',14):''}</button>`).join(''));break;
    case 'color':prefs.color=i;applyTheme();if(scene==='settings')drawSettings();break;
    case 'theme':prefs.theme=document.documentElement.classList.contains('dark')?'light':'dark';applyTheme();if(scene==='settings')drawSettings();break;
    case 'reset':location.reload();break;
    case 'back':show('capture');break;
    case 'commands':pop(anchor,'<label>快捷指令</label>'+commands.map((c,n)=>item(c.glyph,c.name,'choose:'+n)).join('')+'<hr>'+item('add','新建指令','new')+item('edit','管理指令','manage'));break;
    case 'targets':pop(anchor,'<label>仅本次提问</label>'+sites.map((s,n)=>item(n===currentSite?'check':'chat',s,'target:'+n)).join(''));break;
    case 'choose':choose(i);break;
    case 'target':currentSite=i;renderTarget();break;
    case 'direct':case 'submit':submit(name==='direct');break;
    case 'tab':chatSite=i;attach();break;
    case 'fail':clearTimeout(stageTimer);state='failed';drawChat();break;
    case 'retry':attach();break;
    case 'sendChat':state='submitted';drawChat();break;
    case 'copy':if(draft)copy(draft);else notify('没有可复制的问题');break;
    case 'manage':page='ai';show('settings');break;
    case 'page':page=arg;$('article').scrollTop=0;drawSettings();break;
    case 'new':editCommand(-1);break;
    case 'edit':editCommand(i);break;
    case 'raise':case 'lower':{
      const j=i+(name==='raise'?-1:1);[commands[i],commands[j]]=[commands[j],commands[i]];drawSettings();break;
    }
    case 'del':dialog('删除快捷指令',`<p>移除「${esc(commands[i].name)}」？</p>`,()=>{
      if(chosen===commands[i])chosen=null;commands.splice(i,1);drawSettings();
    },'删除');break;
    case 'cancel':editor.close();break;
    case 'arrow':drawing=!drawing;anchor.classList.toggle('active',drawing);selection.style.cursor=drawing?'crosshair':'move';if(drawing)notify('在选区内拖动绘制箭头');break;
    case 'undo':arrows.pop();drawMarks();break;
    case 'hang':cards.push({image:sample()});show('rope');notify('截图已挂到图绳');break;
    case 'pin':pin(sample());break;
    case 'unpin':$('#floating').innerHTML='';break;
    case 'copyPin':copy($('.pin img').src,true);break;
    case 'x':leaveSelection();break;
    case 'check':copy(sample(),true);break;
    case 'scroll':case 'translate':case 'scan':notify(anchor.title+'使用桌面程序的现有功能，预览仅展示入口');break;
    case 'note':note();break;
    case 'remove':removed={i,card:cards.splice(i,1)[0]};drawCards();notify(removed.card.text?'备忘录已删除':'截图已取下',true);break;
    case 'restore':if(removed){cards.splice(removed.i,0,removed.card);removed=null;drawCards();notify('已恢复');}break;
  }
}
document.addEventListener('click',e=>{
  const b=e.target.closest('button');
  if(b?.dataset.scene){show(b.dataset.scene);return;}
  if(b?.dataset.do){act(b.dataset.do,b);return;}
  closeMenu();if(b?.hasAttribute('data-card'))tapCard(b,e);
});
document.addEventListener('contextmenu',e=>{
  const card=e.target.closest('.card');if(!card)return;
  e.preventDefault();clearTimeout(clickTimer);
  pop(card,item('trash',card.classList.contains('note')?'删除备忘录':'从图绳取下','remove:'+card.dataset.card),e.clientX,e.clientY);
});
document.addEventListener('change',e=>{
  const key=e.target.dataset.pref;if(!key)return;
  prefs[key]=e.target.type==='checkbox'?e.target.checked:key==='target'?Number(e.target.value):e.target.value;
  if(key==='entry'&&!prefs.entry){chosen=null;currentSite=prefs.target;}
  if(key==='target')currentSite=prefs.target;
  if(key==='theme')applyTheme();
});
document.addEventListener('keydown',e=>{
  if(editor.open||e.isComposing||e.keyCode===229)return;
  if(e.key==='Escape'){
    if(!menu.hidden){closeMenu();return;}
    if(scene!=='capture')show('capture');else leaveSelection();
  }
  if(e.key==='Enter'&&scene==='capture'&&!dock.hidden&&!e.shiftKey){
    if(e.target===question){e.preventDefault();submit(false);}
    else if(e.target===document.body)copy(sample(),true);
  }
});
question.oninput=()=>{if(!question.value){chosen=null;currentSite=prefs.target;renderTarget();}fitQuestion();};
question.onfocus=()=>$('#tips').innerHTML='<kbd>Enter</kbd> 带图提问 <kbd>Shift + Enter</kbd> 换行';
question.onblur=()=>$('#tips').innerHTML=tips[scene];
matchMedia('(prefers-color-scheme: dark)').addEventListener('change',applyTheme);
window.onresize=()=>{closeMenu();layout();if(scene==='rope')alignCards();};
paintLandscape(wallpaper);
tools();applyTheme();show('capture');
cards=[{image:sample()},{text:'周五评审\n准备新版工具栏\n确认快捷键方案'},{image:wallpaper.toDataURL('image/jpeg',.86)}];
