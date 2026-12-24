# Convenience: run the firmware targets from the top of the repo (make, make upload, make flash ...).
# See esp32-firmware/Makefile for the list.
.PHONY: all drives docs test fake version notes major app-version app-notes app-major
all:
	$(MAKE) -C esp32-firmware

# "drives" and "docs" are also folder names here, so they are listed as phony.
drives docs test fake:
	$(MAKE) -C esp32-firmware $@

# Version numbers (see tools/release.py): the next release's number, its notes so far, or set up
# a major release (writes VERSION; commit and push it).
version:
	@python3 tools/release.py version
notes:
	@python3 tools/release.py notes
major:
	@python3 tools/release.py major
# The same for the tablet app (android-app/VERSION, tags app-vX.Y).
app-version:
	@python3 tools/release.py --app version
app-notes:
	@python3 tools/release.py --app notes
app-major:
	@python3 tools/release.py --app major

%:
	$(MAKE) -C esp32-firmware $@
