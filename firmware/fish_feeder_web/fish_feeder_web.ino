/*
  SMART FISH FEEDER - WEB APP VERSION
  ------------------------------------
  Pins:
    D25 / D26  -> LCD I2C (SCL / SDA, as in your original code)
    D13        -> Servo signal
    D12        -> LED (through 220 ohm resistor)
    D14        -> Water level switch (other leg to GND)
    D27        -> DS18B20 temperature sensor (needs 4.7k pull-up to 3.3V)
    D32        -> Vibration motor (through transistor, see notes)
    D34        -> Push button "Feed Now"
                  NOTE: D34 is INPUT ONLY and has NO internal pull-up.
                  Wire: 3.3V -> 10k resistor -> D34 -> button -> GND
                  (button pressed = LOW)

  Features:
    - Feed duration default 1 second (adjustable in web app)
    - Vibration motor runs together with the servo (tick box in web app)
    - Physical button on D34 feeds immediately
    - Web dashboard: countdown, temperature, water level, Feed Now
    - Web settings: feed interval (hours + minutes), feed duration,
      vibration on/off. Settings are saved and survive power loss.
    - Feeding history saved in flash (survives power off), shown as a weekly
      vertical bar in the web app. Real time comes from the internet (NTP).
    - Works offline too (timer + button) if WiFi is not available
      (history entries made without synced time are saved but not drawn)
*/

#include <WiFi.h>
#include <WebServer.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ESP32Servo.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <time.h>

// --- Network Credentials ---
const char* ssid = "YOUR_WIFI_NAME";
const char* password = "YOUR_WIFI_PASSWORD";

// --- Pin Definitions ---
#define I2C_SDA 26
#define I2C_SCL 25
#define SERVO_PIN 13
#define LED_PIN 12
#define WATER_SWITCH_PIN 14
#define TEMP_PIN 27
#define VIBRATION_PIN 32
// Button: D34 needs an external 10k pull-up to 3.3V (no internal pull-up).
// EASIER: use D33 instead (change 34 -> 33) and wire button between D33 and GND,
// no resistor needed. Set BUTTON_ENABLED to 0 to ignore the button completely.
#define BUTTON_PIN 34
#define BUTTON_ENABLED 1

// --- Servo positions ---
const int SERVO_OPEN_ANGLE = 180;
const int SERVO_CLOSED_ANGLE = 0;

// --- Hardware Objects ---
LiquidCrystal_I2C lcd(0x27, 16, 2);
Servo feederServo;
WebServer server(80);
OneWire oneWire(TEMP_PIN);
DallasTemperature tempSensor(&oneWire);
Preferences prefs;

// --- Real time (NTP) ---
#define GMT_OFFSET_SEC 19800   // Sri Lanka = UTC+5:30 (change for other countries)
#define DST_OFFSET_SEC 0

// --- Feeding history (kept in flash, survives power off) ---
#define MAX_LOG 200            // keeps the newest 200 feeds
struct __attribute__((packed)) FeedLog {
  uint32_t ts;                 // unix time (UTC), 0 = time was not known
  uint8_t src;                 // 0 = timer, 1 = button, 2 = web
};
FeedLog feedLog[MAX_LOG];
int logCount = 0;
uint32_t feedBootMs[MAX_LOG];   // RAM only: millis()+1 of feeds logged this boot without real time

// --- Adjustable settings (saved in flash) ---
unsigned long feedIntervalMin = 600;   // minutes between feeds (default 10 hours)
unsigned long feedDurationMs = 1000;   // servo open time (default 1 second)
bool vibrationEnabled = true;

// --- State variables ---
unsigned long lastFeedTime = 0;
unsigned long feedStartTime = 0;
bool isFeeding = false;
float currentTemp = 0.0;
bool tempValid = false;
bool wifiOk = false;

// --- Function prototypes ---
void startFeeding(const char* source);
void stopFeeding();
void handleStatus();
void handleSettingsGet();
void handleSettingsSet();
void updateDisplay();
void checkButton();
void updateTemperature();
void loadSettings();
void handleHistory();
void logFeed(const char* source);
void saveLog();
void loadLog();
void backfillTimes();
bool timeIsValid();
String formatTime(unsigned long ms);

