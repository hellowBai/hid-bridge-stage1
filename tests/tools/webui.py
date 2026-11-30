#!/usr/bin/env python3
"""Local web console for the HID bridge.

Why a local server instead of a plain .html file: the page has to talk to
http://<board>/ on port 80. A page opened from file:// cannot read those
responses (cross-origin), and even from http:// the board's WebServer sends no
CORS headers. Serving the page from 127.0.0.1 and reversing /api/* to the board
makes every call same-origin, so the status panel can actually read JSON and the
browser never blocks a keystroke.

Usage:
    python3 测试/tools/webui.py                 # -> http://127.0.0.1:8787
    python3 测试/tools/webui.py --board 192.168.10.106 --port 9000
    python3 测试/tools/webui.py --open           # also open the browser

The board address can also come from HID_HOST. Nothing leaves the LAN: the
server only forwards to the board and never touches the internet.
"""
import argparse
import os
import sys
import threading
import time
import urllib.error
import urllib.request
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

BOARD = os.environ.get("HID_HOST", "192.168.10.106")

PAGE = r"""<!doctype html>
<html lang="zh">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>HID 桥控制台</title>
<style>
  :root{
    --bg:#0b0d10; --panel:#141821; --panel2:#1a2029; --line:#252d3a;
    --fg:#e8edf5; --dim:#8b97ab; --accent:#4ade80; --blue:#38bdf8;
    --warn:#fbbf24; --err:#f87171;
  }
  *{box-sizing:border-box}
  html,body{height:100%}
  body{
    margin:0; background:radial-gradient(1200px 600px at 20% -10%,#16202c 0%,var(--bg) 60%);
    color:var(--fg); font:14px/1.5 -apple-system,BlinkMacSystemFont,"Segoe UI","PingFang SC",sans-serif;
  }
  header{
    display:flex; align-items:center; gap:16px; flex-wrap:wrap;
    padding:14px 22px; border-bottom:1px solid var(--line);
    background:rgba(11,13,16,.7); backdrop-filter:blur(8px); position:sticky; top:0; z-index:5;
  }
  h1{font-size:15px; margin:0; font-weight:600; letter-spacing:.02em}
  h1 span{color:var(--dim); font-weight:400; margin-left:8px; font-size:12px}
  .pill{
    display:inline-flex; align-items:center; gap:6px; padding:4px 10px; border-radius:999px;
    background:var(--panel2); border:1px solid var(--line); font-size:12px; color:var(--dim);
  }
  .dot{width:7px;height:7px;border-radius:50%;background:var(--dim)}
  .dot.on{background:var(--accent); box-shadow:0 0 8px var(--accent)}
  .dot.off{background:var(--err)}
  main{display:grid; grid-template-columns:1.15fr .85fr; gap:16px; padding:18px 22px; max-width:1180px}
  @media(max-width:880px){ main{grid-template-columns:1fr} }
  .card{
    background:linear-gradient(180deg,var(--panel) 0%,#11151d 100%);
    border:1px solid var(--line); border-radius:12px; padding:16px;
  }
  .card h2{margin:0 0 12px; font-size:13px; font-weight:600; color:var(--dim);
           letter-spacing:.08em; text-transform:uppercase}
  textarea{
    width:100%; resize:vertical; min-height:64px; padding:10px 12px; border-radius:9px;
    background:#0c1016; color:var(--fg); border:1px solid var(--line); font:inherit; outline:none;
  }
  textarea:focus{border-color:#2f6f52}
  .row{display:flex; gap:8px; align-items:center; margin-top:10px; flex-wrap:wrap}
  button{
    background:var(--panel2); color:var(--fg); border:1px solid var(--line);
    padding:8px 14px; border-radius:9px; font:inherit; cursor:pointer; transition:.12s;
  }
  button:hover{border-color:#3a4757; background:#212836}
  button:active{transform:translateY(1px)}
  button.primary{background:#17361f; border-color:#2c6b3f; color:#b8f5c8}
  button.primary:hover{background:#1c4327}
  button.warn{background:#3a2418; border-color:#6b442c; color:#ffd9be}
  .hint{color:var(--dim); font-size:12px}
  .kv{display:flex; justify-content:space-between; gap:12px; padding:5px 0;
      border-bottom:1px solid #1b2129; font-size:13px}
  .kv:last-of-type{border-bottom:none}
  .kv span{color:var(--dim)}
  .kv b{font-weight:500; font-family:ui-monospace,SFMono-Regular,Menlo,monospace}
  .kv b.ok{color:var(--accent)}
  .kv b.no{color:var(--err)}
  .kv b.mid{color:var(--warn)}
  .grid{display:grid; grid-template-columns:repeat(4,1fr); gap:8px}
  .grid button{padding:9px 4px; font-family:ui-monospace,SFMono-Regular,Menlo,monospace; font-size:12px}
  #pad{
    height:220px; border-radius:12px; border:1px dashed #2b3444; background:
      radial-gradient(circle at 50% 50%,#1a2230 0%,#111620 70%);
    display:flex; align-items:center; justify-content:center; color:var(--dim);
    cursor:grab; user-select:none; touch-action:none; font-size:12px; text-align:center;
  }
  #pad.active{cursor:grabbing; border-color:#2f6f52}
  .mb{display:grid; grid-template-columns:repeat(3,1fr); gap:8px; margin-top:10px}
  .mb button{padding:12px 4px}
  .scroll{display:flex; gap:8px; margin-top:10px}
  .scroll button{flex:1}
  #log{
    grid-column:1/-1; margin:0; padding:12px 14px; height:150px; overflow:auto;
    background:#0a0d12; border:1px solid var(--line); border-radius:12px;
    font:12px/1.6 ui-monospace,SFMono-Regular,Menlo,monospace; color:#9aa7b8; white-space:pre-wrap;
  }
  #log b{color:var(--accent); font-weight:600}
  #log i{color:var(--err); font-style:normal}
</style>
</head>
<body>
<header>
  <h1>HID 桥 · 控制台 <span id="fwhint"></span></h1>
  <div class="pill"><span class="dot" id="dot"></span><span id="link">连接中…</span></div>
  <div class="pill">IP <span id="ip">—</span></div>
  <div class="pill">RSSI <span id="rssi">—</span></div>
  <div class="pill">salt <span id="salt">—</span></div>
  <div class="pill">在线 <span id="up">—</span></div>
</header>

<main>
  <section class="card">
    <h2>文本输入</h2>
    <textarea id="text" placeholder="要打到被控机的文字，Ctrl+Enter 发送（纯 ASCII；中文需被控机开输入法）"></textarea>
    <div class="row">
      <button class="primary" id="send">发送到被控机</button>
      <button id="sendenter">发送并回车</button>
      <span class="hint">走 /type?t=</span>
    </div>
  </section>

  <section class="card">
    <h2>蓝牙可见性</h2>
    <div class="kv"><span>设备名</span><b>HID-Bridge-Test</b></div>
    <div class="kv"><span>地址</span><b id="baddr">—</b></div>
    <div class="kv"><span>广播</span><b id="badv">—</b></div>
    <div class="kv"><span>主机连接</span><b id="bconn">—</b></div>
    <div class="kv"><span>加密握手</span><b id="benc">—</b></div>
    <div class="row">
      <button id="advon">允许被搜索</button>
      <button id="advoff" class="warn">隐藏（停广播）</button>
    </div>
    <div class="row">
      <button id="closehost" class="warn">断开当前主机</button>
    </div>
    <div class="row">
      <button id="ident" class="warn">换新身份（salt+1 重启）</button>
    </div>
    <div class="hint" style="margin-top:8px">
      BLE 外设同时只服务一台主机，<b>被连着的时候不广播</b>，其他电脑/手机就搜不到——
      要换主机先点「断开当前主机」。
    </div>
    <div class="hint" style="margin-top:6px">
      换身份会把 BLE 地址改成新的，主机需要重新配对；重启期间页面会断一下，属正常。
    </div>
  </section>

  <section class="card">
    <h2>快捷键 <span class="hint" style="text-transform:none;letter-spacing:0">— 也可以直接在页面空白处敲真键盘（修饰键会自动带上）</span></h2>
    <div class="grid" id="keys"></div>
  </section>

  <section class="card">
    <h2>鼠标</h2>
    <div id="pad">在此按住拖动 → 移动被控机鼠标</div>
    <div class="mb">
      <button data-btn="left">左键</button>
      <button data-btn="middle">中键</button>
      <button data-btn="right">右键</button>
    </div>
    <div class="scroll">
      <button data-wheel="-1">滚轮 ↑</button>
      <button data-wheel="1">滚轮 ↓</button>
    </div>
    <div class="row"><span class="hint">按住按钮不放可以做拖拽，松开即抬起</span></div>
  </section>

  <pre id="log"></pre>
</main>

<script>
const CODES = {
  Enter:0x28, NumpadEnter:0x28, Escape:0x29, Backspace:0x2A, Tab:0x2B, Space:0x2C,
  Minus:0x2D, Equal:0x2E, BracketLeft:0x2F, BracketRight:0x30, Backslash:0x31,
  Semicolon:0x33, Quote:0x34, Backquote:0x35, Comma:0x36, Period:0x37, Slash:0x38,
  CapsLock:0x39, PrintScreen:0x46, ScrollLock:0x47, Pause:0x48,
  Insert:0x49, Home:0x4A, PageUp:0x4B, Delete:0x4C, End:0x4D, PageDown:0x4E,
  ArrowRight:0x4F, ArrowLeft:0x50, ArrowDown:0x51, ArrowUp:0x52,
  ContextMenu:0x65, NumpadAdd:0x57, NumpadSubtract:0x56, NumpadMultiply:0x55,
  NumpadDivide:0x54, NumpadDecimal:0x63,
};
for (let i = 1; i <= 12; i++) CODES['F' + i] = 0x39 + i;

const MODKEYS = {ControlLeft:1, ControlRight:16, ShiftLeft:2, ShiftRight:32,
                 AltLeft:4, AltRight:64, MetaLeft:8, MetaRight:128};
let modState = 0;

function usageOf(e) {
  const c = e.code;
  if (CODES[c] !== undefined) return CODES[c];
  let m = /^Key([A-Z])$/.exec(c);
  if (m) return 0x04 + (m[1].charCodeAt(0) - 65);
  m = /^Digit([0-9])$/.exec(c);
  if (m) return m[1] === '0' ? 0x27 : 0x1E + (parseInt(m[1], 10) - 1);
  m = /^Numpad([0-9])$/.exec(c);
  if (m) return 0x62 - (m[1] === '0' ? 0 : parseInt(m[1], 10));
  return 0;
}

const log = (msg, bad) => {
  const el = document.getElementById('log');
  const line = document.createElement('div');
  line.innerHTML = '<b>' + new Date().toLocaleTimeString('zh-CN', {hour12:false}) + '</b> ' +
                   (bad ? '<i>' + msg + '</i>' : msg);
  el.appendChild(line);
  el.scrollTop = el.scrollHeight;
};

// One request at a time, in order. Typing fast otherwise races: the board's
// WebServer handles connections one by one and the browser would happily fire
// six in parallel, arriving scrambled.
let chain = Promise.resolve();
function call(path) {
  chain = chain.then(() => fetch('/api' + path).then(async r => {
    const body = (await r.text()).trim();
    log(r.ok ? body : 'HTTP ' + r.status + ' · ' + body, !r.ok);
  }).catch(err => log('请求失败：' + err, true)));
  return chain;
}

const textEl = document.getElementById('text');
const sendText = (enter) => {
  const t = textEl.value;
  if (!t) return;
  call('/type?t=' + encodeURIComponent(t)).then(() => {
    if (enter) call('/key?code=0x28&mod=0');
  });
};

document.getElementById('send').onclick = () => sendText(false);
document.getElementById('sendenter').onclick = () => sendText(true);
textEl.addEventListener('keydown', e => {
  if (e.key === 'Enter' && (e.ctrlKey || e.metaKey)) { e.preventDefault(); sendText(true); }
});

// ---- on-screen keypad ----
const KEYBTNS = [
  ['Ctrl+C', 0x06, 1], ['Ctrl+V', 0x19, 1], ['Ctrl+X', 0x1B, 1], ['Ctrl+Z', 0x1D, 1],
  ['Ctrl+A', 0x04, 1], ['Ctrl+S', 0x16, 1], ['Ctrl+F', 0x09, 1], ['Ctrl+W', 0x1A, 1],
  ['Enter', 0x28, 0], ['Esc', 0x29, 0], ['Tab', 0x2B, 0], ['Backspace', 0x2A, 0],
  ['Win', 0x00, 8], ['Alt+Tab', 0x2B, 4], ['Ctrl+Shift+T', 0x17, 3], ['Shift+Enter', 0x28, 2],
  ['↑', 0x52, 0], ['↓', 0x51, 0], ['←', 0x50, 0], ['→', 0x4F, 0],
  ['Home', 0x4A, 0], ['End', 0x4D, 0], ['PgUp', 0x4B, 0], ['PgDn', 0x4E, 0],
  ['Del', 0x4C, 0], ['Ins', 0x49, 0], ['F5', 0x3E, 0], ['F11', 0x44, 0],
];
const keysEl = document.getElementById('keys');
KEYBTNS.forEach(([label, code, mod]) => {
  const b = document.createElement('button');
  b.textContent = label;
  b.onclick = () => call('/key?code=' + code + '&mod=' + mod);
  keysEl.appendChild(b);
});

// ---- mouse pad ----
const pad = document.getElementById('pad');
let drag = false, last = null, accX = 0, accY = 0, accW = 0;

pad.addEventListener('pointerdown', e => {
  drag = true; last = {x: e.clientX, y: e.clientY};
  pad.classList.add('active'); pad.setPointerCapture(e.pointerId);
});
pad.addEventListener('pointermove', e => {
  if (!drag) return;
  accX += e.clientX - last.x;
  accY += e.clientY - last.y;
  last = {x: e.clientX, y: e.clientY};
});
const endDrag = () => { drag = false; pad.classList.remove('active'); };
pad.addEventListener('pointerup', endDrag);
pad.addEventListener('pointercancel', endDrag);

// Flush on a timer instead of per pointermove: a 60 Hz drag would otherwise be
// 60 requests/s through a single-connection WebServer, which lags far behind.
setInterval(() => {
  const dx = Math.trunc(accX), dy = Math.trunc(accY);
  if (!dx && !dy && !accW) return;
  accX -= dx; accY -= dy; const w = accW; accW = 0;
  call('/move?dx=' + dx + '&dy=' + dy + '&wheel=' + w);
}, 40);

document.querySelectorAll('[data-btn]').forEach(b => {
  const btn = b.dataset.btn;
  b.addEventListener('pointerdown', e => { e.preventDefault(); call('/click?btn=' + btn + '&press=1'); });
  b.addEventListener('pointerup', e => { e.preventDefault(); call('/click?btn=' + btn + '&press=0'); });
  b.addEventListener('pointerleave', e => { /* 保持按下状态，松开在外面点一下也行 */ });
});
document.querySelectorAll('[data-wheel]').forEach(b => {
  b.onclick = () => call('/move?dx=0&dy=0&wheel=' + b.dataset.wheel);
});

// ---- real keyboard passthrough ----
document.addEventListener('keydown', e => {
  if (e.target.tagName === 'TEXTAREA' || e.target.tagName === 'INPUT') return;
  if (MODKEYS[e.code] !== undefined) { modState |= MODKEYS[e.code]; return; }
  const code = usageOf(e);
  if (!code) return;
  e.preventDefault();
  if (e.repeat) return;
  call('/key?code=' + code + '&mod=' + modState);
});
document.addEventListener('keyup', e => {
  if (MODKEYS[e.code] !== undefined) modState &= ~MODKEYS[e.code];
});
window.addEventListener('blur', () => { modState = 0; });

// ---- BLE visibility ----
const advOn  = document.getElementById('advon');
const advOff = document.getElementById('advoff');
const closeHost = document.getElementById('closehost');
advOn.onclick  = () => call('/adv?on=1').then(pollBle);
advOff.onclick = () => call('/adv?on=0').then(pollBle);
closeHost.onclick = () => call('/close').then(pollBle);
document.getElementById('ident').onclick = () => {
  if (!confirm('换新身份 = BLE 地址改变 + 重启，主机需要重新配对。继续？')) return;
  log('正在换身份并重启…');
  call('/ident?new=1');
  setTimeout(poll, 6000);
};

function markEl(id, text, cls) {
  const el = document.getElementById(id);
  el.textContent = text;
  el.className = cls || '';
}

async function pollBle() {
  try {
    const b = await (await fetch('/api/ble', {cache: 'no-store'})).json();
    markEl('baddr', b.addr);
    markEl('badv', b.adv === 1 ? '广播中' : (b.connected ? '连接中已停' : '已停止'),
           b.adv === 1 ? 'ok' : (b.connected ? 'mid' : 'no'));
    markEl('bconn', b.connected ? '已连接（' + b.conns + ' 条）' : '无',
           b.connected ? 'ok' : 'no');
    markEl('benc', b.enc_events + ' 次', b.enc_events > 0 ? 'ok' : 'mid');
  } catch (err) {
    markEl('badv', '板子不可达', 'no');
  }
}

// ---- status polling ----
const set = (id, v) => document.getElementById(id).textContent = v;
async function poll() {
  try {
    const r = await fetch('/api/state', {cache: 'no-store'});
    if (!r.ok) throw new Error('HTTP ' + r.status);
    const s = await r.json();
    const dot = document.getElementById('dot');
    dot.className = 'dot ' + (s.connected ? 'on' : 'off');
    set('link', s.connected ? '主机会话已建立' : '未连接主机');
    set('ip', s.ip); set('rssi', s.rssi + ' dBm'); set('salt', s.salt);
    set('up', Math.floor(s.up_ms / 60000) + ' 分');
    set('fwhint', s.fw + ' · ' + s.ble_addr);
  } catch (err) {
    document.getElementById('dot').className = 'dot off';
    set('link', '板子不可达');
  }
}
poll();
setInterval(poll, 1500);
pollBle();
setInterval(pollBle, 1500);
log('控制台就绪，等待操作');
</script>
</body>
</html>
"""


