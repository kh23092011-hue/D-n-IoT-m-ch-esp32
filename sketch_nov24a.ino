#include <WiFi.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <math.h>

// =========================================================================
// 1. CẤU HÌNH KẾT NỐI & ĐỊA CHỈ FIREBASE
// =========================================================================
#define WIFI_SSID "H2SO4+Cu=?"
#define WIFI_PASSWORD "CuSO4+H2"
#define FIREBASE_URL "https://dong-dat-esp32-default-rtdb.asia-southeast1.firebasedatabase.app/SensorData.json"

// =========================================================================
// 2. CHÂN CẮM & NGƯỠNG CẢNH BÁO (CÓ THỂ ĐIỀU CHỈNH)
// =========================================================================
const int MQ2_AnalogPin = 34;         // Chân ADC1 đọc tín hiệu analog MQ-2 (nhớ chia áp <= 3.3V)
const int FlamePin = 15;              // Chân digital đọc cảm biến lửa IR
const int MPU_addr = 0x68;            // Địa chỉ I2C của MPU6050

const float ACC_THRESHOLD_G = 0.25f;   // Ngưỡng rung/nghiêng a_xy (đơn vị g)
const int MQ2_THRESHOLD = 1800;        // Ngưỡng cảnh báo khí gas MQ-2 (ADC 12-bit: 0..4095)
const bool IR_ACTIVE_LOW = true;       // true nếu cảm biến lửa xuất LOW khi có lửa

const float DEADBAND_G = 0.03f;        // Lọc nhiễu nền nhỏ hơn 0.03g
const float ACTIVE_SEND_G = 0.05f;     // Mức a_xy tối thiểu để gửi định kỳ khi chưa báo động
const uint32_t SAMPLE_MS = 20;         // Chu kỳ đọc cảm biến (20ms = 50Hz)
const uint32_t SEND_MS = 500;          // Chu kỳ gửi tối thiểu lên Firebase (ms)
const uint32_t ALARM_HOLD_MS = 1500;   // Thời gian giữ cảnh báo tối thiểu sau khi hết ngưỡng
const uint32_t WIFI_TIMEOUT_MS = 15000;
const uint32_t WIFI_RETRY_MS = 5000;   // Mất Wi-Fi thì thử kết nối lại mỗi 5 giây

// =========================================================================
// 3. BIẾN TRẠNG THÁI HỆ THỐNG
// =========================================================================
float ax0 = 0.0f, ay0 = 0.0f;          // Giá trị offset ban đầu khi đứng yên
float peakAccG = 0.0f;                 // Giá trị dao động a_xy lớn nhất trong chu kỳ gửi
int peakMq2 = 0;                       // Giá trị MQ-2 lớn nhất trong chu kỳ gửi
bool fireDetected = false;             // Cờ ghi nhận có lửa trong chu kỳ gửi
bool lastAlarmState = false;           // Trạng thái cảnh báo lần gửi trước
uint32_t lastActiveAlarmMs = 0;        // Thời điểm gần nhất có tín hiệu cảnh báo thực
uint32_t lastSampleMs = 0;
uint32_t lastSendMs = 0;
uint32_t lastWifiCheckMs = 0;
bool wasWifiConnected = false;

bool readMpuXY(float &ax_g, float &ay_g) {
  Wire.beginTransmission(MPU_addr);
  Wire.write(0x3B);
  if (Wire.endTransmission(false) != 0) return false;

  uint8_t count = Wire.requestFrom(MPU_addr, (uint8_t)4, (uint8_t)true);
  if (count < 4 || Wire.available() < 4) return false;

  int16_t rawX = (int16_t)((Wire.read() << 8) | Wire.read());
  int16_t rawY = (int16_t)((Wire.read() << 8) | Wire.read());

  ax_g = rawX / 16384.0f;
  ay_g = rawY / 16384.0f;
  return true;
}

void calibrateMpuXY(int samples = 100) {
  float sx = 0.0f, sy = 0.0f;
  int ok = 0;
  for (int i = 0; i < samples; i++) {
    float x, y;
    if (readMpuXY(x, y)) {
      sx += x;
      sy += y;
      ok++;
    }
    delay(5);
  }
  if (ok > 0) {
    ax0 = sx / ok;
    ay0 = sy / ok;
  }
}

void sampleSensors() {
  float x_g, y_g;
  if (readMpuXY(x_g, y_g)) {
    float dx = x_g - ax0;
    float dy = y_g - ay0;
    float a_xy = sqrtf(dx * dx + dy * dy);
    if (a_xy < DEADBAND_G) a_xy = 0.0f;
    if (a_xy > peakAccG) peakAccG = a_xy;
  }

  int mqVal = analogRead(MQ2_AnalogPin);
  if (mqVal > peakMq2) peakMq2 = mqVal;

  int irRaw = digitalRead(FlamePin);
  bool irFire = IR_ACTIVE_LOW ? (irRaw == LOW) : (irRaw == HIGH);
  if (irFire) fireDetected = true;
}

