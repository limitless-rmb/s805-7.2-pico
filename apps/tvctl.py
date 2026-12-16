#!/usr/bin/env python3
# tvctl.py -- .30 的遥控器 / 网页控制服务
#   - 监听 meson-ir 红外按键 ( /dev/input/event1 ) 控制换台
#   - 提供 http://<ip>:8899 手机网页遥控
# 频道来自 /root/iptv/good.m3u
import json, os, re, signal, struct, subprocess, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

PLAYLIST = "/root/iptv/good.m3u"
STATE = "/root/tv_state"     # 当前台号(1起) + 期望播放标记
MUTE = "/root/tv_mute"       # "1" = 静音（声卡层 softvol 音量置 0，视频照常）
VOL = "/root/tv_vol"         # 逻辑音量 1..99（ALSA softvol 控件 'HDMI'）
SCREEN = "/root/tv_screen"   # "1" = 亮屏, "0" = 息屏（gplay 读它做 CRTC 关闭/恢复）
POWER_HOLD = 6.0             # 电源键长按 >= 6 秒 = 关机
VOL_CTL = "HDMI"             # /etc/asound.conf 里 pcm.hdmiout 的 control name
AUDIO_DEV = "hdmiout"        # gplay --audio-dev：ALSA softvol PCM（声卡层音量）
LOG = "/root/gplay_live.log"
PORT = 8899

channels = []  # [{"name": name, "srcs": [(url, label), ...]}]
SRCFILE = "/root/tv_src.json"     # {台号: 源序号} 记住每个台选的是第几个源
srcsel = {}

def _load_srcsel():
    global srcsel
    try:
        with open(SRCFILE) as f: srcsel = json.load(f)
    except Exception:
        srcsel = {}

def load_channels():
    global channels
    out = []
    byname = {}
    name = None; label = ""
    with open(PLAYLIST, encoding="utf-8", errors="ignore") as f:
        for line in f:
            line = line.strip()
            if line.startswith("#EXTINF"):
                m = re.search(r",(.*)$", line)
                name = m.group(1).strip() if m else "?"
                m2 = re.search(r'group-title="([^"]*)"', line)
                label = m2.group(1) if m2 else ""
            elif line.startswith("http") and name:
                if name in byname:
                    ch = byname[name]
                    if all(u != line for u, _ in ch["srcs"]):
                        ch["srcs"].append((line, label))
                else:
                    ch = {"name": name, "srcs": [(line, label)]}
                    byname[name] = ch
                    out.append(ch)
                name = None
    channels = out
    return channels

def nsr(idx):
    try: return len(channels[idx - 1]["srcs"])
    except Exception: return 0

def srsel_get(idx):
    try: return max(0, int(srcsel.get(str(idx), 0))) % max(1, nsr(idx))
    except Exception: return 0

def srsel_set(idx, s):
    srcsel[str(idx)] = int(s)
    try:
        with open(SRCFILE, "w") as f: json.dump(srcsel, f)
    except Exception: pass

state = {"idx": 0, "src": 0, "playing": False, "started": 0.0}
proc = None
lock = threading.Lock()

def log(msg):
    try:
        with open("/root/tvctl.log", "a") as f:
            f.write(time.strftime("%H:%M:%S ") + msg + "\n")
    except Exception:
        pass

# ---------- 声卡层音量/静音（ALSA softvol 控件 'HDMI'，0..99，0=无声） ----------
def _amixer(*args):
    try:
        return subprocess.run(["amixer", "-c", "0"] + list(args),
                              capture_output=True, text=True, timeout=5)
    except Exception:
        return None

def amixer_set_vol(v):
    _amixer("-q", "sset", VOL_CTL, str(int(v)))

def amixer_get_vol():
    r = _amixer("sget", VOL_CTL)
    if r and r.returncode == 0:
        m = re.search(r"Front Left:\s*(\d+)", r.stdout)
        if m: return int(m.group(1))
    return None

