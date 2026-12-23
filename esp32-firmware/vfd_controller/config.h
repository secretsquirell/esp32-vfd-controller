// ---- Settings built into the firmware -----------------------------------------
// Nothing here is secret or personal: the API token and hotspot password are chosen on first
// connection (app or web page) and kept in the controller's flash. To build your own values in
// instead, copy secrets.h.example to secrets.h (git ignores it) and edit that.
#pragma once
#if __has_include("secrets.h")
#include "secrets.h"
#endif

// WiFi. By default the controller IS the hotspot: the Android tablet joins
// network AP_SSID and talks to the controller at AP_IP (192.168.50.1).
// The mode can be changed at any time from the app (gear menu > WiFi) or the web page's
// Setup tab; that choice is saved in flash and overrides the three lines below, which are
// only the starting values for a freshly erased board. In client mode the controller falls
// back to its hotspot if it can't join within 20 s; mode "both" runs the hotspot and the network
// together. Holding BOOT for 5 s returns to the hotspot.
#ifndef WIFI_JOIN_EXISTING
#define WIFI_JOIN_EXISTING false
#endif
#ifndef WIFI_SSID
#define WIFI_SSID        "your-ssid"      // starting network for client mode
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD    "your-wifi-password"
#endif

#define AP_SSID          "VFD-Control"
// Starting hotspot password (WPA2, 8-63 characters). Everyone's firmware has this one, so the
// first-run setup asks for a new one; holding BOOT for 15 s brings this back.
#ifndef AP_PASSWORD
#define AP_PASSWORD      "vfd-setup"
#endif
#define AP_IP            "192.168.50.1" // hotspot address (changeable from the app); avoid your home network's range
#define AP_CHANNEL       6
#define AP_MAX_CLIENTS   3                   // tablet + one spare
#define HOSTNAME         "vfd"

// The app and web page send this token with every request. Empty = chosen on first connection
// (the app and web page ask for it) and kept in flash; holding BOOT for 15 s clears it.
#ifndef API_TOKEN
#define API_TOKEN        ""
#endif
#define HTTP_PORT        8080

// The VFD. Every drive file in drives/ is built into the firmware (`make` / build.sh generate
// drive_def.h); the drive is chosen in the app or web page, which can also upload a new drive
// file, and that choice is kept in flash. DRIVE is the starting choice on a freshly erased board.
//   gk3000_standard = ATO GK3000, SN 9000 series manual: motor in P8, comms in PC (the mill's drive)
//   gk3000_sp       = ATO GK3000-2S0022G, older single-phase manual: groups P0..P9, PA, PF
//   gk3000_ct       = ATO GK3000-CT, groups P0..PE, A0..AC, U0
// Another drive: see docs/ADDING_A_DRIVE.md (a drive file can be written from the manual).
#ifndef DRIVE
#define DRIVE            "gk3000_standard"
#endif
#define DRIVE_ADDRESS    0          // starting Modbus address; 0 = the drive file's (gk3000_standard: PC.02 = 1)
#define FREQ_LIMIT_HZ    60.0f      // highest setpoint the app/API may request (both directions)
// Speed shown in the app and web page: motor rpm = Hz x MOTOR_RPM / MOTOR_HZ (the motor's nameplate).
// Both can be changed from the app (Run screen: tap the rpm), which saves them on the controller.
#ifndef MOTOR_RPM
#define MOTOR_RPM        1710.0f    // nameplate rpm at MOTOR_HZ
#endif
#ifndef MOTOR_HZ
#define MOTOR_HZ         60.0f
#endif

// Safety timing
#define HEARTBEAT_TIMEOUT_MS  2000  // default: stop the drive if the app goes quiet this long (1-10 s, changeable in the app)
#define POLL_INTERVAL_MS      500
#define ALLOW_FACTORY_RESET   false

// Hardware. Pick the board you built with:
//   BOARD_DEVKITC  = ESP32-S3-DevKitC-1 or compatible 44-pin board (e.g. Hosyond N16R8)
//                    on a DIN-rail terminal carrier
//                    + Waveshare TTL TO RS485 (B) isolated converter (current BOM)
//   BOARD_WAVESHARE = Waveshare ESP32-S3-RS485-CAN all-in-one (earlier BOM)
#define BOARD_DEVKITC    1
#define BOARD_WAVESHARE  2
#define BOARD            BOARD_DEVKITC

#if BOARD == BOARD_DEVKITC
  // UART1 to the Waveshare (B) converter. The converter switches direction by
  // itself, so there is no driver-enable pin.
  #define RS485_TX_PIN   17   // -> converter RXD (Waveshare names terminals from its side; swap 17/18 here if the drive never answers)
  #define RS485_RX_PIN   18   // <- converter TXD
  #define RS485_DE_PIN   -1
  // SSD1306 OLED on the carrier's screw terminals
  #define OLED_SDA_PIN   8
  #define OLED_SCL_PIN   9
#else
  // Waveshare ESP32-S3-RS485-CAN (fixed by the board)
  #define RS485_TX_PIN   17
  #define RS485_RX_PIN   18
  #define RS485_DE_PIN   21   // transceiver driver enable, driven by the UART in RS485 mode
  // OLED on the board's SH1.0 header: GND, 3V3, GPIO2, GPIO1
  #define OLED_SDA_PIN   1
  #define OLED_SCL_PIN   2
#endif

// SSD1306 OLED (128x64, I2C)
#define OLED_ENABLED     true
#define OLED_I2C_ADDR    0x3C       // most modules; some are 0x3D
#define OLED_SHOW_PASSWORD true     // show the hotspot password on screen (handy for setup)
#define OLED_REFRESH_MS  500
