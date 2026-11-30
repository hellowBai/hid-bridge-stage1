#pragma once
// Web console HTML, embedded for same-origin serving (no CORS).
static const char CONSOLE_HTML[] PROGMEM = R"HID_CONSOLE_HTML(
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>鼠标模拟 · Web 可视化控制台（原型）</title>
<style>
  :root{
    --bg:#0f1115; --panel:#171a21; --panel2:#1d212a; --line:#2a2f3a;
    --txt:#e6e9ef; --dim:#8b93a7; --cyan:#4cc9c0; --purple:#a78bfa;
    --green:#34d399; --red:#f87171; --amber:#fbbf24;
    --mono:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;
  }
  *{box-sizing:border-box}
  body{margin:0;background:var(--bg);color:var(--txt);font:14px/1.5 -apple-system,BlinkMacSystemFont,"Segoe UI","PingFang SC","Microsoft YaHei",sans-serif}
  header{display:flex;flex-wrap:wrap;align-items:center;gap:14px;padding:14px 20px;background:var(--panel);border-bottom:1px solid var(--line)}
  h1{font-size:16px;margin:0;font-weight:600;letter-spacing:.3px}
  h1 small{color:var(--dim);font-weight:400;font-size:12px;margin-left:8px}
  .spacer{flex:1}
  .dot{width:8px;height:8px;border-radius:50%;display:inline-block;margin-right:6px;background:var(--dim)}
  .dot.on{background:var(--green);box-shadow:0 0 8px var(--green)}
  .dot.err{background:var(--red)}
  .badge{font:12px var(--mono);padding:4px 9px;border:1px solid var(--line);border-radius:6px;color:var(--dim)}
  .badge.mock{color:var(--amber);border-color:#5a4520}
  .badge.live{color:var(--green);border-color:#1d5c45}
  input,select,button{font:inherit;color:var(--txt);background:var(--panel2);border:1px solid var(--line);border-radius:7px;padding:7px 10px;outline:none}
  input:focus,select:focus{border-color:var(--cyan)}
  input[type=text]{width:150px;font-family:var(--mono);font-size:12px}
  button{cursor:pointer;transition:.15s}
  button:hover{border-color:var(--cyan);background:#232833}
  button.primary{background:var(--cyan);color:#06201f;border-color:var(--cyan);font-weight:600}
  button.primary:hover{background:#6ddbd3}
  button.active{background:var(--purple);color:#160c2e;border-color:var(--purple)}
  button.sm{padding:5px 9px;font-size:12px}
  .notice{margin:0;padding:9px 20px;background:#2a2313;border-bottom:1px solid #5a4520;color:var(--amber);font-size:12.5px}
  .notice.hide{display:none}
  main{display:grid;grid-template-columns:minmax(0,1.15fr) minmax(0,1fr);gap:16px;padding:16px 20px;max-width:1500px;margin:0 auto}
  .card{background:var(--panel);border:1px solid var(--line);border-radius:12px;padding:14px;min-width:0}
  .card h2{margin:0 0 4px;font-size:13px;font-weight:600;display:flex;align-items:center;gap:8px}
  .card h2 span{color:var(--dim);font-weight:400;font-size:11.5px}
  .hint{color:var(--dim);font-size:11.5px;margin:0 0 10px}
  #pad{position:relative;height:280px;border:1px dashed #3a4250;border-radius:10px;background:
      linear-gradient(0deg,rgba(76,201,192,.035) 1px,transparent 1px) 0 0/100% 24px,
      linear-gradient(90deg,rgba(76,201,192,.035) 1px,transparent 1px) 0 0/24px 100%, #12161d;
      cursor:crosshair;overflow:hidden;user-select:none;touch-action:none}
  #pad.locked{cursor:none;border-color:var(--cyan)}
  #pad .cross{position:absolute;left:50%;top:50%;width:18px;height:18px;transform:translate(-50%,-50%);pointer-events:none;opacity:.35}
  #pad .cross:before,#pad .cross:after{content:"";position:absolute;background:var(--cyan)}
  #pad .cross:before{left:0;top:8px;width:18px;height:1px}
  #pad .cross:after{left:8px;top:0;width:1px;height:18px}
  #cursor{position:absolute;width:12px;height:12px;border:2px solid var(--cyan);border-radius:50%;transform:translate(-50%,-50%);pointer-events:none;opacity:0;transition:opacity .15s}
  #pad:hover #cursor{opacity:.7}
  .padbar{display:flex;flex-wrap:wrap;align-items:center;gap:8px;margin-top:10px}
  .padbar label{font-size:12px;color:var(--dim);display:flex;align-items:center;gap:6px}
  input[type=range]{width:110px;accent-color:var(--cyan)}
  .coord{font:12px var(--mono);color:var(--cyan);margin-left:auto}
  .kbd{display:flex;flex-direction:column;gap:6px;margin-top:4px}
  .krow{display:flex;gap:5px;justify-content:center}
  .key{flex:1;min-width:0;max-width:62px;padding:9px 2px;text-align:center;font:12px var(--mono);background:var(--panel2);border:1px solid var(--line);border-radius:6px;user-select:none}
  .key:hover,.key.down{background:var(--cyan);color:#06201f;border-color:var(--cyan)}
  .key.wide{max-width:none;flex:2}
  .key.space{flex:5;max-width:none}
  .key.mod.active{background:var(--purple);color:#160c2e;border-color:var(--purple)}
  .kbdtools{display:flex;gap:8px;margin-top:10px;flex-wrap:wrap;align-items:center}
  .kbdtools input[type=text]{flex:1;min-width:120px;width:auto}
  .toolbar{display:flex;flex-wrap:wrap;gap:8px;align-items:center;margin-top:12px;padding-top:12px;border-top:1px solid var(--line)}
  .toolbar .stat{font:12px var(--mono);color:var(--dim);margin-left:auto}
  .toolbar .stat b{color:var(--txt)}
  #log{height:190px;overflow:auto;background:#0c0f14;border:1px solid var(--line);border-radius:9px;padding:9px 11px;font:11.5px/1.65 var(--mono)}
  #log div{white-space:pre-wrap;word-break:break-all}
  .l-out{color:#9fd8d3}.l-in{color:var(--green)}.l-err{color:var(--red)}.l-mock{color:var(--amber)}.l-sys{color:var(--purple)}
  .full{grid-column:1/-1}
  details{background:var(--panel);border:1px solid var(--line);border-radius:12px;padding:12px 16px;margin:0 20px 20px;max-width:1500px}
  summary{cursor:pointer;font-size:13px;font-weight:600}
  details table{border-collapse:collapse;width:100%;margin-top:10px;font-size:12px}
  details th,details td{border:1px solid var(--line);padding:6px 9px;text-align:left}
  details th{color:var(--cyan);font-weight:600}
  details code{font-family:var(--mono);color:var(--purple)}
  .flow{font:12px var(--mono);color:var(--dim);line-height:1.9;margin-top:8px}
  @media(max-width:900px){main{grid-template-columns:1fr}.full{grid-column:auto}}
</style>
</head>
<body>

<header>
  <h1>鼠标模拟 · Web 控制台 <small>ESP32-S3 · BLE HID · 原型 v0.1</small></h1>
  <span class="badge mock" id="modeBadge">MOCK 模式</span>
  <span class="badge"><span class="dot" id="connDot"></span><span id="connText">未连接</span></span>
  <div class="spacer"></div>
  <input type="text" id="ip" placeholder="板子 IP" value="192.168.1.50">
  <input type="text" id="token" placeholder="X-Token">
  <select id="proto" title="传输协议">
    <option value="rpc">JSON-RPC /rpc （推荐）</option>
    <option value="rest">REST (HTTP)</option>
    <option value="ws">WebSocket /ws</option>
  </select>
  <button id="modeBtn" class="primary">切到在线</button>
  <button id="testBtn">测试连接</button>
</header>

<div class="notice" id="notice">当前是 <b>MOCK 模式</b>：不接板子也能完整操作，所有动作按 JSON-RPC 2.0 生成请求并显示在下方日志里 —— 这就是可视化测试空间。填好板子 IP / Token 后点「切到在线」即可把同样的操作打到真板子（默认走 <code>POST /rpc</code>）。</div>

<main>
  <section class="card">
    <h2>虚拟触摸板 <span>按住拖动 = 相对位移；支持指针锁定做无限移动</span></h2>
    <p class="hint">拖动产生 dx/dy → <code>POST /rpc</code>（mouse.move）或 WS 二进制帧 → 板子转 BLE HID → 目标电脑光标移动</p>
    <div id="pad">
      <div class="cross"></div>
      <div id="cursor"></div>
    </div>
    <div class="padbar">
      <button class="sm" id="btnL">左键</button>
      <button class="sm" id="btnM">中键</button>
      <button class="sm" id="btnR">右键</button>
      <button class="sm" id="lockBtn">锁定指针</button>
      <label>灵敏度 <input type="range" id="sens" min="0.2" max="3" step="0.1" value="1"><span id="sensVal">1.0×</span></label>
      <span class="coord" id="coord">dx 0 · dy 0</span>
    </div>
    <div class="toolbar">
      <button class="sm" id="recBtn">● 录制宏</button>
      <button class="sm" id="playBtn">▶ 回放</button>
      <button class="sm" id="clearBtn">清空日志</button>
      <span class="stat">帧 <b id="frames">0</b> · 错误 <b id="errors">0</b> · RTT <b id="rtt">—</b></span>
    </div>
  </section>

  <section class="card">
    <h2>虚拟键盘 <span>点击 = press + release；修饰键可锁定组合</span></h2>
    <p class="hint">USB HID scancode → <code>POST /rpc</code>（keyboard.press / type）→ BLE HID Keyboard → 目标电脑输入字符</p>
    <div class="kbd" id="kbd"></div>
    <div class="kbdtools">
      <input type="text" id="typeText" placeholder="输入文本，一键 type 到目标电脑">
      <button class="sm" id="typeBtn">发送文本</button>
      <button class="sm" id="enterBtn">Enter</button>
    </div>
    <div class="toolbar">
      <span class="hint" style="margin:0">也可以直接用物理键盘输入（焦点不在输入框时自动转发）</span>
    </div>
  </section>

  <section class="card full">
    <h2>事件日志 <span>发出的帧 / 板子回包 / 错误</span></h2>
    <div id="log"></div>
  </section>
</main>

<details>
  <summary>接口规范小抄（JSON-RPC 见《三阶段落地路线》§3.2，WS 帧见《网络蓝牙键鼠方案》§9.4）</summary>
  <table>
    <tr><th>方法</th><th>路径</th><th>载荷</th></tr>
    <tr><td>POST</td><td><code>/rpc</code></td><td><code>{"jsonrpc":"2.0","method":"mouse.move","params":{"dx":10,"dy":-5},"id":1}</code>（见 [[三阶段落地路线]] §3.2）</td></tr>
    <tr><td>GET</td><td><code>/</code></td><td>返回本控制台（板子同源托管，避免 CORS / mixed-content）</td></tr>
    <tr><td>GET</td><td><code>/api/status</code></td><td><code>{wifi,ip,rssi,ble_connected,uptime,fw,protocol}</code></td></tr>
    <tr><td>POST</td><td><code>/api/mouse</code></td><td><code>{"dx":12,"dy":-4,"wheel":0,"buttons":0}</code></td></tr>
    <tr><td>POST</td><td><code>/api/keyboard</code></td><td><code>{"action":"press|release|type","key":0x04,"mods":0,"text":"hi"}</code></td></tr>
    <tr><td>POST</td><td><code>/api/macro</code></td><td><code>{"steps":[...]}</code></td></tr>
    <tr><td>WS</td><td><code>/ws</code></td><td>8 字节二进制帧：type(1) flags(1) dx(2) dy(2) wheel(1) key(1)；板子回 ack 供算 RTT</td></tr>
  </table>
  <p class="flow">
    控制端浏览器 --Wi-Fi(REST/WebSocket)--> ESP32-S3 板子 --BLE HID(Keyboard+Mouse)--> 目标电脑（Windows / macOS / Linux）<br>
    认证：请求头 <code>X-Token</code>；板子响应带 <code>Access-Control-Allow-Origin: *</code> 便于本地原型调试；绝不映射公网。<br>
    目标电脑优先 Windows：设置 → 蓝牙和其他设备 → 添加设备 → 蓝牙，配对键盘与鼠标两个 HID 设备。
  </p>
</details>

<script>
const $ = s => document.querySelector(s);
const S = {
  mode:'mock', ip:'192.168.1.50', token:'', proto:'rpc', ws:null, connected:false,
  frames:0, errors:0, sens:1, mods:new Set(), locked:false,
  dragging:false, last:null, pending:{dx:0,dy:0}, lastSend:0,
  recording:false, macro:[], seq:0, rpcId:0, lastButton:null
};

/* ---------- 日志 ---------- */
function log(tag, text, cls){
  const box = $('#log');
  const d = document.createElement('div');
  d.className = cls || 'l-out';
  const t = new Date().toLocaleTimeString('zh-CN',{hour12:false});
  d.textContent = `[${t}] ${tag.padEnd(6)} ${text}`;
  box.appendChild(d);
  while(box.children.length > 250) box.removeChild(box.firstChild);
  box.scrollTop = box.scrollHeight;
}
function bump(){ $('#frames').textContent = S.frames; $('#errors').textContent = S.errors; }

/* ---------- 发送层 ---------- */
function modsMask(){
  let m=0;
  if(S.mods.has('Ctrl')) m|=1; if(S.mods.has('Shift')) m|=2;
  if(S.mods.has('Alt')) m|=4; if(S.mods.has('Meta')) m|=8;
  return m;
}
function packFrame(p){
  const b = new Uint8Array(8); const v = new DataView(b.buffer);
  b[0] = p.type === 'keyboard' ? 0x02 : 0x01;
  b[1] = p.type === 'keyboard' ? (p.mods|0) : (p.buttons|0);
  v.setInt16(2, Math.max(-32768,Math.min(32767,p.dx|0)), true);
  v.setInt16(4, Math.max(-32768,Math.min(32767,p.dy|0)), true);
  v.setInt8(6, Math.max(-127,Math.min(127,p.wheel|0)));
  v.setInt8(7, p.key|0);
  return b;
}
function rpcCall(path, p){
  let method = '', params = {};
  if(path.includes('mouse')){
    if(p.wheel){ method='mouse.wheel'; params={delta:p.wheel}; }
    else if(p.dx || p.dy){ method='mouse.move'; params={dx:p.dx||0, dy:p.dy||0}; }
    else if(p.buttons){
      const b = p.buttons===1 ? 'left' : p.buttons===2 ? 'right' : p.buttons===4 ? 'middle' : 'left';
      S.lastButton = b; method='mouse.down'; params={button:b};
    } else if(S.lastButton){
      method='mouse.up'; params={button:S.lastButton}; S.lastButton=null;
    } else {
      method='mouse.move'; params={dx:0, dy:0};
    }
  } else {
    const a = p.action;
    if(a === 'type'){ method='keyboard.type'; params={text:p.text||''}; }
    else if(a === 'release'){ method='keyboard.release'; params={key:p.key||0, mods:p.mods||0}; }
    else { method='keyboard.press'; params={key:p.key||0, mods:p.mods||0}; }
  }
  return {jsonrpc:'2.0', method:method, params:params, id:++S.rpcId};
}
function emit(path, payload){
  S.frames++; bump();
  if(S.recording) S.macro.push({path, payload});
  const pretty = JSON.stringify(payload);
  if(S.mode === 'mock'){
    let tag = path + '  ' + pretty + (S.proto==='ws' ? '  [bin 8B]' : '');
    if(S.proto === 'rpc'){ const c = rpcCall(path, payload); tag = 'RPC ' + c.method + ' ' + JSON.stringify(c.params); }
    log('MOCK', tag, 'l-mock');
    return;
  }
  if(S.proto === 'ws' && S.ws && S.ws.readyState === 1){
    const frame = packFrame({
      type: path.includes('keyboard') ? 'keyboard':'mouse',
      buttons: payload.buttons||0, mods: payload.mods||0,
      dx: payload.dx||0, dy: payload.dy||0, wheel: payload.wheel||0, key: payload.key||0
    });
    S.ws.send(frame.buffer);
    log('WS→', [...frame].map(x=>x.toString(16).padStart(2,'0')).join(' '), 'l-out');
    return;
  }
  if(S.proto === 'rpc'){
    const body = rpcCall(path, payload);
    fetch(`http://${S.ip}/rpc`, {
      method:'POST',
      headers:{'Content-Type':'application/json','X-Token':S.token},
      body:JSON.stringify(body)
    }).then(r=>{
      if(!r.ok) throw new Error('HTTP '+r.status);
      return r.json();
    }).then(j=>{
      if(j.error) throw new Error(j.error.message);
      log('RPC→', body.method+' '+JSON.stringify(body.params), 'l-out');
      log('RPC←', 'ok id='+j.id, 'l-in');
    }).catch(e=>{ S.errors++; bump(); log('ERR', e.message, 'l-err'); });
    return;
  }
  fetch(`http://${S.ip}${path}`, {
    method:'POST',
    headers:{'Content-Type':'application/json','X-Token':S.token},
    body:pretty
  }).then(r=>{
    if(!r.ok) throw new Error('HTTP '+r.status);
    log('HTTP→', path+'  '+pretty, 'l-out');
  }).catch(e=>{ S.errors++; bump(); log('ERR', e.message, 'l-err'); });
}
function mouse(dx,dy,buttons=0,wheel=0){
  emit('/api/mouse', {dx:Math.round(dx), dy:Math.round(dy), wheel, buttons, mods:modsMask()});
}
function keyboard(action, key=0, text=''){
  const p = {action, mods:modsMask()};
  if(key) p.key = key;
  if(text) p.text = text;
  emit('/api/keyboard', p);
}

/* ---------- 虚拟触摸板 ---------- */
const pad = $('#pad'), cur = $('#cursor');
function showDelta(dx,dy){
  $('#coord').textContent = `dx ${Math.round(dx)} · dy ${Math.round(dy)}`;
}
function flush(force){
  const now = performance.now();
  if(!force && now - S.lastSend < 16) return;
  if(S.pending.dx || S.pending.dy){
    mouse(S.pending.dx, S.pending.dy, S.dragging?1:0);
    showDelta(S.pending.dx, S.pending.dy);
    S.pending = {dx:0,dy:0};
  }
  S.lastSend = now;
}
pad.addEventListener('pointermove', e=>{
  if(S.locked) return;
  const r = pad.getBoundingClientRect();
  cur.style.left = (e.clientX-r.left)+'px'; cur.style.top = (e.clientY-r.top)+'px';
  if(!S.dragging || !S.last) return;
  S.pending.dx += (e.clientX - S.last.x) * S.sens;
  S.pending.dy += (e.clientY - S.last.y) * S.sens;
  S.last = {x:e.clientX,y:e.clientY};
  flush(false);
});
pad.addEventListener('pointerdown', e=>{
  pad.setPointerCapture(e.pointerId);
  S.dragging = true; S.last = {x:e.clientX,y:e.clientY};
  const btn = e.button === 2 ? 2 : e.button === 1 ? 4 : 1;
  mouse(0,0,btn);
  log('DOWN', 'button='+btn, 'l-sys');
});
pad.addEventListener('pointerup', e=>{ S.dragging=false; S.last=null; flush(true); mouse(0,0,0); });
pad.addEventListener('contextmenu', e=>e.preventDefault());
pad.addEventListener('wheel', e=>{ e.preventDefault(); mouse(0,0,0, e.deltaY>0?-1:1); }, {passive:false});
document.addEventListener('mousemove', e=>{
  if(!S.locked) return;
  S.pending.dx += e.movementX * S.sens;
  S.pending.dy += e.movementY * S.sens;
  flush(false);
});
$('#lockBtn').addEventListener('click', ()=>{
  if(S.locked){ document.exitPointerLock(); return; }
  pad.requestPointerLock && pad.requestPointerLock();
});
document.addEventListener('pointerlockchange', ()=>{
  S.locked = document.pointerLockElement === pad;
  pad.classList.toggle('locked', S.locked);
  $('#lockBtn').textContent = S.locked ? '解除锁定' : '锁定指针';
  $('#lockBtn').classList.toggle('active', S.locked);
  log('SYS', S.locked ? '指针已锁定，移动即发送相对位移' : '指针锁定已解除', 'l-sys');
});
$('#sens').addEventListener('input', e=>{ S.sens = +e.target.value; $('#sensVal').textContent = S.sens.toFixed(1)+'×'; });
['L','M','R'].forEach((n,i)=>{
  $('#btn'+n).addEventListener('click', ()=>{
    const b = [1,4,2][i];
    mouse(0,0,b); setTimeout(()=>mouse(0,0,0), 70);
    log(n, 'click button='+b, 'l-sys');
  });
});

/* ---------- 虚拟键盘 ---------- */
const K = {
  '1':0x1E,'2':0x1F,'3':0x20,'4':0x21,'5':0x22,'6':0x23,'7':0x24,'8':0x25,'9':0x26,'0':0x27,
  'q':0x14,'w':0x1A,'e':0x08,'r':0x15,'t':0x17,'y':0x1C,'u':0x18,'i':0x0C,'o':0x12,'p':0x13,
  'a':0x04,'s':0x16,'d':0x07,'f':0x09,'g':0x0A,'h':0x0B,'j':0x0D,'k':0x0E,'l':0x0F,
  'z':0x1D,'x':0x1B,'c':0x06,'v':0x19,'b':0x05,'n':0x11,'m':0x10,
  '-':0x2D,'=':0x2E,'[':0x2F,']':0x30,'\\':0x31,';':0x33,"'":0x34,',':0x36,'.':0x37,'/':0x38,
  'Enter':0x28,'Esc':0x29,'Back':0x2A,'Tab':0x2B,' ':0x2C,
  '↑':0x52,'↓':0x51,'←':0x50,'→':0x4F
};
const rows = [
  ['1','2','3','4','5','6','7','8','9','0','-','=','Back'],
  ['q','w','e','r','t','y','u','i','o','p','[',']','\\'],
  ['a','s','d','f','g','h','j','k','l',';',"'",'Enter'],
  ['z','x','c','v','b','n','m',',','.','/','↑','↓'],
  ['Ctrl','Shift','Alt','Meta','←','Space','→','Tab','Esc']
];
const kbd = $('#kbd');
rows.forEach(row=>{
  const r = document.createElement('div'); r.className='krow';
  row.forEach(k=>{
    const b = document.createElement('button'); b.className='key'; b.textContent = k === ' ' ? 'Space' : k;
    if(['Ctrl','Shift','Alt','Meta'].includes(k)) b.classList.add('mod');
    if(k==='Space'||k===' ') b.classList.add('space');
    if(['Enter','Back','Tab','Esc','Shift'].includes(k)) b.classList.add('wide');
    b.addEventListener('click', ()=>{
      if(['Ctrl','Shift','Alt','Meta'].includes(k)){
        S.mods.has(k) ? S.mods.delete(k) : S.mods.add(k);
        b.classList.toggle('active', S.mods.has(k));
        log('MOD', k+' '+(S.mods.has(k)?'ON':'OFF')+'  mask='+modsMask(), 'l-sys');
        return;
      }
      const code = K[k === 'Space' ? ' ' : k] || 0;
      keyboard('press', code);
      setTimeout(()=>keyboard('release', code), 60);
      b.classList.add('down'); setTimeout(()=>b.classList.remove('down'), 90);
    });
    r.appendChild(b);
  });
  kbd.appendChild(r);
});
$('#typeBtn').addEventListener('click', ()=>{
  const t = $('#typeText').value; if(!t) return;
  keyboard('type', 0, t);
  $('#typeText').value = '';
});
$('#typeText').addEventListener('keydown', e=>{ if(e.key==='Enter') $('#typeBtn').click(); });
$('#enterBtn').addEventListener('click', ()=>{ keyboard('press',0x28); setTimeout(()=>keyboard('release',0x28),60); });
const PHYS = {Enter:'Enter',Escape:'Esc',Backspace:'Back',Tab:'Tab',' ':' ',ArrowUp:'↑',ArrowDown:'↓',ArrowLeft:'←',ArrowRight:'→'};
document.addEventListener('keydown', e=>{
  if(/INPUT|TEXTAREA|SELECT/.test(document.activeElement.tagName)) return;
  if(e.repeat) return;
  if(e.key==='Control'||e.key==='Shift'||e.key==='Alt'||e.key==='Meta') return;
  const k = PHYS[e.key] || e.key.toLowerCase();
  if(K[k] === undefined) return;
  e.preventDefault();
  keyboard('press', K[k]);
});
document.addEventListener('keyup', e=>{
  if(/INPUT|TEXTAREA|SELECT/.test(document.activeElement.tagName)) return;
  const k = PHYS[e.key] || e.key.toLowerCase();
  if(K[k] === undefined) return;
  keyboard('release', K[k]);
});

/* ---------- 宏录制 ---------- */
$('#recBtn').addEventListener('click', ()=>{
  S.recording = !S.recording;
  if(S.recording) S.macro = [];
  $('#recBtn').classList.toggle('active', S.recording);
  $('#recBtn').textContent = S.recording ? '■ 停止录制' : '● 录制宏';
  log('SYS', S.recording ? '开始录制（'+S.macro.length+' 帧清空）' : '录制结束，共 '+S.macro.length+' 帧', 'l-sys');
});
$('#playBtn').addEventListener('click', ()=>{
  if(!S.macro.length){ log('SYS','没有可回放的宏','l-err'); return; }
  log('SYS','回放 '+S.macro.length+' 帧','l-sys');
  S.macro.forEach((m,i)=>setTimeout(()=>emit(m.path,m.payload), i*40));
});
$('#clearBtn').addEventListener('click', ()=>{ $('#log').innerHTML=''; log('SYS','日志已清空','l-sys'); });

/* ---------- 连接 ---------- */
function setUI(){
  const live = S.mode === 'live';
  $('#modeBadge').textContent = live ? '在线模式' : 'MOCK 模式';
  $('#modeBadge').className = 'badge ' + (live ? 'live':'mock');
  $('#modeBtn').textContent = live ? '切回 MOCK' : '切到在线';
  $('#notice').classList.toggle('hide', live);
  $('#connDot').className = 'dot' + (S.connected ? ' on' : (live ? ' err':''));
  $('#connText').textContent = live ? (S.connected ? '已连接板子' : '未连接板子') : 'MOCK（无需连接）';
}
function disconnect(){ if(S.ws){ try{S.ws.close()}catch(e){} S.ws=null; } S.connected=false; setUI(); }
function connect(){
  S.ip = $('#ip').value.trim() || '192.168.1.50';
  S.token = $('#token').value.trim();
  S.proto = $('#proto').value;
  disconnect();
  const base = `http://${S.ip}`;
  fetch(base+'/api/status', {headers:{'X-Token':S.token}})
    .then(r=>{ if(!r.ok) throw new Error('HTTP '+r.status); return r.json(); })
    .then(j=>{
      S.connected = true; setUI();
      log('HTTP←', '/api/status  '+JSON.stringify(j), 'l-in');
      if(S.proto === 'ws') openWS();
    })
    .catch(e=>{ S.errors++; bump(); log('ERR','连接失败：'+e.message+'（检查 IP / 同源 CORS / 板子是否在线）','l-err'); setUI(); });
}
function openWS(){
  const url = `ws://${S.ip}/ws` + (S.token ? '?token='+encodeURIComponent(S.token) : '');
  try{
    S.ws = new WebSocket(url);
    S.ws.onopen = ()=>log('WS','已连接 '+url,'l-in');
    S.ws.onmessage = ev=>{ log('WS←', ev.data, 'l-in'); try{ const j=JSON.parse(ev.data); if(j.ts) $('#rtt').textContent = Math.max(0,Date.now()-j.ts)+' ms'; }catch(e){} };
    S.ws.onerror = ()=>{ S.errors++; bump(); log('ERR','WebSocket 错误','l-err'); };
    S.ws.onclose = ()=>log('WS','连接关闭','l-sys');
  }catch(e){ S.errors++; bump(); log('ERR', e.message, 'l-err'); }
}
$('#modeBtn').addEventListener('click', ()=>{
  if(S.mode === 'mock'){ S.mode='live'; connect(); }
  else { S.mode='mock'; disconnect(); log('SYS','已切回 MOCK 模式','l-sys'); }
});
$('#testBtn').addEventListener('click', ()=>{ if(S.mode==='live') connect(); else log('SYS','MOCK 模式下无需测试连接；先点「切到在线」','l-sys'); });
$('#proto').addEventListener('change', e=>{ S.proto=e.target.value; if(S.mode==='live') connect(); });
$('#ip').addEventListener('change', e=>S.ip=e.target.value.trim());
$('#token').addEventListener('change', e=>S.token=e.target.value.trim());

setUI();
log('SYS','控制台就绪 · MOCK 模式 · 目标输出 BLE HID（Keyboard + Mouse）','l-sys');
log('SYS','试一下：在触摸板按住拖动、点虚拟键盘、或输入文本后点发送','l-sys');
</script>
</body>
</html>

)HID_CONSOLE_HTML";
