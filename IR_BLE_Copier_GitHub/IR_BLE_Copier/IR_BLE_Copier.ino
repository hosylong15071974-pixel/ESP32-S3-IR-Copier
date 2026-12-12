/*
  IR + BLE Copier  -  ESP32-S3 Super Mini
  Made by Khanh

  Thu vien can cai (Library Manager):
    - Adafruit SSD1306, Adafruit GFX
    - IRremoteESP8266
    - NimBLE-Arduino  (phien ban 2.x)
  Board: ESP32S3 Dev Module, USB CDC On Boot = Enabled
  SD: FAT32

  So do chan:
    SD    CS=11 MOSI=10 CLK=9 MISO=8
    Nut   UP=1 DOWN=2 OK=6   (noi xuong GND, dung INPUT_PULLUP)
    OLED  SDA=12 SCL=13 (SSD1306 128x64, dia chi 0x3C)
    IR    TX (OUT)=5   RX (DAT)=4

  Thao tac chung:
    UP / DOWN bam ngan = len / xuong
    OK = chon
    DOWN giu lau (>0.6s) = quay lai (o cac man hinh danh sach)
*/

#include <Arduino.h>
#include <string.h>
#include <WiFi.h>
#include <DNSServer.h>
#include <WebServer.h>
#include <Wire.h>
#include <SPI.h>
#include <SD.h>
#include <vector>
#include <algorithm>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <IRutils.h>
#include <NimBLEDevice.h>
#include "BleDev.h"
// ---------------- WIFI AP ----------------
const char* WIFI_AP_SSID = "ESP32-S3-IR";   // ten WiFi co dinh, khong doi
bool wifiAPOn = false;

// ----- Trang hien thi khi dien thoai ket noi vao (captive portal) -----
// SUA DONG CHU NAY LAI THANH NOI DUNG BAN MUON:
const char* CAPTIVE_MESSAGE = "Day la WiFi test cua Khanh";

const IPAddress AP_IP(192, 168, 4, 1);
const byte DNS_PORT = 53;
DNSServer dnsServer;
WebServer webServer(80);

void handleCaptivePage() {
  String html = "<!DOCTYPE html><html><head><meta charset='utf-8'>"
                "<meta name='viewport' content='width=device-width, initial-scale=1'>"
                "<title>WiFi</title></head><body style=\"font-family:sans-serif;"
                "display:flex;align-items:center;justify-content:center;height:100vh;"
                "margin:0;text-align:center;padding:16px;\">"
                "<h2>" + String(CAPTIVE_MESSAGE) + "</h2></body></html>";
  webServer.send(200, "text/html", html);
}


// ---------------- PIN ----------------
#define PIN_SD_CS    11
#define PIN_SD_MOSI  10
#define PIN_SD_SCK    9
#define PIN_SD_MISO   8
#define PIN_UP        1
#define PIN_DOWN      2
#define PIN_OK        6
#define PIN_SDA      12
#define PIN_SCL      13
#define PIN_IR_TX     5
#define PIN_IR_RX     4

// Do pin: chan ADC1 ranh (GPIO7), doi lai neu ban noi vao chan khac.
// Can mot cau phan ap tu + pin xuong GND (vd 2 dien tro 100k bang nhau = ty le 2.0)
#define PIN_BATT_ADC         7
#define BATT_DIVIDER_RATIO   2.0f   // doi theo ty le cau phan ap thuc te
#define BATT_VMIN            3.3f   // dien ap pin can (~0%)
#define BATT_VMAX            4.2f   // dien ap pin day (100%)
#define BATT_READ_PERIOD_MS  2000

// ---------------- CONFIG ----------------
#define LONG_MS       600
#define IR_BUF_SIZE   1024
#define IR_TIMEOUT_MS 50
#define IR_FREQ       38000
#define BLE_MAX_DEV   50

// ---------------- OBJECTS ----------------
Adafruit_SSD1306 display(128, 64, &Wire, -1);
IRrecv irrecv(PIN_IR_RX, IR_BUF_SIZE, IR_TIMEOUT_MS, false);
IRsend irsend(PIN_IR_TX);
decode_results irRes;

bool sdOK = false;

