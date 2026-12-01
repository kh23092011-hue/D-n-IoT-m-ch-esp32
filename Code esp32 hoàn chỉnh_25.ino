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
#define MQ2_AO_PIN        34  // MQ-2 Analog (AO)
#define MQ2_DO_PIN        4   // MQ-2 Digital (DO)
#define IR_FLAME_PIN      15  // Cảm biến lửa IR Digital
// MPU6050: SDA (GPIO 21), SCL (GPIO 22)

#define LED_EARTHQUAKE_PIN 19  // LED1: Báo địa chấn
#define LED_SMOKE_PIN      23  // LED2: Báo khói
#define LED_FIRE_PIN       5   // LED3: Báo lửa
#define BUZZER_PIN         18  // Còi báo (Low-Level Trigger: LOW = KÊU, HIGH = TẮT)

// Ngưỡng cảnh báo từ Báo cáo KHKT
#define SMOKE_ANALOG_THRESHOLD 1000  // Ngưỡng ADC MQ-2 (>= 1000)
#define DELTA_A_LIMIT          0.150 // Ngưỡng gia tốc động (g) báo động đất
#define FILTER_N               5     // Kích thước cửa sổ lọc Moving Average N=5

// ==========================================
// 3. BIẾN TOÀN CỤC & THUẬT TOÁN LỌC NUMERIC
// ==========================================
Adafruit_MPU6050 mpu;
unsigned long lastSendTime = 0;
const unsigned long SEND_INTERVAL = 500; 

// Mảng đệm xoay (Circular Buffer) cho lọc Moving Average N=5
float ax_buf[FILTER_N] = {0};
float ay_buf[FILTER_N] = {0};
int buf_index = 0;
float ax_sum = 0, ay_sum = 0;

// Giá trị gia tốc nền tĩnh (A_nền)
float A_nen = 0.010; 

// Hàm tính Moving Average tối ưu O(1)
void applyMovingAverage(float ax_raw, float ay_raw, float &ax_smooth, float &ay_smooth) {
  ax_sum -= ax_buf[buf_index];
  ay_sum -= ay_buf[buf_index];

  ax_buf[buf_index] = ax_raw;
  ay_buf[buf_index] = ay_raw;

  ax_sum += ax_raw;
  ay_sum += ay_raw;

  buf_index = (buf_index + 1) % FILTER_N;

  ax_smooth = ax_sum / FILTER_N;
  ay_smooth = ay_sum / FILTER_N;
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
  digitalWrite(BUZZER_PIN, HIGH); // Tắt còi kích LOW

  pinMode(MQ2_DO_PIN, INPUT);
  pinMode(IR_FLAME_PIN, INPUT);

  Wire.begin(21, 22);
  if (!mpu.begin()) {
    Serial.println("❌ Không tìm thấy MPU6050!");
  } else {
    Serial.println("✅ Đã kết nối MPU6050!");
    mpu.setAccelerometerRange(MPU6050_RANGE_2_G); // Dải ±2g (16384 LSB/g)
    mpu.setFilterBandwidth(MPU6050_BAND_21_HZ);
  }

  // Kết nối WiFi
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Đang kết nối WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\n✅ WiFi đã kết nối!");

  // Hiệu chuẩn giá trị A_nền ban đầu trong 1 giây tĩnh
  float ax_init_sum = 0, ay_init_sum = 0;
  for (int i = 0; i < 20; i++) {
    sensors_event_t a, g, temp;
    mpu.getEvent(&a, &g, &temp);
    float ax_g = a.acceleration.x / 9.80665; 
    float ay_g = a.acceleration.y / 9.80665;
    ax_init_sum += ax_g;
    ay_init_sum += ay_g;
    delay(50);
  }
  float ax_nen = ax_init_sum / 20.0;
  float ay_nen = ay_init_sum / 20.0;
  A_nen = sqrt(ax_nen * ax_nen + ay_nen * ay_nen); 
}

void loop() {
  // ----------------------------------------------------
  // A. ĐỌC DỮ LIỆU & LỌC MOVING AVERAGE (N=5)
  // ----------------------------------------------------
  sensors_event_t a, g, temp;
  mpu.getEvent(&a, &g, &temp);

  // Quy đổi m/s2 sang unit 'g'
  float ax_raw = a.acceleration.x / 9.80665; 
  float ay_raw = a.acceleration.y / 9.80665;

  float ax_smooth, ay_smooth;
  applyMovingAverage(ax_raw, ay_raw, ax_smooth, ay_smooth);

  float A_xy = sqrt(ax_smooth * ax_smooth + ay_smooth * ay_smooth);
  float deltaA = abs(A_xy - A_nen);

  float tiltAngleX = atan2(a.acceleration.y, a.acceleration.z) * 180.0 / PI;
  float tiltAngleY = atan2(-a.acceleration.x, sqrt(a.acceleration.y * a.acceleration.y + a.acceleration.z * a.acceleration.z)) * 180.0 / PI;

  int smokeAnalog = analogRead(MQ2_AO_PIN);
  bool smokeDigital = (digitalRead(MQ2_DO_PIN) == LOW);
  bool isFireDetected = (digitalRead(IR_FLAME_PIN) == LOW);

  // ----------------------------------------------------
  // B. LOGIC CẢNH BÁO TẠI CHỖ
  // ----------------------------------------------------
  bool isEarthquakeDetected = (deltaA > DELTA_A_LIMIT);
  bool isSmokeDetected = (smokeAnalog >= SMOKE_ANALOG_THRESHOLD) || smokeDigital;

  digitalWrite(LED_EARTHQUAKE_PIN, isEarthquakeDetected ? HIGH : LOW);
  digitalWrite(LED_SMOKE_PIN, isSmokeDetected ? HIGH : LOW);
  digitalWrite(LED_FIRE_PIN, isFireDetected ? HIGH : LOW);

  bool globalAlert = (isEarthquakeDetected || isSmokeDetected || isFireDetected);
  if (globalAlert) {
    digitalWrite(BUZZER_PIN, LOW);   // KÊU BÁO ĐỘNG
  } else {
    digitalWrite(BUZZER_PIN, HIGH);  // TẮT CÒI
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
                         ",\"isSmoke\":" + (isSmokeDetected ? "true" : "false") + "},";
      httpRequestData += "\"fire\":{\"isFire\":" + (isFireDetected ? "true" : "false") + "},";
      httpRequestData += "\"system\":{\"isAlertActive\":" + String(globalAlert ? "true" : "false") + "}";
      httpRequestData += "}";

      http.PATCH(httpRequestData);
      http.end();
    }
  }
}
