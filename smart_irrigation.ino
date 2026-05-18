// ╔══════════════════════════════════════════════════════════════╗
// ║         Smart IoT Irrigation System                         ║
// ║         ESP32 WROOM + Telegram Bot                          ║
// ║         Author : Your Name                                  ║
// ║         GitHub : github.com/yourusername/smart-irrigation   ║
// ║         License: MIT                                        ║
// ╚══════════════════════════════════════════════════════════════╝
//
// ── Libraries required (install via Arduino Library Manager) ──
//   • UniversalTelegramBot  by Brian Lough
//   • ArduinoJson           by Benoit Blanchon
//
// ── Board ─────────────────────────────────────────────────────
//   Tools → Board → ESP32 Dev Module
//   Tools → Partition Scheme → Default 4MB

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <UniversalTelegramBot.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <time.h>

// ─── User Config ──────────────────────────────────────────────
#define BOT_TOKEN   "YOUR_BOT_TOKEN"       // from @BotFather
#define CHAT_ID     "YOUR_CHAT_ID"         // from @userinfobot
#define WIFI_SSID   "YOUR_WIFI_SSID"
#define WIFI_PASS   "YOUR_WIFI_PASSWORD"
#define UTC_OFFSET  3600                   // seconds — Algeria = UTC+1

// ─── Feature Flags ────────────────────────────────────────────
#define TANK_ENABLED false   // set true when tank sensor is wired

// ─── Pins ─────────────────────────────────────────────────────
//   ⚠ Always use ADC1 pins (32–39) for sensors when WiFi is active.
//     ADC2 pins (25, 26, 27...) are hijacked by WiFi and return garbage.
#define RELAY_PIN        26   // S pin of relay module   → GPIO26
#define MOISTURE_PIN     34   // AO of soil sensor       → GPIO34 (ADC1)
#define TANK_POWER_PIN   27   // + of tank sensor        → GPIO27 (digital out)
#define TANK_SIGNAL_PIN  32   // S of tank sensor        → GPIO32 (ADC1)

// ─── Moisture Calibration ─────────────────────────────────────
//   Run the test sketch first to find your sensor's dry/wet raw values.
#define DRY_RAW     4095   // raw ADC value in completely dry soil
#define WET_RAW     1530   // raw ADC value in soaking wet soil
#define ADC_SAMPLES    7   // number of readings averaged per call

// ─── Tank Calibration ─────────────────────────────────────────
#define TANK_EMPTY_RAW    0
#define TANK_FULL_RAW   420

// ─── Safety ───────────────────────────────────────────────────
#define PUMP_HARD_TIMEOUT_MS  120000UL   // 2 min absolute max pump run time

// ─── Limits ───────────────────────────────────────────────────
#define MAX_VEGS 20

// ══════════════════════════════════════════════════════════════
//  Data Structures
// ══════════════════════════════════════════════════════════════

struct VegProfile {
  String name;
  int water_days;    // consecutive days to water
  int rest_days;     // consecutive rest days
  int pump_seconds;  // max pump run time per session (seconds)
  int minMoisture;   // pump turns ON below this %
  int maxMoisture;   // pump turns OFF above this %
  int criticalMin;   // alert fired on rest days below this %
};

enum PumpState { PUMP_IDLE, PUMP_RUNNING, PUMP_DONE };

// ══════════════════════════════════════════════════════════════
//  Globals
// ══════════════════════════════════════════════════════════════

WiFiClientSecure      secured_client;
UniversalTelegramBot  bot(BOT_TOKEN, secured_client);
Preferences           prefs;

VegProfile  savedVegs[MAX_VEGS];
int         vegCount        = 0;
VegProfile* selectedProfile = nullptr;
time_t      cycleStartTime  = 0;
int         lastActionDay   = -1;

PumpState    pumpState  = PUMP_IDLE;
unsigned long pumpStart = 0;
unsigned long pumpMaxMs = 0;