// ---------------- BUTTON ----------------
struct Button {
  uint8_t pin;
  bool raw = false, down = false, longDone = false;
  uint32_t tEdge = 0, tPress = 0;
  bool pressEdge = false, shortRel = false, longEdge = false;
  void begin(uint8_t p) { pin = p; pinMode(p, INPUT_PULLUP); }
  void update() {
    pressEdge = shortRel = longEdge = false;
    bool r = (digitalRead(pin) == LOW);
    uint32_t now = millis();
    if (r != raw) { raw = r; tEdge = now; }
    if (now - tEdge > 25 && r != down) {
      down = r;
      if (down) { pressEdge = true; tPress = now; longDone = false; }
      else if (!longDone) shortRel = true;
    }
    if (down && !longDone && now - tPress >= LONG_MS) { longDone = true; longEdge = true; }
  }
};
Button bUp, bDown, bOk;

// Giu Up+Down cung luc >= DELETE_HOLD_MS de xoa file dang chon trong danh sach
#define DELETE_HOLD_MS 600
uint32_t deleteComboStart = 0;

// ---------------- SCREENS ----------------
enum Scr { SCR_MAIN, SCR_IR_MENU, SCR_IR_COPY, SCR_IR_LIST,
           SCR_BLE_MENU, SCR_BLE_SCAN, SCR_BLE_INFO, SCR_BLE_LIST, SCR_WIFI_AP };
Scr scr = SCR_MAIN;
int sel = 0, topRow = 0;

String toast;
uint32_t toastUntil = 0;
void showToast(const String& s, uint32_t ms = 1500) { toast = s; toastUntil = millis() + ms; }

// ================= DISPLAY HELPERS =================
void drawShark(int ox, int oy) {
  // than
  display.fillTriangle(ox + 15, oy + 32, ox + 95, oy + 16, ox + 95, oy + 46, WHITE);
  // mui
  display.fillTriangle(ox + 95, oy + 16, ox + 95, oy + 46, ox + 118, oy + 33, WHITE);
  // vay lung
  display.fillTriangle(ox + 52, oy + 24, ox + 62, oy + 4, ox + 78, oy + 20, WHITE);
  // duoi
  display.fillTriangle(ox + 15, oy + 32, ox + 0, oy + 12, ox + 8, oy + 32, WHITE);
  display.fillTriangle(ox + 15, oy + 32, ox + 0, oy + 52, ox + 8, oy + 32, WHITE);
  // vay bung
  display.fillTriangle(ox + 60, oy + 40, ox + 52, oy + 52, ox + 72, oy + 42, WHITE);
  // mat, mang, mieng
  display.fillCircle(ox + 100, oy + 28, 2, BLACK);
  display.drawLine(ox + 82, oy + 24, ox + 82, oy + 34, BLACK);
  display.drawLine(ox + 86, oy + 23, ox + 86, oy + 35, BLACK);
  display.drawLine(ox + 90, oy + 24, ox + 90, oy + 34, BLACK);
  display.drawLine(ox + 98, oy + 38, ox + 116, oy + 35, BLACK);
  for (int i = 0; i < 4; i++)  // rang
    display.drawPixel(ox + 102 + i * 4, oy + 37 - i / 2, BLACK);
}

void showSplash() {
  for (int f = 0; f < 24; f++) {
    display.clearDisplay();
    drawShark(4, 2);
    for (int b = 0; b < 4; b++) {  // bong bong
      int bx = 110 + b * 4 - (b % 2) * 6;
      int by = 40 - ((f * 3 + b * 9) % 40);
      display.drawCircle(bx, by + 8, 1 + b % 2, WHITE);
    }
    display.setTextSize(1);
    display.setTextColor(WHITE);
    display.setCursor(31, 56);
    display.print("Made by Khanh");
    display.display();
    delay(100);
  }
}

void drawTitle(const char* t) {
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(0, 0);
  display.print(t);
  display.drawFastHLine(0, 9, 128, WHITE);
}

void drawHint(const char* h) {
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(0, 56);
  display.print(h);
}

// ================= BATTERY =================
int battPercentCached = -1;
uint32_t battLastRead = 0;

int readBatteryPercentRaw() {
  int raw = analogRead(PIN_BATT_ADC);
  float vAdc = raw / 4095.0f * 3.3f;          // ESP32-S3 ADC 12-bit, Vref ~3.3V
  float vBatt = vAdc * BATT_DIVIDER_RATIO;
  float pct = (vBatt - BATT_VMIN) / (BATT_VMAX - BATT_VMIN) * 100.0f;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return (int)(pct + 0.5f);
}

