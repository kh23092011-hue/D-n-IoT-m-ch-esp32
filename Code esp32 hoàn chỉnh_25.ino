#include <WiFi.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>

// ==========================================
// 1. CẤU HÌNH WIFI & FIREBASE REST API
// ==========================================
const char* WIFI_SSID     = "YOUR_WIFI_NAME";        
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";    
const char* FIREBASE_URL  = "https://dong-dat-esp32-default-rtdb.asia-southeast1.firebasedatabase.app/SensorData.json";

// ==========================================
// 2. KHAI BÁO SƠ ĐỒ CHÂN (PIN MAPPING)
// ==========================================
#define MQ2_AO_PIN         34  // MQ-2 Analog (AO)
#define MQ2_DO_PIN         4   // MQ-2 Digital (DO) - Giữ khai báo chân
#define IR_FLAME_PIN       15  // Cảm biến lửa IR Digital
// MPU6050: SDA (GPIO 21), SCL (GPIO 22)

#define LED_EARTHQUAKE_PIN 19  // LED1: Báo địa chấn
#define LED_SMOKE_PIN      23  // LED2: Báo khói/gas
#define LED_FIRE_PIN       5   // LED3: Báo lửa
#define BUZZER_PIN         18  // Còi báo (High-Level Trigger: HIGH = KÊU, LOW = TẮT)

// ==========================================
// 3. HẰNG SỐ NGUYỄN VÃN & CẤU HÌNH BỘ LỌC
// ==========================================
#define DELTA_A_LIMIT          0.150 // Ngưỡng gia tốc động (g) báo động đất
#define MPU_FILTER_N           9     // Kích thước lọc Moving Average N=9 cho MPU6050
#define MQ2_FILTER_N           10    // Kích thước lọc Moving Average N=10 cho MQ-2
#define IR_DEBOUNCE_SAMPLES    5     // Số mẫu xác nhận liên tục loại nhiễu ánh sáng IR

// ==========================================
// 4. BIẾN TOÀN CỤC & THUẬT TOÁN LỌC
// ==========================================
Adafruit_MPU6050 mpu;
unsigned long lastSendTime = 0;
const unsigned long SEND_INTERVAL = 300; 

// Biến lọc Moving Average MPU6050 (N=9)
float ax_buf[MPU_FILTER_N] = {0};
float ay_buf[MPU_FILTER_N] = {0};
int mpu_buf_index = 0;
float ax_sum = 0, ay_sum = 0;
float A_nen = 0.0; 

// Biến lọc Moving Average MQ-2 (N=10) & Auto Threshold
int mq2_buf[MQ2_FILTER_N] = {0};
int mq2_buf_index = 0;
long mq2_sum = 0;
int mq2_baseline = 0;
int smokeThreshold = 1000;

// ----------------------------------------------------
// HÀM LỌC MOVING AVERAGE O(1) CHO MPU6050
// ----------------------------------------------------
void applyMovingAverageMPU(float ax_raw, float ay_raw, float &ax_smooth, float &ay_smooth) {
  ax_sum -= ax_buf[mpu_buf_index];
  ay_sum -= ay_buf[mpu_buf_index];

  ax_buf[mpu_buf_index] = ax_raw;
  ay_buf[mpu_buf_index] = ay_raw;

  ax_sum += ax_raw;
  ay_sum += ay_raw;

  mpu_buf_index = (mpu_buf_index + 1) % MPU_FILTER_N;

  ax_smooth = ax_sum / MPU_FILTER_N;
  ay_smooth = ay_sum / MPU_FILTER_N;
}

// ----------------------------------------------------
// HÀM LỌC CHỐNG NHIỄU SỤT ÁP CHO MQ-2 (ANALOG N=10)
// ----------------------------------------------------
int getSmoothedMQ2() {
  int raw_val = analogRead(MQ2_AO_PIN);
  mq2_sum -= mq2_buf[mq2_buf_index];
  mq2_buf[mq2_buf_index] = raw_val;
  mq2_sum += raw_val;
  mq2_buf_index = (mq2_buf_index + 1) % MQ2_FILTER_N;
  return mq2_sum / MQ2_FILTER_N;
}