def get_vol():
    try: return max(1, min(99, int(open(VOL).read().strip())))
    except Exception: return 60

def set_vol(v, by):
    v = max(1, min(99, int(v)))
    try: open(VOL, "w").write(str(v))
    except Exception: pass
    amixer_set_vol(v)
    log("vol %d (%s)" % (v, by))
    try: subprocess.run(["alsactl", "store"], capture_output=True, timeout=5)
    except Exception: pass
    return v

def stop_player():
    global proc
    if proc and proc.poll() is None:
        try: os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
        except Exception: pass
    subprocess.run(["pkill", "-9", "-f", "[g]play"], capture_output=True)
    proc = None
    state["playing"] = False
    try: open(STATE, "w").write("0 %d\n" % state["idx"])
    except Exception: pass

def play_idx(idx, by="api"):
    idx = int(idx)
    if idx < 1 or idx > len(channels):
        return False
    with lock:
        stop_player()
        time.sleep(0.8)
        try: subprocess.run(["systemctl", "stop", "kodi"], capture_output=True, timeout=8)
        except Exception: pass
        ch = channels[idx - 1]
        name = ch["name"]
        si = srsel_get(idx)
        url, label = ch["srcs"][si]
        state["src"] = si
        try: _bl = open(FB_BLANK).read().strip()
        except Exception: _bl = "0"
        if _bl != "0":                    # 只有确实被 blank 过才 unblank，否则会再次触发 fbdev damage 抢画面
            _fb_blank(0)
            time.sleep(0.8)
        lf = open(LOG, "w")
        p = subprocess.Popen(["./gplay", url, "--frames", "100000", "--audio-dev", AUDIO_DEV], cwd="/root",
                             stdin=subprocess.DEVNULL, stdout=lf, stderr=subprocess.STDOUT,
                             start_new_session=True)
        global proc
        proc = p
        state["playing"] = True
        state["started"] = time.time()
        state["idx"] = idx
        try:
            open(STATE, "w").write("1 %d\n" % idx)
            open("/root/tv_idx", "w").write(str(idx))
        except Exception: pass
        log("play #%d %s [源%d/%d %s] (%s) pid=%d" % (idx, name, si + 1, len(ch["srcs"]), label or "-", by, p.pid))
        return True

def cur_idx():
    # watch 进程也会更新 state；这里只读内存，定时从文件同步
    return state["idx"]

def step(delta, by="api"):
    n = state["idx"] or 1
    n = ((n - 1 + delta) % len(channels)) + 1
    return play_idx(n, by)

def step_src(delta, by="api"):
    """同一台切换源 (左右键): 1080p <-> 720p ..."""
    idx = state["idx"] or 1
    n = nsr(idx)
    if n <= 1:
        log("src: 本台只有 1 个源 (%s)" % by)
        return False
    s = (srsel_get(idx) + delta) % n
    srsel_set(idx, s)
    log("src %d/%d (%s)" % (s + 1, n, by))
    return play_idx(idx, "src")

def screen_get():
    try: return open(SCREEN).read().strip()
    except Exception: return "1"

def screen_set(v, by="ir"):
    v = "1" if str(v) in ("1", "on", "true", "True") else "0"
    try: open(SCREEN, "w").write(v)
    except Exception: pass
    log("screen %s (%s)" % ("on" if v == "1" else "off", by))
    return v

def screen_toggle(by="ir"):
    return screen_set("0" if screen_get() == "1" else "1", by)

FB_BLANK = "/sys/class/graphics/fb0/blank"
DPMS_FILE = "/sys/class/drm/card1-HDMI-A-1/dpms"

def _fb_blank(v):
    try: open(FB_BLANK, "w").write(str(v))
    except Exception as e: log("fb blank %s 失败: %r" % (v, e))

def _dpms():
    try: return open(DPMS_FILE).read().strip()
    except Exception: return "?"