int getBatteryPercent() {
  uint32_t now = millis();
  if (battPercentCached < 0 || now - battLastRead >= BATT_READ_PERIOD_MS) {
    battLastRead = now;
    battPercentCached = readBatteryPercentRaw();
  }
  return battPercentCached;
}

void drawBatteryPercent() {
  int pct = getBatteryPercent();
  char buf[6];
  snprintf(buf, sizeof(buf), "%d%%", pct);
  int w = (int)strlen(buf) * 6;   // text size 1 ~ 6px/ky tu
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(128 - w, 0);
  display.print(buf);
}

void drawRows(const std::vector<String>& v, int selected, int& top) {
  const int rows = 4;
  if (selected < top) top = selected;
  if (selected >= top + rows) top = selected - rows + 1;
  for (int i = 0; i < rows; i++) {
    int idx = top + i;
    if (idx >= (int)v.size()) break;
    int y = 11 + i * 10;
    display.setCursor(0, y);
    display.print(idx == selected ? ">" : " ");
    String s = v[idx];
    if (s.length() > 20) s = s.substring(0, 20);
    display.setCursor(8, y);
    display.print(s);
  }
}

void drawWave(const uint16_t* d, uint16_t n, int y0, int y1) {
  uint32_t total = 0;
  for (uint16_t i = 0; i < n; i++) total += d[i];
  if (!total) return;
  uint32_t acc = 0;
  for (uint16_t i = 0; i < n; i++) {
    int xs = (uint64_t)acc * 127 / total;
    acc += d[i];
    int xe = (uint64_t)acc * 127 / total;
    int y = (i % 2 == 0) ? y0 : y1;
    display.drawFastHLine(xs, y, xe - xs + 1, WHITE);
    if (i > 0) display.drawFastVLine(xs, y0, y1 - y0 + 1, WHITE);
  }
}

// ================= SD HELPERS =================
bool initSD() {
  SPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
  if (!SD.begin(PIN_SD_CS, SPI, 4000000)) return false;
  if (!SD.exists("/ir"))  SD.mkdir("/ir");
  if (!SD.exists("/ble")) SD.mkdir("/ble");
  return true;
}

void listDir(const char* dir, std::vector<String>& v) {
  v.clear();
  File d = SD.open(dir);
  if (!d) return;
  File e;
  while ((e = d.openNextFile())) {
    if (!e.isDirectory()) {
      String n = e.name();
      int s = n.lastIndexOf('/');
      if (s >= 0) n = n.substring(s + 1);
      v.push_back(n);
    }
    e.close();
  }
  d.close();
  std::sort(v.begin(), v.end(), [](const String& a, const String& b) { return a < b; });
}

String nextPath(const char* dir, const char* prefix) {
  char p[40];
  for (int i = 1; i < 1000; i++) {
    snprintf(p, sizeof(p), "%s/%s_%03d.txt", dir, prefix, i);
    if (!SD.exists(p)) break;
  }
  return String(p);
}

// ================= IR =================
enum IrState { IR_IDLE, IR_WAIT, IR_DONE };
IrState irState = IR_IDLE;
uint16_t* irBuf = nullptr;
uint16_t irLen = 0;
std::vector<String> irFiles;

void irFree() { if (irBuf) { delete[] irBuf; irBuf = nullptr; } irLen = 0; }

void irStartCapture() {
  irFree();
  irrecv.enableIRIn();
  irState = IR_WAIT;
}
void irStopCapture() {
  irrecv.disableIRIn();
  irState = IR_IDLE;
}

void irPoll() {
  if (irState != IR_WAIT) return;
  if (irrecv.decode(&irRes)) {
    uint16_t n = getCorrectedRawLength(&irRes);
    if (n >= 6) {
      irBuf = resultToRawArray(&irRes);  // don vi us, chinh xac tu rawbuf
      irLen = n;
      irrecv.disableIRIn();
      irState = IR_DONE;
    } else {
      irrecv.resume();
    }
  }
}

bool irSave() {
  if (!sdOK || !irBuf) return false;
  String path = nextPath("/ir", "IR");
  File f = SD.open(path, FILE_WRITE);
  if (!f) return false;
  f.printf("FREQ %u\nLEN %u\nRAW", IR_FREQ, irLen);
  for (uint16_t i = 0; i < irLen; i++) { f.print(' '); f.print(irBuf[i]); }
  f.println();
  f.close();
  return true;
}