// Hàm kiểm tra và tự kết nối lại Wi-Fi mỗi 5 giây khi mất kết nối
void handleWiFiInLoop(uint32_t now) {
  wl_status_t st = WiFi.status();

  if (st == WL_CONNECTED) {
    if (!wasWifiConnected) {
      wasWifiConnected = true;
      Serial.print("\n[WiFi] Da ket noi lai! IP: ");
      Serial.println(WiFi.localIP());
    }
    return;
  }

  if (wasWifiConnected) {
    wasWifiConnected = false;
    Serial.println("\n[WiFi] Mat ket noi! Se thu lai moi 5s...");
  }

  if (now - lastWifiCheckMs >= WIFI_RETRY_MS) {
    lastWifiCheckMs = now;
    Serial.println("[WiFi] Dang thu ket noi lai (chu ky 5s)...");
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
}

int sendPayloadToFirebase(float aRound, int mqVal, bool isFire, bool isAlarm) {
  String payload = "{\"a_xy\":" + String(aRound, 3) +
                   ",\"mq2\":" + String(mqVal) +
                   ",\"fire\":" + String(isFire ? "true" : "false") +
                   ",\"alarm\":" + String(isAlarm ? "true" : "false") + "}";

  HTTPClient http;
  http.setTimeout(3500);
  http.begin(FIREBASE_URL);
  http.addHeader("Content-Type", "application/json");
  int httpCode = http.PUT(payload);
  http.end();
  return httpCode;
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n[B1] Khoi dong ESP32...");

  pinMode(FlamePin, INPUT);
  analogReadResolution(12);
  analogSetPinAttenuation(MQ2_AnalogPin, ADC_11db);

  Wire.begin(21, 22);
  Wire.setClock(400000);
  Wire.beginTransmission(MPU_addr);
  Wire.write(0x6B);
  Wire.write(0x00);
  uint8_t mpuErr = Wire.endTransmission(true);
  Serial.print("[B2] MPU6050 status: ");
  Serial.println(mpuErr);

  calibrateMpuXY(100);

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("[B3] Dang ket noi WiFi");
  uint32_t tStart = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
    if (millis() - tStart > WIFI_TIMEOUT_MS) {
      Serial.println("\n[LOI] Qua 15s chua vao WiFi, chuyen sang tu reconnect 5s trong loop!");
      break;
    }
  }

  if (WiFi.status() == WL_CONNECTED) {
    wasWifiConnected = true;
    Serial.print("\n[B4] WiFi OK, IP: ");
    Serial.println(WiFi.localIP());
  }
  lastWifiCheckMs = millis();
}

void loop() {
  uint32_t now = millis();

  // Luôn ưu tiên đọc cảm biến và kiểm tra Wi-Fi (tự reconnect mỗi 5s nếu rớt mạng)
  handleWiFiInLoop(now);

  if (now - lastSampleMs >= SAMPLE_MS) {
    lastSampleMs = now;
    sampleSensors();
  }

  bool rawAlarm = (peakAccG >= ACC_THRESHOLD_G) || (peakMq2 >= MQ2_THRESHOLD) || fireDetected;
  if (rawAlarm) {
    lastActiveAlarmMs = now;
  }
  bool anyAlarm = rawAlarm || (now - lastActiveAlarmMs < ALARM_HOLD_MS);

  bool stateChanged = (anyAlarm != lastAlarmState);
  bool periodicSend = (now - lastSendMs >= SEND_MS) && (anyAlarm || peakAccG >= ACTIVE_SEND_G);

  if (WiFi.status() == WL_CONNECTED && (stateChanged || periodicSend)) {
    lastSendMs = now;
    float aRound = roundf(peakAccG * 1000.0f) / 1000.0f;
    int code = sendPayloadToFirebase(aRound, peakMq2, fireDetected, anyAlarm);

    Serial.print("HTTP code: ");
    Serial.print(code);
    Serial.print(" | a_xy: ");
    Serial.print(aRound, 3);
    Serial.print(" | mq2: ");
    Serial.print(peakMq2);
    Serial.print(" | fire: ");
    Serial.print(fireDetected);
    Serial.print(" | alarm: ");
    Serial.println(anyAlarm);

    if (code > 0 && code < 400) {
      lastAlarmState = anyAlarm;
      peakAccG = 0.0f;
      peakMq2 = 0;
      fireDetected = false;
    }
  }
}
