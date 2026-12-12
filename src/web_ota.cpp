#include "web_ota.h"
#include <M5Unified.h>
#include <Preferences.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>

namespace webota {

static constexpr const char* AP_SSID = "ComfoFan-OTA";

static const char* HTML_INDEX = R"rawliteral(<!DOCTYPE html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>ComfoFan-S C6L OTA</title>
<style>
body{font-family:-apple-system,sans-serif;max-width:420px;margin:32px auto;padding:0 16px;background:#111;color:#eee}
h2{margin:0 0 12px} .card{background:#1d1d1f;padding:16px;border-radius:12px;margin-bottom:16px}
input,button{width:100%;box-sizing:border-box;padding:10px;margin:6px 0;border-radius:8px;border:1px solid #333;background:#2c2c2e;color:#fff;font-size:15px}
button{background:#0a84ff;border:none;font-weight:600;cursor:pointer}
button.sec{background:#3a3a3c}
#msg{margin-top:10px;font-size:14px;color:#30d158}
</style></head><body>
<h2>ComfoFan-S C6L — Web OTA</h2>
<div class="card">
  <h3>1. Firmware Update (.bin)</h3>
  <input type="file" id="fw" accept=".bin">
  <button onclick="upload()">Upload & Flash</button>
  <div id="msg"></div>
</div>
<div class="card">
  <h3>2. Home Wi-Fi (optional)</h3>
  <form method="POST" action="/wifi">
    <input name="ssid" placeholder="Wi-Fi SSID">
    <input name="pass" type="password" placeholder="Wi-Fi Password">
    <button class="sec" type="submit">Save Wi-Fi to NVS</button>
  </form>
</div>
<div class="card">
  <form method="POST" action="/exit">
    <button class="sec" type="submit">Exit OTA & Reboot to Zigbee</button>
  </form>
</div>
<script>
function upload(){
  var f=document.getElementById('fw').files[0];
  if(!f){alert('Choose firmware.bin first');return;}
  var msg=document.getElementById('msg');
  var xhr=new XMLHttpRequest();
  xhr.open('POST','/update',true);
  xhr.upload.onprogress=function(e){if(e.lengthComputable)msg.textContent='Uploading: '+Math.round(e.loaded*100/e.total)+'%';};
  xhr.onload=function(){msg.textContent=xhr.status===200?'Success! Rebooting to Zigbee...':'Error: '+xhr.responseText;};
  xhr.onerror=function(){msg.textContent='Upload failed';};
  var fd=new FormData();fd.append('firmware',f,f.name);xhr.send(fd);
}
</script></body></html>)rawliteral";

static void drawOtaScreen(const char* l1, const char* l2, const char* l3, const char* l4 = "") {
    auto& d = M5.Display;
    d.wakeup();
    d.startWrite();
    d.fillScreen(BLACK);
    d.setTextWrap(false);
    d.setTextSize(1);
    d.setTextColor(WHITE, BLACK);
    d.setCursor(0, 2);  d.print(l1);
    d.setCursor(0, 14); d.print(l2);
    d.setCursor(0, 26); d.print(l3);
    d.setCursor(0, 38); d.print(l4);
    d.endWrite();
}

void WebOtaServer::saveWifiCredentials(const String& ssid, const String& pass) {
    Preferences p;
    p.begin("webota", false);
    p.putString("ssid", ssid);
    p.putString("pass", pass);
    p.end();
    Serial.printf("[WebOTA] Saved Wi-Fi SSID: %s\n", ssid.c_str());
}

void WebOtaServer::clearWifiCredentials() {
    Preferences p;
    p.begin("webota", false);
    p.clear();
    p.end();
    Serial.println("[WebOTA] Cleared saved Wi-Fi credentials.");
}

void WebOtaServer::requestAndReboot() {
    Preferences p;
    p.begin("webota", false);
    p.putBool("pending", true);
    p.end();
    drawOtaScreen("WEB OTA", "Rebooting", "to Wi-Fi..", "");
    Serial.println("[WebOTA] Flag set in NVS -> rebooting cleanly into Wi-Fi OTA mode...");
    delay(300);
    ESP.restart();
}

bool WebOtaServer::consumeBootFlag() {
    Preferences p;
    p.begin("webota", false);
    bool pending = p.getBool("pending", false);
    if (pending) {
        p.putBool("pending", false);  // Always clear immediately so next boot is guaranteed Zigbee
    }
    p.end();
    return pending;
}

void WebOtaServer::runBlocking() {
    Serial.println("\n[WebOTA] Starting clean Wi-Fi OTA mode (Zigbee not started)...");
    drawOtaScreen("WEB OTA", "Starting", "Wi-Fi...", "");

    Preferences p;
    p.begin("webota", true);
    String ssid = p.getString("ssid", "");
    String pass = p.getString("pass", "");
    p.end();

    bool staConnected = false;
    String ipStr;

    if (!ssid.isEmpty()) {
        Serial.printf("[WebOTA] Connecting to Wi-Fi '%s'...\n", ssid.c_str());
        drawOtaScreen("WEB OTA", "Wi-Fi:", ssid.substring(0, 10).c_str(), "Connect..");
        WiFi.mode(WIFI_STA);
        WiFi.begin(ssid.c_str(), pass.c_str());
        uint32_t t0 = millis();
        while (WiFi.status() != WL_CONNECTED && (millis() - t0 < 10000)) {
            delay(200);
        }
        if (WiFi.status() == WL_CONNECTED) {
            staConnected = true;
            ipStr = WiFi.localIP().toString();
            Serial.printf("[WebOTA] Connected! Open http://%s/\n", ipStr.c_str());
        } else {
            Serial.println("[WebOTA] STA failed, falling back to SoftAP...");
            WiFi.disconnect(true);
        }
    }

    if (!staConnected) {
        WiFi.mode(WIFI_AP);
        WiFi.softAP(AP_SSID);  // Open temporary AP (avoids ESP32-C6 SoftAP WPA2 EAPOL glitches after Zigbee.stop)
        ipStr = WiFi.softAPIP().toString();
        Serial.printf("[WebOTA] Open SoftAP '%s' ready at http://%s/\n",
                      AP_SSID, ipStr.c_str());
    }

    WebServer server(80);
    bool shouldReboot = false;
    bool uploadOk = false;
    uint32_t lastActivity = millis();

    server.on("/", HTTP_GET, [&]() {
        lastActivity = millis();
        server.send(200, "text/html", HTML_INDEX);
    });

    server.on("/wifi", HTTP_POST, [&]() {
        lastActivity = millis();
        String s = server.arg("ssid");
        String pw = server.arg("pass");
        s.trim();
        if (!s.isEmpty()) {
            saveWifiCredentials(s, pw);
            server.send(200, "text/plain", "Saved Wi-Fi! Next Web OTA will connect to " + s);
        } else {
            clearWifiCredentials();
            server.send(200, "text/plain", "Cleared saved Wi-Fi (will use SoftAP).");
        }
    });

    server.on("/exit", HTTP_POST, [&]() {
        server.send(200, "text/plain", "Rebooting to Zigbee...");
        shouldReboot = true;
    });

    server.on(
        "/update",
        HTTP_POST,
        [&]() {
            if (uploadOk) {
                server.send(200, "text/plain", "OK");
                drawOtaScreen("WEB OTA", "SUCCESS!", "Rebooting", "");
                shouldReboot = true;
            } else {
                server.send(500, "text/plain", "Update failed");
                drawOtaScreen("WEB OTA", "FAILED!", ipStr.c_str(), "");
            }
        },
        [&]() {
            HTTPUpload& up = server.upload();
            lastActivity = millis();
            if (up.status == UPLOAD_FILE_START) {
                uploadOk = false;
                Serial.printf("[WebOTA] Receiving %s...\n", up.filename.c_str());
                drawOtaScreen("WEB OTA", "Flashing", "firmware", "...");
                if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
                    Update.printError(Serial);
                }
            } else if (up.status == UPLOAD_FILE_WRITE) {
                if (Update.write(up.buf, up.currentSize) != up.currentSize) {
                    Update.printError(Serial);
                }
            } else if (up.status == UPLOAD_FILE_END) {
                if (Update.end(true)) {
                    Serial.printf("[WebOTA] Flashed %u bytes OK!\n", up.totalSize);
                    uploadOk = true;
                } else {
                    Update.printError(Serial);
                }
            }
        }
    );

    server.begin();
    if (staConnected) {
        drawOtaScreen("WEB OTA", ipStr.c_str(), "Ready", "Btn=Exit");
    } else {
        drawOtaScreen("WEB OTA", "AP:Comfo", "192.168.", "4.1");
    }

    while (!shouldReboot && (millis() - lastActivity < TIMEOUT_MS)) {
        server.handleClient();
        M5.update();
        if (M5.BtnA.wasSingleClicked()) {
            Serial.println("[WebOTA] Cancelled by button.");
            break;
        }
        delay(5);
    }

    Serial.println("[WebOTA] Rebooting back to Zigbee...");
    delay(400);
    ESP.restart();
}

}  // namespace webota
