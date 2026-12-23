// Board check for ESP32-S3 boards: reports the REAL flash size (read from the flash chip's
// own ID, not the size printed on the module) and shows it on the on-board RGB LED.
//
//   LED colour (slow pulse = running)      Flash
//   blue                                    4 MB
//   yellow                                  8 MB
//   green                                  16 MB
//   purple                                 32 MB
//   red, fast blink                         anything else / could not read
//
// It also prints a report on the COM/UART port every 5 s (115200 baud):
//   sudo cu -l /dev/cu.wchusbserial... -s 115200
//
// Build and flash with:  ./build.sh --sketch board_check  then  ./upload.sh <port> --sketch board_check
// It is built for 4 MB flash so it starts on any board. Afterwards flash the controller again
// with ./build.sh and ./upload.sh <port>.

#include <esp_flash.h>
#include <esp_chip_info.h>

// The DevKitC-1's RGB LED (WS2812) is on GPIO48 on most boards and GPIO38 on some (v1.1).
// Both are driven; neither pin is used by anything else on the bare board.
const uint8_t LED_PINS[] = {48, 38};

uint32_t realFlash = 0;
uint32_t flashId = 0;

void led(uint8_t r, uint8_t g, uint8_t b) {
  for (uint8_t p : LED_PINS) rgbLedWrite(p, r, g, b);
}

void readFlash() {
  if (esp_flash_get_physical_size(esp_flash_default_chip, &realFlash) != ESP_OK) realFlash = 0;
  if (esp_flash_read_id(esp_flash_default_chip, &flashId) != ESP_OK) flashId = 0;
}

void report() {
  esp_chip_info_t info;
  esp_chip_info(&info);
  uint64_t mac = ESP.getEfuseMac();
  Serial.println();
  Serial.println("==== Board check ====");
  Serial.printf("Chip:            %s rev %d, %d cores, %lu MHz\r\n", ESP.getChipModel(), ESP.getChipRevision(),
                info.cores, (unsigned long)ESP.getCpuFreqMHz());
  Serial.printf("MAC:             %012llX\r\n", mac);
  if (realFlash)
    Serial.printf("Flash (real):    %lu MB  (chip ID 0x%06lX, maker 0x%02lX)\r\n",
                  (unsigned long)(realFlash >> 20), (unsigned long)flashId, (unsigned long)(flashId >> 16));
  else
    Serial.println("Flash (real):    could not read");
  Serial.printf("Flash (build):   %lu MB  (what this program was built for)\r\n",
                (unsigned long)(ESP.getFlashChipSize() >> 20));
  Serial.printf("Embedded PSRAM:  %s\r\n", (info.features & CHIP_FEATURE_EMB_PSRAM) ? "yes (in the chip package)" : "none in the chip package (a module may still add PSRAM)");
  const char* colour = realFlash == (4u << 20) ? "blue" : realFlash == (8u << 20) ? "yellow"
                     : realFlash == (16u << 20) ? "green" : realFlash == (32u << 20) ? "purple" : "red (blinking)";
  Serial.printf("LED:             %s\r\n", colour);
  Serial.println("Build the controller with FlashSize no larger than the real flash.");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  readFlash();
  report();
}

void loop() {
  static uint32_t lastReport = 0;
  uint32_t t = millis();
  if (t - lastReport > 5000) { lastReport = t; report(); }

  uint8_t r = 0, g = 0, b = 0;
  switch (realFlash >> 20) {
    case 4:  b = 255; break;
    case 8:  r = 255; g = 180; break;
    case 16: g = 255; break;
    case 32: r = 200; b = 255; break;
    default:  // unknown: fast red blink
      led((t / 150) % 2 ? 60 : 0, 0, 0);
      delay(20);
      return;
  }
  // slow pulse so you can see it is running; kept dim so the colour is easy to read
  float level = 0.15f + 0.25f * (1 + sinf(t / 600.0f)) / 2;
  led(r * level, g * level, b * level);
  delay(20);
}