unsigned long lastBotCheck      = 0;
unsigned long lastMoistureCheck = 0;
unsigned long lastTankCheck     = 0;
bool tankWasLow  = false;
bool tankWasFull = false;

// ══════════════════════════════════════════════════════════════
//  Utility
// ══════════════════════════════════════════════════════════════

// Averaged ADC read — eliminates single-sample noise spikes
int avgAnalog(int pin, int samples = ADC_SAMPLES) {
  long sum = 0;
  for (int i = 0; i < samples; i++) { sum += analogRead(pin); delay(10); }
  return (int)(sum / samples);
}

// Returns current local time as formatted string
String timeNow() {
  time_t now = time(nullptr);
  struct tm* t = localtime(&now);
  char buf[20];
  strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", t);
  return String(buf);
}

// Case-insensitive String comparison
bool strEqCI(const String& a, const String& b) {
  if (a.length() != b.length()) return false;
  for (unsigned int i = 0; i < a.length(); i++)
    if (tolower(a[i]) != tolower(b[i])) return false;
  return true;
}

// ══════════════════════════════════════════════════════════════
//  Sensors
// ══════════════════════════════════════════════════════════════

int readMoisturePct() {
  int raw = avgAnalog(MOISTURE_PIN);
  return constrain(map(raw, DRY_RAW, WET_RAW, 0, 100), 0, 100);
}

int readMoistureRaw() {
  return avgAnalog(MOISTURE_PIN);
}

int getTankLevel() {
#if TANK_ENABLED
  digitalWrite(TANK_POWER_PIN, HIGH);
  delay(10);
  int raw = avgAnalog(TANK_SIGNAL_PIN);
  digitalWrite(TANK_POWER_PIN, LOW);
  return constrain(map(raw, TANK_EMPTY_RAW, TANK_FULL_RAW, 0, 100), 0, 100);
#else
  return 100;  // assume full when sensor not connected
#endif
}

String tankBar(int pct) {
#if TANK_ENABLED
  int filled = pct / 10;
  String bar = "[";
  for (int i = 0; i < 10; i++) bar += (i < filled) ? "█" : "░";
  return bar + "] " + String(pct) + "%";
#else
  return "[-- no sensor --]";
#endif
}

// ══════════════════════════════════════════════════════════════
//  NVS Persistence
// ══════════════════════════════════════════════════════════════

void saveAllVegs() {
  prefs.begin("vegs", false);
  prefs.putInt("count", vegCount);
  for (int i = 0; i < vegCount; i++) {
    String k = String(i);
    prefs.putString(("n"    + k).c_str(), savedVegs[i].name);
    prefs.putInt   (("wd"   + k).c_str(), savedVegs[i].water_days);
    prefs.putInt   (("rd"   + k).c_str(), savedVegs[i].rest_days);
    prefs.putInt   (("sec"  + k).c_str(), savedVegs[i].pump_seconds);
    prefs.putInt   (("min"  + k).c_str(), savedVegs[i].minMoisture);
    prefs.putInt   (("max"  + k).c_str(), savedVegs[i].maxMoisture);
    prefs.putInt   (("crit" + k).c_str(), savedVegs[i].criticalMin);
  }
  prefs.end();
}

void loadAllVegs() {
  prefs.begin("vegs", true);
  vegCount = prefs.getInt("count", 0);
  for (int i = 0; i < vegCount; i++) {
    String k = String(i);
    savedVegs[i].name         = prefs.getString(("n"    + k).c_str(), "");
    savedVegs[i].water_days   = prefs.getInt   (("wd"   + k).c_str(), 1);
    savedVegs[i].rest_days    = prefs.getInt   (("rd"   + k).c_str(), 1);
    savedVegs[i].pump_seconds = prefs.getInt   (("sec"  + k).c_str(), 10);
    savedVegs[i].minMoisture  = prefs.getInt   (("min"  + k).c_str(), 40);
    savedVegs[i].maxMoisture  = prefs.getInt   (("max"  + k).c_str(), 70);
    savedVegs[i].criticalMin  = prefs.getInt   (("crit" + k).c_str(), 20);
  }
  prefs.end();
}

