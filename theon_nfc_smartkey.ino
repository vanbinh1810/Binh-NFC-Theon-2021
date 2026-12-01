#include <Wire.h>
#include <Adafruit_PN532.h>
#include <Preferences.h>

// ================== CẤU HÌNH CHÂN KẾT NỐI ==================
// Giao tiếp I2C cho PN532 (trên PN532 gạt switch: 1 = ON, 2 = OFF)
#define PN532_SDA_PIN   21
#define PN532_SCL_PIN   22
#define PN532_IRQ_PIN   16  // Chân dự phòng (không cần nối dây nếu dùng I2C polling)
#define PN532_RST_PIN   17  // Chân dự phòng (không cần nối dây nếu dùng I2C polling)

// 3 kênh điều khiển Optocoupler PC817 (mức HIGH = kích dẫn)
#define PIN_FOB_PWR     25  // PC817 #1: Cấp nguồn 3.3V cho mạch FOB zin
#define PIN_FOB_BTN     26  // PC817 #2: Kích nút Tầm gần trên mạch FOB
#define PIN_KEY_P       27  // PC817 #3: Kích nút P (Green/Yellow) trên tay lái phải

// Nút BOOT có sẵn trên mạch ESP32 & LED báo trạng thái
#define PIN_LEARN_BTN   0   // Nhấn giữ 3s: học thêm thẻ | Nhấn giữ 10s: xóa hết thẻ
#define PIN_LED_STATUS  2   // LED xanh tích hợp trên board ESP32

// ================== THỜI GIAN CHUỖI MỞ/TẮT KHÓA ==================
#define FOB_BOOT_DELAY_MS    300   // Thời gian chờ FOB ổn định sau khi cấp 3.3V
#define FOB_BTN_HOLD_MS      1200  // Thời gian giữ nút tầm gần trên FOB
#define HMI_DETECT_DELAY_MS  500   // Chờ HMI nhận diện sóng FOB
#define KEY_P_PRESS_MS       350   // Thời gian nhấn nút P trên tay lái
#define CARD_COOLDOWN_MS     2500  // Chống đọc trùng thẻ liên tiếp
#define MAX_CARDS            10    // Lưu tối đa 10 thẻ NFC

Adafruit_PN532 nfc(PN532_IRQ_PIN, PN532_RST_PIN, &Wire);
Preferences prefs;

bool isUnlocked = false;
bool learnMode = false;
unsigned long lastCardTime = 0;

void blinkLed(int times, int durationMs) {
  for (int i = 0; i < times; i++) {
    digitalWrite(PIN_LED_STATUS, HIGH);
    delay(durationMs);
    digitalWrite(PIN_LED_STATUS, LOW);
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
    Serial.println("The nay da duoc luu truoc do!");
    blinkLed(2, 150);
    return true;
  }
  int count = getCardCount();
  if (count >= MAX_CARDS) {
    Serial.println("Bo nho day (toi da 10 the)!");
    blinkLed(5, 80);
    return false;
  }
  String key = "c" + String(count);
  prefs.putString(key.c_str(), uidStr);
  prefs.putInt("count", count + 1);
  Serial.println("Da luu the moi: " + uidStr + " (Tong: " + String(count + 1) + ")");
  blinkLed(3, 200);
  return true;
}

void clearAllCards() {
  prefs.clear();
  Serial.println("Da xoa toan bo danh sach the NFC!");
  blinkLed(6, 100);
}

void unlockScooter() {
  Serial.println("[ACTION] Dang mo khoa xe Theon...");
  digitalWrite(PIN_LED_STATUS, HIGH);

  // 1. Cấp nguồn 3.3V cho mạch FOB zin
  digitalWrite(PIN_FOB_PWR, HIGH);
  delay(FOB_BOOT_DELAY_MS);

  // 2. Nhấn giữ nút tầm gần trên FOB để bật sóng LF/BLE
  digitalWrite(PIN_FOB_BTN, HIGH);
  delay(FOB_BTN_HOLD_MS);
  digitalWrite(PIN_FOB_BTN, LOW);
  delay(HMI_DETECT_DELAY_MS);

  // 3. Nhấn nút P (KEY ON/OFF) trên tay lái phải để bật xe
  digitalWrite(PIN_KEY_P, HIGH);
  delay(KEY_P_PRESS_MS);
  digitalWrite(PIN_KEY_P, LOW);

  isUnlocked = true;
  Serial.println("[OK] Da gui lenh mo khoa xong.");
}

