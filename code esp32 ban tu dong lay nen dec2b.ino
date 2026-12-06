#include <WiFi.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>

// ==========================================
// 1. CẤU HÌNH WIFI & FIREBASE REST API
// ==========================================
const char* WIFI_SSID     = "H2SO4+Cu=?";  //ten wifi      
const char* WIFI_PASSWORD = "CuSO4+H2"; //mat khau wifi    
const char* FIREBASE_URL  = "https://dong-dat-esp32-default-rtdb.asia-southeast1.firebasedatabase.app/SensorData.json";// cam doi

// ==========================================
// 2. CẤU HÌNH CHÂN (PIN MAPPING)
// ==========================================
#define MQ2_AO_PIN         34  // MQ-2 Analog Input
#define IR_FLAME_PIN       15  // Cảm biến lửa IR Digital
// MPU6050: SDA (GPIO 21), SCL (GPIO 22)

#define LED_EARTHQUAKE_PIN 19  // LED Báo địa chấn (Đỏ)
#define LED_SMOKE_PIN      23  // LED Báo khói/gas (Vàng)
#define LED_FIRE_PIN       5   // LED Báo lửa (Đỏ)
#define BUZZER_PIN         18  // Còi báo động

// ==========================================
// 3. THIẾT LẬP LOGIC CÒI BUZZER
// ==========================================
// Nếu còi kêu khi an toàn và tắt khi báo động -> Đổi BUZZER_ON thành LOW và BUZZER_OFF thành HIGH
#define BUZZER_ON  HIGH  // Mức kích BẬT còi (High-Level Trigger)
#define BUZZER_OFF LOW   // Mức TẮT còi

// ==========================================
// 4. HẰNG SỐ NGUYỄN VÃN & BỘ LỌC NUMERIC
// ==========================================
#define DELTA_A_LIMIT          0.045 // Ngưỡng gia tốc động (g) báo động đất
#define MPU_FILTER_N           9     // Kích thước cửa sổ lọc Moving Average N=9 cho MPU6050
#define MQ2_FILTER_N           10    // Kích thước cửa sổ lọc Moving Average N=10 cho MQ-2
#define IR_DEBOUNCE_SAMPLES    5     // Số mẫu cửa sổ xác minh IR Flame
#define MQ2_ALERT_OFFSET       150   // Khoảng chênh lệch ADC so với mốc nền để kích báo động khói

// ==========================================
// 5. BIẾN TOÀN CỤC & THUẬT TOÁN
// ==========================================
Adafruit_MPU6050 mpu;
unsigned long lastSendTime = 0;
const unsigned long SEND_INTERVAL = 375; // Gửi dữ liệu Firebase mỗi 375ams

// Bộ đệm lọc MPU6050 (N=9)
float ax_buf[MPU_FILTER_N] = {0};
float ay_buf[MPU_FILTER_N] = {0};
int mpu_buf_index = 0;
float ax_sum = 0, ay_sum = 0;
float A_nen = 0.0; 

// Bộ đệm lọc MQ-2 (N=10) & Biến Tự Cân Bằng (Auto-Calibration)
int mq2_buf[MQ2_FILTER_N] = {0};
int mq2_buf_index = 0;
long mq2_sum = 0;
int mq2_baseline = 0;       // Mốc môi trường phòng tĩnh
int smokeThreshold = 1000;  // Ngưỡng tính tự động = mq2_baseline + MQ2_ALERT_OFFSET

// ----------------------------------------------------
// HÀM LỌC MOVING AVERAGE O(1) CHO MPU6050 (N=9)
// ----------------------------------------------------
void applyMovingAverageMPU(float ax_raw, float ay_raw, float &ax_smooth, float &ay_smooth) {
  ax_sum -= ax_buf[mpu_buf_index];
  ay_sum -= ay_buf[mpu_buf_index];

  ax_buf[mpu_buf_index] = ax_raw;
  ay_buf[mpu_buf_index] = ay_raw;

  ax_sum += ax_raw;
  ay_sum += ay_raw;

  mpu_buf_index = (mpu_buf_index + 1) % MPU_FILTER_N;

  ax_smooth = ax_sum / (float)MPU_FILTER_N;
  ay_smooth = ay_sum / (float)MPU_FILTER_N;
}

