#define BLYNK_TEMPLATE_ID "TMPL26-QrJzvy"
#define BLYNK_TEMPLATE_NAME "VitaBand"
#define BLYNK_AUTH_TOKEN "7c6s1ohOUuMMzHhtALVfCgspZbAFtrkc"

#define BLYNK_PRINT Serial
#include <ESP8266WiFi.h>
#include <BlynkSimpleEsp8266.h>

#include <Wire.h>
#include "MAX30105.h"
#include "heartRate.h"
#include "spo2_algorithm.h"
#include <Adafruit_SSD1306.h>

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 32
#define OLED_RESET -1
#define SCREEN_ADDRESS 0x3C

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

char ssid[] = "Galaxy A53";
char pass[] = "12345678";

BlynkTimer timer;

// ================= MAX30102 =================
bool sensorCardiacoAtivo = true;

MAX30105 particleSensor;

uint32_t irBuffer[100];
uint32_t redBuffer[100];

int32_t spo2;
int32_t heartRate;
int8_t validSPO2;
int8_t validHeartRate;

byte rates[4];
byte rateSpot = 0;
long lastBeat = 0;
float beatsPerMinute;
int beatAvg;

// ================= MPU6050 =================
const int MPU_addr = 0x68;
int16_t AcX, AcY, AcZ, GyX, GyY, GyZ;
float ax, ay, az;

bool quedaAtiva = false;
bool fall = false;

bool trigger1=false, trigger2=false, trigger3=false;
int angleChange=0;

// ================= SERVIDOR WEB =================
#include <ESP8266WebServer.h>
ESP8266WebServer server(80);

void paginaPrincipal() {
  String statusQueda = fall ? "🚨 QUEDA DETECTADA" : "✅ Normal";
  String corQueda = fall ? "#ff4d4d" : "#2ecc71";

  String html = "<!DOCTYPE html><html><head>";
  html += "<meta charset='utf-8'>";
  html += "<meta name='viewport' content='width=device-width, initial-scale=1'>";
  html += "<title>VitaBand - Relatório</title>";

  html += "<style>";
  html += "body{margin:0;font-family:Arial;background:linear-gradient(135deg,#0f2027,#203a43,#2c5364);color:#fff;}";
  html += ".container{max-width:360px;margin:40px auto;background:#1e1e2f;border-radius:20px;padding:20px;box-shadow:0 0 20px rgba(0,0,0,0.5);}";
  html += "h1{text-align:center;font-size:22px;margin-bottom:20px;}";
  html += ".card{background:#2a2a40;padding:15px;border-radius:16px;margin-bottom:15px;text-align:center;}";
  html += ".label{font-size:14px;color:#bbb;}";
  html += ".valor{font-size:28px;font-weight:bold;}";
  html += ".queda{margin-top:10px;font-size:20px;font-weight:bold;color:" + corQueda + ";}";
  html += ".rodape{text-align:center;font-size:12px;color:#aaa;margin-top:10px;}";
  html += "</style></head>";

  html += "<body>";
  html += "<div class='container'>";
  html += "<h1>💙 VitaBand</h1>";

  html += "<div class='card'>";
  html += "<div class='label'>Batimentos Cardíacos</div>";
  html += "<div class='valor'>" + String(beatAvg) + " BPM</div>";
  html += "</div>";

  html += "<div class='card'>";
  html += "<div class='label'>Oximetria</div>";
  html += "<div class='valor'>" + String(spo2) + " %</div>";
  html += "</div>";

  html += "<div class='card'>";
  html += "<div class='queda'>" + statusQueda + "</div>";
  html += "</div>";

  html += "<div class='rodape'>Atualize a página para novos dados</div>";
  html += "</div></body></html>";

  server.send(200, "text/html", html);
}

// ================= SETUP =================
void setup() {
  Serial.begin(115200);
  Wire.begin();

  Blynk.begin(BLYNK_AUTH_TOKEN, ssid, pass);
  server.on("/", paginaPrincipal);
  server.begin();
  timer.setTimeout(3000, enviarIP);

  // MAX30102
  particleSensor.begin(Wire, I2C_SPEED_FAST);
  particleSensor.setup();
  particleSensor.setPulseAmplitudeRed(0x1F);
  particleSensor.setPulseAmplitudeIR(0x1F);

  // MPU6050
  Wire.beginTransmission(MPU_addr);
  Wire.write(0x6B);
  Wire.write(0);
  Wire.endTransmission(true);

  timer.setInterval(1000L, enviarDados);
  timer.setInterval(1000L, atualizarOLED);  

  if (!display.begin(SSD1306_SWITCHCAPVCC, SCREEN_ADDRESS)) {
  Serial.println("Erro ao iniciar OLED");
  while (true);
}

display.clearDisplay();
display.setTextColor(SSD1306_WHITE);
display.setTextSize(1);
display.setCursor(0, 20);
display.println("VitaBand");
display.println("Inicializando...");
display.display();
}