void saveActiveSession() {
  prefs.begin("session", false);
  prefs.putLong  ("cycleStart", (long)cycleStartTime);
  prefs.putInt   ("lastActDay", lastActionDay);
  prefs.putString("veg", selectedProfile ? selectedProfile->name : "");
  prefs.end();
}

void loadActiveSession() {
  prefs.begin("session", true);
  long   saved   = prefs.getLong  ("cycleStart", 0);
  int    lastDay = prefs.getInt   ("lastActDay", -1);
  String vegName = prefs.getString("veg", "");
  prefs.end();

  if (saved > 0 && vegName != "") {
    cycleStartTime = (time_t)saved;
    lastActionDay  = lastDay;
    for (int i = 0; i < vegCount; i++)
      if (savedVegs[i].name == vegName) { selectedProfile = &savedVegs[i]; break; }
  }
}

// ══════════════════════════════════════════════════════════════
//  Irrigation Cycle Logic
// ══════════════════════════════════════════════════════════════

int getDayInCycle() {
  if (!cycleStartTime || !selectedProfile) return -1;
  int total = selectedProfile->water_days + selectedProfile->rest_days;
  return ((time(nullptr) - cycleStartTime) / 86400) % total;
}

bool isWateringDay() {
  int d = getDayInCycle();
  return d >= 0 && d < selectedProfile->water_days;
}

// ══════════════════════════════════════════════════════════════
//  Pump Control  (non-blocking state machine)
// ══════════════════════════════════════════════════════════════

void startPump(unsigned long maxMs) {
  if (pumpState == PUMP_RUNNING) return;
  digitalWrite(RELAY_PIN, LOW);   // active-LOW relay
  pumpState = PUMP_RUNNING;
  pumpStart = millis();
  pumpMaxMs = maxMs;
  Serial.println("[Pump] ON");
}

void stopPump(const String& reason = "") {
  if (pumpState != PUMP_RUNNING) return;
  digitalWrite(RELAY_PIN, HIGH);
  pumpState = PUMP_DONE;
  Serial.println("[Pump] OFF — " + reason);
}

// Call every loop(). Returns true when pump just finished.
bool tickPump() {
  if (pumpState != PUMP_RUNNING) return false;

  unsigned long elapsed = millis() - pumpStart;

  if (elapsed >= PUMP_HARD_TIMEOUT_MS) {
    stopPump("safety timeout");
    bot.sendMessage(CHAT_ID,
      "🛑 Pump hit 2-min safety limit and stopped!\n"
      "🌡️ Final soil: " + String(readMoisturePct()) + "%\n"
      "⚠️ Check sensor calibration.", "");
    return true;
  }
  if (elapsed >= pumpMaxMs) {
    stopPump("max duration");
    return true;
  }
  if (selectedProfile && readMoisturePct() >= selectedProfile->maxMoisture) {
    stopPump("target moisture reached");
    return true;
  }
  return false;
}

void sendWateringSummary() {
  unsigned long dur = millis() - pumpStart;
  bot.sendMessage(CHAT_ID,
    "✅ Watering done!\n"
    "⏱️ Duration : " + String(dur / 1000) + "s\n"
    "🌡️ Soil now : " + String(readMoisturePct()) + "%\n"
    "🪣 Tank     : " + tankBar(getTankLevel()) + "\n"
    "📅 " + timeNow(), "");
}

// ══════════════════════════════════════════════════════════════
//  Smart Watering
// ══════════════════════════════════════════════════════════════