// ----------------------------------------------------
// HÀM LỌC MOVING AVERAGE CHO MQ-2 (ANALOG N=10)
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
// HÀM LỌC CHỐNG NHIỄU ÁNH SÁNG CHO IR FLAME (DEBOUNCE 5 MẪU)
// ----------------------------------------------------
bool checkIRFlameFiltered() {
  int activeCount = 0;
  for (int i = 0; i < IR_DEBOUNCE_SAMPLES; i++) {
    if (digitalRead(IR_FLAME_PIN) == LOW) {
      activeCount++;
    }
    delayMicroseconds(1000); // Đợi 1ms giữa các lần quét (tổng 5ms)
  }
  return (activeCount == IR_DEBOUNCE_SAMPLES);
}

void setup() {
  Serial.begin(115200);

  // Khai báo Output
  pinMode(LED_EARTHQUAKE_PIN, OUTPUT);
  pinMode(LED_SMOKE_PIN, OUTPUT);
  pinMode(LED_FIRE_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);

  // Trạng thái tắt ban đầu
  digitalWrite(LED_EARTHQUAKE_PIN, LOW);
  digitalWrite(LED_SMOKE_PIN, LOW);
  digitalWrite(LED_FIRE_PIN, LOW);
  digitalWrite(BUZZER_PIN, BUZZER_OFF); 

  // Khai báo Input
  pinMode(IR_FLAME_PIN, INPUT);

  // Khởi tạo I2C MPU6050
  Wire.begin(21, 22);
  if (!mpu.begin()) {
    Serial.println("❌ Không tìm thấy MPU6050!");
  } else {
    Serial.println("✅ Đã kết nối MPU6050!");
    mpu.setAccelerometerRange(MPU6050_RANGE_2_G);
    mpu.setFilterBandwidth(MPU6050_BAND_21_HZ);
  }

  // Kết nối WiFi (Timeout 10 giây chống treo mạch)
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("⏳ Đang kết nối WiFi");
  int wifiRetry = 0;
  while (WiFi.status() != WL_CONNECTED && wifiRetry < 20) {
    delay(500);
    Serial.print(".");
    wifiRetry++;
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n✅ WiFi đã kết nối thành công!");
  } else {
    Serial.println("\n⚠️ Không tìm thấy WiFi -> Hệ thống hoạt động chế độ OFFLINE tại chỗ!");
  }

  // ----------------------------------------------------
  // 1. AUTO-CALIBRATION GIA TỐC NỀN TĨNH MPU6050 (30 MẪU)
  // ----------------------------------------------------
  Serial.println("⏳ Đang cân bằng mốc tĩnh MPU6050...");
  float ax_init_sum = 0, ay_init_sum = 0;
  for (int i = 0; i < 30; i++) {
    sensors_event_t a, g, temp;
    mpu.getEvent(&a, &g, &temp);
    ax_init_sum += (a.acceleration.x / 9.80665);
    ay_init_sum += (a.acceleration.y / 9.80665);
    delay(40);
  }
  float ax_nen = ax_init_sum / 30.0;
  float ay_nen = ay_init_sum / 30.0;
  A_nen = sqrt(ax_nen * ax_nen + ay_nen * ay_nen);

  // Nạp dữ liệu nền ban đầu vào mảng xoay MPU6050
  for (int i = 0; i < MPU_FILTER_N; i++) {
    ax_buf[i] = ax_nen;
    ay_buf[i] = ay_nen;
  }
  ax_sum = ax_nen * MPU_FILTER_N;
  ay_sum = ay_nen * MPU_FILTER_N;

  // ----------------------------------------------------
  // 2. AUTO-CALIBRATION TỰ CÂN BẰNG MỐC NỀN MQ-2 (15 MẪU)
  // ----------------------------------------------------
  Serial.println("⏳ Đang tự đo cân bằng không khí môi trường cho MQ-2...");
  long sumMQ2 = 0;
  for (int i = 0; i < MQ2_FILTER_N; i++) {
    int val = analogRead(MQ2_AO_PIN);
    mq2_buf[i] = val;
    sumMQ2 += val;
    delay(100);
  }
  mq2_sum = sumMQ2;
  mq2_baseline = sumMQ2 / MQ2_FILTER_N; // Mốc môi trường tĩnh thực tế
  smokeThreshold = mq2_baseline + MQ2_ALERT_OFFSET; // Ngưỡng kích = Baseline + 300
  if (smokeThreshold < 800) smokeThreshold = 800;    // Sàn an toàn tối thiểu
  
  Serial.print("🎯 Mốc nền MQ-2 môi trường đo được: "); Serial.println(mq2_baseline);
  Serial.print("🔥 Ngưỡng kích báo động Khói/Gas tự động: "); Serial.println(smokeThreshold);
  Serial.println("🚀 ĐÃ HOÀN TẤT KHỞI TẠO! BẮT ĐẦU GIÁM SÁT REALTIME...");
}