void lockScooter() {
  Serial.println("[ACTION] Dang tat xe & ngat nguon FOB...");

  // 1. Nhấn nút P để tắt xe về chế độ khóa
  digitalWrite(PIN_KEY_P, HIGH);
  delay(KEY_P_PRESS_MS);
  digitalWrite(PIN_KEY_P, LOW);
  delay(500);

  // 2. Cắt hoàn toàn nguồn 3.3V của FOB để chống trộm
  digitalWrite(PIN_FOB_BTN, LOW);
  digitalWrite(PIN_FOB_PWR, LOW);

  isUnlocked = false;
  digitalWrite(PIN_LED_STATUS, LOW);
  Serial.println("[OK] Da tat xe & khoa chong trom.");
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_FOB_PWR, OUTPUT);
  pinMode(PIN_FOB_BTN, OUTPUT);
  pinMode(PIN_KEY_P, OUTPUT);
  pinMode(PIN_LED_STATUS, OUTPUT);
  pinMode(PIN_LEARN_BTN, INPUT_PULLUP);

  digitalWrite(PIN_FOB_PWR, LOW);
  digitalWrite(PIN_FOB_BTN, LOW);
  digitalWrite(PIN_KEY_P, LOW);
  digitalWrite(PIN_LED_STATUS, LOW);

  prefs.begin("theon_nfc", false);

  Wire.begin(PN532_SDA_PIN, PN532_SCL_PIN);
  nfc.begin();

  uint32_t versiondata = nfc.getFirmwareVersion();
  if (!versiondata) {
    Serial.println("LOI: Khong tim thay module PN532! Kiem tra day SDA/SCL va cong tac I2C.");
    while (1) {
      blinkLed(1, 100);
      delay(400);
    }
  }
  nfc.SAMConfig();
  Serial.println("San sang! So the da luu: " + String(getCardCount()));

  if (getCardCount() == 0) {
    Serial.println("Chua co the nao -> Tu dong bat che do HOC THE DAU TIEN!");
    learnMode = true;
    digitalWrite(PIN_LED_STATUS, HIGH);
  }
}

void checkLearnButton() {
  if (digitalRead(PIN_LEARN_BTN) == LOW) {
    unsigned long pressStart = millis();
    while (digitalRead(PIN_LEARN_BTN) == LOW) {
      if (millis() - pressStart > 10000) {
        clearAllCards();
        learnMode = true;
        digitalWrite(PIN_LED_STATUS, HIGH);
        while (digitalRead(PIN_LEARN_BTN) == LOW) delay(50);
        return;
      }
      delay(20);
    }
    unsigned long held = millis() - pressStart;
    if (held >= 3000) {
      learnMode = !learnMode;
      if (learnMode) {
        Serial.println("Da bat che do HOC THE MOI. Hay quet the can them...");
        digitalWrite(PIN_LED_STATUS, HIGH);
      } else {
        Serial.println("Da thoat che do hoc the.");
        digitalWrite(PIN_LED_STATUS, isUnlocked ? HIGH : LOW);
      }
    }
  }
}

void loop() {
  checkLearnButton();

  uint8_t uid[7];
  uint8_t uidLength;

  if (nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLength, 100)) {
    if (millis() - lastCardTime < CARD_COOLDOWN_MS) {
      return;
    }
    lastCardTime = millis();

    String uidStr = uidToString(uid, uidLength);
    Serial.println("Phat hien the UID: " + uidStr);

    if (learnMode) {
      saveNewCard(uidStr);
      learnMode = false;
      digitalWrite(PIN_LED_STATUS, isUnlocked ? HIGH : LOW);
      return;
    }

    if (isAuthorizedCard(uidStr)) {
      if (!isUnlocked) {
        unlockScooter();
      } else {
        lockScooter();
      }
    } else {
      Serial.println("Tu choi: The khong hop le!");
      blinkLed(4, 80);
      digitalWrite(PIN_LED_STATUS, isUnlocked ? HIGH : LOW);
    }
  }
}
