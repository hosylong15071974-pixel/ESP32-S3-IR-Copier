/*
 * TV GONE (IR Copier v3) - ESP32-S3 Super Mini
 * Thu (copy) va phat nguyen ban tia hong ngoai, luu file .bin len the micro SD
 *
 * Thu vien: Adafruit SSD1306, Adafruit GFX
 * Board: ESP32S3 Dev Module, USB CDC On Boot: Enabled
 *
 * Gia dinh module IR:
 *   OUT (GPIO5) = ra cua mat thu (idle HIGH, co tin hieu -> LOW, kieu VS1838)
 *   DAT (GPIO4) = vao cua mat phat (HIGH = LED sang)
 */

#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <SD.h>
#include <vector>
#include <algorithm>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ---------------- Chan ----------------
#define OLED_SDA 12
#define OLED_SCL 13
#define BTN_UP 1
#define BTN_DOWN 2
#define BTN_OK 6
#define SD_CS 11
#define SD_MOSI 10
#define SD_SCK 9
#define SD_MISO 8
#define IR_RX_PIN 5
#define IR_TX_PIN 4

// ---------------- Cau hinh ----------------
#define OLED_ADDR 0x3C
#define CARRIER_HZ 38000
#define MAX_PULSES 600
#define FRAME_GAP_US 30000     // im lang > 30ms = het 1 khung
#define MIN_PULSES 6
#define MARK_EXCESS_US 20      // mat thu do mark dai hon that / space ngan hon that ~20us -> bu lai khi phat
#define PERIOD_MS 110          // chu ky lap lai khi phat lien tuc (chuan NEC)
#define MIN_GAP_MS 30
#define IR_DIR "/ir"

// Cuong do = duty cua song mang 38kHz: 10%,20%,30%,40%,50% (8 bit)
static const uint8_t DUTY_TAB[5] = {26, 51, 77, 102, 128};
int txLevel = 3;  // 1..5

Adafruit_SSD1306 display(128, 64, &Wire, -1);

// ---------------- Thu IR (ngat) ----------------
volatile uint16_t isrBuf[MAX_PULSES];
volatile uint16_t isrLen = 0;
volatile bool isrInFrame = false;
volatile uint32_t isrLast = 0;

void IRAM_ATTR irIsr() {
  uint32_t now = micros();
  if (!isrInFrame) {
    if (digitalRead(IR_RX_PIN) == LOW) {   // canh xuong dau tien = bat dau mark
      isrInFrame = true;
      isrLen = 0;
    }
    isrLast = now;
    return;
  }
  uint32_t dt = now - isrLast;
  isrLast = now;
  if (isrLen < MAX_PULSES) isrBuf[isrLen++] = dt > 65535 ? 65535 : (uint16_t)dt;
}

uint16_t sig[MAX_PULSES];
uint16_t sigLen = 0;

// ---------------- Phat IR ----------------
void carrierInit() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(IR_TX_PIN, CARRIER_HZ, 8);
#else
  ledcSetup(0, CARRIER_HZ, 8);
  ledcAttachPin(IR_TX_PIN, 0);
#endif
}

inline void carrier(bool on) {
  uint32_t duty = on ? DUTY_TAB[txLevel - 1] : 0;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(IR_TX_PIN, duty);
#else
  ledcWrite(0, duty);
#endif
}

// Phat 1 khung nguyen ban. Chan = mark (co song mang 38kHz), le = space.
// Dung moc thoi gian tuyet doi nen khong bi troi.
void irSend(const uint16_t *d, uint16_t n) {
  uint32_t t = micros();
  for (uint16_t i = 0; i < n; i++) {
    bool mark = (i & 1) == 0;
    int32_t dur = d[i];
    dur += mark ? -MARK_EXCESS_US : MARK_EXCESS_US;
    if (dur < 50) dur = 50;
    carrier(mark);
    t += (uint32_t)dur;
    while ((int32_t)(micros() - t) < 0) { }
  }
  carrier(false);
}

// ---------------- Nut nhan ----------------
struct Btn {
  uint8_t pin;
  bool last;
  uint32_t t;
};
Btn btns[3] = {{BTN_UP, HIGH, 0}, {BTN_DOWN, HIGH, 0}, {BTN_OK, HIGH, 0}};