void loop() {
  // ----------------------------------------------------
  // A. ĐỌC DỮ LIỆU & LỌC NHIỄU MULTI-SENSOR
  // ----------------------------------------------------
  // 1. Lọc MPU6050 (N=9)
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

  // 2. Lọc mượt MQ-2 (N=10) & So sánh ngưỡng tự cân bằng
  int smokeAnalog = getSmoothedMQ2();
  bool isSmokeDetected = (smokeAnalog >= smokeThreshold);

  // 3. Lọc xác minh cửa sổ IR Flame (Debounce 5 mẫu)
  bool isFireDetected = checkIRFlameFiltered();

  // ----------------------------------------------------
  // B. LOGIC CẢNH BÁO TẠI CHỖ (KÍCH LED & BUZZER)
  // ----------------------------------------------------
  bool isEarthquakeDetected = (deltaA > DELTA_A_LIMIT);

  digitalWrite(LED_EARTHQUAKE_PIN, isEarthquakeDetected ? HIGH : LOW);
  digitalWrite(LED_SMOKE_PIN, isSmokeDetected ? HIGH : LOW);
  digitalWrite(LED_FIRE_PIN, isFireDetected ? HIGH : LOW);

  bool globalAlert = (isEarthquakeDetected || isSmokeDetected || isFireDetected);
  if (globalAlert) {
    digitalWrite(BUZZER_PIN, BUZZER_ON);  // Bật còi
  } else {
    digitalWrite(BUZZER_PIN, BUZZER_OFF); // Tắt còi
  }

  // ----------------------------------------------------
  // C. GỬI DỮ LIỆU LÊN FIREBASE REST API (PATCH)
  // ----------------------------------------------------
  if (millis() - lastSendTime > SEND_INTERVAL) {
    lastSendTime = millis();

    if (WiFi.status() == WL_CONNECTED) {
      HTTPClient http;
      http.begin(FIREBASE_URL);
      http.addHeader("Content-Type", "application/json");

      // Đóng gói JSON chuẩn không bị lỗi pointer C++ / String
      String httpRequestData = "";
      
      // Khối MPU (Địa chấn & Góc nghiêng)
      httpRequestData += "{\"mpu\":{\"accelX\":";
      httpRequestData += String(ax_smooth, 3);
      httpRequestData += ",\"accelY\":";
      httpRequestData += String(ay_smooth, 3);
      httpRequestData += ",\"deltaA\":";
      httpRequestData += String(deltaA, 3);
      httpRequestData += ",\"tiltX\":";
      httpRequestData += String(tiltAngleX, 2);
      httpRequestData += ",\"tiltY\":";
      httpRequestData += String(tiltAngleY, 2);
      httpRequestData += ",\"isEarthquake\":";
      httpRequestData += (isEarthquakeDetected ? "true" : "false");
      
      // Khối Smoke (MQ-2)
      httpRequestData += "},\"smoke\":{\"analog\":";
      httpRequestData += String(smokeAnalog);
      httpRequestData += ",\"baseline\":";
      httpRequestData += String(mq2_baseline);
      httpRequestData += ",\"threshold\":";
      httpRequestData += String(smokeThreshold);
      httpRequestData += ",\"isSmoke\":";
      httpRequestData += (isSmokeDetected ? "true" : "false");
      
      // Khối Fire (IR Flame)
      httpRequestData += "},\"fire\":{\"isFire\":";
      httpRequestData += (isFireDetected ? "true" : "false");
      
      // Khối System (Tổng)
      httpRequestData += "},\"system\":{\"isAlertActive\":";
      httpRequestData += (globalAlert ? "true" : "false");
      httpRequestData += "}}";

      int httpResponseCode = http.PATCH(httpRequestData);
      http.end();
    }
  }
}
