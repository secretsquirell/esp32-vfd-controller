# Convenience: run the firmware targets from the top of the repo (make, make upload, make flash ...).
# See esp32-firmware/Makefile for the list.
.PHONY: all drives docs test fake
all:
	$(MAKE) -C esp32-firmware

# "drives" and "docs" are also folder names here, so they are listed as phony.
drives docs test fake:
	$(MAKE) -C esp32-firmware $@

%:
	$(MAKE) -C esp32-firmware $@
