#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <driver/i2s.h>
#include <math.h>

// =========================
// CONFIG LAYER
// =========================
namespace Config {
  // WiFi
  const char* WIFI_SSID = "vytranzz25";
  const char* WIFI_PASS = "01473589";

  // HTTP
  const char* DEVICE_ID  = "esp32-noise-01";
  const char* SERVER_URL = "http://192.168.0.7:3000/api/noise";
  const unsigned long HTTP_POST_INTERVAL_MS = 5000;

  // TFT ST7789
  const int TFT_CS   = 5;
  const int TFT_DC   = 6;
  const int TFT_RST  = 7;

  // BLK nối thẳng 3V3 thì để -1
  const int TFT_BL   = -1;

  const int TFT_MOSI = 17;  // SDA
  const int TFT_SCLK = 18;  // SCL
  const int TFT_WIDTH  = 240;
  const int TFT_HEIGHT = 240;

  // I2S INMP441 mic
  const i2s_port_t MIC_I2S_PORT = I2S_NUM_0;
  const int I2S_BCLK = 4;
  const int I2S_WS   = 3;
  const int I2S_SD   = 9;
  const int SAMPLE_RATE = 16000;
  const int BUFFER_SAMPLES = 1024;

  // I2S MAX98357 speaker
  const i2s_port_t SPK_I2S_PORT = I2S_NUM_1;
  const int SPK_BCLK = 13;
  const int SPK_LRC  = 14;
  const int SPK_DIN  = 21;
  const int SPK_SAMPLE_RATE = 16000;

  // Alarm theo dBFS
  const float ALARM_DBFS_THRESHOLD = -45.0f;
  const uint16_t ALARM_FREQ_HZ = 2000;
  const uint16_t ALARM_BEEP_ON_MS = 250;
  const uint16_t ALARM_BEEP_OFF_MS = 350;
  const int16_t ALARM_VOLUME = 12000;

  // Làm mượt dBFS
  const float SMOOTH_ALPHA = 0.2f;

  // =========================
  // CLASSIFIER SETTINGS
  // =========================

  // Ngưỡng yên tĩnh.
  // Nếu nói nhỏ bị QUIET, giảm xuống -76.
  // Nếu môi trường yên tĩnh vẫn không về QUIET, tăng lên -70.
  const float QUIET_DBFS_THRESHOLD = -74.0f;

  // Có âm thanh rõ.
  const float ACTIVE_DBFS_THRESHOLD = -68.0f;

  // VOICE dễ hơn bản trước để nói chuyện bình thường không bị MACHINE.
  const float VOICE_SCORE_THRESHOLD = 55.0f;

  // MACHINE khó hơn bản trước, chỉ khi đặc trưng máy rõ mới báo MACHINE.
  const float MACHINE_SCORE_THRESHOLD = 60.0f;

  // Không bắt human phải hơn machine quá nhiều.
  const float VOICE_MACHINE_MARGIN = 5.0f;

  // 2 lần liên tiếp để phản hồi nhanh hơn.
  const int CLASSIFY_CONFIRM_COUNT = 2;
}

// =========================
// DRIVER / HAL LAYER
// =========================
class WifiDriver {
public:
  void begin() {
    WiFi.mode(WIFI_STA);
    WiFi.disconnect(true, true);
    delay(1000);

    WiFi.begin(Config::WIFI_SSID, Config::WIFI_PASS);

    Serial.print("Dang ket noi WiFi");
    int retry = 0;
    while (WiFi.status() != WL_CONNECTED && retry < 40) {
      delay(500);
      Serial.print(".");
      retry++;
    }
    Serial.println();

    Serial.print("WiFi.status() = ");
    Serial.println((int)WiFi.status());

    if (WiFi.status() == WL_CONNECTED) {
      Serial.print("WiFi connected, IP = ");
      Serial.println(WiFi.localIP());
    } else {
      Serial.println("WiFi connect FAILED");
    }
  }

  bool isConnected() {
    return WiFi.status() == WL_CONNECTED;
  }

  String getIP() {
    if (!isConnected()) return "No IP";
    return WiFi.localIP().toString();
  }
};