// --- Web Page HTML (Dark Mode) ---
const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE HTML><html>
<head>
  <title>AquaFeeder</title>
  <meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no">
  <style>
    :root {
      /* Dark Theme (Derived from Palette) */
      --bg: #182130;
      --surface: #25344c;
      --border: #3d4c62;
      --text: #e8a48b;
      --text-mute: #8a9bb3;
      --accent: #c62c33;
      --accent-hover: #671e2c;
      --ok: #e8a48b;
      --good: #00e676;
      --alert: #c62c33;
    }
    body.light-mode {
      /* Light Theme (Derived from Palette) */
      --bg: #e8a48b;
      --surface: #ffffff;
      --border: #25344c;
      --text: #182130;
      --text-mute: #3d4c62;
      --accent: #c62c33;
      --accent-hover: #182130;
      --ok: #25344c;
      --good: #00a63e;
      --alert: #c62c33;
    }

    body {
      margin: 0; padding: 0;
      background-color: var(--bg); color: var(--text);
      font-family: 'Segoe UI', system-ui, sans-serif;
      height: 100dvh; width: 100vw;
      overflow: hidden; /* No scrolling */
      display: flex; flex-direction: column; align-items: center;
      transition: background-color 0.3s, color 0.3s;
    }
    .layout {
      width: 96%; max-width: 480px; height: 100%;
      display: flex; gap: 10px;
    }
    .container {
      flex: 1; min-width: 0;
      height: 100%; display: flex; flex-direction: column;
      justify-content: space-evenly; padding: 2vh 0; box-sizing: border-box;
    }

    /* Header */
    .header { display: flex; justify-content: space-between; align-items: center; }
    h1 { margin: 0; font-size: clamp(1.3rem, 3vh, 2rem); color: var(--text); letter-spacing: 1px; }
    .theme-toggle { background: var(--surface); border: 2px solid var(--border); border-radius: 50px; padding: 8px 14px; cursor: pointer; color: var(--text); font-weight: bold; transition: 0.3s; }

    /* Cards */
    .card { background: var(--surface); border-radius: 16px; padding: 2vh 16px; box-shadow: 0 4px 15px rgba(0,0,0,0.2); transition: background 0.3s; text-align: center; }
    .title { font-size: clamp(0.75rem, 1.8vh, 1rem); color: var(--text-mute); text-transform: uppercase; margin-bottom: 5px; }
    .val { font-size: clamp(1.8rem, 5vh, 3.5rem); font-weight: 800; color: var(--accent); margin: 0; }
    .val.ok { color: var(--ok); }
    .val.good { color: var(--good); }
    .val.alert { color: var(--alert); }

    .grid-2 { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; }
    .grid-2 .val { font-size: clamp(1.3rem, 3vh, 2rem); }

    /* Buttons */
    .btn-main { background: var(--accent); color: #fff; border: none; padding: 2.5vh; font-size: clamp(1.1rem, 2.5vh, 1.5rem); font-weight: 900; border-radius: 12px; cursor: pointer; width: 100%; text-transform: uppercase; letter-spacing: 2px; transition: 0.2s; box-shadow: 0 6px 0 var(--accent-hover); margin-bottom: 6px;}
    .btn-main:active { transform: translateY(6px); box-shadow: 0 0 0 var(--accent-hover); }

    /* Settings Section */
    .settings { padding: 1.5vh 16px; }
    .s-row { margin-bottom: 1.5vh; }
    .s-label { display: flex; justify-content: space-between; font-size: clamp(0.75rem, 1.6vh, 0.9rem); color: var(--text-mute); margin-bottom: 5px; font-weight: 600;}
    .s-label b { color: var(--text); font-size: clamp(0.85rem, 1.8vh, 1rem); }

    /* Custom Range Sliders */
    input[type=range] { -webkit-appearance: none; width: 100%; background: transparent; }
    input[type=range]::-webkit-slider-thumb { -webkit-appearance: none; height: 20px; width: 20px; border-radius: 50%; background: var(--accent); cursor: pointer; margin-top: -6px; }
    input[type=range]::-webkit-slider-runnable-track { width: 100%; height: 8px; cursor: pointer; background: var(--border); border-radius: 4px; }

    .toggle-row { display: flex; justify-content: space-between; align-items: center; font-size: clamp(0.85rem, 1.8vh, 1rem); font-weight: 600;}
    input[type=checkbox] { accent-color: var(--accent); width: 20px; height: 20px; }

    .btn-save { background: var(--border); color: var(--text); border: none; padding: 1.2vh; font-size: 1rem; font-weight: bold; border-radius: 8px; width: 100%; cursor: pointer; transition: 0.2s; margin-top: 1vh;}
    .btn-save:active { background: var(--surface); }

    #msg { text-align: center; color: var(--ok); font-size: 0.85rem; height: 15px; margin-top: 5px; }

    /* ---------- Vertical week history bar (right side, zoomable) ---------- */
    .week { width: 66px; flex-shrink: 0; display: flex; flex-direction: column; align-items: center; padding: 2vh 0; box-sizing: border-box; min-height: 0; }
    .wk-head, .wk-zoomrow { display: flex; gap: 6px; }
    .wk-btn { background: var(--surface); border: 2px solid var(--border); color: var(--text); border-radius: 8px; width: 28px; height: 28px; font-size: 1rem; font-weight: bold; cursor: pointer; padding: 0; line-height: 1; }
    .wk-btn:disabled { opacity: 0.3; cursor: default; }
    .wk-title { font-size: 0.62rem; color: var(--text-mute); text-transform: uppercase; text-align: center; margin: 6px 0 4px; min-height: 2em; font-weight: 700; }
    .wk-view { position: relative; flex: 1; min-height: 0; width: 100%; overflow-y: auto; overflow-x: hidden; padding: 12px 0; box-sizing: border-box; touch-action: pan-y; scrollbar-width: none; }
    .wk-view::-webkit-scrollbar { display: none; }
    .wk-inner { position: relative; width: 100%; }
    .wk-line { position: absolute; top: 0; bottom: 0; right: 11px; width: 6px; background: var(--border); border-radius: 3px; }
    .wk-fill { position: absolute; top: 0; right: 11px; width: 6px; height: 0; background: var(--accent); border-radius: 3px; }
    .wk-node { position: absolute; right: 14px; width: 11px; height: 11px; box-sizing: border-box; background: var(--bg); border: 2px solid var(--border); transform: translate(50%, -50%) rotate(45deg); z-index: 1; }
    .wk-node.done { background: var(--accent); border-color: var(--accent); }
    .wk-tick { position: absolute; right: 8px; width: 12px; height: 2px; background: var(--bg); transform: translateY(-50%); z-index: 1; }
    .wk-hour { position: absolute; right: 30px; transform: translateY(-50%); font-size: 0.58rem; color: var(--text-mute); font-weight: 600; }
    .wk-now { position: absolute; right: 14px; width: 18px; height: 18px; box-sizing: border-box; background: var(--bg); border: 3px solid var(--accent); transform: translate(50%, -50%) rotate(45deg); z-index: 3; }
    .wk-feed { position: absolute; right: 14px; width: 10px; height: 10px; box-sizing: border-box; border-radius: 50%; background: var(--text); border: 2px solid var(--bg); transform: translate(50%, -50%); cursor: pointer; z-index: 2; }
    .wk-feed::after { content: ''; position: absolute; top: -9px; bottom: -9px; left: -9px; right: -9px; }
    .wk-feed.sel { width: 15px; height: 15px; background: var(--accent); border-color: var(--text); z-index: 4; }
    .wk-day { position: absolute; right: 30px; transform: translateY(-50%); font-size: 0.68rem; font-weight: 600; color: var(--text-mute); }
    .wk-day.edge { transform: none; margin-top: 10px; }
    .wk-day.today { color: var(--text); font-weight: 800; }
    .wk-zoomrow { margin-top: 8px; }
    .wk-zoomlbl { font-size: 0.65rem; color: var(--text-mute); font-weight: 700; margin-top: 4px; }
    .wk-count { font-size: 0.62rem; text-align: center; color: var(--text-mute); margin-top: 6px; min-height: 3em; white-space: pre-line; font-weight: 600; }

    .wk-flab { position: absolute; right: 28px; transform: translateY(-50%); font-size: 0.62rem; font-weight: 700; color: var(--text); }
    .wk-list { background: var(--surface); border: 2px solid var(--border); color: var(--text); border-radius: 8px; width: 62px; height: 26px; font-size: 0.58rem; font-weight: 800; cursor: pointer; padding: 0; margin-top: 4px; letter-spacing: 0.5px; }

    /* All-times list (modal) */
    .modal { position: fixed; top: 0; left: 0; right: 0; bottom: 0; background: rgba(0,0,0,0.6); display: none; align-items: center; justify-content: center; z-index: 50; }
    .modal.open { display: flex; }
    .modal-card { background: var(--surface); color: var(--text); width: 88%; max-width: 380px; max-height: 80dvh; border-radius: 16px; padding: 16px; display: flex; flex-direction: column; box-shadow: 0 8px 30px rgba(0,0,0,0.5); }
    .modal-head { display: flex; justify-content: space-between; align-items: center; font-size: 1.1rem; }
    .modal-sub { font-size: 0.75rem; color: var(--text-mute); margin-top: 4px; }
    .modal-body { overflow-y: auto; margin-top: 8px; min-height: 0; }
    .l-day { color: var(--text-mute); font-size: 0.72rem; text-transform: uppercase; margin: 12px 0 4px; font-weight: 700; }
    .l-row { display: flex; justify-content: space-between; align-items: center; padding: 6px 0; border-bottom: 1px solid var(--border); }
    .l-time { font-weight: 800; font-size: 1.05rem; }
    .l-src { color: var(--text-mute); font-size: 0.8rem; }
    .l-empty { color: var(--text-mute); padding: 20px 0; text-align: center; }

    /* Time popup bubble (follows the selected feed) */
    .wk-pop { position: fixed; display: none; transform: translateY(-50%); background: var(--accent); color: #fff; padding: 5px 11px; border-radius: 10px; text-align: center; z-index: 30; box-shadow: 0 4px 10px rgba(0,0,0,0.35); pointer-events: none; }
    .wk-pop::after { content: ''; position: absolute; left: 100%; top: 50%; margin-top: -6px; border: 6px solid transparent; border-left-color: var(--accent); }
    .wk-pop b { display: block; font-size: 1rem; letter-spacing: 0.5px; }
    .wk-pop span { display: block; font-size: 0.62rem; font-weight: 600; opacity: 0.9; }
  </style>
</head>
<body>
  <div class="layout">
    <div class="container">
      <div class="header">
        <h1>AquaFeeder</h1>
        <button class="theme-toggle" onclick="toggleTheme()" id="themeBtn">LHT</button>
      </div>

      <div class="card">
        <div class="title">Next Feed In</div>
        <div class="val ok" id="time">--:--:--</div>
      </div>

      <div class="grid-2">
        <div class="card">
          <div class="title">Temp</div>
          <div class="val ok" id="temp">--&deg;</div>
        </div>
        <div class="card">
          <div class="title">Water Level</div>
          <div class="val" id="water">--</div>
        </div>
      </div>

      <button class="btn-main" onclick="feedNow()">Feed Now</button>

      <div class="card settings">
        <div class="s-row">
          <div class="s-label"><span>Interval</span><b id="intervalVal">1 h</b></div>
          <input type="range" id="interval" min="1" max="192" step="1" value="60" oninput="showVals()">
        </div>
        <div class="s-row">
          <div class="s-label"><span>Duration</span><b id="durVal">1.0 s</b></div>
          <input type="range" id="dur" min="0.2" max="10" step="0.1" value="1" oninput="showVals()">
        </div>
        <div class="toggle-row">
          <span>Vibration Motor</span>
          <input type="checkbox" id="vib">
        </div>
        <button class="btn-save" onclick="saveSettings()">Save Settings</button>
        <div id="msg"></div>
      </div>
    </div>

    <div class="week">
      <div class="wk-head">
        <button class="wk-btn" id="wkPrev" onclick="weekShift(-1)">&lsaquo;</button>
        <button class="wk-btn" id="wkNext" onclick="weekShift(1)">&rsaquo;</button>
      </div>
      <div class="wk-title" id="wkTitle">This week</div>
      <div class="wk-view" id="wkView"><div class="wk-inner" id="wkInner"></div></div>
      <div class="wk-zoomrow">
        <button class="wk-btn" onclick="zoomBtn(-1)">&minus;</button>
        <button class="wk-btn" onclick="zoomBtn(1)">+</button>
      </div>
      <div class="wk-zoomlbl" id="wkZoom">1&times;</div>
      <div class="wk-count" id="wkCount"></div>
      <button class="wk-list" onclick="openList()">ALL TIMES</button>
    </div>
  </div>

  <div class="wk-pop" id="wkPop"><b id="popTime"></b><span id="popSub"></span></div>

  <div class="modal" id="listModal" onclick="closeList()">
    <div class="modal-card" onclick="event.stopPropagation()">
      <div class="modal-head"><b>All feeding times</b><button class="wk-btn" onclick="closeList()">&times;</button></div>
      <div class="modal-sub" id="listSub"></div>
      <div class="modal-body" id="listBody"></div>
    </div>
  </div>

  <script>
    function toggleTheme() {
      document.body.classList.toggle('light-mode');
      let isLight = document.body.classList.contains('light-mode');
      document.getElementById('themeBtn').innerText = isLight ? 'DRK' : 'LHT';
    }

    let wasFeeding = false;
    function updateData() {
      fetch('/status').then(r => r.json()).then(data => {
          document.getElementById('time').innerText = data.rem_time;
          document.getElementById('temp').innerText = data.temp + "\u00B0";
          let waterEl = document.getElementById('water');
          waterEl.innerText = data.water === "Good" ? "OK" : "LOW";
          waterEl.className = data.water === "Good" ? "val good" : "val alert";
          if(data.feeding) document.getElementById('time').innerText = "FEEDING";
          if (wasFeeding && !data.feeding) loadHistory();
          wasFeeding = data.feeding;
      }).catch(() => {});
    }

    function idxToMin(i) {
      i = parseInt(i);
      if (i <= 60) return i;
      if (i <= 120) return 60 + (i - 60) * 5;
      return 360 + (i - 120) * 15;
    }
    function minToIdx(m) {
      if (m <= 60) return Math.max(1, m);
      if (m <= 360) return 60 + Math.round((m - 60) / 5);
      return Math.min(192, 120 + Math.round((m - 360) / 15));
    }
    function fmtMin(m) {
      let h = Math.floor(m / 60), mm = m % 60;
      if (h === 0) return mm + ' min';
      if (mm === 0) return h + ' h';
      return h + 'h ' + mm + 'm';
    }
    function showVals() {
      document.getElementById('intervalVal').innerText = fmtMin(idxToMin(document.getElementById('interval').value));
      document.getElementById('durVal').innerText = parseFloat(document.getElementById('dur').value).toFixed(1) + ' s';
    }
    function loadSettings() {
      fetch('/settings').then(r => r.json()).then(s => {
          document.getElementById('interval').value = minToIdx(s.mins);
          document.getElementById('dur').value = s.dur;
          document.getElementById('vib').checked = s.vib;
          showVals();
      }).catch(() => {});
    }
    function saveSettings() {
      let mins = idxToMin(document.getElementById('interval').value);
      let d = document.getElementById('dur').value;
      let v = document.getElementById('vib').checked ? 1 : 0;
      fetch('/set?mins=' + mins + '&dur=' + d + '&vib=' + v)
        .then(() => { document.getElementById('msg').innerText = 'Saved! Timer Reset.'; loadSettings(); })
        .catch(() => { document.getElementById('msg').innerText = 'Error Saving'; });
      setTimeout(() => { document.getElementById('msg').innerText = ''; }, 3000);
    }
    function feedNow() { fetch('/manualFeed').then(() => setTimeout(loadHistory, 600)); }

    // ---------- Weekly feeding history bar (zoomable) ----------
    const DAYS = ['Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat', 'Sun'];
    const MON = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];
    const SRC = ['Timer', 'Button', 'Web'];
    const PAD = 12, MAXZ = 40, LBL_GAP = 14;
    let hist = { now: 0, tz: 0, feeds: [], saved: 0, max: 200, unk: 0 };
    let weekOffset = 0, zoom = 1;
    let sel = null, popOff = false, lastFeedCount = -1;
    let pinch = null, rafPending = false, pendingZ = 1, pendingY = 0;

    function pad(n) { return n < 10 ? '0' + n : '' + n; }
    function dayName(tl) { return DAYS[(new Date(tl * 1000).getUTCDay() + 6) % 7]; }
    function clockStr(tl) { const d = new Date(tl * 1000); return pad(d.getUTCHours()) + ':' + pad(d.getUTCMinutes()); }
    function clockFull(tl) { const d = new Date(tl * 1000); return clockStr(tl) + ':' + pad(d.getUTCSeconds()); }
    function fmtStamp(tl) { return dayName(tl) + ' ' + clockStr(tl); }

    function latestFeed() { let m = 0; hist.feeds.forEach(f => { if (f[0] > m) m = f[0]; }); return m; }
    // If the internet time is not available yet, the newest saved feed is used as the reference
    // so the saved history is still visible.
    function refNow() { return hist.now || latestFeed(); }

    function weekGeom() {
      const WEEK = 7 * 86400;
      const nowL = refNow() + hist.tz;                           // local "now"
      const dow = (new Date(nowL * 1000).getUTCDay() + 6) % 7;   // Mon = 0
      const todayStart = Math.floor(nowL / 86400) * 86400;
      const weekStart = todayStart - dow * 86400 + weekOffset * WEEK;
      return { WEEK: WEEK, nowL: nowL, dow: dow, weekStart: weekStart, weekEnd: weekStart + WEEK };
    }
    function focusFrac() {   // what to keep in view when zooming with the buttons
      if (!refNow()) return 0.5;
      const g = weekGeom();
      if (sel) return (sel.tl - g.weekStart) / g.WEEK;
      if (weekOffset === 0) return Math.min(1, Math.max(0, (g.nowL - g.weekStart) / g.WEEK));
      return 0.5;
    }

    function placePop() {
      const pop = document.getElementById('wkPop');
      const dot = document.querySelector('.wk-feed.sel');
      if (!sel || !dot) { pop.style.display = 'none'; return; }
      const vr = document.getElementById('wkView').getBoundingClientRect();
      const r = dot.getBoundingClientRect();
      const cy = r.top + r.height / 2;
      if (cy < vr.top + 2 || cy > vr.bottom - 2) { pop.style.display = 'none'; return; }
      document.getElementById('popTime').innerText = clockStr(sel.tl);
      document.getElementById('popSub').innerText = dayName(sel.tl) + ' \u00B7 ' + (SRC[sel.src] || 'Timer');
      pop.style.display = 'block';
      pop.style.top = cy + 'px';
      pop.style.right = (window.innerWidth - r.left + 6) + 'px';
    }

    function weekShift(n) {
      weekOffset = Math.min(0, weekOffset + n);
      sel = null; popOff = false;
      drawWeek('focus');
    }
    function loadHistory() {
      fetch('/history').then(r => r.json()).then(h => {
        hist = h;
        drawWeek();
        if (document.getElementById('listModal').classList.contains('open')) renderList();
      }).catch(() => {});
    }

    function applyZoom(z, y, frac) {
      z = Math.min(MAXZ, Math.max(1, z));
      if (frac === undefined) {
        const v = document.getElementById('wkView'), inner = document.getElementById('wkInner');
        frac = (v.scrollTop + y - PAD) / (inner.offsetHeight || 1);
      }
      zoom = z;
      drawWeek({ frac: frac, y: y });
    }
    function zoomBtn(dir) {
      const v = document.getElementById('wkView');
      applyZoom(dir > 0 ? zoom * 2 : zoom / 2, v.clientHeight / 2, focusFrac());
    }
    function queueZoom(z, y) {
      pendingZ = z; pendingY = y;
      if (rafPending) return;
      rafPending = true;
      requestAnimationFrame(() => { rafPending = false; applyZoom(pendingZ, pendingY); });
    }

    function drawWeek(anchor) {
      const view = document.getElementById('wkView');
      const inner = document.getElementById('wkInner');
      const title = document.getElementById('wkTitle');
      const cnt = document.getElementById('wkCount');
      const oldTop = view.scrollTop;
      inner.innerHTML = '';
      document.getElementById('wkNext').disabled = (weekOffset === 0);
      document.getElementById('wkZoom').innerText = (Math.round(zoom * 10) / 10) + '\u00D7';

      const H = Math.max(view.clientHeight - 2 * PAD, 150) * zoom;
      inner.style.height = H + 'px';

      function mk(cls, topPct, text) {
        const e = document.createElement('div');
        e.className = cls;
        if (topPct !== null) e.style.top = topPct + '%';
        if (text) e.innerText = text;
        inner.appendChild(e);
        return e;
      }

      mk('wk-line', null);
      if (!refNow()) {
        title.innerText = 'No feeds saved yet';
        cnt.innerText = hist.unk ? (hist.unk + ' without time') : '';
        placePop();
        return;
      }

      const synced = !!hist.now;
      const g = weekGeom();
      title.innerText = !synced ? 'Time not synced' : (weekOffset === 0 ? 'This week' : (weekOffset === -1 ? 'Last week' : (-weekOffset) + ' weeks ago'));

      // feeds that belong to this week
      const feeds = hist.feeds.map(f => ({ tl: f[0] + hist.tz, src: f[1] }))
                              .filter(f => f.tl >= g.weekStart && f.tl < g.weekEnd);

      // a new feed arrived -> show its popup again
      if (hist.feeds.length !== lastFeedCount) {
        if (lastFeedCount !== -1) popOff = false;
        lastFeedCount = hist.feeds.length;
        sel = null;
      }
      if (sel && !feeds.some(f => f.tl === sel.tl)) sel = null;
      if (!sel && !popOff && feeds.length) {
        sel = feeds.reduce((a, b) => (b.tl > a.tl ? b : a));
      }

      // elapsed part of the bar
      const frac = weekOffset === 0 ? Math.min(1, Math.max(0, (g.nowL - g.weekStart) / g.WEEK)) : 1;
      mk('wk-fill', null).style.height = (frac * 100) + '%';

      // labels are collected first, then placed without overlapping each other
      const labs = [];

      // hour ticks appear when zoomed in enough
      const pxPerHour = H / 168;
      const step = [1, 2, 3, 6].find(st => st * pxPerHour >= 38);
      if (step) {
        for (let h = step; h < 168; h += step) {
          if (h % 24 === 0) continue;
          mk('wk-tick', (h / 168) * 100);
          labs.push({ prio: 3, cy: (h / 168) * H, cls: 'wk-hour', pct: (h / 168) * 100, text: pad(h % 24) + ':00' });
        }
      }

      // day diamonds + labels
      for (let i = 0; i < 7; i++) {
        mk('wk-node' + ((g.weekStart + i * 86400) <= g.nowL ? ' done' : ''), (i / 7) * 100);
        const isToday = (weekOffset === 0 && synced && i === g.dow);
        const at = step ? i / 7 : (i + 0.5) / 7;
        labs.push({ prio: 1, cy: at * H + (step ? 16 : 0), cls: 'wk-day' + (step ? ' edge' : '') + (isToday ? ' today' : ''), pct: at * 100, text: DAYS[i] });
      }

      // feeding dots (tap = big time bubble, tap again = hide) + a small time label next to each
      let last = 0;
      feeds.forEach(f => {
        if (f.tl > last) last = f.tl;
        const isSel = sel && sel.tl === f.tl;
        const pct = ((f.tl - g.weekStart) / g.WEEK) * 100;
        const dot = mk('wk-feed' + (isSel ? ' sel' : ''), pct);
        dot.onclick = (ev) => {
          ev.stopPropagation();
          if (sel && sel.tl === f.tl) { sel = null; popOff = true; }
          else { sel = { tl: f.tl, src: f.src }; popOff = false; }
          drawWeek();
        };
        if (!isSel) labs.push({ prio: 2, cy: (pct / 100) * H, cls: 'wk-flab', pct: pct, text: clockStr(f.tl) });
      });

      labs.sort((a, b) => a.prio - b.prio);
      const taken = [];
      labs.forEach(l => {
        if (taken.every(c => Math.abs(c - l.cy) >= LBL_GAP)) {
          taken.push(l.cy);
          mk(l.cls, l.pct, l.text);
        }
      });

      if (weekOffset === 0 && synced) mk('wk-now', frac * 100);

      cnt.innerText = feeds.length + (feeds.length === 1 ? ' feed' : ' feeds')
                    + (last ? '\nLast ' + fmtStamp(last) : '')
                    + (hist.unk ? '\n' + hist.unk + ' no time' : '');

      // scroll position
      if (anchor && anchor.frac !== undefined) view.scrollTop = PAD + anchor.frac * H - anchor.y;
      else if (anchor === 'focus') view.scrollTop = PAD + focusFrac() * H - view.clientHeight / 2;
      else view.scrollTop = oldTop;

      placePop();
    }

    // ---------- "All times" list ----------
    function openList() { renderList(); document.getElementById('listModal').classList.add('open'); }
    function closeList() { document.getElementById('listModal').classList.remove('open'); }
    function renderList() {
      const body = document.getElementById('listBody');
      const sub = document.getElementById('listSub');
      body.innerHTML = '';
      sub.innerText = (hist.saved || 0) + ' of ' + (hist.max || 200) + ' feeds saved in memory'
                    + (hist.unk ? ' \u00B7 ' + hist.unk + ' without time' : '');
      const feeds = hist.feeds.map(f => ({ tl: f[0] + hist.tz, src: f[1] })).sort((a, b) => b.tl - a.tl);
      if (!feeds.length) {
        const e = document.createElement('div');
        e.className = 'l-empty';
        e.innerText = 'No feeds with a time yet.';
        body.appendChild(e);
        return;
      }
      const counts = {};
      feeds.forEach(f => { const k = Math.floor(f.tl / 86400); counts[k] = (counts[k] || 0) + 1; });
      let lastK = null;
      feeds.forEach(f => {
        const k = Math.floor(f.tl / 86400);
        if (k !== lastK) {
          lastK = k;
          const d = new Date(f.tl * 1000);
          const h = document.createElement('div');
          h.className = 'l-day';
          h.innerText = dayName(f.tl) + ' ' + d.getUTCDate() + ' ' + MON[d.getUTCMonth()] + ' \u00B7 ' + counts[k] + (counts[k] === 1 ? ' feed' : ' feeds');
          body.appendChild(h);
        }
        const row = document.createElement('div');
        row.className = 'l-row';
        const t = document.createElement('span');
        t.className = 'l-time';
        t.innerText = clockFull(f.tl);
        const sp = document.createElement('span');
        sp.className = 'l-src';
        sp.innerText = SRC[f.src] || 'Timer';
        row.appendChild(t);
        row.appendChild(sp);
        body.appendChild(row);
      });
    }

    // pinch to zoom (touch) and Ctrl + wheel (mouse)
    (function () {
      const v = document.getElementById('wkView');
      function tdist(e) { const a = e.touches[0], b = e.touches[1]; return Math.hypot(a.clientX - b.clientX, a.clientY - b.clientY); }
      function tmidY(e) { return (e.touches[0].clientY + e.touches[1].clientY) / 2 - v.getBoundingClientRect().top; }
      v.addEventListener('touchstart', e => { if (e.touches.length === 2) pinch = { d: tdist(e), z: zoom }; }, { passive: true });
      v.addEventListener('touchmove', e => {
        if (pinch && e.touches.length === 2) {
          e.preventDefault();
          queueZoom(pinch.z * tdist(e) / pinch.d, tmidY(e));
        }
      }, { passive: false });
      v.addEventListener('touchend', e => { if (e.touches.length < 2) pinch = null; }, { passive: true });
      v.addEventListener('wheel', e => {
        if (e.ctrlKey) {
          e.preventDefault();
          queueZoom(zoom * (e.deltaY < 0 ? 1.25 : 0.8), e.clientY - v.getBoundingClientRect().top);
        }
      }, { passive: false });
      v.addEventListener('scroll', placePop);
      window.addEventListener('resize', () => drawWeek());
    })();

    setInterval(updateData, 1000);
    setInterval(loadHistory, 60000);
    loadSettings();
    loadHistory();
  </script>
</body>
</html>
)rawliteral";