// ================= LOOP =================
void loop() {
  Blynk.run();
  timer.run();
  server.handleClient();
  lerMAX();
  lerMPU();
}

void atualizarOLED() {
  display.clearDisplay();
  display.setTextSize(1);

  if (fall) {
    // ===== TELA DE ALERTA =====
    display.setCursor(10, 0);
    display.println("!!! ALERTA !!!");

    display.setCursor(25, 16);
    display.println("QUEDA!");
  } 
  else {
    // ===== TELA NORMAL =====
    display.setCursor(0, 0);
    display.print("BPM:");
    display.print(beatAvg);

    display.setCursor(70, 0);
    display.print("SpO2:");
    display.print(spo2);

    display.setCursor(0, 16);
    display.print("WiFi:");
    display.print(WiFi.status() == WL_CONNECTED ? "OK" : "OFF");

    display.setCursor(70, 16);
    display.print("Q:");
    display.print(fall ? "SIM" : "N");
  }

  display.display();
}

// ================= MAX30102 =================
void lerMAX() {
  if (!sensorCardiacoAtivo) return;

  while (!particleSensor.available()) particleSensor.check();

  long irValue = particleSensor.getIR();
  long redValue = particleSensor.getRed();
  particleSensor.nextSample();

  if (checkForBeat(irValue)) {
    long delta = millis() - lastBeat;
    lastBeat = millis();
    beatsPerMinute = 60 / (delta / 1000.0);

    if (beatsPerMinute < 255 && beatsPerMinute > 20) {
      rates[rateSpot++] = (byte)beatsPerMinute;
      rateSpot %= 4;

      beatAvg = 0;
      for (byte i = 0; i < 4; i++) beatAvg += rates[i];
      beatAvg /= 4;
    }
  }

  static byte index = 0;
  irBuffer[index] = irValue;
  redBuffer[index] = redValue;
  index++;

  if (index >= 100) {
    index = 0;
    maxim_heart_rate_and_oxygen_saturation(
      irBuffer, 100, redBuffer,
      &spo2, &validSPO2,
      &heartRate, &validHeartRate
    );
  }
}

// ================= MPU6050 =================
void lerMPU() {
  Wire.beginTransmission(MPU_addr);
  Wire.write(0x3B);
  Wire.endTransmission(false);
  Wire.requestFrom(MPU_addr,14,true);

  AcX=Wire.read()<<8|Wire.read();
  AcY=Wire.read()<<8|Wire.read();
  AcZ=Wire.read()<<8|Wire.read();
  Wire.read(); Wire.read();
  GyX=Wire.read()<<8|Wire.read();
  GyY=Wire.read()<<8|Wire.read();
  GyZ=Wire.read()<<8|Wire.read();

  ax = (AcX)/16384.00;
  ay = (AcY)/16384.00;
  az = (AcZ)/16384.00;

  float impacto = sqrt(ax*ax + ay*ay + az*az);

  if (impacto > 2.5 && !quedaAtiva) {
    quedaAtiva = true;
    fall = true;

    Blynk.virtualWrite(V2, 1); 
    Blynk.logEvent("queda_detectada", "🚨 Possível queda detectada!");

    Serial.println("QUEDA DETECTADA!");
  }
}

void enviarIP() {
  String ip = WiFi.localIP().toString();
  String link = "http://" + ip;
  Blynk.virtualWrite(V10, link);
  Serial.println("Relatório disponível em: " + link);
}

// ================= BOTÃO DESATIVAR ALERTA =================
BLYNK_WRITE(V4) {
  int botao = param.asInt();

  if (botao == 1) {
    quedaAtiva = false;
    fall = false;
    Blynk.virtualWrite(V2, 0);
    Serial.println("Alerta de queda resetado.");
  }
}

BLYNK_WRITE(V5) {  
  int estado = param.asInt();

  if (estado == 1) {
    sensorCardiacoAtivo = true;
    particleSensor.wakeUp();  
    Serial.println("✅ Sensor cardíaco ATIVADO");
  } 
  else {
    sensorCardiacoAtivo = false;
    particleSensor.shutDown();  
    Serial.println("⛔ Sensor cardíaco DESATIVADO");
  }
}

// ================= ENVIO BLYNK =================
void enviarDados() {
  if (sensorCardiacoAtivo) {
    Blynk.virtualWrite(V0, beatAvg);
    Blynk.virtualWrite(V1, spo2);
  }

  Blynk.virtualWrite(V2, fall ? 1 : 0);
}
