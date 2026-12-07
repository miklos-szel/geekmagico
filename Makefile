.PHONY: help build check openapi ota ota-local release clean

PIO ?= pio
BUILD_DIR := build
PIO_DIR := .pio/build/esp12e
OTA_ARGS ?=
VERSION ?=
MSG ?=
SKIP_CHECK ?= 0

help: ## Show available targets
	@awk 'BEGIN {FS = ":.*## "} /^[a-zA-Z0-9_-]+:.*## / {printf "  %-14s %s\n", $$1, $$2}' $(MAKEFILE_LIST)

build: ## Build firmware.bin and littlefs.bin into build/
	$(PIO) run
	$(PIO) run --target buildfs
	mkdir -p $(BUILD_DIR)
	cp $(PIO_DIR)/firmware.bin $(BUILD_DIR)/firmware.bin
	cp $(PIO_DIR)/littlefs.bin $(BUILD_DIR)/littlefs.bin
	cp $(PIO_DIR)/firmware.elf $(BUILD_DIR)/firmware.elf
	cd $(BUILD_DIR) && (md5 -r firmware.bin littlefs.bin 2>/dev/null || md5sum firmware.bin littlefs.bin) > md5sum.txt
	cd $(BUILD_DIR) && (shasum -a 256 firmware.bin littlefs.bin 2>/dev/null || sha256sum firmware.bin littlefs.bin) > sha256sum.txt

check: ## Run clang-tidy static analysis
	$(PIO) check --fail-on-defect high

openapi: ## Regenerate swagger.yml from @openapi comments
	./scripts/openapi.sh

ota: ## Build images, update OTA manifest on orphan 'ota' branch, and push to origin
	./scripts/publish-ota.sh --push $(OTA_ARGS)

ota-local: ## Build images and update local 'ota' branch & manifest without pushing
	./scripts/publish-ota.sh $(OTA_ARGS)

release: ## Commit, merge into main, tag vX.Y.Z-geekmagico, build, push & publish OTA (VERSION=X.Y.Z)
	SKIP_CHECK=$(SKIP_CHECK) ./scripts/release.sh "$(VERSION)" "$(MSG)"

clean: ## Clean PlatformIO build artifacts
	$(PIO) run --target clean