bool pressed(int i) {
  bool cur = digitalRead(btns[i].pin);
  bool res = false;
  if (cur != btns[i].last && millis() - btns[i].t > 30) {
    btns[i].t = millis();
    btns[i].last = cur;
    if (cur == LOW) res = true;
  }
  return res;
}
#define P_UP pressed(0)
#define P_DOWN pressed(1)
#define P_OK pressed(2)

void syncButtons() {
  for (int i = 0; i < 3; i++) {
    btns[i].last = digitalRead(btns[i].pin);
    btns[i].t = millis();
  }
}

// ---------------- The nho ----------------
bool sdOk = false;

bool saveSignal(String &outName) {
  if (!sdOk) return false;
  if (!SD.exists(IR_DIR)) SD.mkdir(IR_DIR);
  char path[32];
  for (int i = 1; i < 1000; i++) {
    snprintf(path, sizeof(path), IR_DIR "/IR%03d.bin", i);
    if (!SD.exists(path)) break;
  }
  File f = SD.open(path, FILE_WRITE);
  if (!f) return false;
  uint8_t hdr[8] = {'I', 'R', 'B', '1',
                    (uint8_t)(sigLen & 0xFF), (uint8_t)(sigLen >> 8),
                    (uint8_t)((CARRIER_HZ / 1000) & 0xFF), (uint8_t)((CARRIER_HZ / 1000) >> 8)};
  f.write(hdr, 8);
  f.write((uint8_t *)sig, sigLen * 2);
  f.close();
  outName = String(path).substring(strlen(IR_DIR) + 1);
  return true;
}

bool loadSignal(const String &name) {
  File f = SD.open(String(IR_DIR) + "/" + name, FILE_READ);
  if (!f) return false;
  uint8_t hdr[8];
  if (f.read(hdr, 8) != 8 || hdr[0] != 'I' || hdr[1] != 'R' || hdr[2] != 'B' || hdr[3] != '1') {
    f.close();
    return false;
  }
  uint16_t n = hdr[4] | (hdr[5] << 8);
  if (n == 0 || n > MAX_PULSES) { f.close(); return false; }
  int got = f.read((uint8_t *)sig, n * 2);
  f.close();
  if (got != n * 2) return false;
  sigLen = n;
  return true;
}

std::vector<String> files;
void listFiles() {
  files.clear();
  if (!sdOk) return;
  File dir = SD.open(IR_DIR);
  if (!dir) return;
  File e;
  while ((e = dir.openNextFile())) {
    if (!e.isDirectory()) {
      String n = e.name();
      int s = n.lastIndexOf('/');
      if (s >= 0) n = n.substring(s + 1);
      if (n.endsWith(".bin") || n.endsWith(".BIN")) files.push_back(n);
    }
    e.close();
  }
  dir.close();
  std::sort(files.begin(), files.end());
}

// ---------------- Giao dien ----------------
enum Screen { S_MAIN, S_RX, S_LIST };
enum RxState { RX_IDLE, RX_LISTEN, RX_DONE };

Screen screen = S_MAIN;
RxState rx = RX_IDLE;
int mainSel = 0;
int listSel = 0;   // 0 = Back, 1..n = file

void msg(const char *l1, const char *l2 = "") {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 20);
  display.println(l1);
  display.setCursor(0, 34);
  display.println(l2);
  display.display();
}

void header(const char *t) {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.print(t);
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
}

void drawMain() {
  header("TV GONE");
  const char *items[2] = {"Receiving", "Save list"};
  for (int i = 0; i < 2; i++) {
    display.setCursor(0, 20 + i * 14);
    display.print(i == mainSel ? "> " : "  ");
    display.print(items[i]);
  }
  display.setCursor(0, 56);
  display.print(sdOk ? "SD: OK" : "SD: ERROR");
  display.display();
}