def _wait_no_gplay(t=3.0):
    end = time.time() + t
    while time.time() < end:
        if subprocess.run(["pgrep", "-f", "[g]play"], capture_output=True).returncode != 0:
            return True
        time.sleep(0.1)
    return False

def screen_off(by="ir"):
    """息屏 = 让 gplay 关掉 CRTC + 停掉后台播放（杀 gplay）+ fbdev blank，并回读确认 DPMS=Off"""
    screen_set("0", by)
    time.sleep(0.6)            # 留时间给 gplay 处理 SCREEN=0 并关屏
    with lock: stop_player()
    _wait_no_gplay(3.0)        # 等 gplay 真正退出（lastclose -> fbdev 恢复会异步跑）
    time.sleep(0.5)
    for i in range(6):         # 回读确认：fbdev 恢复可能把 dpms 又顶成 On
        _fb_blank(4)           # 4 = FB_BLANK_POWERDOWN
        time.sleep(0.3)
        if _dpms() == "Off":
            break
    log("息屏: 已停止后台播放 (%s) dpms=%s" % (by, _dpms()))
    return True

def screen_on(by="ir"):
    """亮屏 = 恢复播放当前频道（gplay 启动时会把 CRTC 打回来）"""
    screen_set("1", by)
    _fb_blank(0)
    time.sleep(0.8)            # 等 fbdev unblank 落定，避免它盖掉 gplay 的首次 commit
    log("亮屏 (%s)" % by)
    return play_idx(state["idx"] or 1, by)

def do_screen(by="ir"):
    if screen_get() == "0":
        return screen_on(by)
    return screen_off(by)

def do_shutdown():
    log("power 长按 -> 关机 (systemctl poweroff)")
    try:
        cur = int(open("/root/tv_idx").read().strip())
        state["idx"] = cur
    except Exception:
        try: open("/root/tv_idx", "w").write(str(state["idx"] or 1))   # 记下当前频道，下次开机自动播
        except Exception: pass
    try: screen_set("0", "power")
    except Exception: pass
    _fb_blank(4)
    try: subprocess.Popen(["systemctl", "poweroff"])
    except Exception as e: log("poweroff 失败: %r" % (e,))

def do_mute(by="ir"):
    """静音开关（纯声卡层）：ALSA softvol 'HDMI' 音量 0 <-> 恢复 /root/tv_vol"""
    cur = amixer_get_vol()
    if cur is None:
        log("mute: amixer 读不到 %s" % VOL_CTL)
        return False
    if cur == 0:
        v = get_vol()
        set_vol(v, by)
        log("mute off (%s) -> vol %d" % (by, v))
    else:
        try: open(VOL, "w").write(str(cur))
        except Exception: pass
        amixer_set_vol(0)
        log("mute on (%s)" % by)
    try: open(MUTE, "w").write("0")     # 不再用 gplay 的 GStreamer mute
    except Exception: pass
    return True

def handle_action(a, by="ir"):
    """a: play:<n> / next / prev / stop / mute / volup / voldown / screen / list"""
    a = (a or "").strip()
    if a in ("srcnext", "srcdown", "src+", "source_next"):
        if screen_get() == "0": screen_set("1", by)
        return step_src(+1, by)
    if a in ("srcprev", "srcup", "src-", "source_prev"):
        if screen_get() == "0": screen_set("1", by)
        return step_src(-1, by)
    if a in ("screen", "lcd"):
        return do_screen(by)
    if a in ("mute", "mute_toggle"):
        return do_mute(by)
    if a in ("volup", "vol+"):
        set_vol(get_vol() + 5, by); return True
    if a in ("voldown", "vol-"):
        set_vol(get_vol() - 5, by); return True
    if a in ("next", "chup", "up", "right"):
        if screen_get() == "0": screen_set("1", by)
        return step(+1, by)
    if a in ("prev", "chdown", "down", "left"):
        if screen_get() == "0": screen_set("1", by)
        return step(-1, by)
    if a in ("stop", "off"):
        with lock: stop_player()
        log("stop (%s)" % by)
        return True
    if a in ("replay",):
        if screen_get() == "0": screen_set("1", by)
        return play_idx(state["idx"] or 1, by)
    if a.startswith("play:"):
        if screen_get() == "0": screen_set("1", by)
        try: return play_idx(int(a.split(":")[1]), by)
        except Exception: return False
    if a.startswith("digit:"):
        if screen_get() == "0": screen_set("1", by)
        try: return play_idx(int(a.split(":")[1]), by)
        except Exception: return False
    if a in ("reload",):
        load_channels(); return True
    return False