// =====================================================
void setup() {
  Serial.begin(115200);

  pinMode(LED_PIN, OUTPUT);
  pinMode(VIBRATION_PIN, OUTPUT);
  digitalWrite(VIBRATION_PIN, LOW);
  pinMode(WATER_SWITCH_PIN, INPUT_PULLUP);
  // GPIO 34/35/36/39 cannot use the internal pull-up; other pins can
  pinMode(BUTTON_PIN, (BUTTON_PIN >= 34) ? INPUT : INPUT_PULLUP);

  feederServo.attach(SERVO_PIN);
  feederServo.write(SERVO_CLOSED_ANGLE);

  loadSettings();
  loadLog();

  tempSensor.begin();
  tempSensor.setWaitForConversion(false);   // non-blocking reads
  tempSensor.requestTemperatures();

  // Initialize I2C and LCD
  Wire.begin(I2C_SDA, I2C_SCL);
  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("Connecting WiFi");

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(ssid, password);

  unsigned long wifiStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 20000) {
    delay(500);
    Serial.print(".");
  }

  // Start internet time sync (works in background, also if WiFi connects later)
  configTime(GMT_OFFSET_SEC, DST_OFFSET_SEC, "pool.ntp.org", "time.google.com");

  lcd.clear();
  lcd.setCursor(0, 0);
  if (WiFi.status() == WL_CONNECTED) {
    wifiOk = true;
    lcd.print("WiFi Connected!");
    Serial.println("\nWiFi connected. IP: " + WiFi.localIP().toString());

    if (!MDNS.begin("feeder")) {
      Serial.println("Error setting up MDNS responder!");
    } else {
      Serial.println("mDNS responder started");
      MDNS.addService("http", "tcp", 80);
    }
  } else {
    lcd.print("WiFi Failed     ");
    lcd.setCursor(0, 1);
    lcd.print("Offline mode    ");
    Serial.println("\nWiFi failed - running offline (timer + button still work)");
  }
  delay(1500);
  lcd.clear();

  server.on("/", HTTP_GET, []() { server.send(200, "text/html", index_html); });
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/settings", HTTP_GET, handleSettingsGet);
  server.on("/set", HTTP_GET, handleSettingsSet);
  server.on("/history", HTTP_GET, handleHistory);
  server.on("/manualFeed", HTTP_GET, []() {
    startFeeding("web");
    server.send(200, "text/plain", "Feeding started");
  });
  server.begin();

  lastFeedTime = millis();
}