bool irLoad(const String& name, uint16_t** out, uint16_t* n, uint16_t* freq) {
  File f = SD.open("/ir/" + name);
  if (!f) return false;
  f.find("FREQ"); *freq = f.parseInt();
  f.find("LEN");  *n = f.parseInt();
  if (*n == 0 || *n > 4096) { f.close(); return false; }
  f.find("RAW");
  *out = new uint16_t[*n];
  for (uint16_t i = 0; i < *n; i++) (*out)[i] = (uint16_t)f.parseInt();
  f.close();
  return true;
}

// Phat lap lai khi giu OK; tha nut se dung sau khi khung IR hien tai ket thuc.
void irTransmitWhileHeld(const String& name) {
  uint16_t* buf = nullptr;
  uint16_t n = 0, fq = IR_FREQ;

  if (!irLoad(name, &buf, &n, &fq)) {
    showToast("Loi doc file");
    return;
  }

  display.clearDisplay();
  drawTitle("PHAT IR LIEN TUC");
  display.setCursor(0, 16);
  display.print("Dang phat:");
  display.setCursor(0, 28);
  display.print(name);
  drawHint("Tha OK de dung");
  display.display();

  // bOk.down da duoc xac nhan boi bo loc nut nhan trong loop().
  // Gui lai mau IR voi khoang nghi ngan de phat nhanh hon.
  while (bOk.down) {
    irsend.sendRaw(buf, n, fq / 1000);
    bOk.update();       // cap nhat trang thai nut trong luc phat
    if (bOk.down) delay(10);
  }

  delete[] buf;
}

// ================= BLE =================
std::vector<BleDev> bleDevs;
enum BleState { BS_IDLE, BS_SCAN, BS_STOP };
BleState bleState = BS_IDLE;
bool bleInited = false;
bool bleAdvOn = false;
bool bleAddrCloned = false;
BleDev bleCur;                       // thiet bi dang xem / dang phat
std::vector<String> bleFiles, bleLabels;
uint32_t lastPoll = 0;

String toHex(const std::vector<uint8_t>& d) {
  String s; char t[3];
  for (auto b : d) { snprintf(t, 3, "%02X", b); s += t; }
  return s;
}
void fromHex(const String& s, std::vector<uint8_t>& d) {
  d.clear();
  for (unsigned i = 0; i + 1 < s.length(); i += 2)
    d.push_back((uint8_t)strtoul(s.substring(i, i + 2).c_str(), nullptr, 16));
}

void bleInitScanMode() {
  if (bleInited) { NimBLEDevice::deinit(true); bleInited = false; }
  NimBLEDevice::init("");
  NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_PUBLIC);
  bleInited = true;
}
void bleDeinit() {
  if (bleInited) { NimBLEDevice::deinit(true); bleInited = false; }
}

void bleStartScan() {
  bleInitScanMode();
  bleDevs.clear();
  NimBLEScan* sc = NimBLEDevice::getScan();
  sc->clearResults();
  sc->setActiveScan(true);
  sc->setInterval(100);
  sc->setWindow(99);
  sc->start(0, false);      // quet lien tuc
  bleState = BS_SCAN;
}
void bleStopScan() {
  NimBLEDevice::getScan()->stop();
  bleState = BS_STOP;
}

void blePoll() {
  if (bleState != BS_SCAN) return;
  if (millis() - lastPoll < 300) return;
  lastPoll = millis();
  NimBLEScanResults r = NimBLEDevice::getScan()->getResults();
  for (int i = 0; i < (int)r.getCount(); i++) {
    const NimBLEAdvertisedDevice* d = r.getDevice(i);
    if (!d) continue;
    String a = String(d->getAddress().toString().c_str());
    int found = -1;
    for (int k = 0; k < (int)bleDevs.size(); k++)
      if (bleDevs[k].addr == a) { found = k; break; }
    if (found < 0) {
      if ((int)bleDevs.size() >= BLE_MAX_DEV) continue;
      BleDev nd;
      nd.addr = a;
      nd.type = d->getAddress().getType();
      bleDevs.push_back(nd);
      found = bleDevs.size() - 1;
    }
    BleDev& b = bleDevs[found];
    b.rssi = d->getRSSI();
    b.name = String(d->getName().c_str());
    const std::vector<uint8_t>& p = d->getPayload();
    b.data.assign(p.begin(), p.end());
  }
}

