#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <Update.h>
#include <PubSubClient.h>
#include "soc/soc.h"
#include "soc/rtc_cntl_reg.h"

WebServer server(80);
Preferences preferences;
WiFiClient espClient;
PubSubClient mqttClient(espClient);

// Giris ve Cikis Pinleri
const int inPins[4]  = {34, 35, 32, 33};
const int outPins[4] = {25, 26, 27, 14};
bool outStates[4]    = {false, false, false, false};
int lastInStates[4]  = {-1, -1, -1, -1};

// Kalici Ayarlar
String cfgDeviceName = "Mese-IoT-01";
String cfgWifiSsid   = "";
String cfgWifiPass   = "";
String cfgMqttHost   = "";
int    cfgMqttPort   = 1883;
String cfgMqttUser   = "";
String cfgMqttPass   = "";
String cfgMqttTopic  = "mese/iot/device1";
bool   cfgMqttEn     = false;

unsigned long lastMqttReconnectAttempt = 0;
unsigned long lastMqttPublish = 0;

// Personel ve Log Yapilari
struct Person {
  String name;
  String cardId;
  String dept;
};

#define MAX_PERSON 15
Person personList[MAX_PERSON];
int personCount = 0;

#define MAX_LOGS 25
String sysLogs[MAX_LOGS];
int sysLogCount = 0;

String pLogs[MAX_LOGS];
int pLogCount = 0;

String getUptimeStr() {
  unsigned long sec = millis() / 1000;
  unsigned long min = sec / 60;
  unsigned long hr  = min / 60;
  return String(hr) + "s " + String(min % 60) + "d " + String(sec % 60) + "sn";
}

void addSysLog(String msg) {
  String entry = "[" + getUptimeStr() + "] " + msg;
  if (sysLogCount < MAX_LOGS) {
    sysLogs[sysLogCount++] = entry;
  } else {
    for (int i = 1; i < MAX_LOGS; i++) sysLogs[i - 1] = sysLogs[i];
    sysLogs[MAX_LOGS - 1] = entry;
  }
}

void addPersonLog(String name, String cardId, String action) {
  String entry = "[" + getUptimeStr() + "] " + name + " (" + cardId + ") - " + action;
  if (pLogCount < MAX_LOGS) {
    pLogs[pLogCount++] = entry;
  } else {
    for (int i = 1; i < MAX_LOGS; i++) pLogs[i - 1] = pLogs[i];
    pLogs[MAX_LOGS - 1] = entry;
  }
}

String jsonEscape(String s) {
  s.replace("\\", "\\\\");
  s.replace("\"", "\\\"");
  return s;
}

void publishStatusMqtt() {
  if (!mqttClient.connected()) return;
  String payload = "{";
  payload += "\"device\":\"" + jsonEscape(cfgDeviceName) + "\",";
  payload += "\"uptime\":\"" + getUptimeStr() + "\",";
  payload += "\"in1\":" + String(digitalRead(inPins[0])) + ",";
  payload += "\"in2\":" + String(digitalRead(inPins[1])) + ",";
  payload += "\"in3\":" + String(digitalRead(inPins[2])) + ",";
  payload += "\"in4\":" + String(digitalRead(inPins[3])) + ",";
  payload += "\"q1\":" + String(outStates[0] ? 1 : 0) + ",";
  payload += "\"q2\":" + String(outStates[1] ? 1 : 0) + ",";
  payload += "\"q3\":" + String(outStates[2] ? 1 : 0) + ",";
  payload += "\"q4\":" + String(outStates[3] ? 1 : 0);
  payload += "}";
  mqttClient.publish((cfgMqttTopic + "/status").c_str(), payload.c_str());
}

// Disaridan MQTT uzerinden gelen komutlari isler
// Ornek Topic: mese/iot/device1/set  | Mesaj: Q1:1 veya Q1:0 veya Q2:TOGGLE
void mqttCallback(char* topic, byte* payload, unsigned int length) {
  String msg = "";
  for (unsigned int i = 0; i < length; i++) {
    msg += (char)payload[i];
  }
  msg.trim();
  msg.toUpperCase();
  addSysLog("MQTT Komut Alindi: " + msg);

  if (msg.startsWith("Q") && msg.length() >= 4 && msg.charAt(2) == ':') {
    int qIdx = msg.charAt(1) - '1';
    if (qIdx >= 0 && qIdx < 4) {
      String cmd = msg.substring(3);
      if (cmd == "1" || cmd == "ON") outStates[qIdx] = true;
      else if (cmd == "0" || cmd == "OFF") outStates[qIdx] = false;
      else if (cmd == "TOGGLE") outStates[qIdx] = !outStates[qIdx];

      digitalWrite(outPins[qIdx], outStates[qIdx] ? HIGH : LOW);
      addSysLog("MQTT ile Q" + String(qIdx + 1) + (outStates[qIdx] ? " ACILDI" : " KAPATILDI"));
      publishStatusMqtt();
    }
  }
}

bool reconnectMqtt() {
  String clientId = "MeseIoT-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  bool connected = false;
  if (cfgMqttUser.length() > 0) {
    connected = mqttClient.connect(clientId.c_str(), cfgMqttUser.c_str(), cfgMqttPass.c_str());
  } else {
    connected = mqttClient.connect(clientId.c_str());
  }

  if (connected) {
    addSysLog("MQTT Broker baglantisi kuruldu.");
    mqttClient.subscribe((cfgMqttTopic + "/set").c_str());
    publishStatusMqtt();
  }
  return connected;
}

void savePersonListToNVS() {
  preferences.begin("person-db", false);
  preferences.putInt("count", personCount);
  for (int i = 0; i < personCount; i++) {
    preferences.putString(("n" + String(i)).c_str(), personList[i].name);
    preferences.putString(("c" + String(i)).c_str(), personList[i].cardId);
    preferences.putString(("d" + String(i)).c_str(), personList[i].dept);
  }
  preferences.end();
}

void loadAllConfig() {
  preferences.begin("mese-cfg", true);
  cfgDeviceName = preferences.getString("devName", "Mese-IoT-01");
  cfgWifiSsid   = preferences.getString("ssid", "");
  cfgWifiPass   = preferences.getString("pass", "");
  cfgMqttHost   = preferences.getString("mHost", "");
  cfgMqttPort   = preferences.getInt("mPort", 1883);
  cfgMqttUser   = preferences.getString("mUser", "");
  cfgMqttPass   = preferences.getString("mPass", "");
  cfgMqttTopic  = preferences.getString("mTopic", "mese/iot/device1");
  cfgMqttEn     = preferences.getBool("mEn", false);
  preferences.end();

  preferences.begin("person-db", true);
  personCount = preferences.getInt("count", 0);
  if (personCount > MAX_PERSON) personCount = MAX_PERSON;
  for (int i = 0; i < personCount; i++) {
    personList[i].name   = preferences.getString(("n" + String(i)).c_str(), "");
    personList[i].cardId = preferences.getString(("c" + String(i)).c_str(), "");
    personList[i].dept   = preferences.getString(("d" + String(i)).c_str(), "");
  }
  preferences.end();
}