class HttpDriver {
public:
  int postJson(const String& url, const String& jsonBody, String& response) {
    if (WiFi.status() != WL_CONNECTED) {
      response = "WiFi not connected";
      return -1;
    }

    HTTPClient http;
    http.begin(url);
    http.addHeader("Content-Type", "application/json");

    int code = http.POST(jsonBody);
    response = http.getString();
    http.end();

    return code;
  }
};

class TftDriver {
private:
  Adafruit_ST7789 tft;
  bool statusLayoutDrawn = false;

  void printField(int x, int y, int w, const String& value, uint16_t color, uint8_t textSize = 2) {
    tft.fillRect(x, y, w, 24, ST77XX_BLACK);
    tft.setTextSize(textSize);
    tft.setTextColor(color, ST77XX_BLACK);
    tft.setCursor(x, y);
    tft.print(value);
  }

  void drawStatusLayout() {
    tft.fillScreen(ST77XX_BLACK);
    tft.setTextWrap(false);

    tft.setTextSize(2);
    tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);

    tft.setCursor(10, 10);
    tft.print("Noise Monitor");
    tft.drawFastHLine(10, 35, 220, ST77XX_WHITE);

    tft.setTextColor(ST77XX_GREEN, ST77XX_BLACK);
    tft.setCursor(10, 50);
    tft.print("dBFS:");

    tft.setTextColor(ST77XX_CYAN, ST77XX_BLACK);
    tft.setCursor(10, 82);
    tft.print("Type:");

    tft.setTextColor(ST77XX_YELLOW, ST77XX_BLACK);
    tft.setCursor(10, 114);
    tft.print("H:");

    tft.setTextColor(ST77XX_CYAN, ST77XX_BLACK);
    tft.setCursor(10, 146);
    tft.print("M:");

    tft.setTextColor(ST77XX_YELLOW, ST77XX_BLACK);
    tft.setCursor(10, 178);
    tft.print("HTTP:");

    tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);
    tft.setCursor(10, 210);
    tft.print("Alarm:");

    statusLayoutDrawn = true;
  }

public:
  // SOFTWARE SPI: dùng đúng chân custom trên ESP32-S3
  TftDriver() : tft(
    Config::TFT_CS,
    Config::TFT_DC,
    Config::TFT_MOSI,
    Config::TFT_SCLK,
    Config::TFT_RST
  ) {}

  bool begin() {
    if (Config::TFT_BL >= 0) {
      pinMode(Config::TFT_BL, OUTPUT);
      digitalWrite(Config::TFT_BL, HIGH);
    }

    tft.init(Config::TFT_WIDTH, Config::TFT_HEIGHT);
    tft.setRotation(0);
    tft.fillScreen(ST77XX_BLACK);
    tft.setTextWrap(false);
    statusLayoutDrawn = false;
    return true;
  }

  void showBootScreen(const String& line1, const String& line2) {
    statusLayoutDrawn = false;
    tft.fillScreen(ST77XX_BLACK);
    tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);
    tft.setTextSize(2);

    tft.setCursor(10, 20);
    tft.println(line1);

    tft.setCursor(10, 60);
    tft.println(line2);
  }

  void showStatus(float dbfs, const String& noiseType, float humanScore, float machineScore,
                  const String& wifiStatus, const String& httpStatus, bool alarmOn) {
    if (!statusLayoutDrawn) {
      drawStatusLayout();
    }

    uint16_t typeColor = ST77XX_WHITE;
    if (noiseType == "VOICE") typeColor = ST77XX_GREEN;
    else if (noiseType == "MACHINE") typeColor = ST77XX_CYAN;
    else if (noiseType == "QUIET") typeColor = ST77XX_WHITE;
    else typeColor = ST77XX_YELLOW;

    printField(90, 50, 140, String(dbfs, 1), ST77XX_GREEN);
    printField(90, 82, 140, noiseType, typeColor);
    printField(90, 114, 140, String(humanScore, 0) + "%", ST77XX_YELLOW);
    printField(90, 146, 140, String(machineScore, 0) + "%", ST77XX_CYAN);
    printField(90, 178, 140, httpStatus, httpStatus.startsWith("OK") ? ST77XX_GREEN : ST77XX_RED);
    printField(90, 210, 140, alarmOn ? "ON" : "OFF", alarmOn ? ST77XX_RED : ST77XX_WHITE);
  }
};