// =====================================================
void loop() {
  server.handleClient();
  unsigned long currentMillis = millis();

  checkButton();
  updateTemperature();

  static bool timeFixed = false;
  if (!timeFixed && timeIsValid()) {
    backfillTimes();
    timeFixed = true;
  }

  // Scheduled feeding
  unsigned long intervalMs = feedIntervalMin * 60000UL;
  if (!isFeeding && (currentMillis - lastFeedTime >= intervalMs)) {
    startFeeding("timer");
  }

  if (isFeeding) {
    // Blink LED while feeding
    if ((currentMillis / 250) % 2 == 0) digitalWrite(LED_PIN, HIGH);
    else digitalWrite(LED_PIN, LOW);

    if (currentMillis - feedStartTime >= feedDurationMs) stopFeeding();
  }

  updateDisplay();
}

// =====================================================
void startFeeding(const char* source) {
  if (isFeeding) return;
  isFeeding = true;
  logFeed(source);   // save to flash FIRST, before the motors start
  feedStartTime = millis();
  feederServo.write(SERVO_OPEN_ANGLE);
  if (vibrationEnabled) digitalWrite(VIBRATION_PIN, HIGH);

  lcd.clear();
  lcd.setCursor(4, 0);
  lcd.print("FEEDING!");
  Serial.print("Feeding started by: ");
  Serial.println(source);
}