def board_get(path, timeout=12.0):
    """GET on the board, bypassing any system proxy (127.0.0.1/LAN only)."""
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open(f"http://{BOARD}{path}", timeout=timeout) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()
    except Exception as e:  # noqa: BLE001 - report upstream failure to the page
        return 502, f"board unreachable: {e}".encode()


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def _send(self, status, body, ctype="text/html; charset=utf-8"):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/" or self.path.startswith("/?"):
            self._send(200, PAGE.encode())
        elif self.path.startswith("/api/"):
            status, body = board_get(self.path[4:])
            self._send(status, body, "text/plain; charset=utf-8")
        elif self.path == "/favicon.ico":
            self._send(204, b"", "image/x-icon")
        else:
            self._send(404, b"not found", "text/plain; charset=utf-8")

    def log_message(self, fmt, *args):
        # Reversed calls are one per keystroke; logging them buries real errors.
        if "/api/state" in (args[0] if args else ""):
            return
        sys.stderr.write("[webui] " + (fmt % args) + "\n")


def daemonize():
    """Detach from the controlling session so the server survives the shell
    (and the agent turn) that started it. Two forks: the first leaves the
    process group, setsid() then detaches from the terminal, the second makes
    sure we can never reacquire one."""
    if os.fork() > 0:
        time.sleep(0.8)      # let the parent return after the child is set up
        sys.exit(0)
    os.setsid()
    if os.fork() > 0:
        sys.exit(0)
    log = os.open("/tmp/webui.log", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o644)
    os.dup2(log, 1)
    os.dup2(log, 2)
    devnull = os.open(os.devnull, os.O_RDONLY)
    os.dup2(devnull, 0)


def main():
    global BOARD
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--board", default=BOARD, help="board IP (default %(default)s)")
    ap.add_argument("--port", type=int, default=8787)
    ap.add_argument("--open", action="store_true", help="open the browser")
    ap.add_argument("--daemon", action="store_true",
                    help="detach and keep running after the shell exits (log: /tmp/webui.log)")
    a = ap.parse_args()

    BOARD = a.board

    if a.daemon:
        daemonize()

    srv = ThreadingHTTPServer(("127.0.0.1", a.port), Handler)
    url = f"http://127.0.0.1:{a.port}"
    print(f"webui on {url}  ->  board {BOARD}", flush=True)
    if a.open:
        threading.Timer(0.4, lambda: webbrowser.open(url)).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\nbye")


if __name__ == "__main__":
    main()