void drawRx() {
  header("Receiving");
  display.setCursor(0, 14);
  switch (rx) {
    case RX_IDLE:
      display.println("San sang");
      display.setCursor(0, 54);
      display.print("OK:thu    DOWN:back");
      break;
    case RX_LISTEN:
      display.println("Dang cho tin hieu...");
      display.setCursor(0, 24);
      display.print("Xung: ");
      display.println(sigLen);
      if (sigLen >= 2) {
        display.setCursor(0, 34);
        display.print("Lead:");
        display.print(sig[0]);
        display.print("/");
        display.print(sig[1]);
      }
      display.setCursor(0, 54);
      display.print("OK:dung   DOWN:back");
      break;
    case RX_DONE:
      display.println(sigLen ? "Da thu xong" : "Chua co tin hieu");
      display.setCursor(0, 24);
      display.print("Xung: ");
      display.println(sigLen);
      if (sigLen >= 2) {
        display.setCursor(0, 34);
        display.print("Lead:");
        display.print(sig[0]);
        display.print("/");
        display.print(sig[1]);
      }
      display.setCursor(0, 46);
      display.print("OK:phat   UP:save");
      display.setCursor(0, 56);
      display.print("DOWN:back");
      break;
  }
  display.display();
}

void drawList() {
  header("Save list");
  display.setCursor(66, 0);
  display.print("UP+DN:xoa");
  int total = files.size() + 1;
  int rows = 5;
  int top = listSel - rows + 1;
  if (top < 0) top = 0;
  for (int r = 0; r < rows && top + r < total; r++) {
    int idx = top + r;
    display.setCursor(0, 14 + r * 10);
    display.print(idx == listSel ? "> " : "  ");
    if (idx == 0) display.print("< Back");
    else display.print(files[idx - 1]);
  }
  display.display();
}

void drawTx(const char *name) {
  header("Dang phat");
  display.setCursor(0, 14);
  display.print(name);
  display.setCursor(0, 24);
  display.print("Cuong do: ");
  display.print(txLevel);
  display.print("/5");
  display.drawRect(0, 34, 128, 8, SSD1306_WHITE);
  display.fillRect(2, 36, (124 * txLevel) / 5, 4, SSD1306_WHITE);
  display.setCursor(0, 46);
  display.print("UP/DN: cuong do");
  display.setCursor(0, 56);
  display.print("OK: huy");
  display.display();
}

// Phat lien tuc den khi bam OK lan nua. UP/DOWN chinh cuong do.
void txContinuous(const char *name) {
  if (!sigLen) return;
  uint32_t frameUs = 0;
  for (uint16_t i = 0; i < sigLen; i++) frameUs += sig[i];
  uint32_t frameMs = frameUs / 1000;
  uint32_t waitMs = (PERIOD_MS > frameMs + MIN_GAP_MS) ? (PERIOD_MS - frameMs) : MIN_GAP_MS;

  drawTx(name);
  bool run = true;
  while (run) {
    irSend(sig, sigLen);
    uint32_t t0 = millis();
    while (millis() - t0 < waitMs) {
      if (P_OK) { run = false; break; }
      if (P_UP && txLevel < 5) { txLevel++; drawTx(name); }
      if (P_DOWN && txLevel > 1) { txLevel--; drawTx(name); }
      delay(1);
    }
  }
  carrier(false);
  syncButtons();
}

// Hoi xac nhan roi xoa file. OK = xoa, nut khac = huy
bool confirmDelete(const String &name) {
  header("Xoa file?");
  display.setCursor(0, 20);
  display.println(name);
  display.setCursor(0, 46);
  display.print("OK:xoa");
  display.setCursor(0, 56);
  display.print("UP/DOWN:huy");
  display.display();
  while (digitalRead(BTN_UP) == LOW || digitalRead(BTN_DOWN) == LOW || digitalRead(BTN_OK) == LOW) delay(10);
  syncButtons();
  while (true) {
    if (P_OK) return SD.remove(String(IR_DIR) + "/" + name);
    if (P_UP || P_DOWN) return false;
    delay(5);
  }
}

uint32_t bothSince = 0;
int lastMoveSel = 0;
uint32_t lastMoveTime = 0;

void startListen() {
  noInterrupts();
  isrInFrame = false;
  isrLen = 0;
  interrupts();
  sigLen = 0;
  attachInterrupt(digitalPinToInterrupt(IR_RX_PIN), irIsr, CHANGE);
  rx = RX_LISTEN;
}

void stopListen() {
  detachInterrupt(digitalPinToInterrupt(IR_RX_PIN));
  rx = RX_DONE;
}

