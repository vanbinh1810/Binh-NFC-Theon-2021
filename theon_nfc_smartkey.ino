#include <Wire.h>
#include <Adafruit_PN532.h>
#include <Preferences.h>
#include <Arduino_GFX_Library.h>

// ================== CẤU HÌNH MÀN HÌNH CYD 2.8 INCH (320x240) ==================
#define PIN_LCD_BL      21  // Đèn nền màn hình (HIGH = sáng, LOW = tắt)
Arduino_DataBus *bus = new Arduino_ESP32SPI(2 /* DC */, 15 /* CS */, 14 /* SCK */, 13 /* MOSI */, 12 /* MISO */);
Arduino_GFX *gfx = new Arduino_ILI9341(bus, GFX_NOT_DEFINED /* RST */, 1 /* rotation: ngang 320x240 */);

// Màu sắc giao diện (RGB565)
#define COL_BG          0x0841  // Xám đen dịu
#define COL_HEADER      0x10A5  // Xanh navy đậm
#define COL_CARD_LOCK   0x8000  // Đỏ sẫm
#define COL_CARD_OPEN   0x0400  // Xanh lá đậm
#define COL_CARD_LEARN  0x9300  // Cam đậm
#define COL_BORDER      0x4228  // Viền xám
#define COL_WHITE       0xFFFF
#define COL_YELLOW      0xFFE0
#define COL_CYAN        0x07FF
#define COL_GRAY        0xBDF7

// ================== CẤU HÌNH CHÂN NFC & 3 KÊNH PC817 ==================
#define PN532_SDA_PIN   27  // Chân SDA trên cổng CN1
#define PN532_SCL_PIN   22  // Chân SCL trên cổng CN1
#define PN532_IRQ_PIN   35  // Chân dự phòng Input-only (không cần nối dây)
#define PN532_RST_PIN   5   // Chân CS khe thẻ SD (không cần nối dây)

#define PIN_FOB_PWR     18  // PC817 #1: Cấp nguồn 3.3V cho mạch FOB zin
#define PIN_FOB_BTN     19  // PC817 #2: Kích nút Tầm gần trên mạch FOB
#define PIN_KEY_P       23  // PC817 #3: Kích nút P (Green/Yellow) trên tay lái phải

#define PIN_LED_STATUS  17  // LED Blue mặt sau bo CYD (LOW = sáng, HIGH = tắt)
#define PIN_LEARN_BTN   0   // Nút BOOT trên bo CYD: giữ 3s thêm thẻ | giữ 10s xóa hết

// ================== THỜI GIAN CHUỖI MỞ/TẮT KHÓA ==================
#define FOB_BOOT_DELAY_MS    300
#define FOB_BTN_HOLD_MS      1200
#define HMI_DETECT_DELAY_MS  500
#define KEY_P_PRESS_MS       350
#define CARD_COOLDOWN_MS     2500
#define LOCK_SCREEN_OFF_MS   8000  // Tự tắt đèn nền sau 8s khi xe đang khóa để tiết kiệm bình
#define MAX_CARDS            10

Adafruit_PN532 nfc(PN532_IRQ_PIN, PN532_RST_PIN, &Wire);
Preferences prefs;

bool isUnlocked = false;
bool learnMode = false;
bool pn532Ok = false;
bool screenOn = true;
unsigned long lastCardTime = 0;
unsigned long screenTimerMs = 0;
String lastUidText = "---";

void setStatusLed(bool on) {
  digitalWrite(PIN_LED_STATUS, on ? LOW : HIGH);
}

void setBacklight(bool on) {
  screenOn = on;
  digitalWrite(PIN_LCD_BL, on ? HIGH : LOW);
  if (on) screenTimerMs = millis();
}

void blinkLed(int times, int durationMs) {
  for (int i = 0; i < times; i++) {
    setStatusLed(true);
    delay(durationMs);
    setStatusLed(false);
    delay(durationMs);
  }
}

String uidToString(uint8_t *uid, uint8_t uidLength) {
  String s = "";
  for (uint8_t i = 0; i < uidLength; i++) {
    if (uid[i] < 0x10) s += "0";
    s += String(uid[i], HEX);
  }
  s.toUpperCase();
  return s;
}

int getCardCount() {
  return prefs.getInt("count", 0);
}

// ================== VẼ GIAO DIỆN MÀN HÌNH 2.8" ==================
void drawHeader() {
  gfx->fillRect(0, 0, 320, 38, COL_HEADER);
  gfx->drawFastHLine(0, 38, 320, COL_CYAN);
  gfx->setTextColor(COL_WHITE);
  gfx->setTextSize(2);
  gfx->setCursor(12, 11);
  gfx->print("THEON 2021");
  gfx->setTextColor(COL_CYAN);
  gfx->setCursor(178, 11);
  gfx->print("NFC KEY");
}

