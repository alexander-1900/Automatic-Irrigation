// ── TEST SKETCH: Soil Sensor (GPIO34) + Pump Relay (GPIO26) ──
// No WiFi — use this to calibrate your sensor before the main sketch.
// Open Serial Monitor at 115200 baud.
//
// Serial commands:
//   p  → toggle pump manually
//   r  → print raw ADC value
//   c  → run calibration helper

#define RELAY_PIN    26
#define MOISTURE_PIN 34

#define DRY_RAW  4095
#define WET_RAW  1530

#define PUMP_ON_BELOW   40
#define PUMP_OFF_ABOVE  70

int readMoistureRaw() { return analogRead(MOISTURE_PIN); }

int readMoisturePct() {
  return constrain(map(readMoistureRaw(), DRY_RAW, WET_RAW, 0, 100), 0, 100);
}

String moistureBar(int pct) {
  int filled = pct / 10;
  String bar = "[";
  for (int i = 0; i < 10; i++) bar += (i < filled) ? "#" : "-";
  return bar + "] " + String(pct) + "%";
}

bool pumpRunning = false;

void pumpOn()  { digitalWrite(RELAY_PIN, LOW);  pumpRunning = true;  Serial.println(">>> PUMP ON <<<"); }
void pumpOff() { digitalWrite(RELAY_PIN, HIGH); pumpRunning = false; Serial.println(">>> PUMP OFF <<<"); }

void setup() {
  Serial.begin(115200);
  delay(500);
  pinMode(RELAY_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, HIGH);
  Serial.println("\n=== Soil + Pump Test ===");
  Serial.println("p=pump toggle  r=raw value  c=calibrate");
}

unsigned long lastPrint = 0;

void loop() {
  if (millis() - lastPrint > 2000) {
    lastPrint = millis();
    int raw = readMoistureRaw();
    int pct = readMoisturePct();
    Serial.print("Soil: "); Serial.print(moistureBar(pct));
    Serial.print("  raw: "); Serial.print(raw);
    Serial.print("  pump: "); Serial.println(pumpRunning ? "ON" : "off");

    if (raw > 4090) Serial.println("  ⚠ Raw=4095 — sensor may not be in soil or wiring loose");
    if (raw < 100)  Serial.println("  ⚠ Raw very low — check wiring");

    if (pct < PUMP_ON_BELOW  && !pumpRunning) { Serial.println("  → Dry — auto pump ON");  pumpOn(); }
    if (pct >= PUMP_OFF_ABOVE &&  pumpRunning) { Serial.println("  → Wet — auto pump OFF"); pumpOff(); }
  }

  if (Serial.available()) {
    char cmd = Serial.read();
    if (cmd == 'p') { pumpRunning ? pumpOff() : pumpOn(); }
    if (cmd == 'r') { Serial.print("Raw ADC: "); Serial.println(readMoistureRaw()); }
    if (cmd == 'c') {
      Serial.println("\n── Calibration ──");
      Serial.println("Keep sensor DRY, wait 3s...");
      delay(3000);
      int dryVal = readMoistureRaw();
      Serial.print("DRY_RAW = "); Serial.println(dryVal);
      Serial.println("Put sensor in WET soil/water, wait 5s...");
      delay(5000);
      int wetVal = readMoistureRaw();
      Serial.print("WET_RAW = "); Serial.println(wetVal);
      Serial.println("\nUpdate your main code:");
      Serial.print("#define DRY_RAW  "); Serial.println(dryVal);
      Serial.print("#define WET_RAW  "); Serial.println(wetVal);
      Serial.println();
    }
  }
}
