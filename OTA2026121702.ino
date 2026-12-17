#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Update.h>
#include <ArduinoJson.h> // 請先在 Arduino IDE 安裝 ArduinoJson (支援 v6 / v7)

const char* ssid = "labor";
const char* password = "98668800";

const char* CURRENT_VERSION = "0.0.2";

// 你的 version.json 原始檔網址（請確認分支名稱為 main 或 master，以及檔案路徑是否正確）
const char* VERSION_JSON_URL = "https://raw.githubusercontent.com/johnsonhsf-eng/OTA2026/main/version.json";

// 檢查間隔（例如每 60 秒檢查一次）
const unsigned long CHECK_INTERVAL_MS = 60000;
unsigned long lastCheckTime = 0;

// 將可能出現多餘斜線或非 raw 的 GitHub 檔案網址正規化
String normalizeFirmwareUrl(const char* rawUrl) {
  String url = String(rawUrl);
  url.trim();

  // 修正 https:// 之後的多餘斜線，例如 https://github.com//... -> https://github.com/...
  url.replace("https:///github.com/", "https://github.com/");
  url.replace("https://github.com//", "https://github.com/");
  url.replace("https://raw.githubusercontent.com//", "https://raw.githubusercontent.com/");

  // 若使用者貼的是 https://github.com/<user>/<repo>/<branch>/<file>.bin（非 /raw/ 或 /releases/download/）
  // 則自動轉成 raw.githubusercontent.com/<user>/<repo>/<file>.bin 或對應 raw 路徑
  if (url.startsWith("https://github.com/") && url.indexOf("/releases/download/") == -1 && url.indexOf("/raw/") == -1) {
    String rest = url.substring(strlen("https://github.com/"));
    int firstSlash = rest.indexOf('/');
    int secondSlash = (firstSlash != -1) ? rest.indexOf('/', firstSlash + 1) : -1;
    if (firstSlash != -1 && secondSlash != -1) {
      String user = rest.substring(0, firstSlash);
      String repo = rest.substring(firstSlash + 1, secondSlash);
      String afterRepo = rest.substring(secondSlash + 1);
      // 依你的 JSON 格式 https://github.com/johnsonhsf-eng/OTA2026/A004.bin，預設補上 main/
      if (!afterRepo.startsWith("main/") && !afterRepo.startsWith("master/") && !afterRepo.startsWith("blob/")) {
        url = "https://raw.githubusercontent.com/" + user + "/" + repo + "/main/" + afterRepo;
      } else if (afterRepo.startsWith("blob/")) {
        afterRepo.replace("blob/", "");
        url = "https://raw.githubusercontent.com/" + user + "/" + repo + "/" + afterRepo;
      } else {
        url = "https://raw.githubusercontent.com/" + user + "/" + repo + "/" + afterRepo;
      }
    }
  }

  return url;
}

void performOTA(const String& binUrl) {
  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient https;
  https.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  https.setTimeout(15000);

  Serial.print("準備下載韌體: ");
  Serial.println(binUrl);

  if (!https.begin(client, binUrl)) {
    Serial.println("無法初始化 HTTPS 連線（韌體網址）");
    return;
  }

  int httpCode = https.GET();
  if (httpCode != HTTP_CODE_OK) {
    Serial.printf("韌體下載失敗，HTTP 狀態碼: %d\n", httpCode);
    https.end();
    return;
  }

  int contentLength = https.getSize();
  Serial.printf("韌體大小: %d bytes\n", contentLength);

  if (contentLength <= 0) {
    Serial.println("無法取得有效的韌體大小");
    https.end();
    return;
  }

  if (!Update.begin(contentLength)) {
    Serial.println("Update.begin() 失敗（請檢查 Partition Scheme 是否支援 OTA）");
    Update.printError(Serial);
    https.end();
    return;
  }

  WiFiClient* stream = https.getStreamPtr();
  size_t written = Update.writeStream(*stream);

  Serial.printf("已寫入: %u / %d bytes\n", written, contentLength);

  if (written != (size_t)contentLength) {
    Serial.println("寫入位元組數不符，中止更新");
    Update.abort();
    https.end();
    return;
  }

  if (Update.end()) {
    if (Update.isFinished()) {
      Serial.println("OTA 更新成功！1 秒後重新啟動...");
      delay(1000);
      ESP.restart();
    } else {
      Serial.println("OTA 未完成結束旗標");
    }
  } else {
    Serial.print("Update.end() 失敗: ");
    Update.printError(Serial);
  }

  https.end();
}

void checkForUpdate() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Wi-Fi 未連線，略過 OTA 檢查");
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient https;
  https.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  https.setTimeout(10000);

  Serial.print("檢查版本資訊: ");
  Serial.println(VERSION_JSON_URL);

  if (!https.begin(client, VERSION_JSON_URL)) {
    Serial.println("無法初始化 HTTPS 連線（version.json）");
    return;
  }

  int httpCode = https.GET();
  if (httpCode != HTTP_CODE_OK) {
    Serial.printf("取得 version.json 失敗，HTTP 狀態碼: %d\n", httpCode);
    https.end();
    return;
  }

  String payload = https.getString();
  https.end();

  JsonDocument doc; // 相容 ArduinoJson v7；若使用 v6 可改為 StaticJsonDocument<512> doc;
  DeserializationError error = deserializeJson(doc, payload);
  if (error) {
    Serial.print("解析 version.json 失敗: ");
    Serial.println(error.c_str());
    return;
  }

  // 假設 version.json 格式為 {"version":"0.0.3","url":"https://..."}
  const char* latestVersion = doc["version"] | "";
  const char* rawBinUrl = doc["url"] | "";

  if (strlen(latestVersion) == 0 || strlen(rawBinUrl) == 0) {
    Serial.println("version.json 缺少 version 或 url 欄位");
    return;
  }

  Serial.printf("目前版本: %s | 最新版本: %s\n", CURRENT_VERSION, latestVersion);

  // 若版本不同則執行 OTA（若需嚴格比對大小版號，可改寫語意化版本比較函式）
  if (strcmp(CURRENT_VERSION, latestVersion) != 0) {
    String binUrl = normalizeFirmwareUrl(rawBinUrl);
    performOTA(binUrl);
  } else {
    Serial.println("目前已是最新版本，無需更新");
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);

  Serial.printf("啟動中，目前韌體版本: %s\n", CURRENT_VERSION);
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);

  Serial.print("連線 Wi-Fi 中");
  unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 20000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Wi-Fi 已連線，IP: ");
    Serial.println(WiFi.localIP());
    checkForUpdate();
    lastCheckTime = millis();
  } else {
    Serial.println("Wi-Fi 連線逾時");
  }
}

void loop() {
  if (millis() - lastCheckTime >= CHECK_INTERVAL_MS) {
    lastCheckTime = millis();
    checkForUpdate();
  }
}