void drawFooter() {
  gfx->fillRect(0, 188, 320, 52, COL_BG);
  gfx->drawFastHLine(0, 188, 320, COL_BORDER);
  gfx->setTextSize(1);

  gfx->setTextColor(COL_GRAY);
  gfx->setCursor(12, 198);
  gfx->print("The da luu: ");
  gfx->setTextColor(COL_YELLOW);
  gfx->print(String(getCardCount()) + "/" + String(MAX_CARDS));

  gfx->setTextColor(COL_GRAY);
  gfx->setCursor(165, 198);
  gfx->print("PN532: ");
  gfx->setTextColor(pn532Ok ? 0x07E0 : 0xF800);
  gfx->print(pn532Ok ? "SAN SANG" : "LOI I2C");

  gfx->setTextColor(COL_GRAY);
  gfx->setCursor(12, 214);
  gfx->print("UID gan nhat: ");
  gfx->setTextColor(COL_WHITE);
  gfx->print(lastUidText);

  gfx->setTextColor(COL_GRAY);
  gfx->setCursor(12, 227);
  gfx->print("Nut BOOT: Giu 3s Them the | Giu 10s Xoa het");
}

void drawStatusCard(uint16_t bgCol, const String &title, const String &sub1, const String &sub2) {
  gfx->fillRoundRect(12, 50, 296, 126, 10, bgCol);
  gfx->drawRoundRect(12, 50, 296, 126, 10, COL_WHITE);

  gfx->setTextColor(COL_WHITE);
  gfx->setTextSize(3);
  int16_t x1 = 160 - (title.length() * 18) / 2;
  if (x1 < 18) x1 = 18;
  gfx->setCursor(x1, 70);
  gfx->print(title);

  gfx->setTextSize(2);
  gfx->setTextColor(COL_YELLOW);
  int16_t x2 = 160 - (sub1.length() * 12) / 2;
  if (x2 < 18) x2 = 18;
  gfx->setCursor(x2, 114);
  gfx->print(sub1);

  gfx->setTextSize(1);
  gfx->setTextColor(COL_WHITE);
  int16_t x3 = 160 - (sub2.length() * 6) / 2;
  if (x3 < 18) x3 = 18;
  gfx->setCursor(x3, 148);
  gfx->print(sub2);

  drawFooter();
}

void showIdleScreen() {
  if (learnMode) {
    drawStatusCard(COL_CARD_LEARN, "HOC THE MOI", "Quet the NFC...", "Cham the vao dau doc PN532");
  } else if (isUnlocked) {
    drawStatusCard(COL_CARD_OPEN, "DA MO KHOA", "SAN SANG CHAY", "Quet the lan nua de tat xe");
  } else {
    drawStatusCard(COL_CARD_LOCK, "DA KHOA XE", "Quet the de mo", "FOB dang ngat nguon chong trom");
  }
}

// ================== LƯU & KIỂM TRA THẺ NFC ==================
bool isAuthorizedCard(const String &uidStr) {
  int count = getCardCount();
  for (int i = 0; i < count; i++) {
    String key = "c" + String(i);
    if (prefs.getString(key.c_str(), "") == uidStr) {
      return true;
    }
  }
  return false;
}

bool saveNewCard(const String &uidStr) {
  if (isAuthorizedCard(uidStr)) {
    drawStatusCard(COL_CARD_LEARN, "DA CO THE NAY", uidStr, "The da duoc luu truoc do");
    blinkLed(2, 150);
    delay(1200);
    return true;
  }
  int count = getCardCount();
  if (count >= MAX_CARDS) {
    drawStatusCard(COL_CARD_LOCK, "BO NHO DAY", "Toi da 10 the", "Giu BOOT 10s de xoa bot");
    blinkLed(5, 80);
    delay(1500);
    return false;
  }
  String key = "c" + String(count);
  prefs.putString(key.c_str(), uidStr);
  prefs.putInt("count", count + 1);
  drawStatusCard(COL_CARD_OPEN, "LUU THANH CONG", uidStr, "Tong so the: " + String(count + 1));
  blinkLed(3, 200);
  delay(1200);
  return true;
}

void clearAllCards() {
  prefs.clear();
  lastUidText = "---";
  drawStatusCard(COL_CARD_LEARN, "DA XOA HET", "0 the duoc luu", "Hay quet the dau tien");
  blinkLed(6, 100);
}

// ================== CHUỖI MỞ / TẮT KHÓA THEON 2021 ==================
void unlockScooter() {
  setBacklight(true);
  setStatusLed(true);

  drawStatusCard(COL_CARD_OPEN, "DANG MO KHOA", "1. Cap nguon FOB", "Vui long cho trong giay lat...");
  digitalWrite(PIN_FOB_PWR, HIGH);
  delay(FOB_BOOT_DELAY_MS);

  drawStatusCard(COL_CARD_OPEN, "DANG MO KHOA", "2. Bat song FOB", "Dang kich nut tam gan...");
  digitalWrite(PIN_FOB_BTN, HIGH);
  delay(FOB_BTN_HOLD_MS);
  digitalWrite(PIN_FOB_BTN, LOW);
  delay(HMI_DETECT_DELAY_MS);

  drawStatusCard(COL_CARD_OPEN, "DANG MO KHOA", "3. Nhan nut P", "Dang danh thuc VCU & HMI...");
  digitalWrite(PIN_KEY_P, HIGH);
  delay(KEY_P_PRESS_MS);
  digitalWrite(PIN_KEY_P, LOW);

  isUnlocked = true;
  showIdleScreen();
}