void startSmartWater() {
  if (pumpState == PUMP_RUNNING) {
    bot.sendMessage(CHAT_ID, "⚠️ Pump already running!", ""); return;
  }

  int tank     = getTankLevel();
  int moisture = readMoisturePct();

#if TANK_ENABLED
  if (tank < 10) {
    bot.sendMessage(CHAT_ID,
      "🪣 Cannot water — tank too low (" + String(tank) + "%)!\nRefill first.", "");
    return;
  }
#endif

  if (selectedProfile && moisture >= selectedProfile->minMoisture) {
    bot.sendMessage(CHAT_ID,
      "💧 Soil already fine (" + String(moisture) + "%) — skipping 👍", "");
    return;
  }

  unsigned long maxMs = selectedProfile
    ? (unsigned long)(selectedProfile->pump_seconds) * 1000UL
    : 10000UL;

  bot.sendMessage(CHAT_ID,
    "🚿 Pump starting!\n"
    "🌡️ Soil now : " + String(moisture) + "%\n"
    "🪣 Tank     : " + tankBar(tank) + "\n"
    "⏱️ Max      : " + String(maxMs / 1000) + "s\n"
    "📩 Update coming when done...", "");

  startPump(maxMs);
}

// ══════════════════════════════════════════════════════════════
//  Info Messages
// ══════════════════════════════════════════════════════════════

String getInfoMessage() {
  int moisture = readMoisturePct();
  int tank     = getTankLevel();

  if (!selectedProfile)
    return "📊 No active vegetable.\nSend /start to choose one.";

  int  day      = getDayInCycle();
  int  total    = selectedProfile->water_days + selectedProfile->rest_days;
  bool watering = isWateringDay();
  int  daysLeft = watering
    ? (selectedProfile->water_days - day)
    : (total - day);

  String soilStatus;
  if      (moisture < selectedProfile->criticalMin) soilStatus = "🔴 CRITICAL";
  else if (moisture < selectedProfile->minMoisture) soilStatus = "🟡 Dry";
  else if (moisture > selectedProfile->maxMoisture) soilStatus = "🔵 Saturated";
  else                                              soilStatus = "🟢 Good";

  String pumpStatus = (pumpState == PUMP_RUNNING) ? "🟢 RUNNING" : "⚪ idle";

  String tankLine;
#if TANK_ENABLED
  tankLine = "🪣 Tank      : " + tankBar(tank);
#else
  tankLine = "🪣 Tank      : sensor not connected";
#endif

  String msg = "";
  msg += "📊 System Info — " + timeNow() + "\n";
  msg += "──────────────\n";
  msg += "🌿 Vegetable : " + selectedProfile->name + "\n";
  msg += "📅 Cycle     : Day " + String(day + 1) + "/" + String(total) + "\n";
  msg += "💧 Phase     : ";
  msg += watering ? "WATERING 🚿" : "REST 🌤️";
  msg += "\n";
  msg += "⏳ Days left : " + String(daysLeft) + "\n";
  msg += "──────────────\n";
  msg += "🌡️ Soil      : " + String(moisture) + "% " + soilStatus + "\n";
  msg += "   Target    : " + String(selectedProfile->minMoisture) + "% – " + String(selectedProfile->maxMoisture) + "%\n";
  msg += "   Alert <   : " + String(selectedProfile->criticalMin) + "%\n";
  msg += "──────────────\n";
  msg += tankLine + "\n";
  msg += "🔌 Pump      : " + pumpStatus;

  return msg;
}

String getVegList() {
  if (vegCount == 0)
    return "🌱 No vegetables yet.\nUse /addveg to add one!";

  String msg = "🌿 Saved Vegetables (" + String(vegCount) + "):\n──────────────\n";
  for (int i = 0; i < vegCount; i++) {
    bool active = selectedProfile && strEqCI(selectedProfile->name, savedVegs[i].name);
    msg += active ? "▶️ " : "▪️ ";
    msg += "/" + savedVegs[i].name;
    msg += " — 💧" + String(savedVegs[i].water_days)   + "d";
    msg += " 🌤️"  + String(savedVegs[i].rest_days)    + "d";
    msg += " ⏱️"  + String(savedVegs[i].pump_seconds) + "s";
    msg += " 🌡️"  + String(savedVegs[i].minMoisture)  + "-" + String(savedVegs[i].maxMoisture) + "%\n";
  }
  return msg;
}

