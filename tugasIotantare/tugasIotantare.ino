#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <DHT.h>

// ====== CONFIG ======
const char* ssid = "Atas";
const char* pass = "atas4Gcuy";

const char* ACCESS_KEY     = "c169360e01ca2ba5:d54ec84febb8ad43";
const char* APP_NAME       = "SmartHome_Kelompok1"; // case sensitive
const char* DEVICE_SENSOR  = "Device1";
const char* DEVICE_LED     = "Device2";

#define DHTPIN 4
#define DHTTYPE DHT11
#define LEDPIN 5
#define LDRPIN 18

const unsigned long SEND_INTERVAL = 5000;
unsigned long lastSend = 0;

DHT dht(DHTPIN, DHTTYPE);
WiFiClientSecure wifiClient;

// ----- Helper: POST sensor (sama seperti sebelumnya) -----
int antaresPostSensor(float temperature, float humidity, int light_status) {
  HTTPClient https;
  String url = String("https://platform.antares.id:8443/~/antares-cse/antares-id/") + APP_NAME + "/" + DEVICE_SENSOR;
  Serial.print("[POST] URL: ");
  Serial.println(url);

  wifiClient.setInsecure();
  if (!https.begin(wifiClient, url)) { Serial.println("[POST] begin() failed"); return -1; }

  String conPayload = String("{\\\"temperature\\\": ") + String(temperature, 2) +
                      String(", \\\"humidity\\\": ") + String(humidity, 2) +
                      String(", \\\"light_status\\\": ") + String(light_status) + String("}");
  String body = String("{\"m2m:cin\":{\"con\":\"") + conPayload + String("\"}}");

  https.addHeader("X-M2M-Origin", ACCESS_KEY);
  https.addHeader("Content-Type", "application/json;ty=4");

  int code = https.POST(body);
  Serial.print("[POST] Response code: ");
  Serial.println(code);
  String resp = https.getString();
  Serial.println("[POST] Response payload (truncated):");
  Serial.println(resp.substring(0, min((int)resp.length(), 800)));
  https.end();
  return code;
}

// ----- Helper: manual GET + extract "con" value from response -----
// Returns HTTP code; outCon is set to the raw con string (may be escaped) if found.
int antaresGetLedCommand(String &outCon) {
  HTTPClient https;
  String url = String("https://platform.antares.id:8443/~/antares-cse/antares-id/") + APP_NAME + "/" + DEVICE_LED + "/la";
  Serial.print("[GET] URL: "); Serial.println(url);

  wifiClient.setInsecure();
  if (!https.begin(wifiClient, url)) { Serial.println("[GET] begin() failed"); return -1; }

  https.addHeader("X-M2M-Origin", ACCESS_KEY);
  int code = https.GET();
  Serial.print("[GET] Response code: "); Serial.println(code);
  String resp = https.getString();
  Serial.println("[GET] Response payload (truncated):");
  Serial.println(resp.substring(0, min((int)resp.length(), 1000)));
  https.end();

  if (code == 200 || code == 201) {
    // Cari pola: "con":"..."}  (nilai con dikelilingi tanda kutip dan mungkin berisi escaped quotes)
    const String key = "\"con\":\"";
    int idx = resp.indexOf(key);
    if (idx >= 0) {
      int start = idx + key.length();
      // Ambil sampai kutip penutup yang bukan escaped (tangani escaped \" )
      String extracted = "";
      bool escape = false;
      for (int i = start; i < resp.length(); ++i) {
        char c = resp.charAt(i);
        if (!escape && c == '\"') {
          // selesai
          break;
        }
        if (c == '\\' && !escape) {
          escape = true;
          // jangan langsung tambahkan backslash; akan di-handle pada unescape step
        } else {
          // tambahkan char (escape true berarti char sebelumnya adalah backslash)
          extracted += c;
          escape = false;
        }
      }
      // 'extracted' berisi isi con dengan escape yang sudah di-handle (\" menjadi " karena skip '\' dan ambil selanjutnya)
      outCon = extracted;
    } else {
      Serial.println("[GET] Tidak menemukan field \"con\" di response.");
      outCon = "";
    }
  } else {
    outCon = "";
  }

  return code;
}

