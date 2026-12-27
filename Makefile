PYTHON ?= python3
PORT_VERSION ?= v0.3.3-p4
TARGET ?= z50ii-c103
FIRMWARE ?= $(Z50II_STOCK_EG_103)
BUILD ?= build
CARD_DIR ?= card_file
PLUGINS_DIR ?=
PLUGINS ?=
SOUNDS_DIR ?=
FONT ?=
ZIP_OUT ?= $(BUILD)/z502-fenestra-$(TARGET)-$(PORT_VERSION).zip

CARD_ARGS := --version "$(PORT_VERSION)" --target "$(TARGET)" --build-dir "$(BUILD)" --card-dir "$(CARD_DIR)"
ifneq ($(strip $(FIRMWARE)),)
CARD_ARGS += --firmware "$(FIRMWARE)"
endif
ifneq ($(strip $(PLUGINS_DIR)),)
CARD_ARGS += --plugins-dir "$(PLUGINS_DIR)" --plugins $(PLUGINS)
endif
ifneq ($(strip $(SOUNDS_DIR)),)
CARD_ARGS += --sounds-dir "$(SOUNDS_DIR)"
endif
ifneq ($(strip $(FONT)),)
CARD_ARGS += --font "$(FONT)"
endif

.PHONY: all boot port card release-zip sdk check doctor sync-specs test clean
all: card

doctor:
	$(PYTHON) -B scripts/doctor.py

sync-specs:
	$(PYTHON) -B host/z50ii_service_specs.py --sync

boot:
	$(PYTHON) -B tools/make_card_file.py --boot-only --version "$(PORT_VERSION)" --build-dir "$(BUILD)"

port:
	$(PYTHON) -B tools/make_card_file.py --port-only $(CARD_ARGS)

card:
	$(PYTHON) -B tools/make_card_file.py $(CARD_ARGS)

release-zip:
	$(PYTHON) -B tools/make_card_file.py $(CARD_ARGS) --zip "$(ZIP_OUT)"

sdk:
	$(PYTHON) -B fenestra.py export-sdk --output "$(BUILD)/sdk" --overwrite

check:
	$(PYTHON) -B tools/check_public_export.py

test:
	$(PYTHON) -B tools/make_card_file.py --run-tests --build-dir "$(BUILD)" $(if $(strip $(FIRMWARE)),--firmware "$(FIRMWARE)")

clean:
	rm -rf "$(BUILD)" "$(CARD_DIR)"