class I2SMicDriver {
public:
  bool begin() {
    i2s_config_t i2s_config = {
      .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
      .sample_rate = Config::SAMPLE_RATE,
      .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,
      .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
      .communication_format = I2S_COMM_FORMAT_STAND_I2S,
      .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
      .dma_buf_count = 8,
      .dma_buf_len = 256,
      .use_apll = false,
      .tx_desc_auto_clear = false,
      .fixed_mclk = 0
    };

    i2s_pin_config_t pin_config = {
      .bck_io_num = Config::I2S_BCLK,
      .ws_io_num = Config::I2S_WS,
      .data_out_num = I2S_PIN_NO_CHANGE,
      .data_in_num = Config::I2S_SD
    };

    esp_err_t err;
    err = i2s_driver_install(Config::MIC_I2S_PORT, &i2s_config, 0, NULL);
    if (err != ESP_OK) return false;

    err = i2s_set_pin(Config::MIC_I2S_PORT, &pin_config);
    if (err != ESP_OK) return false;

    err = i2s_zero_dma_buffer(Config::MIC_I2S_PORT);
    if (err != ESP_OK) return false;

    return true;
  }

  bool readSamples(int32_t* buffer, size_t sampleCount, size_t& samplesRead) {
    size_t bytesRead = 0;
    esp_err_t err = i2s_read(
      Config::MIC_I2S_PORT,
      (void*)buffer,
      sampleCount * sizeof(int32_t),
      &bytesRead,
      portMAX_DELAY
    );

    if (err != ESP_OK) {
      samplesRead = 0;
      return false;
    }

    samplesRead = bytesRead / sizeof(int32_t);
    return true;
  }
};

class SpeakerDriver {
private:
  bool speakerEnabled = false;

public:
  bool begin() {
    i2s_config_t i2s_config = {
      .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
      .sample_rate = Config::SPK_SAMPLE_RATE,
      .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
      .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT,
      .communication_format = I2S_COMM_FORMAT_STAND_I2S,
      .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
      .dma_buf_count = 8,
      .dma_buf_len = 256,
      .use_apll = false,
      .tx_desc_auto_clear = true,
      .fixed_mclk = 0
    };

    i2s_pin_config_t pin_config = {
      .bck_io_num = Config::SPK_BCLK,
      .ws_io_num = Config::SPK_LRC,
      .data_out_num = Config::SPK_DIN,
      .data_in_num = I2S_PIN_NO_CHANGE
    };

    esp_err_t err;
    err = i2s_driver_install(Config::SPK_I2S_PORT, &i2s_config, 0, NULL);
    if (err != ESP_OK) return false;

    err = i2s_set_pin(Config::SPK_I2S_PORT, &pin_config);
    if (err != ESP_OK) return false;

    err = i2s_zero_dma_buffer(Config::SPK_I2S_PORT);
    if (err != ESP_OK) return false;

    speakerEnabled = true;
    return true;
  }

  void writeSilence(uint16_t durationMs) {
    if (!speakerEnabled) return;

    const int samples = (Config::SPK_SAMPLE_RATE * durationMs) / 1000;
    int16_t samplePair[2] = {0, 0};
    size_t written = 0;

    for (int i = 0; i < samples; i++) {
      i2s_write(Config::SPK_I2S_PORT, samplePair, sizeof(samplePair), &written, portMAX_DELAY);
    }
  }

  void beep(uint16_t freqHz, uint16_t durationMs, int16_t amplitude) {
    if (!speakerEnabled) return;

    const int totalSamples = (Config::SPK_SAMPLE_RATE * durationMs) / 1000;
    const int halfPeriodSamples = max(1, Config::SPK_SAMPLE_RATE / (freqHz * 2));

    int16_t value = amplitude;
    int counter = 0;
    size_t written = 0;

    for (int i = 0; i < totalSamples; i++) {
      if (counter++ >= halfPeriodSamples) {
        counter = 0;
        value = -value;
      }

      int16_t stereo[2] = { value, value };
      i2s_write(Config::SPK_I2S_PORT, stereo, sizeof(stereo), &written, portMAX_DELAY);
    }
  }
};