// ══════════════════════════════════════════════════════════════
//  Telegram Message Handler
// ══════════════════════════════════════════════════════════════

void handleMessage(String text, String chat_id) {
  text.trim();
  String tl = text;
  tl.toLowerCase();

  // /start
  if (tl == "/start") {
    bot.sendMessage(chat_id,
      "🌱 Smart Irrigation Bot\n\n"
      "📋 Commands:\n"
      "/addveg   — add / update a vegetable profile\n"
      "/listveg  — list all saved vegetables\n"
      "/delveg   — delete a vegetable\n"
      "/info     — full system status\n"
      "/moisture — quick soil moisture reading\n"
      "/tank     — water reserve level\n"
      "/water    — force water now\n"
      "/pumpoff  — emergency pump stop (keeps session)\n"
      "/stop     — stop pump + clear session\n\n" +
      getVegList(), "");
    return;
  }

  if (tl == "/listveg")  { bot.sendMessage(chat_id, getVegList(), "");     return; }
  if (tl == "/info")     { bot.sendMessage(chat_id, getInfoMessage(), ""); return; }

  // Quick moisture check
  if (tl == "/moisture") {
    int raw = readMoistureRaw();
    int pct = readMoisturePct();
    String status = "—";
    if (selectedProfile) {
      if      (pct < selectedProfile->criticalMin) status = "🔴 CRITICAL — needs water!";
      else if (pct < selectedProfile->minMoisture) status = "🟡 Dry";
      else if (pct > selectedProfile->maxMoisture) status = "🔵 Saturated";
      else                                         status = "🟢 Good";
    }
    bot.sendMessage(chat_id,
      "🌡️ Soil Moisture\n"
      "──────────────\n"
      "Percentage : " + String(pct) + "%\n"
      "Raw ADC    : " + String(raw) + "\n"
      "Status     : " + status + "\n"
      "📅 " + timeNow(), "");
    return;
  }

  // Tank level
  if (tl == "/tank") {
#if TANK_ENABLED
    int t = getTankLevel();
    bot.sendMessage(chat_id,
      "🪣 Tank: " + tankBar(t) + "\n" +
      (t < 20 ? "⚠️ Low — please refill!" : t > 90 ? "✅ Full!" : "👍 Level OK"), "");
#else
    bot.sendMessage(chat_id, "🪣 Tank sensor not connected yet.\nSet TANK_ENABLED true in code.", "");
#endif
    return;
  }

  // Force water
  if (tl == "/water") {
    if (!selectedProfile) {
      bot.sendMessage(chat_id, "❌ No vegetable active. Pick one first.", ""); return;
    }
    startSmartWater(); return;
  }

  // Emergency stop — keeps session active
  if (tl == "/pumpoff") {
    stopPump("user emergency stop");
    pumpState = PUMP_IDLE;
    bot.sendMessage(chat_id,
      "🛑 Pump off.\n"
      "Session still active — send /water to resume or /stop to clear.", "");
    return;
  }

  // Full stop — clears session
  if (tl == "/stop") {
    stopPump("user /stop");
    pumpState      = PUMP_IDLE;
    selectedProfile = nullptr;
    cycleStartTime  = 0;
    lastActionDay   = -1;
    saveActiveSession();
    bot.sendMessage(chat_id, "🛑 Pump off. Irrigation session cleared.", "");
    return;
  }

  // /addveg — show guide
  if (tl == "/addveg") {
    bot.sendMessage(chat_id,
      "➕ Format:\n"
      "/addveg name water_days rest_days pump_sec min_moisture max_moisture critical_min\n\n"
      "📖 Guide:\n"
      "• name          — no spaces (e.g. potato)\n"
      "• water_days    — consecutive days to water\n"
      "• rest_days     — consecutive rest days\n"
      "• pump_sec      — max pump run time (seconds)\n"
      "• min_moisture  — pump starts below this %\n"
      "• max_moisture  — pump stops above this %\n"
      "• critical_min  — rest-day alert below this %\n\n"
      "✏️ Example:\n"
      "/addveg potato 3 2 30 40 70 20", "");
    return;
  }

  // /addveg with values
  if (tl.startsWith("/addveg ")) {
    char buf[120];
    text.toCharArray(buf, 120);
    strtok(buf, " ");
    char* n    = strtok(NULL, " ");
    char* wd   = strtok(NULL, " ");
    char* rd   = strtok(NULL, " ");
    char* sec  = strtok(NULL, " ");
    char* minM = strtok(NULL, " ");
    char* maxM = strtok(NULL, " ");
    char* crit = strtok(NULL, " ");

    if (!n || !wd || !rd || !sec || !minM || !maxM || !crit) {
      bot.sendMessage(chat_id, "❌ Missing values. Send /addveg for format.", ""); return;
    }
    if (atoi(minM) >= atoi(maxM)) {
      bot.sendMessage(chat_id, "❌ min_moisture must be less than max_moisture.", ""); return;
    }
    if (atoi(crit) >= atoi(minM)) {
      bot.sendMessage(chat_id, "❌ critical_min must be less than min_moisture.", ""); return;
    }
    if (vegCount >= MAX_VEGS) {
      bot.sendMessage(chat_id, "❌ Max " + String(MAX_VEGS) + " vegetables reached.", ""); return;
    }

    int idx = -1;
    for (int i = 0; i < vegCount; i++)
      if (strEqCI(savedVegs[i].name, String(n))) { idx = i; break; }
    bool isUpdate = (idx != -1);
    if (idx == -1) idx = vegCount++;

    savedVegs[idx] = { String(n), atoi(wd), atoi(rd), atoi(sec),
                       atoi(minM), atoi(maxM), atoi(crit) };
    saveAllVegs();

    bot.sendMessage(chat_id,
      (isUpdate ? "✏️ Updated: " : "✅ Added: ") + String(n) + "\n\n"
      "💧 Waters " + String(wd) + "d, rests " + String(rd) + "d\n"
      "⏱️ Pump max " + String(sec) + "s/session\n"
      "🌡️ Range: " + String(minM) + "% – " + String(maxM) + "%\n"
      "⚠️ Rest alert below: " + String(crit) + "%\n\n"
      "Activate with /" + String(n), "");
    return;
  }

  // /delveg name
  if (tl.startsWith("/delveg")) {
    String name = tl.substring(8); name.trim();
    if (name == "") { bot.sendMessage(chat_id, "Usage: /delveg name", ""); return; }
    for (int i = 0; i < vegCount; i++) {
      if (strEqCI(savedVegs[i].name, name)) {
        if (selectedProfile && strEqCI(selectedProfile->name, name)) {
          stopPump("vegetable deleted");
          pumpState      = PUMP_IDLE;
          selectedProfile = nullptr;
          cycleStartTime  = 0;
          lastActionDay   = -1;
        }
        for (int j = i; j < vegCount - 1; j++) savedVegs[j] = savedVegs[j + 1];
        vegCount--;
        saveAllVegs();
        saveActiveSession();
        bot.sendMessage(chat_id, "🗑️ Deleted: " + name, "");
        return;
      }
    }
    bot.sendMessage(chat_id, "❌ Not found: " + name, ""); return;
  }

  // Dynamic /vegetablename activation
  if (tl.startsWith("/")) {
    String cmd = tl.substring(1);
    for (int i = 0; i < vegCount; i++) {
      if (strEqCI(savedVegs[i].name, cmd)) {
        if (pumpState == PUMP_RUNNING) {
          bot.sendMessage(chat_id, "⚠️ Pump is running. Send /pumpoff first.", ""); return;
        }
        selectedProfile = &savedVegs[i];
        cycleStartTime  = time(nullptr);
        lastActionDay   = -1;
        saveActiveSession();
        bot.sendMessage(chat_id,
          "✅ Started: " + savedVegs[i].name + "\n\n" + getInfoMessage(), "");
        return;
      }
    }
    bot.sendMessage(chat_id, "❓ Unknown command. Send /listveg to see options.", "");
  }
}