void stopFeeding() {
  isFeeding = false;
  feederServo.write(SERVO_CLOSED_ANGLE);
  digitalWrite(VIBRATION_PIN, LOW);
  digitalWrite(LED_PIN, LOW);
  lastFeedTime = millis();
  lcd.clear();
  Serial.println("Feeding finished");
}

// =====================================================
// Physical button on D34 (external pull-up, pressed = LOW) with debounce
void checkButton() {
  if (!BUTTON_ENABLED) return;
  static bool lastReading = HIGH;
  static bool stableState = HIGH;
  static unsigned long lastChange = 0;

  bool reading = digitalRead(BUTTON_PIN);
  if (reading != lastReading) {
    lastChange = millis();
    lastReading = reading;
  }
  if (millis() - lastChange > 50 && reading != stableState) {
    stableState = reading;
    if (stableState == LOW) {
      startFeeding("button");
    }
  }
}

// =====================================================
// Non-blocking temperature read every 2 seconds
void updateTemperature() {
  static unsigned long lastTempRead = 0;
  if (millis() - lastTempRead < 2000) return;
  lastTempRead = millis();

  float t = tempSensor.getTempCByIndex(0);
  if (t == DEVICE_DISCONNECTED_C) {
    tempValid = false;
  } else {
    currentTemp = t;
    tempValid = true;
  }
  tempSensor.requestTemperatures();   // start next conversion
}