// ----- Simple parser for con string (which may be a JSON string like {"status":"1"} or plain "1") -----
bool parseConStringSimple(const String &con, String &statusOut) {
  String s = con;
  s.trim();
  if (s.length() == 0) return false;

  // Jika con terlihat seperti JSON object (dimulai dengan {)
  if (s.charAt(0) == '{') {
    // Cari "status"
    int p = s.indexOf("\"status\"");
    if (p >= 0) {
      int colon = s.indexOf(':', p);
      if (colon >= 0) {
        int quote = s.indexOf('\"', colon);
        if (quote >= 0) {
          int endq = s.indexOf('\"', quote+1);
          if (endq > quote) {
            statusOut = s.substring(quote+1, endq);
            return true;
          }
        } else {
          // status might be numeric: {"status":1}
          int comma = s.indexOf(',', colon);
          int brace = s.indexOf('}', colon);
          int endpos = (comma < 0) ? brace : min(comma, brace);
          if (endpos > colon) {
            statusOut = s.substring(colon+1, endpos);
            statusOut.trim();
            return true;
          }
        }
      }
    }
    // Jika tidak ada "status", coba cari key "on" atau "power"
    int p2 = s.indexOf("\"on\"");
    if (p2 >= 0) {
      int colon = s.indexOf(':', p2);
      int quote = s.indexOf('\"', colon);
      if (quote >= 0) {
        int endq = s.indexOf('\"', quote+1);
        if (endq > quote) {
          statusOut = s.substring(quote+1, endq);
          return true;
        }
      } else {
        int comma = s.indexOf(',', colon);
        int brace = s.indexOf('}', colon);
        int endpos = (comma < 0) ? brace : min(comma, brace);
        if (endpos > colon) {
          statusOut = s.substring(colon+1, endpos);
          statusOut.trim();
          return true;
        }
      }
    }
    return false;
  } else {
    // jika hanya "1" atau "0" atau "\"1\"" sudah dibersihkan di extraction
    statusOut = s;
    // hapus tanda kutip jika ada
    if (statusOut.length() >= 2 && statusOut.charAt(0) == '\"' && statusOut.charAt(statusOut.length()-1) == '\"') {
      statusOut = statusOut.substring(1, statusOut.length()-1);
    }
    statusOut.trim();
    return true;
  }
}

void ensureWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.print("[WIFI] Connecting to ");
  Serial.println(ssid);
  WiFi.begin(ssid, pass);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(250);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("[WIFI] Connected, IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("[WIFI] Failed to connect within 20s.");
  }
}

void setup() {
  Serial.begin(115200);
  delay(100);
  pinMode(LEDPIN, OUTPUT);
  pinMode(LDRPIN, INPUT);
  dht.begin();
  wifiClient.setInsecure();
  ensureWiFi();
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) ensureWiFi();

  if (millis() - lastSend >= SEND_INTERVAL) {
    lastSend = millis();

    float hum = dht.readHumidity();
    float temp = dht.readTemperature();
    int ldrStatus = digitalRead(LDRPIN);
    String ldrText = (ldrStatus == HIGH) ? "Gelap" : "Terang";

    if (isnan(hum) || isnan(temp)) {
      Serial.println("[SENSOR] Error: Gagal membaca DHT!");
    } else {
      Serial.printf("[SENSOR] Suhu: %.2f C | Lembab: %.2f %% | Cahaya: %s (%d)\n", temp, hum, ldrText.c_str(), ldrStatus);
      int rc = antaresPostSensor(temp, hum, ldrStatus);
      if (rc == 201 || rc == 200) {
        Serial.println("[ANTARES] Data terkirim SUKSES.");
      } else {
        Serial.print("[ANTARES] Gagal kirim, kode: ");
        Serial.println(rc);
      }
    }

    String conStr;
    int getRc = antaresGetLedCommand(conStr);
    if (getRc == 200 || getRc == 201) {
      Serial.print("[ANTARES] got con: ");
      Serial.println(conStr);
      String ledStatus;
      if (parseConStringSimple(conStr, ledStatus)) {
        Serial.print("[COMMAND] Parsed status: ");
        Serial.println(ledStatus);
        if (ledStatus == "1" || ledStatus.equalsIgnoreCase("ON")) {
          digitalWrite(LEDPIN, HIGH);
          Serial.println("-> LED Dinyalakan");
        } else {
          digitalWrite(LEDPIN, LOW);
          Serial.println("-> LED Dimatikan");
        }
      } else {
        Serial.println("[COMMAND] Tidak bisa parse con -> abaikan.");
      }
    } else {
      Serial.print("[ANTARES] GET failed or no data. code=");
      Serial.println(getRc);
    }
  }

  delay(50);
}