// ----------------------------------------------------
// HÀM LỌC CHỐNG NHIỄU ÁNH SÁNG CHO IR FLAME (DEBOUNCE 5 SAMPLES)
// ----------------------------------------------------
bool checkIRFlameFiltered() {
  int activeCount = 0;
  for (int i = 0; i < IR_DEBOUNCE_SAMPLES; i++) {
    if (digitalRead(IR_FLAME_PIN) == LOW) {
      activeCount++;
    }
    delayMicroseconds(1000); // Đợi 1ms giữa các lần đọc mẫu (tổng 5ms)
  }
  return (activeCount == IR_DEBOUNCE_SAMPLES);
}

void setup() {
  Serial.begin(115200);

  pinMode(LED_EARTHQUAKE_PIN, OUTPUT);
  pinMode(LED_SMOKE_PIN, OUTPUT);
  pinMode(LED_FIRE_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);

  digitalWrite(LED_EARTHQUAKE_PIN, LOW);
  digitalWrite(LED_SMOKE_PIN, LOW);
  digitalWrite(LED_FIRE_PIN, LOW);
  digitalWrite(BUZZER_PIN, LOW); // Tắt còi ban đầu (High-Level Trigger: LOW = TẮT)

  pinMode(MQ2_DO_PIN, INPUT);
  pinMode(IR_FLAME_PIN, INPUT);

  Wire.begin(21, 22);
  if (!mpu.begin()) {
    Serial.println("❌ Không tìm thấy MPU6050!");
  } else {
    Serial.println("✅ Đã kết nối MPU6050!");
    mpu.setAccelerometerRange(MPU6050_RANGE_2_G);
    mpu.setFilterBandwidth(MPU6050_BAND_21_HZ);
  }

  // Kết nối WiFi
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("⏳ Đang kết nối WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\n✅ WiFi đã kết nối thành công!");

  // ----------------------------------------------------
  // 1. AUTO-CALIBRATION GIA TỐC NỀN TĨNH MPU6050 (30 MẪU)
  // ----------------------------------------------------
  Serial.println("⏳ Đang cân bằng mốc tĩnh cho MPU6050...");
  float ax_init_sum = 0, ay_init_sum = 0;
  for (int i = 0; i < 30; i++) {
    sensors_event_t a, g, temp;
    mpu.getEvent(&a, &g, &temp);
    ax_init_sum += (a.acceleration.x / 9.80665);
    ay_init_sum += (a.acceleration.y / 9.80665);
    delay(50);
  }
  float ax_nen = ax_init_sum / 30.0;
  float ay_nen = ay_init_sum / 30.0;
  A_nen = sqrt(ax_nen * ax_nen + ay_nen * ay_nen);

  // Khởi tạo bộ đệm xoay N=9 cho MPU6050
  for (int i = 0; i < MPU_FILTER_N; i++) {
    ax_buf[i] = ax_nen;
    ay_buf[i] = ay_nen;
  }
  ax_sum = ax_nen * MPU_FILTER_N;
  ay_sum = ay_nen * MPU_FILTER_N;

  // ----------------------------------------------------
  // 2. AUTO-CALIBRATION MỐC NỀN KHÔNG KHÍ MQ-2 (10 MẪU)
  // ----------------------------------------------------
  Serial.println("⏳ Đang đo mốc nền MQ-2 và nạp bộ đệm lọc...");
  long sumMQ2 = 0;
  for (int i = 0; i < MQ2_FILTER_N; i++) {
    int val = analogRead(MQ2_AO_PIN);
    mq2_buf[i] = val;
    sumMQ2 += val;
    delay(100);
  }
  mq2_sum = sumMQ2;
  mq2_baseline = sumMQ2 / MQ2_FILTER_N;
  smokeThreshold = mq2_baseline + 300; // Ngưỡng tự động = Baseline + 300 ADC
  if (smokeThreshold < 800) smokeThreshold = 800; // Sàn an toàn tối thiểu
  
  Serial.print("✅ Baseline MQ-2: "); Serial.println(mq2_baseline);
  Serial.print("🎯 Ngưỡng báo động Khói/Gas: "); Serial.println(smokeThreshold);
}