// =====================================================
void handleStatus() {
  bool waterGood = (digitalRead(WATER_SWITCH_PIN) == LOW);
  unsigned long intervalMs = feedIntervalMin * 60000UL;
  unsigned long elapsed = millis() - lastFeedTime;
  unsigned long remaining = (elapsed >= intervalMs) ? 0 : (intervalMs - elapsed);

  String json = "{";
  json += "\"rem_time\":\"" + formatTime(remaining) + "\",";
  json += "\"temp\":\"" + (tempValid ? String(currentTemp, 1) : String("--")) + "\",";
  json += "\"water\":\"" + String(waterGood ? "Good" : "Bad") + "\",";
  json += "\"feeding\":" + String(isFeeding ? "true" : "false");
  json += "}";
  server.send(200, "application/json", json);
}

void handleSettingsGet() {
  String json = "{";
  json += "\"mins\":" + String(feedIntervalMin) + ",";
  json += "\"dur\":" + String(feedDurationMs / 1000.0, 1) + ",";
  json += "\"vib\":" + String(vibrationEnabled ? "true" : "false");
  json += "}";
  server.send(200, "application/json", json);
}

void handleSettingsSet() {
  if (server.hasArg("mins")) {
    long total = server.arg("mins").toInt();
    if (total < 1) total = 1;            // minimum 1 minute
    if (total > 10080) total = 10080;    // maximum 7 days
    feedIntervalMin = (unsigned long)total;
  }
  if (server.hasArg("dur")) {
    long ms = (long)(server.arg("dur").toFloat() * 1000.0);
    if (ms < 200) ms = 200;              // minimum 0.2 sec
    if (ms > 10000) ms = 10000;          // maximum 10 sec
    feedDurationMs = (unsigned long)ms;
  }
  if (server.hasArg("vib")) {
    vibrationEnabled = (server.arg("vib") == "1");
  }

  // Save to flash so settings survive power loss
  prefs.putULong("intMin", feedIntervalMin);
  prefs.putULong("durMs", feedDurationMs);
  prefs.putBool("vib", vibrationEnabled);

  lastFeedTime = millis();   // restart countdown with the new interval
  server.send(200, "text/plain", "OK");
}