String bleLabel(const BleDev& d) {
  String s = d.name.length() ? d.name : d.addr;
  return s;
}

bool bleSave(const BleDev& d) {
  if (!sdOK) return false;
  String path = nextPath("/ble", "BLE");
  File f = SD.open(path, FILE_WRITE);
  if (!f) return false;
  String nm = d.name; nm.replace("\n", " ");
  f.printf("ADDR %s\nTYPE %u\nRSSI %d\nNAME %s\nDATA %s\n",
           d.addr.c_str(), d.type, d.rssi, nm.c_str(), toHex(d.data).c_str());
  f.close();
  return true;
}

bool bleLoad(const String& file, BleDev& d) {
  File f = SD.open("/ble/" + file);
  if (!f) return false;
  d = BleDev();
  while (f.available()) {
    String line = f.readStringUntil('\n'); line.trim();
    if      (line.startsWith("ADDR ")) d.addr = line.substring(5);
    else if (line.startsWith("TYPE ")) d.type = line.substring(5).toInt();
    else if (line.startsWith("RSSI ")) d.rssi = line.substring(5).toInt();
    else if (line.startsWith("NAME ")) d.name = line.substring(5);
    else if (line.startsWith("DATA ")) fromHex(line.substring(5), d.data);
  }
  f.close();
  return d.addr.length() > 0 && d.data.size() > 0;
}

void bleRefreshFiles() {
  listDir("/ble", bleFiles);
  bleLabels.clear();
  for (auto& fn : bleFiles) {
    BleDev d;
    bleLabels.push_back(bleLoad(fn, d) ? bleLabel(d) : fn);
  }
}

// Tach payload thanh Advertising data (<=31B) va Scan response (<=31B)
void splitPayload(const std::vector<uint8_t>& p, std::vector<uint8_t>& adv, std::vector<uint8_t>& sr) {
  adv.clear(); sr.clear();
  size_t i = 0; bool inSr = false;
  while (i < p.size()) {
    uint8_t l = p[i];
    size_t tot = (size_t)l + 1;
    if (l == 0 || i + tot > p.size()) break;
    if (!inSr && adv.size() + tot > 31) inSr = true;
    std::vector<uint8_t>& t = inSr ? sr : adv;
    if (t.size() + tot <= 31) t.insert(t.end(), p.begin() + i, p.begin() + i + tot);
    i += tot;
  }
}

void bleStartAdv(const BleDev& d) {
  bleDeinit();
  NimBLEDevice::init("");
  bleInited = true;

  // Chi gia dia chi duoc khi la "static random" (2 bit cao = 11)
  bleAddrCloned = false;
  unsigned first = strtoul(d.addr.substring(0, 2).c_str(), nullptr, 16);
  if (d.type == 1 && (first & 0xC0) == 0xC0) {
    NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_RANDOM);
    bleAddrCloned = NimBLEDevice::setOwnAddr(NimBLEAddress(d.addr.c_str(), BLE_ADDR_RANDOM));
  }

  std::vector<uint8_t> a, s;
  splitPayload(d.data, a, s);

  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  NimBLEAdvertisementData ad, sd;
  ad.addData(a.data(), a.size());
  if (!s.empty()) sd.addData(s.data(), s.size());
  adv->setAdvertisementData(ad);
  if (!s.empty()) adv->setScanResponseData(sd);
  adv->start();
  bleAdvOn = true;
  bleCur = d;
}
void bleStopAdv() {
  if (bleInited) NimBLEDevice::getAdvertising()->stop();
  bleAdvOn = false;
  bleDeinit();
}