void loop() {
  // ----------------------------------------------------
  // A. ĐỌC DỮ LIỆU & LỌC CHỐNG NHIỄU MULTI-SENSOR
  // ----------------------------------------------------
  // 1. Lọc Moving Average MPU6050 (N=9)
  sensors_event_t a, g, temp;
  mpu.getEvent(&a, &g, &temp);

  float ax_raw = a.acceleration.x / 9.80665; 
  float ay_raw = a.acceleration.y / 9.80665;

  float ax_smooth, ay_smooth;
  applyMovingAverageMPU(ax_raw, ay_raw, ax_smooth, ay_smooth);

  float A_xy = sqrt(ax_smooth * ax_smooth + ay_smooth * ay_smooth);
  float deltaA = abs(A_xy - A_nen);
  
  // Sàn triệt nhiễu tĩnh: Động đất nhỏ mờ dưới 0.035g ép phẳng về 0.000g
  if (deltaA < 0.035) deltaA = 0.0;

  float tiltAngleX = atan2(a.acceleration.y, a.acceleration.z) * 180.0 / PI;
  float tiltAngleY = atan2(-a.acceleration.x, sqrt(a.acceleration.y * a.acceleration.y + a.acceleration.z * a.acceleration.z)) * 180.0 / PI;

  // 2. Lọc mượt MQ-2 Analog (N=10)
  int smokeAnalog = getSmoothedMQ2();
  bool isSmokeDetected = (smokeAnalog >= smokeThreshold);

  // 3. Lọc xác minh cửa sổ IR Flame (Debounce 5 mẫu)
  bool isFireDetected = checkIRFlameFiltered();

  // ----------------------------------------------------
  // B. LOGIC CẢNH BÁO TẠI CHỖ
  // ----------------------------------------------------
  bool isEarthquakeDetected = (deltaA > DELTA_A_LIMIT);

  digitalWrite(LED_EARTHQUAKE_PIN, isEarthquakeDetected ? HIGH : LOW);
  digitalWrite(LED_SMOKE_PIN, isSmokeDetected ? HIGH : LOW);
  digitalWrite(LED_FIRE_PIN, isFireDetected ? HIGH : LOW);

  bool globalAlert = (isEarthquakeDetected || isSmokeDetected || isFireDetected);
  if (globalAlert) {
    digitalWrite(BUZZER_PIN, HIGH);  // Bật còi (High-Level Trigger: HIGH = KÊU)
  } else {
    digitalWrite(BUZZER_PIN, LOW);   // Tắt còi (LOW = TẮT)
  }

  // ----------------------------------------------------
  // C. GỬI DATA LÊN FIREBASE REST API (PATCH)
  // ----------------------------------------------------
  if (millis() - lastSendTime > SEND_INTERVAL) {
    lastSendTime = millis();

    if (WiFi.status() == WL_CONNECTED) {
      HTTPClient http;
      http.begin(FIREBASE_URL);
      http.addHeader("Content-Type", "application/json");

      String httpRequestData = "{";
      httpRequestData += "\"mpu\":{\"accelX\":" + String(ax_smooth, 3) + 
                         ",\"accelY\":" + String(ay_smooth, 3) + 
                         ",\"deltaA\":" + String(deltaA, 3) + 
                         ",\"tiltX\":" + String(tiltAngleX, 2) + 
                         ",\"tiltY\":" + String(tiltAngleY, 2) + 
                         ",\"isEarthquake\":" + (isEarthquakeDetected ? "true" : "false") + "},";
      httpRequestData += "\"smoke\":{\"analog\":" + String(smokeAnalog) + 
                         ",\"baseline\":" + String(mq2_baseline) + 
                         ",\"threshold\":" + String(smokeThreshold) + 
                         ",\"isSmoke\":" + (isSmokeDetected ? "true" : "false") + "},";
      httpRequestData += "\"fire\":{\"isFire\":" + (isFireDetected ? "true" : "false") + "},";
      httpRequestData += "\"system\":{\"isAlertActive\":" + (globalAlert ? "true" : "false") + "}";
      httpRequestData += "}";

      http.PATCH(httpRequestData);
      http.end();
    }
  }
}
