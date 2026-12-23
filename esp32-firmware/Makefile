# Build and flash the ESP32 firmware with make (wraps build.sh / upload.sh).
#
#   make                  build the controller firmware
#   make upload           build if needed, then flash it        (PORT=... if not found automatically)
#   make monitor          serial monitor with cu at 115200      (quit with ~.)
#   make flash            upload, then monitor
#   make reset            ERASE the whole flash (token, WiFi, drive choice, saved settings, uploaded drive files),
#                         then flash the firmware and monitor: back to a new controller
#   make check            build + flash the board-check program (real flash size on the LED)
#   make setup            install the ESP32 core and libraries (first time)
#   make test             run the PC tests of the Modbus core against every drive file
#   make drives           check every drive definition in drives/
#   make fake             run the fake controller (no hardware needed)
#   make docs             rebuild the .html and .pdf copies of the .md docs
#   make ports            list serial ports
#   make clean            delete build output
#
# PORT is found automatically when exactly one USB serial port is present
# (/dev/cu.SLAB_USBtoUART, /dev/cu.wchusbserial*, /dev/cu.usbserial*); otherwise: make upload PORT=/dev/cu.xxx

HERE   := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
SKETCH ?= vfd_controller
BAUD   ?= 115200
PORTS  := $(wildcard /dev/cu.SLAB_USBtoUART* /dev/cu.wchusbserial* /dev/cu.usbserial* /dev/ttyUSB* /dev/ttyACM*)
PORT   ?= $(if $(filter 1,$(words $(PORTS))),$(PORTS),)

ifeq ($(SKETCH),vfd_controller)
BUILD_DIR := $(HERE)build
else
BUILD_DIR := $(HERE)build-$(SKETCH)
endif
BIN := $(BUILD_DIR)/$(SKETCH).ino.bin
SRC := $(wildcard $(HERE)$(SKETCH)/*.ino $(HERE)$(SKETCH)/*.h $(HERE)../drives/*.json)
# ArduinoJson for the PC tests: the copy arduino-cli / Arduino IDE installed.
AJSON ?= $(firstword $(wildcard $(HOME)/Documents/Arduino/libraries/ArduinoJson/src $(HOME)/Arduino/libraries/ArduinoJson/src))

.PHONY: all build upload monitor flash reset check setup test drives fake docs ports clean need-port

all: build

build: $(BIN)

# Rebuild only when a source file changed.
$(BIN): $(SRC)
	cd "$(HERE)" && ./build.sh --sketch $(SKETCH)

need-port:
	@if [ -z "$(PORT)" ]; then \
	  echo "No single serial port found. Found: $(if $(PORTS),$(PORTS),none)"; \
	  echo "Use: make $(MAKECMDGOALS) PORT=/dev/cu.xxx"; exit 1; fi

upload: build need-port
	cd "$(HERE)" && ./upload.sh "$(PORT)" --sketch $(SKETCH)

monitor: need-port
	@echo "Serial monitor on $(PORT) at $(BAUD) baud. Quit with ~. (tilde, period)"
	sudo cu -l "$(PORT)" -s $(BAUD)

flash: upload monitor

reset: build need-port
	cd "$(HERE)" && ./upload.sh "$(PORT)" --erase
	$(MAKE) -f "$(firstword $(MAKEFILE_LIST))" monitor

check:
	$(MAKE) -f "$(firstword $(MAKEFILE_LIST))" upload SKETCH=board_check
	@echo "LED: blue 4 MB, yellow 8 MB, green 16 MB, purple 32 MB. 'make flash' puts the controller back."

setup:
	cd "$(HERE)" && ./build.sh --setup

test:
	@if [ -z "$(AJSON)" ]; then echo "ArduinoJson not found: run 'make setup' first (or make test AJSON=/path/to/ArduinoJson/src)"; exit 1; fi
	g++ -std=c++17 -I"$(HERE)vfd_controller" -I"$(AJSON)" "$(HERE)test/test_core.cpp" -o /tmp/vfd_test_core && /tmp/vfd_test_core "$(HERE)../drives"

drives:
	python3 "$(HERE)../tools/drive_tool.py" check

fake:
	python3 "$(HERE)../tools/fake_controller.py"

docs:
	python3 "$(HERE)../tools/md2html.py"

ports:
	@ls /dev/cu.* /dev/ttyUSB* /dev/ttyACM* 2>/dev/null || true

clean:
	rm -rf "$(HERE)build" "$(HERE)"build-*