void wifiAPStart() {
  if (bleState == BS_SCAN) {
    bleStopScan();
  }

  if (bleAdvOn) {
    bleStopAdv();
  } else if (bleInited) {
    bleDeinit();
  }

  WiFi.mode(WIFI_AP);
  // SSID khong truyen mat khau (nullptr) => mang mo, khong can nhap mat khau
  wifiAPOn = WiFi.softAP(WIFI_AP_SSID, nullptr);
  WiFi.setTxPower(WIFI_POWER_19_5dBm);   // cong suat phat toi da => song khoe hon
  WiFi.softAPConfig(AP_IP, AP_IP, IPAddress(255, 255, 255, 0));

  // DNS: tra loi MOI ten mien ve dia chi cua ESP32 => dien thoai nghi la
  // "mang can dang nhap" va tu mo trinh duyet toi trang captive portal ben duoi.
  dnsServer.start(DNS_PORT, "*", AP_IP);

  // Cac duong dan dien thoai/may tinh tu dong goi de kiem tra co Internet khong;
  // tra ve trang cua minh cho tat ca de kich hoat man hinh captive portal.
  webServer.on("/generate_204", handleCaptivePage);   // Android
  webServer.on("/gen_204", handleCaptivePage);        // Android
  webServer.on("/hotspot-detect.html", handleCaptivePage); // iOS/macOS
  webServer.on("/library/test/success.html", handleCaptivePage); // iOS cu
  webServer.on("/connecttest.txt", handleCaptivePage); // Windows
  webServer.on("/ncsi.txt", handleCaptivePage);        // Windows
  webServer.on("/", handleCaptivePage);
  webServer.onNotFound(handleCaptivePage);
  webServer.begin();

  showToast(wifiAPOn ? "WiFi AP da bat" : "Loi bat WiFi");
}

void wifiAPStop() {
  webServer.stop();
  dnsServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  wifiAPOn = false;
  showToast("WiFi AP da tat");
}

// Goi lien tuc trong loop() khi AP dang bat, de tra loi DNS va phuc vu trang web.
void wifiAPPoll() {
  if (!wifiAPOn) return;
  dnsServer.processNextRequest();
  webServer.handleClient();
}

// ================= MENUS =================
const char* mainItems[]   = { "IR transmitter", "Bluetooth", "WiFi AP" };
const char* irMenuItems[] = { "Sao chep IR", "Save list IR" };
const char* bleMenuItems[] = { "Truy tim Bluetooth", "Save list BLE" };

void drawMenu(const char* title, const char** items, int n) {
  display.clearDisplay();
  drawTitle(title);
  for (int i = 0; i < n; i++) {
    display.setCursor(0, 16 + i * 12);
    display.print(i == sel ? "> " : "  ");
    display.print(items[i]);
  }
  if (!sdOK) { display.setCursor(0, 56); display.print("Khong co the SD!"); }
}

bool navMenu(int n) {  // tra ve true neu da doi sel
  if (bUp.shortRel)   { sel = (sel + n - 1) % n; return true; }
  if (bDown.shortRel) { sel = (sel + 1) % n;     return true; }
  return false;
}
void navList(int n) {
  if (n <= 0) return;
  if (bUp.shortRel)   sel = (sel + n - 1) % n;
  if (bDown.shortRel) sel = (sel + 1) % n;
}
void go(Scr s) { scr = s; sel = 0; topRow = 0; }

// ================= SETUP / LOOP =================
void setup() {
  Serial.begin(115200);
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  display.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  display.clearDisplay(); display.display();
  bUp.begin(PIN_UP); bDown.begin(PIN_DOWN); bOk.begin(PIN_OK);
  showSplash();
  sdOK = initSD();
  irsend.begin();
  go(SCR_MAIN);
}