// ══════════════════════════════════════════════════════════════
//  Setup
// ══════════════════════════════════════════════════════════════

void setup() {
  Serial.begin(115200);

  pinMode(RELAY_PIN,       OUTPUT);
  pinMode(TANK_POWER_PIN,  OUTPUT);
  digitalWrite(RELAY_PIN,      HIGH);  // pump OFF (active-LOW)
  digitalWrite(TANK_POWER_PIN, LOW);   // tank sensor power OFF

  // Connect WiFi
  Serial.print("Connecting WiFi");
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.println(" connected — IP: " + WiFi.localIP().toString());

  // Sync time (Algeria = UTC+1)
  configTime(UTC_OFFSET, 0, "pool.ntp.org", "time.nist.gov");
  Serial.print("Syncing time");
  while (time(nullptr) < 100000) { delay(500); Serial.print("."); }
  Serial.println(" done — " + timeNow());

  // Load saved data
  loadAllVegs();
  loadActiveSession();

  // Init Telegram
  secured_client.setInsecure();

  String bootMsg = "🌱 Bot online! — " + timeNow() + "\n";
#if !TANK_ENABLED
  bootMsg += "⚠️ Tank sensor disabled (TANK_ENABLED false)\n";
#endif
  bootMsg += "\n" + getInfoMessage();
  bot.sendMessage(CHAT_ID, bootMsg, "");

  Serial.println("Bot ready.");
}