# ---------- 红外按键 ----------
def find_ir_event():
    for d in sorted(os.listdir("/sys/class/input")):
        if not d.startswith("input"): continue
        try:
            nm = open("/sys/class/input/%s/name" % d).read().strip()
        except Exception:
            continue
        if "meson-ir" in nm or "ir" == nm:
            # 找对应 eventN
            for e in os.listdir("/sys/class/input/%s" % d):
                if e.startswith("event"):
                    return "/dev/input/" + e
    return None

# 常见 Linux input 键码 -> 动作
KEYMAP = {
    # 方向键（scancode -> 键码 由 /etc/rc_keymaps/rc6_meson.toml 决定）
    103: "prev",   # KEY_UP
    108: "next",   # KEY_DOWN
    105: "srcprev", # KEY_LEFT  -> 同台换源
    106: "srcnext", # KEY_RIGHT -> 同台换源
    28:  "replay", # KEY_ENTER (确定) -> 重新拉当前台
    14:  "stop",   # KEY_BACKSPACE (返回)
    158: "stop",   # KEY_BACK
    113: "mute",   # KEY_MUTE (静音开关，只静音音频，不影响视频)
    402: "next", 403: "prev",   # KEY_CHANNELUP / CHANNELDOWN
    115: "volup", 114: "voldown",   # KEY_VOLUMEUP / VOLUMEDOWN（声卡层音量）
    163: "next", 165: "prev",   # KEY_NEXTSONG / PREVIOUSSONG
}
# 数字键 1-9,0
DIGITS = {2:1, 3:2, 4:3, 5:4, 6:5, 7:6, 8:7, 9:8, 10:9, 11:0}

KNOWN_SCAN = {0x2280,0x2281,0x2282,0x2288,0x228c,0x2295,0x2299,0x229c,
              0x22c1,0x22ca,0x22ce,0x22d2,0x22dd,0x22dc}
POWER_KEY = 116                      # KEY_POWER (遥控器 0x22dc)
_pwr = {"t0": 0.0, "fired": False}   # 电源键按下时刻 / 是否已触发关机