void lockScooter() {
  setBacklight(true);
  drawStatusCard(COL_CARD_LOCK, "DANG TAT XE", "1. Nhan nut P", "Dang tat he thong xe...");

  digitalWrite(PIN_KEY_P, HIGH);
  delay(KEY_P_PRESS_MS);
  digitalWrite(PIN_KEY_P, LOW);
  delay(500);

  drawStatusCard(COL_CARD_LOCK, "DANG TAT XE", "2. Ngat nguon FOB", "Kich hoat chong trom...");
  digitalWrite(PIN_FOB_BTN, LOW);
  digitalWrite(PIN_FOB_PWR, LOW);

  isUnlocked = false;
  setStatusLed(false);
  showIdleScreen();
  screenTimerMs = millis(); // Đếm ngược 8s rồi tự tắt đèn nền
}

// ================== SETUP & LOOP ==================
void setup() {
  Serial.begin(115200);

  pinMode(PIN_FOB_PWR, OUTPUT);
  pinMode(PIN_FOB_BTN, OUTPUT);
  pinMode(PIN_KEY_P, OUTPUT);
  pinMode(PIN_LCD_BL, OUTPUT);
  pinMode(PIN_LED_STATUS, OUTPUT);
  pinMode(PIN_LEARN_BTN, INPUT_PULLUP);

  digitalWrite(PIN_FOB_PWR, LOW);
  digitalWrite(PIN_FOB_BTN, LOW);
  digitalWrite(PIN_KEY_P, LOW);
  setStatusLed(false);

  // Khởi động màn hình CYD 2.8"
  gfx->begin();
  gfx->fillScreen(COL_BG);
  setBacklight(true);
  drawHeader();

  prefs.begin("theon_nfc", false);

  Wire.begin(PN532_SDA_PIN, PN532_SCL_PIN);
  nfc.begin();

  uint32_t versiondata = nfc.getFirmwareVersion();
  if (!versiondata) {
    pn532Ok = false;
    drawStatusCard(COL_CARD_LOCK, "LOI PN532", "Khong thay I2C", "Kiem tra CN1 (GPIO 27/22)");
    while (1) {
      blinkLed(1, 100);
      delay(400);
    }
  }

  pn532Ok = true;
  nfc.SAMConfig();

  if (getCardCount() == 0) {
    learnMode = true;
    setStatusLed(true);
  }
  showIdleScreen();
}

void checkLearnButton() {
  if (digitalRead(PIN_LEARN_BTN) == LOW) {
    setBacklight(true);
    unsigned long pressStart = millis();
    while (digitalRead(PIN_LEARN_BTN) == LOW) {
      if (millis() - pressStart > 10000) {
        clearAllCards();
        learnMode = true;
        setStatusLed(true);
        while (digitalRead(PIN_LEARN_BTN) == LOW) delay(50);
        return;
      }
      delay(20);
    }
    unsigned long held = millis() - pressStart;
    if (held >= 3000) {
      learnMode = !learnMode;
      setStatusLed(learnMode ? true : isUnlocked);
      showIdleScreen();
    } else if (held >= 50) {
      // Nhấn nhanh nút BOOT: bật sáng màn hình lại để xem trạng thái
      showIdleScreen();
    }
  }
}

void loop() {
  checkLearnButton();

  // Khi xe đang khóa và không ở chế độ học thẻ: tự tắt đèn nền sau 8s để tiết kiệm bình 12V
  if (!isUnlocked && !learnMode && screenOn && (millis() - screenTimerMs > LOCK_SCREEN_OFF_MS)) {
    setBacklight(false);
  }

  uint8_t uid[7];
  uint8_t uidLength;

  if (nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLength, 100)) {
    if (millis() - lastCardTime < CARD_COOLDOWN_MS) {
      return;
    }
    lastCardTime = millis();

    String uidStr = uidToString(uid, uidLength);
    lastUidText = uidStr;
    setBacklight(true);

    if (learnMode) {
      saveNewCard(uidStr);
      learnMode = false;
      setStatusLed(isUnlocked);
      showIdleScreen();
      return;
    }

    if (isAuthorizedCard(uidStr)) {
      if (!isUnlocked) {
        unlockScooter();
      } else {
        lockScooter();
      }
    } else {
      drawStatusCard(COL_CARD_LOCK, "TU CHOI!", uidStr, "The NFC khong co quyen mo xe");
      blinkLed(4, 80);
      delay(1500);
      setStatusLed(isUnlocked);
      showIdleScreen();
    }
  }
}