// ══════════════════════════════════════════════════════════════
//  Loop
// ══════════════════════════════════════════════════════════════

void loop() {

  // ── Non-blocking pump tick
  if (tickPump()) {
    sendWateringSummary();
    pumpState = PUMP_IDLE;
  }

  // ── Telegram polling every 2s
  if (millis() - lastBotCheck > 2000) {
    lastBotCheck = millis();
    int n = bot.getUpdates(bot.last_message_received + 1);
    while (n) {
      for (int i = 0; i < n; i++)
        handleMessage(bot.messages[i].text, bot.messages[i].chat_id);
      n = bot.getUpdates(bot.last_message_received + 1);
    }
  }

  // ── Daily watering / rest logic
  if (selectedProfile && pumpState == PUMP_IDLE) {
    int today = getDayInCycle();
    if (today != lastActionDay && today >= 0) {
      lastActionDay = today;
      saveActiveSession();

      if (isWateringDay()) {
        bot.sendMessage(CHAT_ID,
          "🌅 Watering day for " + selectedProfile->name + "!", "");
        startSmartWater();
      } else {
        bot.sendMessage(CHAT_ID,
          "🌤️ Rest day for " + selectedProfile->name + "\n\n" + getInfoMessage(), "");
      }
    }

    // Rest-day critical moisture check every 30 min
    if (!isWateringDay() && millis() - lastMoistureCheck > 1800000UL) {
      lastMoistureCheck = millis();
      int m = readMoisturePct();
      if (m < selectedProfile->criticalMin)
        bot.sendMessage(CHAT_ID,
          "⚠️ " + selectedProfile->name + " critically dry (" + String(m) +
          "%) on rest day!\nSend /water if needed.", "");
    }
  }

  // ── Tank alerts every 15 min
#if TANK_ENABLED
  if (millis() - lastTankCheck > 900000UL) {
    lastTankCheck = millis();
    int t = getTankLevel();
    if (t < 20 && !tankWasLow) {
      tankWasLow = true; tankWasFull = false;
      bot.sendMessage(CHAT_ID, "🪣⚠️ Tank LOW!\n" + tankBar(t) + "\nPlease refill.", "");
    } else if (t > 90 && !tankWasFull) {
      tankWasFull = true; tankWasLow = false;
      bot.sendMessage(CHAT_ID, "🪣✅ Tank FULL!\n" + tankBar(t), "");
    } else if (t >= 20 && t <= 90) {
      tankWasLow = false; tankWasFull = false;
    }
  }
#endif
}
