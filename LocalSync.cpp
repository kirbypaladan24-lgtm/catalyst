#include "LocalSync.h"
#include "AppState.h"
#include "Billing.h"
#include "StorageFS.h"
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>

static WebServer server(HTTP_SERVER_PORT);
static DNSServer dnsServer;

static bool          mdnsStarted          = false;
static bool          scanInProgress       = false;
static unsigned long connectAttemptStart  = 0;
static unsigned long nextReconnectMs      = 0;
static unsigned long apShutdownAtMs       = 0;
static unsigned long reconnectBackoffMs   = WIFI_RECONNECT_BASE_MS;
static uint8_t       consecutiveFails     = 0;
static bool          userInitiatedConnect = false;

static char savedSsid[33] = {0};
static char savedPass[65] = {0};

// ============================================================================
// PER-DEVICE UNIQUE SETUP PASSWORD GENERATOR (DERIVED FROM EFUSE MAC)
// ============================================================================
static void generateDeviceSetupKey() {
  // Unambiguous 32-char alphabet (excludes 0, O, 1, I)
  static const char ALPHABET[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
  uint64_t mac = ESP.getEfuseMac();
  // Mix bits with FNV-1a style hash so every ESP32 produces a distinct 8-char WPA2 key
  uint64_t hash = 1469598103934665603ULL ^ mac;
  for (int i = 0; i < 8; i++) {
    hash ^= (hash >> 13);
    hash *= 1099511628211ULL;
    deviceSetupKey[i] = ALPHABET[(hash >> (i * 5)) & 0x1F];
  }
  deviceSetupKey[8] = '\0';
}

// ============================================================================
// MOBILE-OPTIMIZED CAPTIVE PORTAL & WI-FI CONFIG PAGE (PROGMEM)
// ============================================================================
static const char WIFI_PORTAL_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1">
<title>CATALYST Wi-Fi Setup</title>
<style>
  :root{--bg:#0b1220;--card:#131c31;--line:#24324d;--pri:#10b981;--pri2:#059669;--txt:#f1f5f9;--sub:#94a3b8;--err:#ef4444;--warn:#f59e0b}
  *{box-sizing:border-box;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif}
  body{margin:0;background:var(--bg);color:var(--txt);padding:16px;display:flex;justify-content:center}
  .wrap{width:100%;max-width:440px}
  .hdr{text-align:center;margin-bottom:14px}
  .logo{font-size:24px;font-weight:800;letter-spacing:2px;color:var(--pri)}
  .tag{font-size:12px;color:var(--sub);margin-top:2px}
  .badge{display:inline-block;margin-top:8px;padding:4px 10px;border-radius:999px;font-size:11px;font-weight:600;background:#1e293b;border:1px solid var(--line);color:#cbd5e1}
  .card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:16px;margin-bottom:14px}
  .row{display:flex;justify-content:space-between;align-items:center;margin-bottom:10px}
  h2{font-size:15px;margin:0}
  label{display:block;font-size:12px;color:var(--sub);margin:10px 0 5px}
  input{width:100%;padding:11px 12px;border-radius:10px;border:1px solid var(--line);background:#0b1220;color:var(--txt);font-size:15px;outline:none}
  input:focus{border-color:var(--pri)}
  .pw-box{position:relative}
  .pw-btn{position:absolute;right:8px;top:50%;transform:translateY(-50%);background:#1e293b;border:1px solid var(--line);color:var(--txt);padding:5px 9px;border-radius:7px;font-size:11px;cursor:pointer}
  .btn{width:100%;padding:12px;border:none;border-radius:10px;background:var(--pri);color:#042f2e;font-weight:700;font-size:15px;cursor:pointer;margin-top:14px}
  .btn:disabled{opacity:.55;cursor:not-allowed}
  .btn-sm{padding:6px 11px;border-radius:8px;border:1px solid var(--line);background:#1e293b;color:var(--txt);font-size:12px;cursor:pointer}
  .nets{max-height:190px;overflow-y:auto;border:1px solid var(--line);border-radius:10px;background:#0b1220}
  .net{display:flex;justify-content:space-between;align-items:center;padding:10px 12px;border-bottom:1px solid #162035;cursor:pointer}
  .net:last-child{border-bottom:none}
  .net:hover,.net.sel{background:#162642}
  .net-name{font-size:14px;font-weight:600}
  .net-meta{font-size:11px;color:var(--sub)}
  .msg{display:none;padding:12px;border-radius:10px;font-size:13px;line-height:1.45;margin-top:12px}
  .msg.show{display:block}
  .msg.info{background:#0f2942;border:1px solid #1d4ed8;color:#bfdbfe}
  .msg.ok{background:#052e16;border:1px solid #15803d;color:#bbf7d0}
  .msg.err{background:#3b0d0c;border:1px solid #b91c1c;color:#fecaca}
  .spin{display:inline-block;width:13px;height:13px;border:2px solid #93c5fd;border-top-color:transparent;border-radius:50%;animation:sp .8s linear infinite;vertical-align:-2px;margin-right:6px}
  @keyframes sp{to{transform:rotate(360deg)}}
  .foot{text-align:center;font-size:11px;color:var(--sub);margin-top:8px}
  a{color:var(--pri)}
</style>
</head>
<body>
<div class="wrap">
  <div class="hdr">
    <div class="logo">CATALYST</div>
    <div class="tag">Smart NILM Energy Monitor &bull; Wi-Fi Setup</div>
    <div class="badge" id="modeBadge">Checking device mode...</div>
  </div>

  <div class="card">
    <div class="row">
      <h2>1. Select Household Wi-Fi</h2>
      <button class="btn-sm" id="scanBtn" onclick="scanNets()">Scan</button>
    </div>
    <div class="nets" id="netList">
      <div class="net"><span class="net-meta">Scanning nearby 2.4 GHz networks...</span></div>
    </div>

    <label for="ssid">Network Name (SSID)</label>
    <input id="ssid" type="text" maxlength="32" placeholder="Tap a network above or type SSID" autocomplete="off">

    <label for="pass">Wi-Fi Password</label>
    <div class="pw-box">
      <input id="pass" type="password" maxlength="64" placeholder="Leave blank if open network">
      <button type="button" class="pw-btn" id="togglePw" onclick="togglePass()">Show</button>
    </div>

    <div id="pinWrap" style="display:none">
      <label for="pin">Device Setup Key (Shown on OLED &rarr; System Info)</label>
      <input id="pin" type="text" maxlength="12" placeholder="8-character Device Key" autocomplete="off">
    </div>

    <button class="btn" id="connBtn" onclick="connectWifi()">Save &amp; Connect</button>
    <div class="msg" id="statusBox"></div>
  </div>

  <div class="foot">
    Offline-first local metering works with or without internet.<br>
    <a href="/dashboard">Open Local Energy Dashboard</a>
  </div>
</div>

<script>
let isLanMode = false;
let pollTimer = null;

function togglePass(){
  const p = document.getElementById('pass');
  const b = document.getElementById('togglePw');
  if(p.type === 'password'){ p.type = 'text'; b.textContent = 'Hide'; }
  else { p.type = 'password'; b.textContent = 'Show'; }
}

function showMsg(type, html){
  const box = document.getElementById('statusBox');
  box.className = 'msg show ' + type;
  box.innerHTML = html;
}

function bars(rssi){
  if(rssi >= -55) return 'Excellent (' + rssi + ' dBm)';
  if(rssi >= -67) return 'Good (' + rssi + ' dBm)';
  if(rssi >= -78) return 'Fair (' + rssi + ' dBm)';
  return 'Weak (' + rssi + ' dBm)';
}

async function loadState(){
  try{
    const r = await fetch('/api/wifi/status');
    const d = await r.json();
    isLanMode = (d.state === 'connected' && !d.apActive);
    document.getElementById('pinWrap').style.display = isLanMode ? 'block' : 'none';
    if(d.state === 'connected'){
      document.getElementById('modeBadge').textContent = 'Connected: ' + d.ssid + ' (' + d.ip + ')';
      if(d.ssid && !document.getElementById('ssid').value) document.getElementById('ssid').value = d.ssid;
    } else {
      document.getElementById('modeBadge').textContent = 'Setup Portal (192.168.4.1)';
    }
  }catch(e){}
}

async function scanNets(){
  const btn = document.getElementById('scanBtn');
  btn.disabled = true; btn.textContent = 'Scanning...';
  try{
    const r = await fetch('/api/wifi/scan');
    const d = await r.json();
    if(d.scanning){
      setTimeout(scanNets, 1200);
      return;
    }
    const list = document.getElementById('netList');
    if(!d.networks || d.networks.length === 0){
      list.innerHTML = '<div class="net"><span class="net-meta">No 2.4 GHz networks found. Tap Scan to retry.</span></div>';
    } else {
      list.innerHTML = '';
      d.networks.forEach(n => {
        const div = document.createElement('div');
        div.className = 'net';
        div.innerHTML = '<div><div class="net-name">' + esc(n.ssid) + '</div><div class="net-meta">' + bars(n.rssi) + '</div></div>'
                      + '<div class="net-meta">' + (n.secure ? '&#128274; WPA' : 'Open') + '</div>';
        div.onclick = () => {
          document.querySelectorAll('.net').forEach(el => el.classList.remove('sel'));
          div.classList.add('sel');
          document.getElementById('ssid').value = n.ssid;
          document.getElementById('pass').focus();
        };
        list.appendChild(div);
      });
    }
  }catch(e){
    document.getElementById('netList').innerHTML = '<div class="net"><span class="net-meta">Scan error. Retry.</span></div>';
  }
  btn.disabled = false; btn.textContent = 'Scan';
}

function esc(s){
  return s.replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
}

async function connectWifi(){
  const ssid = document.getElementById('ssid').value.trim();
  const pass = document.getElementById('pass').value;
  const pin  = document.getElementById('pin').value.trim().toUpperCase();
  if(!ssid){ showMsg('err', 'Please select or enter a Wi-Fi network name (SSID).'); return; }
  if(isLanMode && !pin){ showMsg('err', 'Enter the 8-character Device Setup Key shown on CATALYST System Info.'); return; }

  const btn = document.getElementById('connBtn');
  btn.disabled = true;
  showMsg('info', '<span class="spin"></span>Connecting to <b>' + esc(ssid) + '</b>... Please wait up to 15 seconds.');

  const body = new URLSearchParams();
  body.append('ssid', ssid);
  body.append('password', pass);
  if(pin) body.append('pin', pin);

  try{
    const r = await fetch('/api/wifi/connect', { method:'POST', body });
    const d = await r.json();
    if(!r.ok || !d.ok){
      showMsg('err', esc(d.reason || 'Unable to start connection.'));
      btn.disabled = false;
      return;
    }
    if(pollTimer) clearInterval(pollTimer);
    pollTimer = setInterval(pollConnectProgress, 1200);
  }catch(e){
    showMsg('err', 'Request failed. Confirm you are still connected to CATALYST-Setup.');
    btn.disabled = false;
  }
}

async function pollConnectProgress(){
  try{
    const r = await fetch('/api/wifi/status');
    const d = await r.json();
    if(d.state === 'connecting'){
      showMsg('info', '<span class="spin"></span>Associating with <b>' + esc(d.ssid) + '</b> and requesting IP address...');
    } else if(d.state === 'connected'){
      clearInterval(pollTimer);
      document.getElementById('connBtn').disabled = false;
      showMsg('ok',
        '<b>Connected to ' + esc(d.ssid) + '!</b><br>' +
        'Assigned Local IP: <b>' + esc(d.ip) + '</b><br>' +
        'Switch your phone back to your home Wi-Fi and open:<br>' +
        '&bull; <a href="http://catalyst.local">http://catalyst.local</a><br>' +
        '&bull; <a href="http://' + esc(d.ip) + '">http://' + esc(d.ip) + '</a>'
      );
      loadState();
    } else if(d.state === 'failed'){
      clearInterval(pollTimer);
      document.getElementById('connBtn').disabled = false;
      showMsg('err', '<b>Connection Failed:</b> ' + esc(d.reason || 'Check password and try again.'));
    }
  }catch(e){}
}

loadState();
scanNets();
</script>
</body>
</html>)rawliteral";

// ============================================================================
// LOCAL LAN DASHBOARD PAGE (PROGMEM - SERVED AT http://catalyst.local/)
// ============================================================================
static const char LOCAL_DASHBOARD_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>CATALYST Local Monitor</title>
<style>
  :root{--bg:#0b1220;--card:#131c31;--line:#24324d;--pri:#10b981;--txt:#f1f5f9;--sub:#94a3b8}
  *{box-sizing:border-box;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif}
  body{margin:0;background:var(--bg);color:var(--txt);padding:16px;display:flex;justify-content:center}
  .wrap{width:100%;max-width:480px}
  .top{display:flex;justify-content:space-between;align-items:center;margin-bottom:14px}
  .logo{font-size:20px;font-weight:800;letter-spacing:1.5px;color:var(--pri)}
  .pill{font-size:11px;padding:4px 9px;border-radius:999px;background:#052e16;border:1px solid #15803d;color:#bbf7d0}
  .card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:16px;margin-bottom:12px}
  .hero{font-size:34px;font-weight:800;margin:4px 0}
  .lbl{font-size:12px;color:var(--sub)}
  .grid{display:grid;grid-template-columns:1fr 1fr;gap:10px}
  .stat{background:#0b1220;border:1px solid var(--line);border-radius:10px;padding:10px}
  .stat b{display:block;font-size:16px;margin-top:2px}
  .nav{display:flex;gap:8px;margin-top:10px}
  .nav a{flex:1;text-align:center;text-decoration:none;padding:10px;border-radius:10px;background:#1e293b;border:1px solid var(--line);color:var(--txt);font-size:13px;font-weight:600}
</style>
</head>
<body>
<div class="wrap">
  <div class="top">
    <div class="logo">CATALYST</div>
    <div class="pill" id="netPill">LOCAL WI-FI</div>
  </div>
  <div class="card">
    <div class="lbl">CURRENT BILLING CYCLE</div>
    <div class="hero" id="billVal">&#8369;0.00</div>
    <div class="lbl" id="livePower">Live Load: -- W &bull; Today: &#8369;0.00</div>
  </div>
  <div class="card">
    <div class="grid">
      <div class="stat"><span class="lbl">Voltage / Current</span><b id="viVal">-- V / -- A</b></div>
      <div class="stat"><span class="lbl">Power Factor / Freq</span><b id="pfVal">-- / -- Hz</b></div>
      <div class="stat"><span class="lbl">Previous Bill</span><b id="prevVal">--</b></div>
      <div class="stat"><span class="lbl">Tariff Rate</span><b id="rateVal">&#8369;12.00/kWh</b></div>
    </div>
    <div class="nav">
      <a href="/wifi">Change Wi-Fi Network</a>
      <a href="/api/status">JSON API</a>
    </div>
  </div>
</div>
<script>
async function refresh(){
  try{
    const r = await fetch('/api/status');
    const d = await r.json();
    document.getElementById('billVal').innerHTML = '&#8369;' + d.currBillPhp.toFixed(2);
    document.getElementById('livePower').innerHTML = 'Live Load: ' + d.watts.toFixed(0) + ' W &bull; Today: &#8369;' + d.todayCostPhp.toFixed(2) + ' (' + d.todayKwh.toFixed(2) + ' kWh)';
    document.getElementById('viVal').textContent = d.vRms.toFixed(1) + ' V / ' + d.iRms.toFixed(2) + ' A';
    document.getElementById('pfVal').textContent = d.pf.toFixed(2) + ' / ' + d.hz.toFixed(1) + ' Hz';
    document.getElementById('prevVal').innerHTML = d.hasPrevBill ? ('&#8369;' + d.prevBillPhp.toFixed(2)) : '--';
    document.getElementById('rateVal').innerHTML = '&#8369;' + d.ratePhpPerKwh.toFixed(2) + '/kWh';
    document.getElementById('netPill').textContent = d.ip + ' (catalyst.local)';
  }catch(e){}
}
refresh();
setInterval(refresh, 2000);
</script>
</body>
</html>)rawliteral";

// ============================================================================
// WI-FI MODE HELPERS (SOFTAP, STATION, MDNS)
// ============================================================================
static void startMdnsService() {
  if (mdnsStarted) return;
  if (MDNS.begin(MDNS_HOSTNAME)) {
    MDNS.addService("http", "tcp", HTTP_SERVER_PORT);
    MDNS.addServiceTxt("http", "tcp", "device", "CATALYST");
    MDNS.addServiceTxt("http", "tcp", "version", "2.0");
    mdnsStarted = true;
    Serial.println("{\"mdns\":\"http://catalyst.local\"}");
  }
}

static void stopMdnsService() {
  if (!mdnsStarted) return;
  MDNS.end();
  mdnsStarted = false;
}

static void startSoftApPortal(bool keepStaForRetry) {
  (void)keepStaForRetry;
  IPAddress apIp(192, 168, 4, 1);
  IPAddress gateway(192, 168, 4, 1);
  IPAddress subnet(255, 255, 255, 0);

  // Use WIFI_AP_STA so the setup portal can scan routers while hosting SoftAP
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(SOFTAP_SSID, deviceSetupKey);
  delay(100);
  WiFi.softAPConfig(apIp, gateway, subnet);

  dnsServer.start(DNS_SERVER_PORT, "*", apIp);
  softApActive = true;

  // Trigger initial async scan so the portal has networks ready immediately
  WiFi.scanDelete();
  WiFi.scanNetworks(true);
  scanInProgress = true;

  Serial.printf("{\"softap\":\"%s\",\"ip\":\"192.168.4.1\",\"setupKey\":\"%s\"}\n",
                SOFTAP_SSID, deviceSetupKey);
}

static void stopSoftApPortal() {
  if (!softApActive) return;
  dnsServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  softApActive = false;
  apShutdownAtMs = 0;
  Serial.println("{\"softap\":\"STOPPED\"}");
}

static void beginStaConnection(const char *ssid, const char *pass, bool keepApOpen) {
  WiFi.mode(keepApOpen ? WIFI_AP_STA : WIFI_STA);
  WiFi.setHostname(MDNS_HOSTNAME);
  if (strlen(pass) > 0) {
    WiFi.begin(ssid, pass);
  } else {
    WiFi.begin(ssid);
  }
  wifiProvState = WIFI_PROV_CONNECTING;
  connectAttemptStart = millis();
  snprintf(wifiStatusReason, sizeof(wifiStatusReason), "Connecting to router...");
  Serial.printf("{\"wifi\":\"CONNECTING\",\"ssid\":\"%s\"}\n", ssid);
}

void forceSoftApSetupMode() {
  consecutiveFails = 0;
  userInitiatedConnect = false;
  wifiProvState = WIFI_PROV_SETUP_AP;
  snprintf(wifiStatusReason, sizeof(wifiStatusReason), "Setup Portal Enabled");
  startSoftApPortal(strlen(savedSsid) > 0);
}

void disableSoftApSetupMode() {
  stopSoftApPortal();
  if (strlen(savedSsid) > 0) {
    if (WiFi.status() == WL_CONNECTED) {
      wifiConnected = true;
      wifiProvState = WIFI_PROV_CONNECTED;
      snprintf(wifiStatusReason, sizeof(wifiStatusReason), "Connected");
    } else {
      wifiConnected = false;
      wifiProvState = WIFI_PROV_RECONNECTING;
      nextReconnectMs = millis();
      snprintf(wifiStatusReason, sizeof(wifiStatusReason), "Reconnecting to router...");
    }
  } else {
    wifiConnected = false;
    wifiProvState = WIFI_PROV_SETUP_AP;
    snprintf(wifiStatusReason, sizeof(wifiStatusReason), "Wifi Portal Off");
  }
}

bool provisionWifiFromBle(const char *ssid, const char *pass, const char *pin, char *errOut, size_t errSize) {
  if (!ssid || strlen(ssid) == 0 || strlen(ssid) > 32) {
    if (errOut) snprintf(errOut, errSize, "SSID must be 1-32 chars");
    return false;
  }
  if (pass && strlen(pass) > 64) {
    if (errOut) snprintf(errOut, errSize, "Password too long");
    return false;
  }

  // Require Device Setup Key (from System Info) to authorize BLE Wi-Fi writes
  String p = pin ? String(pin) : "";
  p.trim();
  p.toUpperCase();
  if (p != String(deviceSetupKey)) {
    if (errOut) snprintf(errOut, errSize, "Invalid Device Setup Key");
    return false;
  }

  snprintf(savedSsid, sizeof(savedSsid), "%s", ssid);
  snprintf(savedPass, sizeof(savedPass), "%s", pass ? pass : "");

  prefs.putString("wifi_ssid", savedSsid);
  prefs.putString("wifi_pass", savedPass);

  consecutiveFails = 0;
  userInitiatedConnect = true;

  // Zero-switch: connect STA directly without forcing phone onto CATALYST-Setup SoftAP
  beginStaConnection(savedSsid, savedPass, softApActive);
  Serial.printf("{\"ble_wifi_prov\":\"CONNECTING\",\"ssid\":\"%s\"}\n", savedSsid);
  return true;
}

bool forgetWifiFromBle(const char *pin, char *errOut, size_t errSize) {
  String p = pin ? String(pin) : "";
  p.trim();
  p.toUpperCase();
  if (p != String(deviceSetupKey)) {
    if (errOut) snprintf(errOut, errSize, "Invalid Device Setup Key");
    return false;
  }

  prefs.remove("wifi_ssid");
  prefs.remove("wifi_pass");
  savedSsid[0] = '\0';
  savedPass[0] = '\0';
  WiFi.disconnect(true);
  wifiConnected = false;
  stopMdnsService();
  snprintf(localIpStr, sizeof(localIpStr), "0.0.0.0");
  forceSoftApSetupMode();
  return true;
}

// ============================================================================
// HTTP HANDLERS: CAPTIVE PORTAL, WI-FI PROVISIONING & LOCALSYNC REST API
// ============================================================================
static void sendJsonCorsHeaders() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
}

static void handleRootPage() {
  if (softApActive && wifiProvState != WIFI_PROV_CONNECTED) {
    server.send_P(200, "text/html", WIFI_PORTAL_HTML);
  } else {
    server.send_P(200, "text/html", LOCAL_DASHBOARD_HTML);
  }
}

static void handleWifiConfigPage() {
  server.send_P(200, "text/html", WIFI_PORTAL_HTML);
}

static void handleDashboardPage() {
  server.send_P(200, "text/html", LOCAL_DASHBOARD_HTML);
}

static void handleCaptiveRedirect() {
  if (softApActive) {
    server.sendHeader("Location", "http://192.168.4.1/", true);
    server.send(302, "text/plain", "");
  } else {
    server.send(204, "text/plain", "");
  }
}

static void handleNotFound() {
  if (softApActive) {
    server.sendHeader("Location", "http://192.168.4.1/", true);
    server.send(302, "text/plain", "");
  } else {
    sendJsonCorsHeaders();
    server.send(404, "application/json", "{\"error\":\"not_found\"}");
  }
}

static void jsonEscape(const char *src, char *dst, size_t dstSize) {
  size_t p = 0;
  for (size_t i = 0; src[i] != '\0' && p + 2 < dstSize; i++) {
    char c = src[i];
    if (c == '"' || c == '\\') {
      dst[p++] = '\\';
      dst[p++] = c;
    } else if ((uint8_t)c >= 0x20) {
      dst[p++] = c;
    }
  }
  dst[p] = '\0';
}

static void handleApiWifiScan() {
  sendJsonCorsHeaders();
  int16_t n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) {
    server.send(200, "application/json", "{\"scanning\":true,\"networks\":[]}");
    return;
  }
  if (n < 0) {
    if (!scanInProgress) {
      WiFi.scanNetworks(true);
      scanInProgress = true;
    }
    server.send(200, "application/json", "{\"scanning\":true,\"networks\":[]}");
    return;
  }

  scanInProgress = false;
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "application/json", "");
  server.sendContent("{\"scanning\":false,\"networks\":[");

  // Deduplicate identical SSIDs (mesh/dual-AP) keeping strongest RSSI
  bool first = true;
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (s.length() == 0) continue;
    int32_t rssi = WiFi.RSSI(i);

    bool dupWithStronger = false;
    for (int j = 0; j < n; j++) {
      if (i == j) continue;
      if (WiFi.SSID(j) == s) {
        if (WiFi.RSSI(j) > rssi || (WiFi.RSSI(j) == rssi && j < i)) {
          dupWithStronger = true;
          break;
        }
      }
    }
    if (dupWithStronger) continue;

    char escSsid[80];
    jsonEscape(s.c_str(), escSsid, sizeof(escSsid));
    bool secure = (WiFi.encryptionType(i) != WIFI_AUTH_OPEN);

    char item[140];
    snprintf(item, sizeof(item), "%s{\"ssid\":\"%s\",\"rssi\":%ld,\"secure\":%s}",
             first ? "" : ",", escSsid, (long)rssi, secure ? "true" : "false");
    server.sendContent(item);
    first = false;
  }

  server.sendContent("]}");
  server.sendContent("");
  WiFi.scanDelete();
}

static void handleApiWifiStatus() {
  sendJsonCorsHeaders();
  const char *stateStr = "setup";
  if (wifiProvState == WIFI_PROV_CONNECTING)        stateStr = "connecting";
  else if (wifiProvState == WIFI_PROV_CONNECTED)    stateStr = "connected";
  else if (wifiProvState == WIFI_PROV_RECONNECTING) stateStr = "reconnecting";
  else if (wifiProvState == WIFI_PROV_FAILED_AP)    stateStr = "failed";

  char escSsid[80], escReason[110];
  jsonEscape(savedSsid, escSsid, sizeof(escSsid));
  jsonEscape(wifiStatusReason, escReason, sizeof(escReason));

  char buf[340];
  snprintf(buf, sizeof(buf),
           "{\"state\":\"%s\",\"ssid\":\"%s\",\"ip\":\"%s\",\"apActive\":%s,\"apIp\":\"192.168.4.1\",\"hostname\":\"catalyst.local\",\"reason\":\"%s\"}",
           stateStr, escSsid, localIpStr, softApActive ? "true" : "false", escReason);
  server.send(200, "application/json", buf);
}

static void handleApiWifiConnect() {
  sendJsonCorsHeaders();
  if (!server.hasArg("ssid")) {
    server.send(400, "application/json", "{\"ok\":false,\"reason\":\"Missing SSID\"}");
    return;
  }

  String newSsid = server.arg("ssid");
  String newPass = server.hasArg("password") ? server.arg("password") : "";
  newSsid.trim();

  if (newSsid.length() == 0 || newSsid.length() > 32) {
    server.send(400, "application/json", "{\"ok\":false,\"reason\":\"SSID must be 1-32 characters\"}");
    return;
  }
  if (newPass.length() > 64) {
    server.send(400, "application/json", "{\"ok\":false,\"reason\":\"Password too long\"}");
    return;
  }

  // Require Device Setup Key when changing Wi-Fi over the household LAN
  if (!softApActive) {
    String pin = server.hasArg("pin") ? server.arg("pin") : "";
    pin.trim();
    pin.toUpperCase();
    if (pin != String(deviceSetupKey)) {
      server.send(403, "application/json", "{\"ok\":false,\"reason\":\"Invalid Device Setup Key\"}");
      return;
    }
  }

  snprintf(savedSsid, sizeof(savedSsid), "%s", newSsid.c_str());
  snprintf(savedPass, sizeof(savedPass), "%s", newPass.c_str());

  // Persist household credentials in ESP32 NVS Flash (never logged to Serial)
  prefs.putString("wifi_ssid", savedSsid);
  prefs.putString("wifi_pass", savedPass);

  consecutiveFails = 0;
  userInitiatedConnect = true;

  // Keep SoftAP active while testing STA so the smartphone can read the result
  if (!softApActive) {
    startSoftApPortal(true);
  }
  beginStaConnection(savedSsid, savedPass, true);

  Serial.printf("{\"wifi_prov\":\"CONNECTING\",\"ssid\":\"%s\"}\n", savedSsid);
  server.send(200, "application/json", "{\"ok\":true,\"state\":\"connecting\"}");
}

static void handleApiWifiForget() {
  sendJsonCorsHeaders();
  if (!softApActive) {
    String pin = server.hasArg("pin") ? server.arg("pin") : "";
    pin.trim();
    pin.toUpperCase();
    if (pin != String(deviceSetupKey)) {
      server.send(403, "application/json", "{\"ok\":false,\"reason\":\"Invalid Device Setup Key\"}");
      return;
    }
  }

  prefs.remove("wifi_ssid");
  prefs.remove("wifi_pass");
  savedSsid[0] = '\0';
  savedPass[0] = '\0';
  WiFi.disconnect(true);
  wifiConnected = false;
  stopMdnsService();
  snprintf(localIpStr, sizeof(localIpStr), "0.0.0.0");

  forceSoftApSetupMode();
  server.send(200, "application/json", "{\"ok\":true,\"state\":\"setup\"}");
}

// ============================================================================
// LOCALSYNC API: GET /api/status, GET /api/history, POST /api/settings
// ============================================================================
static void handleApiStatus() {
  sendJsonCorsHeaders();

  char buf[1150];
  int off = snprintf(buf, sizeof(buf),
    "{\"device\":\"CATALYST\",\"version\":\"2.0\","
    "\"wifiConnected\":%s,\"ip\":\"%s\",\"hostname\":\"catalyst.local\","
    "\"vRms\":%.1f,\"iRms\":%.2f,\"watts\":%.1f,\"va\":%.1f,\"pf\":%.2f,\"hz\":%.1f,\"thd\":%.1f,"
    "\"todayKwh\":%.4f,\"todayCostPhp\":%.2f,"
    "\"currBillKwh\":%.4f,\"currBillPhp\":%.2f,\"prevBillPhp\":%.2f,\"hasPrevBill\":%s,"
    "\"ratePhpPerKwh\":%.4f,\"dailyBudgetPhp\":%.2f,"
    "\"trackMode\":%u,\"billDay\":%u,\"intervalDays\":%u,\"cloudSyncEnabled\":%s,"
    "\"recognizedCount\":%d,\"unknownLoadWatts\":%.1f,\"appliances\":[",
    wifiConnected ? "true" : "false",
    localIpStr,
    vRms, iRms, realWatts, apparentVA, powerFactor, gridFreqHz, thdPct,
    todayKwh, todayCostPhp,
    currBillKwh, getCurrentBillPhp(), prevBillPhp, hasPrevBill ? "true" : "false",
    ratePhpPerKwh, dailyBudgetPhp,
    trackMode, billDay, intervalDays, cloudSyncEnabled ? "true" : "false",
    recognizedCount, unknownLoadWatts
  );

  bool firstApp = true;
  for (int i = 0; i < MAX_APPLIANCES && off < (int)sizeof(buf) - 100; i++) {
    if (!appliances[i].active) continue;
    off += snprintf(buf + off, sizeof(buf) - off,
                    "%s{\"name\":\"%s\",\"watts\":%.1f,\"confidence\":%u}",
                    firstApp ? "" : ",",
                    appliances[i].name,
                    appliances[i].watts,
                    appliances[i].confidence);
    firstApp = false;
  }

  snprintf(buf + off, sizeof(buf) - off, "]}");
  server.send(200, "application/json", buf);
}

static void handleApiHistory() {
  sendJsonCorsHeaders();
  String range = server.hasArg("range") ? server.arg("range") : "daily";
  uint32_t limit = server.hasArg("limit") ? (uint32_t)server.arg("limit").toInt() : 168;
  if (limit == 0 || limit > 1000) limit = 168;

  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "application/json", "");

  if (range == "hourly") {
    uint32_t total = getHourlyRecordCount();
    uint32_t start = (total > limit) ? (total - limit) : 0;
    server.sendContent("{\"range\":\"hourly\",\"records\":[");
    bool first = true;
    HourlyRecord rec;
    for (uint32_t i = start; i < total; i++) {
      if (!readHourlyRecordAt(i, rec)) continue;
      const char *appName = (rec.topApplianceIdx < MAX_APPLIANCES)
                            ? appliances[rec.topApplianceIdx].name : "Unknown";
      char row[160];
      snprintf(row, sizeof(row),
               "%s{\"epoch\":%lld,\"kwh\":%.4f,\"costPhp\":%.2f,\"peakW\":%.1f,\"topApp\":\"%s\"}",
               first ? "" : ",", (long long)rec.epoch, rec.kwh, rec.costPhp, rec.peakWatts, appName);
      server.sendContent(row);
      first = false;
    }
    server.sendContent("]}");
  } else {
    uint32_t total = getDailyRecordCount();
    uint32_t start = (total > limit) ? (total - limit) : 0;
    server.sendContent("{\"range\":\"daily\",\"records\":[");
    bool first = true;
    DailyRecord rec;
    for (uint32_t i = start; i < total; i++) {
      if (!readDailyRecordAt(i, rec)) continue;
      char row[140];
      snprintf(row, sizeof(row),
               "%s{\"ymd\":%ld,\"epoch\":%lld,\"kwh\":%.4f,\"costPhp\":%.2f,\"peakW\":%.1f}",
               first ? "" : ",", (long)rec.ymd, (long long)rec.epoch, rec.kwh, rec.costPhp, rec.peakWatts);
      server.sendContent(row);
      first = false;
    }
    server.sendContent("]}");
  }
  server.sendContent("");
}

static void handleApiSettings() {
  sendJsonCorsHeaders();
  bool changed = false;

  if (server.hasArg("epoch")) {
    time_t ep = (time_t)strtoll(server.arg("epoch").c_str(), nullptr, 10);
    if ((int64_t)ep >= MIN_VALID_EPOCH) {
      syncTimeFromEpoch(ep);
      checkMidnightAndRollover();
      changed = true;
    }
  }
  if (server.hasArg("rate")) {
    float r = server.arg("rate").toFloat();
    if (r > 0.0f && r <= 200.0f) {
      ratePhpPerKwh = r;
      todayCostPhp  = (float)(todayKwh * (double)ratePhpPerKwh);
      changed = true;
    }
  }
  if (server.hasArg("budget")) {
    float b = server.arg("budget").toFloat();
    if (b >= 0.0f && b <= 50000.0f) {
      dailyBudgetPhp   = b;
      budgetAlertMuted = false;
      changed = true;
    }
  }
  if (server.hasArg("billArrived") && server.arg("billArrived") == "1") {
    triggerBillArrived();
    changed = true;
  } else if (server.hasArg("trackMode")) {
    int tmMode = server.arg("trackMode").toInt();
    if (tmMode == TRACK_DAY_OF_MONTH && server.hasArg("billDay")) {
      setDayOfMonthMode((uint8_t)server.arg("billDay").toInt());
      changed = true;
    } else if (tmMode == TRACK_EVERY_N_DAYS && server.hasArg("intervalDays")) {
      setEveryNDaysMode((uint8_t)server.arg("intervalDays").toInt());
      changed = true;
    }
  }
  if (server.hasArg("cloudSyncEnabled")) {
    cloudSyncEnabled = (server.arg("cloudSyncEnabled") == "1" || server.arg("cloudSyncEnabled") == "true");
    changed = true;
  }

  if (changed) {
    saveAllBillingToNVS();
  }
  server.send(200, "application/json", "{\"ok\":true}");
}

static void registerHttpRoutes() {
  server.on("/", HTTP_GET, handleRootPage);
  server.on("/wifi", HTTP_GET, handleWifiConfigPage);
  server.on("/dashboard", HTTP_GET, handleDashboardPage);

  // Captive portal detection probes across iOS, Android, Windows, macOS
  server.on("/generate_204", HTTP_GET, handleCaptiveRedirect);
  server.on("/gen_204", HTTP_GET, handleCaptiveRedirect);
  server.on("/hotspot-detect.html", HTTP_GET, handleCaptiveRedirect);
  server.on("/library/test/success.html", HTTP_GET, handleCaptiveRedirect);
  server.on("/connecttest.txt", HTTP_GET, handleCaptiveRedirect);
  server.on("/ncsi.txt", HTTP_GET, handleCaptiveRedirect);
  server.on("/canonical.html", HTTP_GET, handleCaptiveRedirect);
  server.on("/success.txt", HTTP_GET, handleCaptiveRedirect);

  // Wi-Fi Provisioning endpoints
  server.on("/api/wifi/scan", HTTP_GET, handleApiWifiScan);
  server.on("/api/wifi/status", HTTP_GET, handleApiWifiStatus);
  server.on("/api/wifi/connect", HTTP_POST, handleApiWifiConnect);
  server.on("/api/wifi/forget", HTTP_POST, handleApiWifiForget);

  // LocalSync REST API endpoints
  server.on("/api/status", HTTP_GET, handleApiStatus);
  server.on("/api/history", HTTP_GET, handleApiHistory);
  server.on("/api/settings", HTTP_POST, handleApiSettings);

  server.onNotFound(handleNotFound);
  server.enableDelay(false);
  server.begin();
}

// ============================================================================
// PUBLIC LIFECYCLE & NON-BLOCKING STATE MACHINE
// ============================================================================
void initLocalSync() {
  generateDeviceSetupKey();
  WiFi.persistent(false); // We manage NVS cleanly via Preferences

  String s = prefs.getString("wifi_ssid", "");
  String p = prefs.getString("wifi_pass", "");
  snprintf(savedSsid, sizeof(savedSsid), "%s", s.c_str());
  snprintf(savedPass, sizeof(savedPass), "%s", p.c_str());

  // Initialize Wi-Fi (and LwIP TCP/IP stack) BEFORE calling server.begin()
  if (strlen(savedSsid) == 0) {
    wifiProvState = WIFI_PROV_SETUP_AP;
    snprintf(wifiStatusReason, sizeof(wifiStatusReason), "No saved network");
    startSoftApPortal(false);
  } else {
    beginStaConnection(savedSsid, savedPass, false);
  }

  registerHttpRoutes();
}

void localSyncTick(unsigned long nowMs) {
  if (softApActive) {
    dnsServer.processNextRequest();
  }
  server.handleClient();

  wl_status_t st = WiFi.status();

  switch (wifiProvState) {
    case WIFI_PROV_SETUP_AP:
      wifiConnected = false;
      break;

    case WIFI_PROV_CONNECTING:
      if (st == WL_CONNECTED) {
        wifiConnected = true;
        wifiProvState = WIFI_PROV_CONNECTED;
        consecutiveFails = 0;
        reconnectBackoffMs = WIFI_RECONNECT_BASE_MS;

        IPAddress ip = WiFi.localIP();
        snprintf(localIpStr, sizeof(localIpStr), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
        snprintf(wifiStatusReason, sizeof(wifiStatusReason), "Connected");
        startMdnsService();

        // Keep AP briefly after user-initiated connect so mobile browser reads success + IP
        if (softApActive) {
          apShutdownAtMs = userInitiatedConnect ? (nowMs + AP_GRACE_AFTER_CONNECT_MS) : (nowMs + 1000UL);
        }
        userInitiatedConnect = false;
        Serial.printf("{\"wifi\":\"CONNECTED\",\"ssid\":\"%s\",\"ip\":\"%s\"}\n", savedSsid, localIpStr);
      } else if (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL ||
                 (nowMs - connectAttemptStart >= WIFI_CONNECT_TIMEOUT_MS)) {
        wifiConnected = false;
        consecutiveFails++;

        if (st == WL_NO_SSID_AVAIL) {
          snprintf(wifiStatusReason, sizeof(wifiStatusReason), "Router SSID not found");
        } else if (st == WL_CONNECT_FAILED) {
          snprintf(wifiStatusReason, sizeof(wifiStatusReason), "Incorrect password or auth rejected");
        } else {
          snprintf(wifiStatusReason, sizeof(wifiStatusReason), "Connection timed out");
        }

        WiFi.disconnect(false);

        if (userInitiatedConnect || consecutiveFails >= WIFI_MAX_FAIL_BEFORE_AP) {
          // Restore SoftAP setup portal so owner can fix credentials or retry
          wifiProvState = WIFI_PROV_FAILED_AP;
          userInitiatedConnect = false;
          if (!softApActive) {
            startSoftApPortal(true);
          }
          nextReconnectMs = nowMs + WIFI_RECONNECT_MAX_MS;
          Serial.printf("{\"wifi\":\"PORTAL_FALLBACK\",\"reason\":\"%s\"}\n", wifiStatusReason);
        } else {
          wifiProvState = WIFI_PROV_RECONNECTING;
          nextReconnectMs = nowMs + reconnectBackoffMs;
          reconnectBackoffMs = min(WIFI_RECONNECT_MAX_MS, reconnectBackoffMs * 2UL);
        }
      }
      break;

    case WIFI_PROV_CONNECTED:
      if (st != WL_CONNECTED) {
        // Router connection dropped: enter non-blocking automatic reconnection
        wifiConnected = false;
        stopMdnsService();
        snprintf(localIpStr, sizeof(localIpStr), "0.0.0.0");
        wifiProvState = WIFI_PROV_RECONNECTING;
        nextReconnectMs = nowMs + WIFI_RECONNECT_BASE_MS;
        reconnectBackoffMs = WIFI_RECONNECT_BASE_MS;
        snprintf(wifiStatusReason, sizeof(wifiStatusReason), "Link lost, reconnecting...");
        Serial.println("{\"wifi\":\"LOST_RECONNECTING\"}");
      } else {
        wifiConnected = true;
        if (softApActive && apShutdownAtMs > 0 && nowMs >= apShutdownAtMs) {
          stopSoftApPortal();
        }
      }
      break;

    case WIFI_PROV_RECONNECTING:
      wifiConnected = false;
      if (strlen(savedSsid) == 0) {
        forceSoftApSetupMode();
      } else if (nowMs >= nextReconnectMs) {
        beginStaConnection(savedSsid, savedPass, softApActive);
      }
      break;

    case WIFI_PROV_FAILED_AP:
      wifiConnected = false;
      // Keep setup portal open for owner, while quietly retrying saved router every 30s
      if (strlen(savedSsid) > 0 && nowMs >= nextReconnectMs) {
        nextReconnectMs = nowMs + WIFI_RECONNECT_MAX_MS;
        WiFi.begin(savedSsid, savedPass);
      } else if (st == WL_CONNECTED) {
        wifiConnected = true;
        wifiProvState = WIFI_PROV_CONNECTED;
        consecutiveFails = 0;
        IPAddress ip = WiFi.localIP();
        snprintf(localIpStr, sizeof(localIpStr), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
        snprintf(wifiStatusReason, sizeof(wifiStatusReason), "Connected");
        startMdnsService();
        stopSoftApPortal();
      }
      break;
  }
}

void connectToHouseholdWiFi(const char *ssid, const char *pass) {
  if (!ssid || strlen(ssid) == 0) return;
  snprintf(savedSsid, sizeof(savedSsid), "%s", ssid);
  snprintf(savedPass, sizeof(savedPass), "%s", pass ? pass : "");
  prefs.putString("wifi_ssid", savedSsid);
  prefs.putString("wifi_pass", savedPass);
  consecutiveFails = 0;
  userInitiatedConnect = true;
  beginStaConnection(savedSsid, savedPass, softApActive);
}