// =====================================================
// Feeding history
bool timeIsValid() {
  return time(nullptr) > 1700000000;   // true once NTP has set the clock
}

void saveLog() {
  size_t want = logCount * sizeof(FeedLog);
  size_t wrote = prefs.putBytes("log", feedLog, want);
  prefs.putUInt("logN", logCount);
  if (wrote != want) Serial.println("WARNING: history save failed!");
}

void loadLog() {
  logCount = prefs.getUInt("logN", 0);
  if (logCount < 0 || logCount > MAX_LOG) logCount = 0;
  if (logCount > 0) {
    size_t n = prefs.getBytes("log", feedLog, logCount * sizeof(FeedLog));
    logCount = n / sizeof(FeedLog);
  }
  Serial.print("History entries loaded: ");
  Serial.println(logCount);
}

void logFeed(const char* source) {
  FeedLog e;
  e.ts = timeIsValid() ? (uint32_t)time(nullptr) : 0;
  e.src = (strcmp(source, "button") == 0) ? 1 : (strcmp(source, "web") == 0) ? 2 : 0;

  if (logCount >= MAX_LOG) {   // full: drop the oldest entry
    memmove(&feedLog[0], &feedLog[1], (MAX_LOG - 1) * sizeof(FeedLog));
    memmove(&feedBootMs[0], &feedBootMs[1], (MAX_LOG - 1) * sizeof(uint32_t));
    logCount = MAX_LOG - 1;
  }
  feedBootMs[logCount] = e.ts ? 0 : (millis() + 1);
  feedLog[logCount++] = e;
  saveLog();
}