// =========================
// SERVICE LAYER
// =========================
struct NoiseAnalysisResult {
  float dbfs;
  float rms;
  float zcr;
  float modulation;
  float crest;
  float humanScore;
  float machineScore;
  float confidence;
  String noiseType;
};

class NoiseProcessingService {
private:
  float smoothedDbfs = -90.0f;
  float smoothedHumanScore = 0.0f;
  float smoothedMachineScore = 0.0f;
  bool firstRun = true;

  String stableType = "QUIET";
  String candidateType = "QUIET";
  int candidateCount = 0;

  String stabilizeType(const String& rawType) {
    if (rawType == "QUIET") {
      stableType = "QUIET";
      candidateType = "QUIET";
      candidateCount = 0;
      return stableType;
    }

    if (rawType == candidateType) {
      candidateCount++;
    } else {
      candidateType = rawType;
      candidateCount = 1;
    }

    if (candidateCount >= Config::CLASSIFY_CONFIRM_COUNT) {
      stableType = candidateType;
    }

    return stableType;
  }

public:
  NoiseAnalysisResult process(int32_t* samples, size_t count) {
    NoiseAnalysisResult result;
    result.dbfs = -90.0f;
    result.rms = 0.0f;
    result.zcr = 0.0f;
    result.modulation = 0.0f;
    result.crest = 0.0f;
    result.humanScore = 0.0f;
    result.machineScore = 0.0f;
    result.confidence = 0.0f;
    result.noiseType = "QUIET";

    if (count < 32) return result;

    // =========================
    // TÍNH MEAN ĐỂ LOẠI DC OFFSET
    // =========================
    double mean = 0.0;
    for (size_t i = 0; i < count; i++) {
      mean += (samples[i] >> 8);
    }
    mean /= count;

    double sumSq = 0.0;
    double maxAbs = 0.0;
    int prevSign = 0;
    int zeroCrossings = 0;

    for (size_t i = 0; i < count; i++) {
      double s = (samples[i] >> 8) - mean;
      double a = fabs(s);

      sumSq += s * s;
      if (a > maxAbs) maxAbs = a;

      int sign = (s > 0) ? 1 : ((s < 0) ? -1 : 0);

      if (sign != 0 && prevSign != 0 && sign != prevSign) {
        zeroCrossings++;
      }

      if (sign != 0) {
        prevSign = sign;
      }
    }

    double rms = sqrt(sumSq / count);
    if (rms < 1.0) rms = 1.0;

    const double fullScale = 8388607.0;
    double dbfs = 20.0 * log10(rms / fullScale);

    if (firstRun) {
      smoothedDbfs = (float)dbfs;
      firstRun = false;
    } else {
      smoothedDbfs = Config::SMOOTH_ALPHA * (float)dbfs
                   + (1.0f - Config::SMOOTH_ALPHA) * smoothedDbfs;
    }

    float zcr = (float)zeroCrossings / (float)(count - 1);

    // =========================
    // TÍNH MODULATION
    // =========================
    const int frames = 16;
    const int frameLen = count / frames;

    double frameRms[frames];
    double envMean = 0.0;

    for (int f = 0; f < frames; f++) {
      double fsq = 0.0;

      for (int j = 0; j < frameLen; j++) {
        int idx = f * frameLen + j;
        double s = (samples[idx] >> 8) - mean;
        fsq += s * s;
      }

      frameRms[f] = sqrt(fsq / frameLen);
      envMean += frameRms[f];
    }

    envMean /= frames;

    double envVar = 0.0;
    for (int f = 0; f < frames; f++) {
      double d = frameRms[f] - envMean;
      envVar += d * d;
    }

    double envStd = sqrt(envVar / frames);
    float modulation = (envMean > 1.0) ? (float)(envStd / envMean) : 0.0f;

    float crest = (rms > 1.0) ? (float)(maxAbs / rms) : 0.0f;

    // =========================
    // QUIET GATE
    // =========================
    if (smoothedDbfs < Config::QUIET_DBFS_THRESHOLD) {
      smoothedHumanScore = 0.0f;
      smoothedMachineScore = 0.0f;

      result.dbfs = smoothedDbfs;
      result.rms = (float)rms;
      result.zcr = zcr;
      result.modulation = modulation;
      result.crest = crest;
      result.humanScore = 0.0f;
      result.machineScore = 0.0f;
      result.confidence = 100.0f;
      result.noiseType = stabilizeType("QUIET");

      return result;
    }

    // =========================
    // HUMAN SCORE
    // =========================
    float humanScore = 0.0f;

    // Có âm thanh đủ lớn
    if (smoothedDbfs >= Config::QUIET_DBFS_THRESHOLD) {
      humanScore += 10.0f;
    }

    // ZCR rộng hơn để nói chuyện bình thường dễ lên VOICE
    if (zcr > 0.035f && zcr < 0.30f) {
      humanScore += 25.0f;
    }

    // Vùng ZCR khá giống tiếng nói
    if (zcr > 0.055f && zcr < 0.24f) {
      humanScore += 10.0f;
    }

    // Tiếng người có modulation do nhịp nói
    if (modulation > 0.07f && modulation < 0.55f) {
      humanScore += 25.0f;
    }

    if (modulation > 0.12f && modulation < 0.42f) {
      humanScore += 10.0f;
    }

    // Crest vừa phải
    if (crest > 2.0f && crest < 9.0f) {
      humanScore += 20.0f;
    }

    // Phạt nhẹ nếu quá đều hoặc quá bất thường
    if (zcr < 0.025f || zcr > 0.34f) {
      humanScore -= 18.0f;
    }

    if (modulation < 0.05f) {
      humanScore -= 15.0f;
    }

    if (crest > 10.0f) {
      humanScore -= 18.0f;
    }

    if (crest < 1.8f) {
      humanScore -= 12.0f;
    }

    if (humanScore < 0.0f) humanScore = 0.0f;
    if (humanScore > 100.0f) humanScore = 100.0f;

    // =========================
    // MACHINE SCORE
    // =========================
    float machineScore = 0.0f;

    // Có âm rõ
    if (smoothedDbfs >= Config::ACTIVE_DBFS_THRESHOLD) {
      machineScore += 15.0f;
    }

    // Tiếng máy thường đều hơn
    if (modulation < 0.08f) {
      machineScore += 30.0f;
    } else if (modulation < 0.14f) {
      machineScore += 15.0f;
    }

    // Tiếng máy/loa điện thoại có thể méo hoặc rất đều
    if (crest > 9.0f) {
      machineScore += 25.0f;
    } else if (crest < 2.2f) {
      machineScore += 18.0f;
    }

    // ZCR quá thấp hoặc quá cao
    if (zcr < 0.025f) {
      machineScore += 25.0f;
    }

    if (zcr > 0.34f) {
      machineScore += 25.0f;
    }

    // Nếu humanScore rất thấp thì nghiêng về máy
    if (humanScore < 35.0f) {
      machineScore += 15.0f;
    }

    if (machineScore < 0.0f) machineScore = 0.0f;
    if (machineScore > 100.0f) machineScore = 100.0f;

    // =========================
    // LÀM MƯỢT SCORE
    // =========================
    bool weakSpeechPattern =
      zcr < 0.025f ||
      zcr > 0.34f ||
      modulation < 0.05f ||
      crest > 10.0f;

    // Human score không bị rơi quá nhanh, để nói chuyện bình thường ổn định hơn
    if (weakSpeechPattern) {
      smoothedHumanScore = 0.25f * humanScore + 0.75f * smoothedHumanScore;
    } else {
      smoothedHumanScore = 0.45f * humanScore + 0.55f * smoothedHumanScore;
    }

    // Machine score làm mượt vừa phải
    smoothedMachineScore = 0.35f * machineScore + 0.65f * smoothedMachineScore;

    // =========================
    // PHÂN LOẠI CUỐI
    // =========================
    String rawType = "UNKNOWN";

    bool speechLike =
      smoothedHumanScore >= Config::VOICE_SCORE_THRESHOLD &&
      zcr > 0.035f &&
      zcr < 0.30f &&
      modulation > 0.07f &&
      crest > 2.0f &&
      crest < 9.0f &&
      smoothedHumanScore >= smoothedMachineScore - Config::VOICE_MACHINE_MARGIN;

    bool machineLike =
      smoothedMachineScore >= Config::MACHINE_SCORE_THRESHOLD &&
      smoothedMachineScore > smoothedHumanScore + 10.0f;

    if (speechLike) {
      rawType = "VOICE";
    } else if (machineLike) {
      rawType = "MACHINE";
    } else if (smoothedDbfs >= Config::ACTIVE_DBFS_THRESHOLD) {
      rawType = "UNKNOWN";
    } else {
      rawType = "UNKNOWN";
    }

    String finalType = stabilizeType(rawType);

    float confidence = 0.0f;
    if (finalType == "VOICE") {
      confidence = smoothedHumanScore;
    } else if (finalType == "MACHINE") {
      confidence = smoothedMachineScore;
    } else if (finalType == "QUIET") {
      confidence = 100.0f;
    } else {
      confidence = max(smoothedHumanScore, smoothedMachineScore);
    }

    result.dbfs = smoothedDbfs;
    result.rms = (float)rms;
    result.zcr = zcr;
    result.modulation = modulation;
    result.crest = crest;
    result.humanScore = smoothedHumanScore;
    result.machineScore = smoothedMachineScore;
    result.confidence = confidence;
    result.noiseType = finalType;

    return result;
  }
};