void pollCapture() {
  if (!isrInFrame) return;
  if ((uint32_t)(micros() - isrLast) < FRAME_GAP_US) return;
  static uint16_t tmp[MAX_PULSES];
  uint16_t n;
  noInterrupts();
  n = isrLen;
  for (uint16_t i = 0; i < n; i++) tmp[i] = isrBuf[i];
  isrInFrame = false;
  isrLen = 0;
  interrupts();
  if (n < MIN_PULSES) return;
  // Giu khung day du nhat (dai nhat) trong phien thu, tranh khung lap ngan de len
  if (n >= sigLen) {
    memcpy(sig, tmp, n * 2);
    sigLen = n;
    Serial.printf("Captured %u pulses:\n", n);
    for (uint16_t i = 0; i < n; i++) Serial.printf("%u%c", sig[i], (i & 1) ? '\n' : ',');
    Serial.println();
    drawRx();
  }
}

// ---------------- setup / loop ----------------
void setup() {
  Serial.begin(115200);
  for (int i = 0; i < 3; i++) pinMode(btns[i].pin, INPUT_PULLUP);
  pinMode(IR_RX_PIN, INPUT);
  carrierInit();
  carrier(false);

  Wire.begin(OLED_SDA, OLED_SCL);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("OLED khong tim thay!");
  }
  display.clearDisplay();
  display.display();

  SPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  sdOk = SD.begin(SD_CS, SPI);
  if (sdOk && !SD.exists(IR_DIR)) SD.mkdir(IR_DIR);

  drawMain();
}

void loop() {
  switch (screen) {
    case S_MAIN:
      if (P_UP || P_DOWN) {
        mainSel = 1 - mainSel;
        drawMain();
      }
      if (P_OK) {
        if (mainSel == 0) {
          rx = RX_IDLE;
          sigLen = 0;
          screen = S_RX;
          drawRx();
        } else {
          listFiles();
          listSel = 0;
          screen = S_LIST;
          drawList();
        }
      }
      break;

    case S_RX:
      if (rx == RX_LISTEN) pollCapture();

      if (P_DOWN) {
        if (rx == RX_LISTEN) stopListen();
        screen = S_MAIN;
        drawMain();
        break;
      }
      if (P_OK) {
        if (rx == RX_IDLE) {
          startListen();
          drawRx();
        } else if (rx == RX_LISTEN) {
          stopListen();
          drawRx();
        } else if (rx == RX_DONE) {
          if (sigLen) {
            txContinuous("Tin hieu vua thu");
            drawRx();
          } else {
            startListen();
            drawRx();
          }
        }
      }
      if (P_UP && rx == RX_DONE && sigLen) {
        String name;
        if (saveSignal(name)) msg("Da luu:", name.c_str());
        else msg("Loi luu SD!");
        delay(900);
        drawRx();
      }
      break;

    case S_LIST: {
      int total = files.size() + 1;
      bool pu = P_UP, pd = P_DOWN;
      if (pu || pd) {
        bool otherHeld = pu ? (digitalRead(BTN_DOWN) == LOW) : (digitalRead(BTN_UP) == LOW);
        if (otherHeld && millis() - lastMoveTime < 400) {
          listSel = lastMoveSel;
        } else if (!otherHeld) {
          lastMoveSel = listSel;
          lastMoveTime = millis();
          listSel = pu ? (listSel + total - 1) % total : (listSel + 1) % total;
        }
        drawList();
      }
      // Giu UP + DOWN 0.7s de xoa file
      if (digitalRead(BTN_UP) == LOW && digitalRead(BTN_DOWN) == LOW) {
        if (bothSince == 0) bothSince = millis();
        if (millis() - bothSince > 700 && listSel > 0) {
          bothSince = 0;
          String nm = files[listSel - 1];
          if (confirmDelete(nm)) {
            msg("Da xoa:", nm.c_str());
            delay(700);
            listFiles();
            if (listSel > (int)files.size()) listSel = files.size();
          }
          drawList();
          break;
        }
      } else {
        bothSince = 0;
      }
      if (P_OK) {
        if (listSel == 0) {
          screen = S_MAIN;
          drawMain();
        } else if (loadSignal(files[listSel - 1])) {
          // OK: phat lien tuc, OK lan nua: huy, UP/DOWN: cuong do
          txContinuous(files[listSel - 1].c_str());
          drawList();
        } else {
          msg("File loi!");
          delay(800);
          drawList();
        }
      }
      break;
    }
  }
}