// Feeds made before the internet time arrived get their real time as soon as it does
void backfillTimes() {
  uint32_t nowE = (uint32_t)time(nullptr);
  bool changed = false;
  for (int i = 0; i < logCount; i++) {
    if (feedLog[i].ts == 0 && feedBootMs[i] != 0) {
      uint32_t agoSec = (millis() - (feedBootMs[i] - 1)) / 1000;
      feedLog[i].ts = nowE - agoSec;
      feedBootMs[i] = 0;
      changed = true;
    }
  }
  if (changed) {
    saveLog();
    Serial.println("Offline feeds updated with real time");
  }
}

void handleHistory() {
  String json;
  json.reserve(logCount * 18 + 64);
  json = "{\"now\":";
  json += String(timeIsValid() ? (unsigned long)time(nullptr) : 0UL);
  json += ",\"tz\":";
  json += String(GMT_OFFSET_SEC + DST_OFFSET_SEC);
  json += ",\"feeds\":[";
  bool first = true;
  int unk = 0;
  for (int i = 0; i < logCount; i++) {
    if (feedLog[i].ts == 0) { unk++; continue; }   // unknown time: counted, not drawn
    if (!first) json += ",";
    first = false;
    json += "[" + String((unsigned long)feedLog[i].ts) + "," + String((int)feedLog[i].src) + "]";
  }
  json += "],\"saved\":" + String(logCount);
  json += ",\"max\":" + String(MAX_LOG);
  json += ",\"unk\":" + String(unk) + "}";
  server.send(200, "application/json", json);
}

void loadSettings() {
  prefs.begin("feeder", false);
  feedIntervalMin = prefs.getULong("intMin", 600);
  feedDurationMs = prefs.getULong("durMs", 1000);
  vibrationEnabled = prefs.getBool("vib", true);
}

// =====================================================
void updateDisplay() {
  static unsigned long lastLcdUpdate = 0;
  if (millis() - lastLcdUpdate < 1000) return;
  lastLcdUpdate = millis();

  if (isFeeding) return;

  unsigned long intervalMs = feedIntervalMin * 60000UL;
  unsigned long elapsed = millis() - lastFeedTime;
  unsigned long remaining = (elapsed >= intervalMs) ? 0 : (intervalMs - elapsed);

  // Top row: countdown to next feed
  lcd.setCursor(0, 0);
  lcd.print("Next:");
  lcd.print(formatTime(remaining));
  lcd.print("   ");

  // Bottom row: alternates every 4 seconds between address and sensor info
  char line[17];
  bool waterGood = (digitalRead(WATER_SWITCH_PIN) == LOW);
  if ((millis() / 4000) % 2 == 0) {
    snprintf(line, sizeof(line), "%-16s", wifiOk ? "feeder.local" : "Offline mode");
  } else if (tempValid) {
    snprintf(line, sizeof(line), "%4.1fC Water:%-4s", currentTemp, waterGood ? "OK" : "LOW");
  } else {
    snprintf(line, sizeof(line), "--.-C Water:%-4s", waterGood ? "OK" : "LOW");
  }
  lcd.setCursor(0, 1);
  lcd.print(line);
}

String formatTime(unsigned long ms) {
  unsigned long totalSecs = ms / 1000;
  char buffer[12];
  snprintf(buffer, sizeof(buffer), "%02lu:%02lu:%02lu", totalSecs / 3600, (totalSecs % 3600) / 60, totalSecs % 60);
  return String(buffer);
}