class PayloadService {
public:
  String buildNoiseJson(const String& deviceId, const NoiseAnalysisResult& a, const String& ip) {
    StaticJsonDocument<512> doc;
    doc["device_id"] = deviceId;
    doc["timestamp"] = millis() / 1000;
    doc["dbfs"] = a.dbfs;
    doc["rms"] = a.rms;
    doc["noise_type"] = a.noiseType;
    doc["human_score"] = a.humanScore;
    doc["machine_score"] = a.machineScore;
    doc["confidence"] = a.confidence;
    doc["zcr"] = a.zcr;
    doc["modulation"] = a.modulation;
    doc["crest"] = a.crest;
    doc["ip"] = ip;

    String body;
    serializeJson(doc, body);
    return body;
  }
};

class HttpService {
private:
  HttpDriver* httpDriver;

public:
  HttpService(HttpDriver* driver) : httpDriver(driver) {}

  bool sendNoiseData(const String& payload, int& httpCode, String& response) {
    httpCode = httpDriver->postJson(Config::SERVER_URL, payload, response);
    return (httpCode >= 200 && httpCode < 300);
  }
};

class DisplayService {
private:
  TftDriver* tft;

public:
  DisplayService(TftDriver* tftDriver) : tft(tftDriver) {}

  void showSystemStatus(const NoiseAnalysisResult& a, bool wifiOk, const String& httpText, bool alarmOn) {
    tft->showStatus(
      a.dbfs,
      a.noiseType,
      a.humanScore,
      a.machineScore,
      wifiOk ? "OK" : "FAIL",
      httpText,
      alarmOn
    );
  }
};