const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="tr">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>Mese IoT - Device Manager</title>
<style>
:root {
    --primary: #2563eb; --primary-dark: #1d4ed8; --navy: #0f172a; --navy-light: #1e293b;
    --text: #172033; --muted: #64748b; --background: #f5f7fb; --white: #ffffff;
    --border: #e2e8f0; --success: #16a34a; --danger: #dc2626; --warning: #d97706;
    --purple: #7c3aed; --radius: 14px; --shadow: 0 8px 28px rgba(15, 23, 42, 0.07);
}
* { box-sizing: border-box; }
html, body {
    margin: 0; padding: 0; min-height: 100%;
    font-family: Inter, "Segoe UI", Arial, sans-serif;
    background: var(--background); color: var(--text);
}
button, input, select { font-family: inherit; }
button { cursor: pointer; }
.topbar {
    height: 56px; padding: 0 28px; display: flex; align-items: center; gap: 25px;
    position: sticky; top: 0; z-index: 100; background: var(--primary); color: white;
    box-shadow: 0 4px 18px rgba(0, 0, 0, 0.12);
}
.brand { min-width: 205px; display: flex; align-items: center; gap: 11px; }
.brand-logo {
    width: 36px; height: 36px; border-radius: 9px; display: grid; place-items: center;
    background: rgba(255, 255, 255, 0.16); color: white;
}
.brand-text strong { display: block; font-size: 13px; letter-spacing: 0.3px; }
.brand-text span { display: block; margin-top: 2px; font-size: 9px; color: #dbeafe; letter-spacing: 0.8px; }
.main-menu { flex: 1; display: flex; align-items: center; justify-content: center; gap: 4px; flex-wrap: wrap; }
.menu-item {
    padding: 9px 13px; border: 0; border-radius: 8px; background: transparent;
    color: #dbeafe; font-size: 11.5px; transition: 0.2s;
}
.menu-item:hover { background: var(--navy-light); color: white; }
.menu-item.active { background: #1e40af; color: white; font-weight: 600; }
.connection-status { display: flex; align-items: center; gap: 7px; font-size: 11.5px; white-space: nowrap; }
.status-dot { width: 8px; height: 8px; border-radius: 50%; }
.status-dot.offline { background: #ef4444; }
.status-dot.online { background: #22c55e; box-shadow: 0 0 0 4px rgba(34, 197, 94, 0.25); }
.container { width: 100%; max-width: 1200px; margin: auto; padding: 35px 24px 70px; }
.page { display: none; animation: fadeIn 0.18s ease; }
.page.active { display: block; }
@keyframes fadeIn { from { opacity: 0; transform: translateY(4px); } to { opacity: 1; transform: translateY(0); } }
.page-header { display: flex; align-items: flex-end; justify-content: space-between; gap: 20px; margin-bottom: 25px; }
.eyebrow { color: var(--primary); font-size: 10px; font-weight: 700; letter-spacing: 1.5px; }
.page-header h1 { margin: 5px 0 6px; font-size: 29px; line-height: 1.15; letter-spacing: -0.7px; }
.page-header p { margin: 0; color: var(--muted); font-size: 13px; }
.device-badge {
    padding: 9px 15px; border: 1px solid var(--border); border-radius: 9px;
    background: white; font-size: 11px; min-width: 80px;
}
.device-badge span { display: block; color: var(--muted); margin-bottom: 3px; }
.dashboard-cards { display: grid; grid-template-columns: repeat(4, 1fr); gap: 15px; margin-bottom: 18px; }
.status-card {
    display: flex; align-items: center; gap: 14px; padding: 20px;
    background: white; border: 1px solid var(--border); border-radius: var(--radius); box-shadow: var(--shadow);
}
.status-icon { width: 44px; height: 44px; display: grid; place-items: center; border-radius: 11px; }
.wifi-icon { color: #2563eb; background: #eff6ff; }
.mqtt-icon { color: #059669; background: #ecfdf5; }
.firmware-icon { color: #7c3aed; background: #f5f3ff; }
.memory-icon { color: #d97706; background: #fffbeb; }
.status-card span { display: block; color: var(--muted); font-size: 10px; letter-spacing: 0.5px; }
.status-card strong { display: block; margin-top: 2px; font-size: 15px; }
.status-card small { display: block; margin-top: 2px; color: var(--muted); font-size: 11px; }
.two-column { display: grid; grid-template-columns: 1fr 1fr; gap: 18px; }
.panel {
    background: white; border: 1px solid var(--border); border-radius: var(--radius);
    box-shadow: var(--shadow); padding: 22px; margin-bottom: 18px;
}
.panel-header { display: flex; justify-content: space-between; align-items: center; margin-bottom: 18px; }
.panel-header h2 { margin: 4px 0 0; font-size: 18px; }
.info-list { display: grid; gap: 12px; }
.info-list div {
    display: flex; justify-content: space-between; padding: 10px 0;
    border-bottom: 1px solid #f1f5f9; font-size: 13px;
}
.info-list div:last-child { border-bottom: 0; }
.info-list span { color: var(--muted); }
.form-group { margin-bottom: 14px; }
.form-group label { display: block; font-size: 12px; font-weight: 600; margin-bottom: 6px; color: var(--text); }
.form-control {
    width: 100%; padding: 10px 13px; border: 1px solid var(--border); border-radius: 9px;
    font-size: 13px; color: var(--text); background: #f8fafc; outline: none; transition: 0.2s;
}
.form-control:focus { border-color: var(--primary); background: white; box-shadow: 0 0 0 3px rgba(37, 99, 235, 0.12); }
.btn { padding: 10px 16px; border: 0; border-radius: 9px; font-size: 12.5px; font-weight: 600; transition: 0.2s; }
.btn-primary { background: var(--primary); color: white; }
.btn-primary:hover { background: var(--primary-dark); }
.btn-outline { background: #eff6ff; color: var(--primary); }
.btn-outline:hover { background: #dbeafe; }
.btn-danger { background: #fee2e2; color: var(--danger); }
.btn-danger:hover { background: #fecaca; }
.btn-success { background: #dcfce7; color: var(--success); }
.relay-grid { display: grid; grid-template-columns: repeat(2, 1fr); gap: 12px; }
.relay-box {
    display: flex; justify-content: space-between; align-items: center;
    padding: 14px 16px; border: 1px solid var(--border); border-radius: 11px; background: #f8fafc;
}
.relay-box strong { display: block; font-size: 14px; }
.relay-box small { color: var(--muted); font-size: 11px; }
.wifi-list, .log-box { display: grid; gap: 8px; max-height: 280px; overflow-y: auto; }
.wifi-item {
    display: flex; justify-content: space-between; align-items: center;
    padding: 10px 14px; border: 1px solid var(--border); border-radius: 9px; font-size: 13px; cursor: pointer;
}
.wifi-item:hover { border-color: var(--primary); background: #f8fafc; }
.wifi-rssi { font-size: 11px; color: var(--muted); background: #f1f5f9; padding: 3px 8px; border-radius: 6px; }
table { width: 100%; border-collapse: collapse; font-size: 13px; }
th, td { text-align: left; padding: 11px 10px; border-bottom: 1px solid #f1f5f9; }
th { color: var(--muted); font-weight: 600; font-size: 11.5px; }
.log-line {
    padding: 8px 12px; background: #f8fafc; border: 1px solid #e2e8f0;
    border-radius: 8px; font-family: monospace; font-size: 12px; color: var(--navy);
}
.alert-box {
    margin-top: 12px; padding: 10px 14px; border-radius: 9px; font-size: 12.5px; display: none;
    background: #ecfdf5; color: #065f46; border: 1px solid #a7f3d0;
}
.hint-box {
    margin-top: 16px; padding: 12px 14px; border-radius: 9px; font-size: 12px;
    background: #f8fafc; border: 1px solid var(--border); color: var(--muted); line-height: 1.5;
}
@media (max-width: 1000px) {
    .topbar { gap: 12px; padding: 0 16px; }
    .brand { min-width: auto; }
    .dashboard-cards { grid-template-columns: repeat(2, 1fr); }
}
@media (max-width: 720px) {
    .dashboard-cards, .two-column, .relay-grid { grid-template-columns: 1fr; }
}
</style>
</head>
<body>

<header class="topbar">
    <div class="brand">
        <div class="brand-logo">
            <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">
                <rect x="4" y="4" width="16" height="16" rx="2" ry="2"></rect>
                <rect x="9" y="9" width="6" height="6"></rect>
                <line x1="9" y1="1" x2="9" y2="4"></line><line x1="15" y1="1" x2="15" y2="4"></line>
                <line x1="9" y1="20" x2="9" y2="23"></line><line x1="15" y1="20" x2="15" y2="23"></line>
                <line x1="20" y1="9" x2="23" y2="9"></line><line x1="20" y1="14" x2="23" y2="14"></line>
                <line x1="1" y1="9" x2="4" y2="9"></line><line x1="1" y1="14" x2="4" y2="14"></line>
            </svg>
        </div>
        <div class="brand-text">
            <strong>Mese IoT</strong>
            <span>Device Manager</span>
        </div>
    </div>

    <nav class="main-menu">
        <button class="menu-item active" onclick="openPage('genel', this)">Genel Bakış</button>
        <button class="menu-item" onclick="openPage('wifi', this)">WiFi</button>
        <button class="menu-item" onclick="openPage('mqtt', this)">MQTT</button>
        <button class="menu-item" onclick="openPage('cihaz', this)">Cihaz</button>
        <button class="menu-item" onclick="openPage('personel', this)">Personel</button>
        <button class="menu-item" onclick="openPage('personel-logs', this)">Personel Logs</button>
        <button class="menu-item" onclick="openPage('loglar', this)">Loglar</button>
        <button class="menu-item" onclick="openPage('firmware', this)">Firmware</button>
        <button class="menu-item" onclick="openPage('sistem', this)">Sistem</button>
    </nav>

    <div class="connection-status">
        <span id="connDot" class="status-dot offline"></span>
        <span id="connText">Bağlantı Yok</span>
    </div>
</header>

<main class="container">
    <!-- 1. GENEL BAKIŞ -->
    <section id="genel" class="page active">
        <div class="page-header">
            <div>
                <span class="eyebrow">CİHAZ YÖNETİMİ</span>
                <h1>Genel Bakış</h1>
                <p>IoT cihazınızın bağlantı ve sistem durumunu görüntüleyin.</p>
            </div>
            <div class="device-badge">
                <span>Cihaz</span>
                <strong id="badgeDevice">--</strong>
            </div>
        </div>

        <div class="dashboard-cards">
            <div class="status-card">
                <div class="status-icon wifi-icon">
                    <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
                        <circle cx="12" cy="12" r="9"></circle><circle cx="12" cy="12" r="3"></circle>
                    </svg>
                </div>
                <div><span>WiFi</span><strong id="cardWifi">--</strong><small id="cardWifiSub">--</small></div>
            </div>
            <div class="status-card">
                <div class="status-icon mqtt-icon">
                    <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
                        <polygon points="12 2 22 12 12 22 2 12 12 2"></polygon><circle cx="12" cy="12" r="2"></circle>
                    </svg>
                </div>
                <div><span>MQTT</span><strong id="cardMqtt">--</strong><small id="cardMqttSub">--</small></div>
            </div>
            <div class="status-card">
                <div class="status-icon firmware-icon">
                    <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
                        <circle cx="12" cy="12" r="3"></circle>
                        <path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 0 1 0 2.83 2 2 0 0 1-2.83 0l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 0 1-2 2 2 2 0 0 1-2-2v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 0 1-2.83 0 2 2 0 0 1 0-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 0 1-2-2 2 2 0 0 1 2-2h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 0 1 0-2.83 2 2 0 0 1 2.83 0l.06.06a1.65 1.65 0 0 0 1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 0 1 2-2 2 2 0 0 1 2 2v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 0 1 2.83 0 2 2 0 0 1 0 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82V9a1.65 1.65 0 0 0 1.51 1H21a2 2 0 0 1 2 2 2 2 0 0 1-2 2h-.09a1.65 1.65 0 0 0-1.51 1z"></path>
                    </svg>
                </div>
                <div><span>Firmware</span><strong id="cardFw">--</strong><small id="cardFwSub">--</small></div>
            </div>
            <div class="status-card">
                <div class="status-icon memory-icon">
                    <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
                        <rect x="4" y="4" width="16" height="16" rx="2"></rect><rect x="9" y="9" width="6" height="6"></rect>
                    </svg>
                </div>
                <div><span>Free Heap</span><strong id="cardHeap">--</strong><small>ESP32 RAM</small></div>
            </div>
        </div>

        <div class="two-column">
            <div class="panel">
                <div class="panel-header"><div><span class="eyebrow">NETWORK</span><h2>Ağ Bilgileri</h2></div></div>
                <div class="info-list">
                    <div><span>IP Adresi</span><strong id="netIp">--</strong></div>
                    <div><span>MAC Adresi</span><strong id="netMac">--</strong></div>
                    <div><span>Hostname</span><strong id="netHost">--</strong></div>
                    <div><span>WiFi Sinyali</span><strong id="netRssi">--</strong></div>
                    <div><span>Kanal</span><strong id="netCh">--</strong></div>
                </div>
            </div>
            <div class="panel">
                <div class="panel-header"><div><span class="eyebrow">SYSTEM</span><h2>Sistem Durumu</h2></div></div>
                <div class="info-list">
                    <div><span>Chip</span><strong id="sysChip">--</strong></div>
                    <div><span>CPU</span><strong id="sysCpu">--</strong></div>
                    <div><span>Flash</span><strong id="sysFlash">--</strong></div>
                    <div><span>IN1 Degeri</span><strong id="sysIn1">--</strong></div>
                    <div><span>IN2 Degeri</span><strong id="sysIn2">--</strong></div>
                    <div><span>IN3 Degeri</span><strong id="sysIn3">--</strong></div>
                    <div><span>IN4 Degeri</span><strong id="sysIn4">--</strong></div>
                    <div><span>Uptime</span><strong id="sysUptime">--</strong></div>
                </div>
            </div>
        </div>
    </section>

    <!-- 2. WIFI -->
    <section id="wifi" class="page">
        <div class="page-header">
            <div><span class="eyebrow">AĞ AYARLARI</span><h1>WiFi Yapılandırması</h1><p>Cihazın internete çıkacağı kablosuz ağı seçin veya kaydedin.</p></div>
        </div>
        <div class="two-column">
            <div class="panel">
                <div class="panel-header"><div><span class="eyebrow">BAĞLANTI</span><h2>Kablosuz Ağ Ayarları</h2></div></div>
                <div class="form-group"><label>WiFi Adı (SSID)</label><input type="text" id="wifiSsid" class="form-control" placeholder="Örn: Redmi Note 12"></div>
                <div class="form-group"><label>WiFi Şifresi</label><input type="password" id="wifiPass" class="form-control" placeholder="Ağ şifresi"></div>
                <button class="btn btn-primary" onclick="saveWifi()">Kaydet ve Bağlan</button>
                <div id="wifiAlert" class="alert-box">Ayarlar kaydedildi! Cihaz yeniden başlatılıyor...</div>
            </div>
            <div class="panel">
                <div class="panel-header">
                    <div><span class="eyebrow">TARAMA</span><h2>Çevredeki Ağlar</h2></div>
                    <button class="btn btn-outline" id="scanBtn" onclick="scanWifi()">Ağları Tara</button>
                </div>
                <div id="wifiList" class="wifi-list"><div style="color:var(--muted);font-size:13px;">Ağları listelemek için "Ağları Tara" butonuna basın.</div></div>
            </div>
        </div>
    </section>

    <!-- 3. MQTT -->
    <section id="mqtt" class="page">
        <div class="page-header">
            <div><span class="eyebrow">BULUT İLETİŞİMİ</span><h1>MQTT Ayarları</h1><p>Uzak sunucu ve broker bağlantı parametrelerini yapılandırın.</p></div>
        </div>
        <div class="two-column">
            <div class="panel">
                <div class="panel-header"><div><span class="eyebrow">BROKER</span><h2>MQTT Bağlantı Parametreleri</h2></div></div>
                <div class="form-group">
                    <label>MQTT Durumu</label>
                    <select id="mqttEn" class="form-control">
                        <option value="0">Devre Dışı</option>
                        <option value="1">Aktif</option>
                    </select>
                </div>
                <div class="two-column">
                    <div class="form-group"><label>Broker Adresi (Host / IP)</label><input type="text" id="mqttHost" class="form-control" placeholder="broker.hivemq.com"></div>
                    <div class="form-group"><label>Port</label><input type="number" id="mqttPort" class="form-control" value="1883"></div>
                </div>
                <div class="two-column">
                    <div class="form-group"><label>Kullanıcı Adı</label><input type="text" id="mqttUser" class="form-control" placeholder="Opsiyonel"></div>
                    <div class="form-group"><label>Şifre</label><input type="password" id="mqttPass" class="form-control" placeholder="Opsiyonel"></div>
                </div>
                <div class="form-group"><label>Ana Topic</label><input type="text" id="mqttTopic" class="form-control" value="mese/iot/device1"></div>
                <button class="btn btn-primary" onclick="saveMqtt()">Kaydet ve Bağlan</button>
                <div id="mqttAlert" class="alert-box">MQTT ayarları kaydedildi ve bağlantı başlatıldı.</div>
            </div>

            <div class="panel">
                <div class="panel-header"><div><span class="eyebrow">KULLANIM REHBERİ</span><h2>Uzaktan Kontrol Formatı</h2></div></div>
                <div class="info-list">
                    <div><span>Bağlantı Durumu</span><strong id="mqttConnBadge">--</strong></div>
                    <div><span>Veri Yayın Topic (Publish)</span><strong id="pubTopicView">mese/iot/device1/status</strong></div>
                    <div><span>Komut Dinleme Topic (Subscribe)</span><strong id="subTopicView">mese/iot/device1/set</strong></div>
                </div>
                <div class="hint-box">
                    <strong>Uzaktan Röle Kontrolü:</strong><br>
                    Telefonunuzdaki herhangi bir MQTT uygulamasından (örn. IoT MQTT Panel veya MQTTX) <code>[Ana Topic]/set</code> kanalına şu mesajları göndererek çıkışları kontrol edebilirsiniz:<br>
                    • <code>Q1:1</code> → 1. Çıkışı Açar<br>
                    • <code>Q1:0</code> → 1. Çıkışı Kapatır<br>
                    • <code>Q2:TOGGLE</code> → 2. Çıkışı Tersler
                </div>
            </div>
        </div>
    </section>

    <!-- 4. CİHAZ -->
    <section id="cihaz" class="page">
        <div class="page-header">
            <div><span class="eyebrow">DONANIM KONTROLÜ</span><h1>Cihaz ve Çıkış Yönetimi</h1><p>Cihaz kimliğini düzenleyin ve dijital çıkışları (Q1-Q4) kontrol edin.</p></div>
        </div>
        <div class="two-column">
            <div class="panel">
                <div class="panel-header"><div><span class="eyebrow">RÖLE / ÇIKIŞ</span><h2>Dijital Çıkış Kontrolü</h2></div></div>
                <div class="relay-grid">
                    <div class="relay-box"><div><strong>Çıkış 1 (Q1)</strong><small>GPIO 25</small></div><button id="btnQ1" class="btn btn-outline" onclick="toggleOut(0)">KAPALI</button></div>
                    <div class="relay-box"><div><strong>Çıkış 2 (Q2)</strong><small>GPIO 26</small></div><button id="btnQ2" class="btn btn-outline" onclick="toggleOut(1)">KAPALI</button></div>
                    <div class="relay-box"><div><strong>Çıkış 3 (Q3)</strong><small>GPIO 27</small></div><button id="btnQ3" class="btn btn-outline" onclick="toggleOut(2)">KAPALI</button></div>
                    <div class="relay-box"><div><strong>Çıkış 4 (Q4)</strong><small>GPIO 14</small></div><button id="btnQ4" class="btn btn-outline" onclick="toggleOut(3)">KAPALI</button></div>
                </div>
            </div>
            <div class="panel">
                <div class="panel-header"><div><span class="eyebrow">KİMLİK</span><h2>Cihaz Bilgisi</h2></div></div>
                <div class="form-group"><label>Cihaz Adı / Etiketi</label><input type="text" id="devNameInput" class="form-control" placeholder="Mese-IoT-01"></div>
                <button class="btn btn-primary" onclick="saveDevice()">Cihaz Adını Kaydet</button>
                <div id="devAlert" class="alert-box">Cihaz adı güncellendi.</div>
            </div>
        </div>
    </section>

    <!-- 5. PERSONEL -->
    <section id="personel" class="page">
        <div class="page-header">
            <div><span class="eyebrow">YETKİLENDİRME</span><h1>Personel Yönetimi</h1><p>Sisteme tanımlı kart sahipleri ve geçiş yetkilerini yönetin.</p></div>
        </div>
        <div class="two-column">
            <div class="panel">
                <div class="panel-header"><div><span class="eyebrow">YENİ KAYIT</span><h2>Personel Ekle</h2></div></div>
                <div class="form-group"><label>Ad Soyad</label><input type="text" id="pName" class="form-control" placeholder="Örn: Ahmet Yılmaz"></div>
                <div class="form-group"><label>Kart / RFID ID</label><input type="text" id="pCard" class="form-control" placeholder="Örn: A4-92-1F-08"></div>
                <div class="form-group"><label>Departman</label><input type="text" id="pDept" class="form-control" placeholder="Örn: Üretim / Ar-Ge"></div>
                <button class="btn btn-primary" onclick="addPerson()">Personeli Kaydet</button>
            </div>
            <div class="panel">
                <div class="panel-header"><div><span class="eyebrow">KAYITLI LİSTE</span><h2>Personeller</h2></div></div>
                <table>
                    <thead><tr><th>Ad Soyad</th><th>Kart ID</th><th>Bölüm</th><th>İşlem</th></tr></thead>
                    <tbody id="personTableBody"></tbody>
                </table>
            </div>
        </div>
    </section>

    <!-- 6. PERSONEL LOGS -->
    <section id="personel-logs" class="page">
        <div class="page-header">
            <div><span class="eyebrow">GEÇİŞ KAYITLARI</span><h1>Personel Logs</h1><p>Kart okutma ve personel giriş-çıkış hareketleri.</p></div>
            <button class="btn btn-danger" onclick="clearPersonLogs()">Kayıtları Temizle</button>
        </div>
        <div class="panel"><div id="personLogList" class="log-box"></div></div>
    </section>

    <!-- 7. LOGLAR -->
    <section id="loglar" class="page">
        <div class="page-header">
            <div><span class="eyebrow">SİSTEM GÜNLÜĞÜ</span><h1>Sistem Logları</h1><p>Cihaz olayları, bağlantı durumları ve donanım işlemleri.</p></div>
            <button class="btn btn-danger" onclick="clearSysLogs()">Logları Temizle</button>
        </div>
        <div class="panel"><div id="sysLogList" class="log-box"></div></div>
    </section>

    <!-- 8. FIRMWARE -->
    <section id="firmware" class="page">
        <div class="page-header">
            <div><span class="eyebrow">YAZILIM GÜNCELLEME</span><h1>Firmware (OTA)</h1><p>Cihaz yazılımını kablosuz olarak (.bin dosyası ile) güncelleyin.</p></div>
        </div>
        <div class="panel" style="max-width:560px;">
            <div class="panel-header"><div><span class="eyebrow">OTA UPLOAD</span><h2>Yeni Yazılım Yükle</h2></div></div>
            <p style="font-size:13px;color:var(--muted);margin-top:0;">Mevcut Sürüm: <strong>v1.0.0 (Mese IoT Core)</strong></p>
            <div class="form-group"><label>Firmware Dosyası (.bin)</label><input type="file" id="otaFile" accept=".bin" class="form-control"></div>
            <button class="btn btn-primary" onclick="uploadOta()">Güncellemeyi Başlat</button>
            <div id="otaStatus" style="margin-top:12px;font-size:13px;font-weight:600;color:var(--primary);"></div>
        </div>
    </section>

    <!-- 9. SİSTEM -->
    <section id="sistem" class="page">
        <div class="page-header">
            <div><span class="eyebrow">BAKIM VE YÖNETİM</span><h1>Sistem Ayarları</h1><p>Cihazı yeniden başlatın veya fabrika ayarlarına döndürün.</p></div>
        </div>
        <div class="two-column">
            <div class="panel">
                <div class="panel-header"><div><span class="eyebrow">GÜÇ YÖNETİMİ</span><h2>Yeniden Başlat</h2></div></div>
                <p style="font-size:13px;color:var(--muted);">Ağ ayarlarını veya donanımı tazelemek için cihazı güvenli şekilde yeniden başlatır.</p>
                <button class="btn btn-primary" onclick="rebootDevice()">Cihazı Yeniden Başlat</button>
            </div>
            <div class="panel">
                <div class="panel-header"><div><span class="eyebrow">SIFIRLAMA</span><h2>Fabrika Ayarları</h2></div></div>
                <p style="font-size:13px;color:var(--muted);">Kayıtlı WiFi, MQTT ve personel verilerinin tamamını kalıcı hafızadan siler.</p>
                <button class="btn btn-danger" onclick="factoryReset()">Fabrika Ayarlarına Sıfırla</button>
            </div>
        </div>
    </section>
</main>

<script>
let cfgLoaded = false;

function openPage(id, btn) {
    document.querySelectorAll('.page').forEach(p => p.classList.remove('active'));
    document.querySelectorAll('.menu-item').forEach(b => b.classList.remove('active'));
    document.getElementById(id).classList.add('active');
    btn.classList.add('active');
    if (id === 'personel') loadPersons();
    if (id === 'personel-logs') loadPersonLogs();
    if (id === 'loglar') loadSysLogs();
}

function updateStatus() {
    fetch('/api/status')
        .then(res => res.json())
        .then(data => {
            document.getElementById('connDot').className = 'status-dot online';
            document.getElementById('connText').innerText = 'Bağlı';

            document.getElementById('badgeDevice').innerText = data.devName;
            document.getElementById('cardWifi').innerText = data.wifi;
            document.getElementById('cardWifiSub').innerText = data.wifiSub;
            document.getElementById('cardMqtt').innerText = data.mqtt;
            document.getElementById('cardMqttSub').innerText = data.mqttSub;
            document.getElementById('cardFw').innerText = data.fw;
            document.getElementById('cardFwSub').innerText = data.fwSub;
            document.getElementById('cardHeap').innerText = data.heap;

            document.getElementById('netIp').innerText = data.ip;
            document.getElementById('netMac').innerText = data.mac;
            document.getElementById('netHost').innerText = data.host;
            document.getElementById('netRssi').innerText = data.rssi;
            document.getElementById('netCh').innerText = data.ch;

            document.getElementById('sysChip').innerText = data.chip;
            document.getElementById('sysCpu').innerText = data.cpu;
            document.getElementById('sysFlash').innerText = data.flash;
            document.getElementById('sysIn1').innerText = data.in1;
            document.getElementById('sysIn2').innerText = data.in2;
            document.getElementById('sysIn3').innerText = data.in3;
            document.getElementById('sysIn4').innerText = data.in4;
            document.getElementById('sysUptime').innerText = data.uptime;

            document.getElementById('mqttConnBadge').innerText = data.mqtt;
            document.getElementById('pubTopicView').innerText = (data.mqttTopic || 'mese/iot/device1') + '/status';
            document.getElementById('subTopicView').innerText = (data.mqttTopic || 'mese/iot/device1') + '/set';

            for (let i = 0; i < 4; i++) {
                const btn = document.getElementById('btnQ' + (i + 1));
                const st = data.outs[i];
                btn.innerText = st ? 'AÇIK' : 'KAPALI';
                btn.className = st ? 'btn btn-success' : 'btn btn-outline';
            }

            if (!cfgLoaded) {
                document.getElementById('wifiSsid').value = data.savedSsid || '';
                document.getElementById('mqttEn').value = data.mqttEn ? '1' : '0';
                document.getElementById('mqttHost').value = data.mqttHost || '';
                document.getElementById('mqttPort').value = data.mqttPort || 1883;
                document.getElementById('mqttUser').value = data.mqttUser || '';
                document.getElementById('mqttTopic').value = data.mqttTopic || 'mese/iot/device1';
                document.getElementById('devNameInput').value = data.devName || 'Mese-IoT-01';
                cfgLoaded = true;
            }
        })
        .catch(() => {
            document.getElementById('connDot').className = 'status-dot offline';
            document.getElementById('connText').innerText = 'Bağlantı Yok';
        });
}

function scanWifi() {
    const btn = document.getElementById('scanBtn');
    const list = document.getElementById('wifiList');
    btn.innerText = 'Taranıyor...'; btn.disabled = true;
    fetch('/api/wifi/scan').then(r => r.json()).then(nets => {
        list.innerHTML = nets.length ? '' : '<div style="color:var(--muted);font-size:13px;">Ağ bulunamadı.</div>';
        nets.forEach(n => {
            const d = document.createElement('div');
            d.className = 'wifi-item';
            d.innerHTML = '<strong>' + n.ssid + '</strong><span class="wifi-rssi">' + n.rssi + ' dBm</span>';
            d.onclick = () => { document.getElementById('wifiSsid').value = n.ssid; document.getElementById('wifiPass').focus(); };
            list.appendChild(d);
        });
        btn.innerText = 'Ağları Tara'; btn.disabled = false;
    });
}

function saveWifi() {
    const fd = new URLSearchParams();
    fd.append('ssid', document.getElementById('wifiSsid').value.trim());
    fd.append('pass', document.getElementById('wifiPass').value);
    fetch('/api/wifi/save', { method: 'POST', body: fd }).then(() => {
        document.getElementById('wifiAlert').style.display = 'block';
    });
}

function saveMqtt() {
    const fd = new URLSearchParams();
    fd.append('en', document.getElementById('mqttEn').value);
    fd.append('host', document.getElementById('mqttHost').value.trim());
    fd.append('port', document.getElementById('mqttPort').value);
    fd.append('user', document.getElementById('mqttUser').value.trim());
    fd.append('pass', document.getElementById('mqttPass').value);
    fd.append('topic', document.getElementById('mqttTopic').value.trim());
    fetch('/api/mqtt/save', { method: 'POST', body: fd }).then(() => {
        const a = document.getElementById('mqttAlert');
        a.style.display = 'block'; setTimeout(() => a.style.display = 'none', 2500);
        updateStatus();
    });
}

function toggleOut(idx) {
    fetch('/api/out/toggle?id=' + idx, { method: 'POST' }).then(() => updateStatus());
}

function saveDevice() {
    const fd = new URLSearchParams();
    fd.append('name', document.getElementById('devNameInput').value.trim());
    fetch('/api/device/save', { method: 'POST', body: fd }).then(() => {
        const a = document.getElementById('devAlert');
        a.style.display = 'block'; setTimeout(() => a.style.display = 'none', 2500);
        updateStatus();
    });
}

function loadPersons() {
    fetch('/api/person/list').then(r => r.json()).then(list => {
        const tb = document.getElementById('personTableBody');
        tb.innerHTML = '';
        list.forEach((p, idx) => {
            tb.innerHTML += `<tr>
                <td><strong>${p.name}</strong></td>
                <td>${p.cardId}</td>
                <td>${p.dept}</td>
                <td>
                    <button class="btn btn-outline" style="padding:5px 9px;font-size:11px;" onclick="simScan(${idx})">Geçiş Testi</button>
                    <button class="btn btn-danger" style="padding:5px 9px;font-size:11px;" onclick="delPerson(${idx})">Sil</button>
                </td>
            </tr>`;
        });
    });
}

function addPerson() {
    const name = document.getElementById('pName').value.trim();
    const card = document.getElementById('pCard').value.trim();
    const dept = document.getElementById('pDept').value.trim();
    if (!name || !card) return;
    const fd = new URLSearchParams();
    fd.append('name', name); fd.append('card', card); fd.append('dept', dept);
    fetch('/api/person/add', { method: 'POST', body: fd }).then(() => {
        document.getElementById('pName').value = '';
        document.getElementById('pCard').value = '';
        document.getElementById('pDept').value = '';
        loadPersons();
    });
}

function delPerson(idx) {
    fetch('/api/person/del?id=' + idx, { method: 'POST' }).then(() => loadPersons());
}

function simScan(idx) {
    fetch('/api/person/scan?id=' + idx, { method: 'POST' }).then(() => alert('Personel geçiş kaydı oluşturuldu.'));
}

function loadPersonLogs() {
    fetch('/api/plogs').then(r => r.json()).then(arr => {
        const box = document.getElementById('personLogList');
        box.innerHTML = arr.length ? arr.map(l => `<div class="log-line">${l}</div>`).join('') : '<div style="color:var(--muted);font-size:13px;">Henüz geçiş kaydı yok.</div>';
    });
}

function clearPersonLogs() {
    fetch('/api/plogs/clear', { method: 'POST' }).then(() => loadPersonLogs());
}

function loadSysLogs() {
    fetch('/api/logs').then(r => r.json()).then(arr => {
        const box = document.getElementById('sysLogList');
        box.innerHTML = arr.length ? arr.map(l => `<div class="log-line">${l}</div>`).join('') : '<div style="color:var(--muted);font-size:13px;">Kayıt bulunamadı.</div>';
    });
}

function clearSysLogs() {
    fetch('/api/logs/clear', { method: 'POST' }).then(() => loadSysLogs());
}

function uploadOta() {
    const fileInput = document.getElementById('otaFile');
    if (!fileInput.files.length) return;
    const status = document.getElementById('otaStatus');
    status.innerText = 'Yükleniyor, lütfen bekleyin...';
    const formData = new FormData();
    formData.append('update', fileInput.files[0]);
    fetch('/api/ota', { method: 'POST', body: formData })
        .then(r => r.text())
        .then(txt => { status.innerText = txt; })
        .catch(() => { status.innerText = 'Güncelleme tamamlandı, cihaz yeniden başlatılıyor...'; });
}

function rebootDevice() {
    if (confirm('Cihaz yeniden başlatılsın mı?')) {
        fetch('/api/system/reboot', { method: 'POST' });
        alert('Cihaz yeniden başlatılıyor...');
    }
}

function factoryReset() {
    if (confirm('Tüm ayarlar silinip cihaz sıfırlansın mı?')) {
        fetch('/api/system/reset', { method: 'POST' });
        alert('Fabrika ayarlarına sıfırlandı, cihaz yeniden başlatılıyor...');
    }
}

setInterval(updateStatus, 2000);
updateStatus();
</script>
</body>
</html>
)rawliteral";

void handleRoot() {
  server.send_P(200, "text/html", index_html);
}

void handleApiStatus() {
  bool staConnected = (WiFi.status() == WL_CONNECTED);
  String wifiName   = staConnected ? WiFi.SSID() : "Mese_IoT_Panel";
  String wifiSub    = staConnected ? "Bağlı (" + WiFi.localIP().toString() + ")" : "AP Modu Aktif";
  String ipText     = staConnected ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
  String rssiText   = staConnected ? String(WiFi.RSSI()) + " dBm" : "Yerel AP";

  String mqttStateStr = "Devre Dışı";
  if (cfgMqttEn) {
    mqttStateStr = mqttClient.connected() ? "Bağlı" : "Bağlanıyor...";
  }

  String json = "{";
  json += "\"devName\":\"" + jsonEscape(cfgDeviceName) + "\",";
  json += "\"wifi\":\"" + jsonEscape(wifiName) + "\",";
  json += "\"wifiSub\":\"" + jsonEscape(wifiSub) + "\",";
  json += "\"mqtt\":\"" + mqttStateStr + "\",";
  json += "\"mqttSub\":\"" + jsonEscape(cfgMqttHost.length() > 0 ? cfgMqttHost : "Broker Bekleniyor") + "\",";
  json += "\"fw\":\"v1.0.0\",";
  json += "\"fwSub\":\"Mese IoT Core\",";
  json += "\"heap\":\"" + String(ESP.getFreeHeap() / 1024) + " KB\",";
  json += "\"ip\":\"" + ipText + "\",";
  json += "\"mac\":\"" + WiFi.macAddress() + "\",";
  json += "\"host\":\"mese-iot-device\",";
  json += "\"rssi\":\"" + rssiText + "\",";
  json += "\"ch\":\"" + String(WiFi.channel()) + "\",";
  json += "\"chip\":\"" + String(ESP.getChipModel()) + "\",";
  json += "\"cpu\":\"" + String(ESP.getCpuFreqMHz()) + " MHz\",";
  json += "\"flash\":\"" + String(ESP.getFlashChipSize() / (1024 * 1024)) + " MB\",";
  json += "\"in1\":\"" + String(digitalRead(inPins[0])) + "\",";
  json += "\"in2\":\"" + String(digitalRead(inPins[1])) + "\",";
  json += "\"in3\":\"" + String(digitalRead(inPins[2])) + "\",";
  json += "\"in4\":\"" + String(digitalRead(inPins[3])) + "\",";
  json += "\"uptime\":\"" + getUptimeStr() + "\",";
  json += "\"savedSsid\":\"" + jsonEscape(cfgWifiSsid) + "\",";
  json += "\"mqttEn\":" + String(cfgMqttEn ? "true" : "false") + ",";
  json += "\"mqttHost\":\"" + jsonEscape(cfgMqttHost) + "\",";
  json += "\"mqttPort\":" + String(cfgMqttPort) + ",";
  json += "\"mqttUser\":\"" + jsonEscape(cfgMqttUser) + "\",";
  json += "\"mqttTopic\":\"" + jsonEscape(cfgMqttTopic) + "\",";
  json += "\"outs\":[" + String(outStates[0] ? "true" : "false") + "," +
                         String(outStates[1] ? "true" : "false") + "," +
                         String(outStates[2] ? "true" : "false") + "," +
                         String(outStates[3] ? "true" : "false") + "]";
  json += "}";

  server.send(200, "application/json", json);
}

void handleWifiScan() {
  int n = WiFi.scanNetworks();
  String json = "[";
  for (int i = 0; i < n; i++) {
    if (i > 0) json += ",";
    json += "{\"ssid\":\"" + jsonEscape(WiFi.SSID(i)) + "\",\"rssi\":" + String(WiFi.RSSI(i)) + "}";
  }
  json += "]";
  WiFi.scanDelete();
  server.send(200, "application/json", json);
}

void handleWifiSave() {
  preferences.begin("mese-cfg", false);
  preferences.putString("ssid", server.arg("ssid"));
  preferences.putString("pass", server.arg("pass"));
  preferences.end();
  addSysLog("WiFi ayarlari guncellendi: " + server.arg("ssid"));
  server.send(200, "text/plain", "OK");
  delay(800);
  ESP.restart();
}

void handleMqttSave() {
  cfgMqttEn    = (server.arg("en") == "1");
  cfgMqttHost  = server.arg("host");
  cfgMqttPort  = server.arg("port").toInt();
  cfgMqttUser  = server.arg("user");
  cfgMqttPass  = server.arg("pass");
  cfgMqttTopic = server.arg("topic");

  preferences.begin("mese-cfg", false);
  preferences.putBool("mEn", cfgMqttEn);
  preferences.putString("mHost", cfgMqttHost);
  preferences.putInt("mPort", cfgMqttPort);
  preferences.putString("mUser", cfgMqttUser);
  preferences.putString("mPass", cfgMqttPass);
  preferences.putString("mTopic", cfgMqttTopic);
  preferences.end();

  if (mqttClient.connected()) mqttClient.disconnect();
  if (cfgMqttEn && cfgMqttHost.length() > 0) {
    mqttClient.setServer(cfgMqttHost.c_str(), cfgMqttPort);
  }
  addSysLog("MQTT ayarlari guncellendi (" + cfgMqttHost + ")");
  server.send(200, "text/plain", "OK");
}

void handleOutToggle() {
  int id = server.arg("id").toInt();
  if (id >= 0 && id < 4) {
    outStates[id] = !outStates[id];
    digitalWrite(outPins[id], outStates[id] ? HIGH : LOW);
    addSysLog("Cikis Q" + String(id + 1) + (outStates[id] ? " ACILDI" : " KAPATILDI"));
    publishStatusMqtt();
  }
  server.send(200, "text/plain", "OK");
}

void handleDeviceSave() {
  String n = server.arg("name");
  if (n.length() > 0) {
    cfgDeviceName = n;
    preferences.begin("mese-cfg", false);
    preferences.putString("devName", cfgDeviceName);
    preferences.end();
    addSysLog("Cihaz adi degistirildi: " + cfgDeviceName);
  }
  server.send(200, "text/plain", "OK");
}

void handlePersonList() {
  String json = "[";
  for (int i = 0; i < personCount; i++) {
    if (i > 0) json += ",";
    json += "{\"name\":\"" + jsonEscape(personList[i].name) + "\",";
    json += "\"cardId\":\"" + jsonEscape(personList[i].cardId) + "\",";
    json += "\"dept\":\"" + jsonEscape(personList[i].dept) + "\"}";
  }
  json += "]";
  server.send(200, "application/json", json);
}

void handlePersonAdd() {
  if (personCount < MAX_PERSON) {
    personList[personCount].name   = server.arg("name");
    personList[personCount].cardId = server.arg("card");
    personList[personCount].dept   = server.arg("dept");
    addSysLog("Yeni personel eklendi: " + personList[personCount].name);
    personCount++;
    savePersonListToNVS();
  }
  server.send(200, "text/plain", "OK");
}

void handlePersonDel() {
  int id = server.arg("id").toInt();
  if (id >= 0 && id < personCount) {
    addSysLog("Personel silindi: " + personList[id].name);
    for (int i = id; i < personCount - 1; i++) {
      personList[i] = personList[i + 1];
    }
    personCount--;
    savePersonListToNVS();
  }
  server.send(200, "text/plain", "OK");
}

void handlePersonScan() {
  int id = server.arg("id").toInt();
  if (id >= 0 && id < personCount) {
    addPersonLog(personList[id].name, personList[id].cardId, "Giris Yetkisi Onaylandi");
    addSysLog("Kart gecisi: " + personList[id].name);
    if (mqttClient.connected()) {
      String msg = "{\"person\":\"" + jsonEscape(personList[id].name) + "\",\"card\":\"" + jsonEscape(personList[id].cardId) + "\"}";
      mqttClient.publish((cfgMqttTopic + "/access").c_str(), msg.c_str());
    }
  }
  server.send(200, "text/plain", "OK");
}

void handleGetPersonLogs() {
  String json = "[";
  for (int i = pLogCount - 1; i >= 0; i--) {
    if (i < pLogCount - 1) json += ",";
    json += "\"" + jsonEscape(pLogs[i]) + "\"";
  }
  json += "]";
  server.send(200, "application/json", json);
}

void handleClearPersonLogs() {
  pLogCount = 0;
  server.send(200, "text/plain", "OK");
}

void handleGetSysLogs() {
  String json = "[";
  for (int i = sysLogCount - 1; i >= 0; i--) {
    if (i < sysLogCount - 1) json += ",";
    json += "\"" + jsonEscape(sysLogs[i]) + "\"";
  }
  json += "]";
  server.send(200, "application/json", json);
}

void handleClearSysLogs() {
  sysLogCount = 0;
  addSysLog("Sistem loglari temizlendi.");
  server.send(200, "text/plain", "OK");
}

void handleSystemReboot() {
  server.send(200, "text/plain", "OK");
  delay(600);
  ESP.restart();
}

void handleSystemReset() {
  preferences.begin("mese-cfg", false);
  preferences.clear();
  preferences.end();
  preferences.begin("person-db", false);
  preferences.clear();
  preferences.end();
  server.send(200, "text/plain", "OK");
  delay(600);
  ESP.restart();
}

void setup() {
  WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0);

  for (int i = 0; i < 4; i++) {
    pinMode(inPins[i], INPUT);
    pinMode(outPins[i], OUTPUT);
    digitalWrite(outPins[i], LOW);
  }

  loadAllConfig();
  addSysLog("Sistem baslatildi (" + cfgDeviceName + ")");

  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP("Mese_IoT_Panel", "12345678");

  if (cfgWifiSsid.length() > 0) {
    WiFi.begin(cfgWifiSsid.c_str(), cfgWifiPass.c_str());
    addSysLog("WiFi baglantisi baslatildi: " + cfgWifiSsid);
  }

  mqttClient.setCallback(mqttCallback);
  if (cfgMqttEn && cfgMqttHost.length() > 0) {
    mqttClient.setServer(cfgMqttHost.c_str(), cfgMqttPort);
  }

  server.on("/", handleRoot);
  server.on("/api/status", handleApiStatus);
  server.on("/api/wifi/scan", handleWifiScan);
  server.on("/api/wifi/save", HTTP_POST, handleWifiSave);
  server.on("/api/mqtt/save", HTTP_POST, handleMqttSave);
  server.on("/api/out/toggle", HTTP_POST, handleOutToggle);
  server.on("/api/device/save", HTTP_POST, handleDeviceSave);
  server.on("/api/person/list", handlePersonList);
  server.on("/api/person/add", HTTP_POST, handlePersonAdd);
  server.on("/api/person/del", HTTP_POST, handlePersonDel);
  server.on("/api/person/scan", HTTP_POST, handlePersonScan);
  server.on("/api/plogs", handleGetPersonLogs);
  server.on("/api/plogs/clear", HTTP_POST, handleClearPersonLogs);
  server.on("/api/logs", handleGetSysLogs);
  server.on("/api/logs/clear", HTTP_POST, handleClearSysLogs);
  server.on("/api/system/reboot", HTTP_POST, handleSystemReboot);
  server.on("/api/system/reset", HTTP_POST, handleSystemReset);

  server.on("/api/ota", HTTP_POST, []() {
    server.send(200, "text/plain", (Update.hasError()) ? "Guncelleme Hatasi!" : "Basarili! Cihaz yeniden baslatiliyor...");
    delay(800);
    ESP.restart();
  }, []() {
    HTTPUpload& upload = server.upload();
    if (upload.status == UPLOAD_FILE_START) {
      Update.begin(UPDATE_SIZE_UNKNOWN);
    } else if (upload.status == UPLOAD_FILE_WRITE) {
      Update.write(upload.buf, upload.currentSize);
    } else if (upload.status == UPLOAD_FILE_END) {
      Update.end(true);
    }
  });

  server.begin();
}

void loop() {
  server.handleClient();

  // MQTT Baglanti ve Veri Dongusu
  if (cfgMqttEn && cfgMqttHost.length() > 0 && WiFi.status() == WL_CONNECTED) {
    if (!mqttClient.connected()) {
      unsigned long now = millis();
      if (now - lastMqttReconnectAttempt > 5000) {
        lastMqttReconnectAttempt = now;
        if (reconnectMqtt()) {
          lastMqttReconnectAttempt = 0;
        }
      }
    } else {
      mqttClient.loop();

      // Her 5 saniyede bir sistem durumunu MQTT'ye yayinla
      if (millis() - lastMqttPublish > 5000) {
        lastMqttPublish = millis();
        publishStatusMqtt();
      }
    }
  }
}