def ir_loop():
    dev = find_ir_event()
    if not dev:
        log("找不到 meson-ir 输入设备，红外禁用")
        return
    log("红外设备: " + dev)
    try:
        fd = os.open(dev, os.O_RDONLY)
        buf = b""
        # 32 位 ARM 上 input_event 是 16 字节（long=4），不是 24！
        EVFMT = "llHHi"
        EVSZ = struct.calcsize(EVFMT)
        log("evdev struct size = %d" % EVSZ)
        last_unk = [None, 0.0]
        while True:
            chunk = os.read(fd, EVSZ * 16)
            if not chunk:
                time.sleep(0.2)
                continue
            buf += chunk
            while len(buf) >= EVSZ:
                sec, usec, typ, code, val = struct.unpack(EVFMT, buf[:EVSZ])
                buf = buf[EVSZ:]
                if typ == 1:
                    if code == POWER_KEY:      # 电源键: 短按=息屏/亮屏, 长按 >= POWER_HOLD 秒=关机
                        nowf = time.time()
                        if val == 1:
                            _pwr["t0"] = nowf; _pwr["fired"] = False
                        elif val == 2:
                            if _pwr["t0"] and not _pwr["fired"] and nowf - _pwr["t0"] >= POWER_HOLD:
                                _pwr["fired"] = True
                                log("IR power 长按 %.1fs -> 关机" % (nowf - _pwr["t0"]))
                                threading.Thread(target=do_shutdown, daemon=True).start()
                        elif val == 0:
                            dt = (nowf - _pwr["t0"]) if _pwr["t0"] else 0.0
                            _pwr["t0"] = 0.0
                            if _pwr["fired"]:
                                log("IR power 释放 (已触发关机)")
                            elif dt >= POWER_HOLD:
                                _pwr["fired"] = True
                                log("IR power 长按 %.1fs -> 关机" % dt)
                                threading.Thread(target=do_shutdown, daemon=True).start()
                            else:
                                log("IR power 短按 %.2fs -> 息屏切换" % dt)
                                do_screen("ir")
                        continue
                    if val != 1:               # 其它键只看按下
                        continue
                    act = KEYMAP.get(code)
                    if act and act != "ignore":
                        log("IR key=%d -> %s" % (code, act))
                        handle_action(act, "ir")
                    elif code in DIGITS:
                        d = DIGITS[code]
                        if d:
                            log("IR key=%d -> digit %d" % (code, d))
                            handle_action("digit:%d" % d, "ir")
                    else:
                        log("IR key=%d (未映射)" % code)
                elif typ == 4 and code == 4:        # EV_MSC / MSC_SCAN
                    sc = val & 0xffffffff
                    now = time.time()
                    if sc not in KNOWN_SCAN and (sc != last_unk[0] or now - last_unk[1] > 1.0):
                        log("IR scan 0x%x (scancode 未在内核 keymap 里)" % sc)
                        last_unk[0] = sc
                        last_unk[1] = now
    except Exception as e:
        log("ir_loop 结束: %r" % e)

# ---------- 看门狗：期望播放却没进程就拉起来 ----------
def watch_loop():
    while True:
        time.sleep(5)
        try:
            want, idx = open(STATE).read().split()
            idx = int(idx); want = int(want)
        except Exception:
            continue
        if idx != state["idx"]:
            state["idx"] = idx
        alive = proc.poll() is None if proc else False
        if not alive:
            alive = subprocess.run(["pgrep", "-f", "[g]play"], capture_output=True).returncode == 0
        state["playing"] = alive
        if want == 1 and not alive:
            # 进程没了但期望播放 -> 15s 后重启（防抖）
            log("gplay 不在，重启 #%d" % idx)
            time.sleep(10)
            play_idx(idx, "watchdog")

# ---------- 网页 ----------
PAGE = """<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1">
<title>电视遥控</title>
<style>
body{background:#111;color:#eee;font-family:sans-serif;margin:0;padding:10px}
.bar{display:flex;gap:8px;margin-bottom:10px}
button{font-size:18px;padding:14px;border-radius:10px;border:0;background:#2a2a2a;color:#eee;flex:1}
button.on{background:#0a5;color:#fff}
button:active{background:#555}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:8px}
.st{font-size:14px;color:#aaa;margin:6px 0}
</style></head><body>
<div class="st" id="st">加载中…</div>
<div class="bar"><button onclick="api('prev')">◀ 上一台</button>
<button onclick="api('mute')">🔇 静音</button>
<button onclick="api('stop')">⏹ 停</button>
<button onclick="api('next')">下一台 ▶</button></div>
<div class="bar"><button onclick="api('srcprev')">◀ 换源</button>
<button onclick="api('srcnext')">换源 ▶</button></div>
<div class="bar"><button onclick="api('voldown')">🔉 音量 −</button>
<button onclick="api('volup')">🔊 音量 ＋</button>
<button onclick="api('screen')">📺 息屏/亮屏</button></div>
<div class="grid" id="g"></div>
<script>
let ch=[];
function api(a){fetch('/api/'+a).then(()=>setTimeout(refresh,300));}
function refresh(){
 fetch('/api/state').then(r=>r.json()).then(s=>{
  document.getElementById('st').textContent = (s.playing? '▶ 正在播: ':'⏹ 停止 / 上次: ') + (s.name||'-') + '  ('+s.idx+'/'+s.total+')  音量 '+(s.mute?'静音':s.vol);
  if(!ch.length && s.channels.length){ ch=s.channels; render(); }
  document.querySelectorAll('[data-i]').forEach(b=>b.className=(+b.dataset.i===s.idx?'on':''));
 });
}
function render(){
 document.getElementById('g').innerHTML = ch.map(c=>`<button data-i="${c.i}" onclick="api('play:${c.i}')">${c.i}. ${c.n}</button>`).join('');
}
setInterval(refresh, 2000); refresh();
</script></body></html>"""