class AlarmService {
private:
  SpeakerDriver* speaker;
  bool alarmState = false;
  unsigned long lastToggleMs = 0;
  bool beepPhaseOn = false;

public:
  AlarmService(SpeakerDriver* spk) : speaker(spk) {}

  bool isAlarming() const {
    return alarmState;
  }

  void update(float dbfs) {
    alarmState = (dbfs >= Config::ALARM_DBFS_THRESHOLD);

    if (!alarmState) {
      beepPhaseOn = false;
      return;
    }

    unsigned long now = millis();

    if (!beepPhaseOn) {
      if (now - lastToggleMs >= Config::ALARM_BEEP_OFF_MS) {
        beepPhaseOn = true;
        lastToggleMs = now;
        speaker->beep(Config::ALARM_FREQ_HZ, Config::ALARM_BEEP_ON_MS, Config::ALARM_VOLUME);
      }
    } else {
      beepPhaseOn = false;
      lastToggleMs = now;
      speaker->writeSilence(10);
    }
  }
};

// =========================
// APPLICATION LAYER
// =========================
class NoiseMonitoringApp {
private:
  WifiDriver wifiDriver;
  HttpDriver httpDriver;
  TftDriver tftDriver;
  I2SMicDriver micDriver;
  SpeakerDriver speakerDriver;

  NoiseProcessingService noiseService;
  PayloadService payloadService;
  HttpService httpService;
  DisplayService displayService;
  AlarmService alarmService;

  unsigned long lastPostTime = 0;
  String lastHttpText = "NONE";

