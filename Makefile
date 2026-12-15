# MicroFlo — build, test, and release automation.
#
#   make                    show this help
#   make build              configure + build the native tree (CMake)
#   make test               build + run the native test suites (ctest)
#   make test-release       smoketest scripts/release.sh against a fixture repo
#   make clean              remove build artifacts
#   make release V=x.y.z    cut a version (tests + bumps + commit)
#   make publish            publish to the PlatformIO registry
#   make publish-dry        validate packaging without uploading
#
# `make release` (scripts/release.sh, POSIX sh — no JS tooling) bumps
# library.json / CMakeLists.txt / src/microflo/version.hpp in lockstep,
# stamps the changelog, writes RELEASE_NOTES.md, and commits. Tagging,
# pushing, the GitHub release, and `pio pkg publish` stay manual — the
# script prints them as follow-ups.

J ?= $(shell nproc 2>/dev/null || echo 2)

.PHONY: help build test test-release clean release publish publish-dry
.DEFAULT_GOAL := help

help: ## Show this help
	@echo "MicroFlo — flow-based programming for microcontrollers"
	@echo
	@echo "Targets:"
	@echo "  build           cmake configure + build (build/)"
	@echo "  test            build + ctest --output-on-failure"
	@echo "  test-release    smoketest scripts/release.sh against a fixture repo"
	@echo "  clean           remove build/"
	@echo
	@echo "  release         cut a version: make release V=2.0.0-alpha.1 (tests + bumps + commit)"
	@echo "  publish         pio pkg publish (PlatformIO registry)"
	@echo "  publish-dry     pio pkg publish --dry-run"

build: ## Configure + build the native tree
	cmake -B build -S . && cmake --build build -j$(J)

test: build ## Build + run the native test suites
	ctest --test-dir build --output-on-failure

test-release: ## Smoketest scripts/release.sh against a fixture repo
	sh scripts/release.test.sh

clean: ## Remove build artifacts
	rm -rf build

release: ## Cut a version: run tests, bump manifests, stamp changelog, commit
	@if [ -z "$(V)" ]; then \
		echo "Usage: make release V=2.0.0-alpha.1  (or: sh scripts/release.sh <version>)"; \
		exit 1; \
	fi
	sh scripts/release.sh $(V)

publish: ## Publish to the PlatformIO registry (pio pkg publish)
	pio pkg publish

publish-dry: ## Validate PlatformIO packaging without uploading
	pio pkg publish --dry-run