class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def _send(self, code, body, ctype="text/html; charset=utf-8"):
        b = body.encode() if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        try: self.wfile.write(b)
        except Exception: pass

    def do_GET(self):
        u = urlparse(self.path)
        p = u.path
        if p == "/" or p == "/index.html":
            return self._send(200, PAGE)
        if p == "/api/state":
            load_channels()
            _ci = state["idx"] - 1
            _si = srsel_get(state["idx"]) if 0 <= _ci < len(channels) else 0
            st = {"idx": state["idx"], "playing": state["playing"],
                  "total": len(channels),
                  "name": channels[_ci]["name"] if 0 <= _ci < len(channels) else "",
                  "src": _si + 1, "nsrc": nsr(state["idx"]),
                  "srclabel": (channels[_ci]["srcs"][_si][1] if 0 <= _ci < len(channels) else ""),
                  "vol": get_vol(), "mute": (amixer_get_vol() or 0) == 0,
                  "screen": screen_get(),
                  "channels": [{"i": i+1, "n": c["name"], "ns": len(c["srcs"])} for i, c in enumerate(channels)]}
            return self._send(200, json.dumps(st), "application/json")
        if p.startswith("/api/"):
            a = p[5:]
            ok = handle_action(a, "web")
            return self._send(200, json.dumps({"ok": bool(ok)}), "application/json")
        return self._send(404, "not found")

def boot_play(idx):
    """开机自动播放关机前那个频道（等系统/DRM 就绪后拉起 gplay）"""
    time.sleep(2.0)
    log("开机自动播放上次频道 #%d" % idx)
    play_idx(idx, "boot")

def main():
    load_channels()
    _load_srcsel()
    try:
        want, idx = open(STATE).read().split()
        state["idx"] = int(idx); want = int(want)
    except Exception:
        state["idx"] = int(open("/root/tv_idx").read().strip()) if os.path.exists("/root/tv_idx") else 1
        want = 1
    # 开机总规则：恢复「关机前最后在播的频道」并自动播（/root/tv_idx 由 play_idx 写入）
    auto_idx = state["idx"]
    try:
        t = int(open("/root/tv_idx").read().strip())
        if 1 <= t <= len(channels): auto_idx = t
    except Exception:
        pass
    state["idx"] = auto_idx
    try: open(STATE, "w").write("1 %d\n" % auto_idx)   # 期望播放 = 1
    except Exception: pass
    try: open(SCREEN, "w").write("1")     # 每次开机都是亮屏
    except Exception: pass
    log("tvctl 启动 channels=%d idx=%d (开机自动恢复)" % (len(channels), auto_idx))
    # 开机音量：若声卡 softvol 是 0（上次静音残留），恢复 /root/tv_vol，避免"没声音"
    try:
        if amixer_get_vol() == 0:
            set_vol(get_vol(), "boot")
    except Exception:
        pass
    threading.Thread(target=ir_loop, daemon=True).start()
    threading.Thread(target=watch_loop, daemon=True).start()
    threading.Thread(target=boot_play, args=(auto_idx,), daemon=True).start()
    srv = ThreadingHTTPServer(("0.0.0.0", PORT), H)
    log("http on %d" % PORT)
    srv.serve_forever()

if __name__ == "__main__":
    main()