void loop() {
  bUp.update(); bDown.update(); bOk.update();
  irPoll();
  blePoll();
  wifiAPPoll();

  display.clearDisplay();

  switch (scr) {
    // ---------- MAIN ----------
    case SCR_MAIN:
      navMenu(3);
      if (bOk.shortRel) { if (sel == 0) go(SCR_IR_MENU); else if (sel == 1) go(SCR_BLE_MENU); else go(SCR_WIFI_AP); }
      drawMenu("MENU", mainItems, 3);
      break;

    // ---------- IR MENU ----------
    case SCR_IR_MENU:
      navMenu(2);
      if (bDown.longEdge) { go(SCR_MAIN); break; }
      if (bOk.shortRel) {
        if (sel == 0) { go(SCR_IR_COPY); irState = IR_IDLE; }
        else { listDir("/ir", irFiles); go(SCR_IR_LIST); }
        break;
      }
      drawMenu("IR TRANSMITTER", irMenuItems, 2);
      display.setCursor(0, 56); display.print("Giu Down: quay lai");
      break;

    // ---------- IR COPY ----------
    case SCR_IR_COPY:
      drawTitle("SAO CHEP IR");
      if (irState == IR_IDLE) {
        if (bOk.shortRel) irStartCapture();
        if (bDown.shortRel) { irFree(); go(SCR_IR_MENU); break; }
        display.setCursor(0, 20); display.print("Nhan OK de bat dau");
        display.setCursor(0, 32); display.print("thu song hong ngoai");
        drawHint("OK:Bat dau Dn:Back");
      } else if (irState == IR_WAIT) {
        if (bOk.shortRel) { irStopCapture(); break; }
        display.setCursor(0, 14); display.print("Huong remote vao module");
        display.setCursor(0, 26); display.print("Dang cho song...  0%");
        int x = (millis() / 20) % 128;
        display.drawFastHLine(0, 44, 128, WHITE);
        display.fillRect(x, 41, 8, 6, WHITE);
        drawHint("OK:Huy");
      } else {  // IR_DONE
        if (bOk.shortRel) { irFree(); irState = IR_IDLE; break; }
        if (bUp.shortRel) {
          showToast(irSave() ? "Da luu vao SD" : "Luu that bai");
          irFree(); irState = IR_IDLE; break;
        }
        if (bDown.shortRel) { irFree(); irState = IR_IDLE; go(SCR_IR_MENU); break; }
        display.setCursor(0, 12);
        display.printf("Sao chep 100%%  %u xung", irLen);
        drawWave(irBuf, irLen, 26, 46);
        drawHint("OK:Huy Up:Luu Dn:Back");
      }
      break;

    // ---------- IR LIST ----------
    case SCR_IR_LIST:
      drawTitle("SAVE LIST IR");
      navList(irFiles.size());
      if (bDown.longEdge && !bUp.down) { go(SCR_IR_MENU); break; }
      if (!irFiles.empty() && bUp.down && bDown.down) {
        if (!deleteComboStart) deleteComboStart = millis();
        if (millis() - deleteComboStart >= DELETE_HOLD_MS) {
          String delName = irFiles[sel];
          SD.remove("/ir/" + delName);
          listDir("/ir", irFiles);
          if (sel >= (int)irFiles.size()) sel = irFiles.empty() ? 0 : (int)irFiles.size() - 1;
          showToast("Da xoa: " + delName);
          deleteComboStart = 0;
          break;
        }
      } else {
        deleteComboStart = 0;
      }
      if (irFiles.empty()) {
        display.setCursor(0, 24); display.print("Chua co song nao");
      } else {
        drawRows(irFiles, sel, topRow);
        if (bOk.pressEdge) { irTransmitWhileHeld(irFiles[sel]); }
      }
      drawHint(deleteComboStart ? "Giu de xoa..." : "Giu OK:phat U+D:Xoa");
      break;

    // ---------- BLE MENU ----------
    case SCR_BLE_MENU:
      navMenu(2);
      if (bDown.longEdge) { go(SCR_MAIN); break; }
      if (bOk.shortRel) {
        if (sel == 0) { bleState = BS_IDLE; go(SCR_BLE_SCAN); }
        else { bleRefreshFiles(); go(SCR_BLE_LIST); }
        break;
      }
      drawMenu("BLUETOOTH", bleMenuItems, 2);
      display.setCursor(0, 56); display.print("Giu Down: quay lai");
      break;

    // ---------- BLE SCAN ----------
    case SCR_BLE_SCAN:
      if (bleState == BS_IDLE) {
        drawTitle("TRUY TIM BLUETOOTH");
        if (bOk.shortRel) { bleStartScan(); sel = 0; topRow = 0; break; }
        if (bDown.shortRel) { bleDeinit(); go(SCR_BLE_MENU); break; }
        display.setCursor(0, 20); display.print("Nhan OK de quet");
        display.setCursor(0, 32); display.print("song Bluetooth");
        drawHint("OK:Quet Dn:Back");
      } else {
        char t[24]; snprintf(t, sizeof(t), "%s BLE (%d)", bleState == BS_SCAN ? "QUET" : "DUNG", (int)bleDevs.size());
        drawTitle(t);
        navList(bleDevs.size());
        if (bDown.longEdge) { if (bleState == BS_SCAN) bleStopScan(); bleDeinit(); bleState = BS_IDLE; go(SCR_BLE_MENU); break; }
        if (bOk.shortRel) {
          if (bleState == BS_SCAN) bleStopScan();
          else if (!bleDevs.empty()) { bleCur = bleDevs[sel]; scr = SCR_BLE_INFO; break; }
        }
        std::vector<String> rows;
        for (auto& d : bleDevs) { rows.push_back(bleLabel(d) + " " + String(d.rssi)); }
        drawRows(rows, sel, topRow);
        drawHint(bleState == BS_SCAN ? "OK:Dung Up/Dn:Chon" : "OK:Xem Giu Dn:Back");
      }
      break;

    // ---------- BLE INFO ----------
    case SCR_BLE_INFO:
      drawTitle("THONG TIN BLE");
      if (bUp.shortRel) { showToast(bleSave(bleCur) ? "Da luu vao SD" : "Luu that bai"); }
      if (bDown.shortRel) { scr = SCR_BLE_SCAN; break; }
      display.setCursor(0, 12); display.print("Ten: ");  display.print(bleCur.name.length() ? bleCur.name : "(none)");
      display.setCursor(0, 22); display.print(bleCur.addr);
      display.setCursor(0, 32); display.printf("Type:%u RSSI:%d", bleCur.type, bleCur.rssi);
      display.setCursor(0, 42); display.printf("Payload: %u byte", (unsigned)bleCur.data.size());
      drawHint("Up:Luu Dn:Back");
      break;

    // ---------- BLE LIST ----------
    case SCR_BLE_LIST:
      if (bleAdvOn) {
        drawTitle("DANG PHAT BLE");
        if (bOk.shortRel || bDown.shortRel) { bleStopAdv(); break; }
        display.setCursor(0, 14); display.print(bleCur.name.length() ? bleCur.name : "(no name)");
        display.setCursor(0, 24); display.print(bleCur.addr);
        display.setCursor(0, 36);
        display.print(bleAddrCloned ? "Dia chi: da gia lap" : "Dia chi: khong doi");
        display.setCursor(0, 46); display.printf("Payload: %u byte", (unsigned)bleCur.data.size());
        drawHint("OK/Dn: Dung phat");
      } else {
        drawTitle("SAVE LIST BLE");
        navList(bleLabels.size());
        if (bDown.longEdge && !bUp.down) { go(SCR_BLE_MENU); break; }
        if (!bleFiles.empty() && bUp.down && bDown.down) {
          if (!deleteComboStart) deleteComboStart = millis();
          if (millis() - deleteComboStart >= DELETE_HOLD_MS) {
            String delFile = bleFiles[sel];
            SD.remove("/ble/" + delFile);
            bleRefreshFiles();
            if (sel >= (int)bleFiles.size()) sel = bleFiles.empty() ? 0 : (int)bleFiles.size() - 1;
            showToast("Da xoa: " + delFile);
            deleteComboStart = 0;
            break;
          }
        } else {
          deleteComboStart = 0;
        }
        if (bleLabels.empty()) {
          display.setCursor(0, 24); display.print("Chua co song nao");
        } else {
          drawRows(bleLabels, sel, topRow);
          if (bOk.shortRel) {
            BleDev d;
            if (bleLoad(bleFiles[sel], d)) bleStartAdv(d);
            else showToast("Loi doc file");
          }
        }
        drawHint(deleteComboStart ? "Giu de xoa..." : "OK:Phat U+D:Xoa");
      }
      break;

    // ---------- WIFI AP ----------
    case SCR_WIFI_AP:
      drawTitle("WIFI AP TEST");
      if (bDown.longEdge) {
        if (wifiAPOn) wifiAPStop();
        go(SCR_MAIN);
        break;
      }
      if (bOk.shortRel) {
        if (wifiAPOn) wifiAPStop();
        else wifiAPStart();
      }
      display.setCursor(0, 16);
      display.print(wifiAPOn ? "Trang thai: BAT" : "Trang thai: TAT");
      display.setCursor(0, 28);
      display.print("SSID: ");
      display.print(WIFI_AP_SSID);
      display.setCursor(0, 40);
      display.print(wifiAPOn ? "Khong mat khau" : "");
      display.setCursor(0, 52);
      if (wifiAPOn) {
        display.print(WiFi.softAPIP());
      } else {
        display.print("OK: Bat WiFi AP");
      }
      break;
  }

  drawBatteryPercent();

  if (millis() < toastUntil) {
    display.fillRect(0, 22, 128, 20, BLACK);
    display.drawRect(0, 22, 128, 20, WHITE);
    display.setCursor(6, 28);
    display.print(toast);
  }
  display.display();
  delay(10);
}