  int32_t sampleBuffer[Config::BUFFER_SAMPLES];

public:
  NoiseMonitoringApp()
    : httpService(&httpDriver),
      displayService(&tftDriver),
      alarmService(&speakerDriver) {}

  void begin() {
    Serial.begin(115200);
    delay(1000);

    bool tftOk = tftDriver.begin();
    if (tftOk) {
      tftDriver.showBootScreen("Noise Monitor", "Booting...");
    }

    wifiDriver.begin();

    if (tftOk) {
      tftDriver.showBootScreen("WiFi Init", wifiDriver.isConnected() ? "Connected" : "Failed");
      delay(800);
    }

    bool micOk = micDriver.begin();
    Serial.print("I2S Mic init: ");
    Serial.println(micOk ? "OK" : "FAIL");

    if (tftOk) {
      tftDriver.showBootScreen("I2S Mic", micOk ? "Ready" : "Fail");
      delay(800);
    }

    bool speakerOk = speakerDriver.begin();
    Serial.print("I2S Speaker init: ");
    Serial.println(speakerOk ? "OK" : "FAIL");

    if (tftOk) {
      tftDriver.showBootScreen("MAX98357", speakerOk ? "Ready" : "Fail");
      delay(800);
    }

    Serial.println("System ready.");
  }

  void run() {
    size_t samplesRead = 0;
    bool micOk = micDriver.readSamples(sampleBuffer, Config::BUFFER_SAMPLES, samplesRead);

    NoiseAnalysisResult analysis;
    analysis.dbfs = -90.0f;
    analysis.rms = 0.0f;
    analysis.zcr = 0.0f;
    analysis.modulation = 0.0f;
    analysis.crest = 0.0f;
    analysis.humanScore = 0.0f;
    analysis.machineScore = 0.0f;
    analysis.confidence = 0.0f;
    analysis.noiseType = "QUIET";

    if (micOk && samplesRead > 0) {
      analysis = noiseService.process(sampleBuffer, samplesRead);
    }

    alarmService.update(analysis.dbfs);

    bool wifiOk = wifiDriver.isConnected();
    String httpText = lastHttpText;

    static unsigned long dbg = 0;
    if (millis() - dbg > 2000) {
      dbg = millis();

      Serial.print("Samples: ");
      Serial.print(samplesRead);

      Serial.print(" | RMS: ");
      Serial.print(analysis.rms, 2);

      Serial.print(" | dBFS: ");
      Serial.print(analysis.dbfs, 2);

      Serial.print(" | Type: ");
      Serial.print(analysis.noiseType);

      Serial.print(" | H: ");
      Serial.print(analysis.humanScore, 1);

      Serial.print("% | M: ");
      Serial.print(analysis.machineScore, 1);

      Serial.print("% | Conf: ");
      Serial.print(analysis.confidence, 1);

      Serial.print("% | ZCR: ");
      Serial.print(analysis.zcr, 3);

      Serial.print(" | Mod: ");
      Serial.print(analysis.modulation, 3);

      Serial.print(" | Crest: ");
      Serial.print(analysis.crest, 2);

      Serial.print(" | Alarm: ");
      Serial.println(alarmService.isAlarming() ? "ON" : "OFF");
    }

    unsigned long now = millis();

    if (wifiOk && (now - lastPostTime >= Config::HTTP_POST_INTERVAL_MS)) {
      lastPostTime = now;

      String payload = payloadService.buildNoiseJson(
        Config::DEVICE_ID,
        analysis,
        wifiDriver.getIP()
      );

      int httpCode = 0;
      String response;
      bool ok = httpService.sendNoiseData(payload, httpCode, response);

      Serial.println("------ HTTP POST ------");
      Serial.print("Payload: ");
      Serial.println(payload);
      Serial.print("HTTP code: ");
      Serial.println(httpCode);
      Serial.print("Response: ");
      Serial.println(response);

      lastHttpText = ok ? "OK " + String(httpCode) : "ERR " + String(httpCode);
      httpText = lastHttpText;
    }

    displayService.showSystemStatus(
      analysis,
      wifiOk,
      httpText,
      alarmService.isAlarming()
    );

    delay(100);
  }
};

// =========================
// GLOBAL APP OBJECT
// =========================
NoiseMonitoringApp app;

void setup() {
  app.begin();
}

void loop() {
  app.run();
}