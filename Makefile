BUILD_DIR_DEBUG   := build/debug
BUILD_DIR_RELEASE := build/release

# The floppy distribution ships a source subset with no tests/ directory, so
# asking meson for tests there configures a build that cannot succeed.
MESON_FLAGS := -Dbuild_tests=$(if $(wildcard tests/meson.build),true,false)

# Detect Haiku and set appropriate paths
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Haiku)
    PREFIX ?= $(HOME)/config/non-packaged
    DATADIR = $(PREFIX)/data
    INCLUDEDIR = $(PREFIX)/develop/headers
    DIST_DATADIR = dist/data
    # Clang's -fPIE on Haiku emits R_X86_64_PC32 relocations against
    # preemptible symbols that ld.lld rejects in a PIE link. Disable b_pie
    # so meson doesn't add -fPIE; meson.build then supplies -fPIC compile
    # args and -pie link args directly for the Haiku build.
    MESON_FLAGS += -Db_pie=false
else
    PREFIX ?= /usr
    DATADIR = $(PREFIX)/share
    INCLUDEDIR = $(PREFIX)/include
    DIST_DATADIR = dist/share
endif

# Use clang by default for better LLVM integration
# Use ccache if available for faster rebuilds
CCACHE := $(shell command -v ccache 2>/dev/null)
ifdef CCACHE
    export CC  := ccache clang
    export CXX := ccache clang++
else
    export CC  := clang
    export CXX := clang++
endif

# Commands to copy. Derived from what is present rather than listed, so a source
# subset that omits a tool builds as-is -- the floppy distribution drops
# cmd/quadlsp and used to sed this list, which also ate the word "quadlsp" out
# of every path below it. quadrepl is excluded because it is built
# conditionally further down.
CMDS := $(filter-out quadrepl,$(notdir $(wildcard cmd/quad*)))

# Every tool that ships a binary, conditionally-built ones included. Three rules
# below needed this list and each spelled it out again.
ALL_CMDS := $(CMDS) quadrepl

# bash-completion loads a completion file lazily, named after the command being
# completed: typing `quaddoc <TAB>` makes it look for a file called `quaddoc`.
# One file serves all eight tools, so every tool bar `quad` -- which is the file
# itself -- needs a link under its own name, or it silently gets no completion
# at all. quaddoc was missing from the hand-written list this replaces, so it
# completed nothing however complete completions/quad.bash was.
#
# fish autoloads the same way and so needs the same links, named <tool>.fish.
# zsh is the exception: completions/_quad names all eight commands on its #compdef
# line, and zsh indexes the file by those names when compinit runs.
COMPLETION_LINKS := $(filter-out quad,$(ALL_CMDS))

# Toolchain libraries with C components (directory names under lib/)
TOOLCHAIN_LIBS_WITH_C := rt qd qc interp

# Standard library modules with C components (directory names under stdlib/)
STDLIB_LIBS_WITH_C := decimal fmt io math mem net os signal sort strings strconv time thread testing tty tls http log unicode

LIBS_WITH_C := $(TOOLCHAIN_LIBS_WITH_C) $(STDLIB_LIBS_WITH_C)

# Libraries with headers to install
TOOLCHAIN_LIBS_WITH_HEADERS := $(TOOLCHAIN_LIBS_WITH_C)
STDLIB_LIBS_WITH_HEADERS := $(STDLIB_LIBS_WITH_C)
LIBS_WITH_HEADERS := $(LIBS_WITH_C)

# Standard library modules (auto-discovered from stdlib/*/qd/*/)
STDLIB_MODULES := $(shell find stdlib/*/qd -maxdepth 1 -mindepth 1 -type d -exec basename {} \; 2>/dev/null | sort -u)

.PHONY: all debug release docker-x64 docker-arm64 docker-all tests tests-failed tests-clear valgrind asan fuzz examples format fmtcheck docscheck wrapaudit docsaudit playgroundaudit install uninstall clean docs playground

all: debug

# A regular static library from the one meson built. Meson builds thin archives, which only
# reference the objects in the build tree, except where ar has none, as on macOS.
# Usage: $(call pack_archive,DIR,SOURCE,DEST), with SOURCE in DIR
define pack_archive
(cd $(1) && rm -f "$(CURDIR)/$(3)" && \
	if [ "$$(head -c 7 $(2))" = '!<thin>' ]; then ar rcs "$(CURDIR)/$(3)" $$(ar -t $(2)); else cp $(2) "$(CURDIR)/$(3)"; fi)
endef

# Common build function - called by debug and release targets
# Usage: $(call do_build,BUILD_DIR,BUILD_TYPE,MSG)
define do_build
	meson setup $(1) --buildtype=$(2) $(MESON_FLAGS)
	meson compile -C $(1)
	@mkdir -p dist/bin dist/lib/quadrate dist/include/quadrate
	@# `install`, not `cp -f`: it replaces the file rather than writing over it, so a quadc
	@# still running from the old one (a test or docscheck run) keeps it intact. Writing a
	@# library in place under a quadc that has it loaded crashed it at exit.
	@install -m 755 $(1)/lib/rt/libqdrt.so dist/lib/
	@install -m 755 $(1)/lib/qd/libqd.so dist/lib/
	@# What links libqdrt.so or libqd.so finds it in dist/lib by the runpath meson gives it
	@for cmd in $(CMDS); do \
		install -m 755 $(1)/cmd/$$cmd/$$cmd dist/bin/; \
	done
	@if [ -f $(1)/cmd/quadrepl/quadrepl ]; then \
		install -m 755 $(1)/cmd/quadrepl/quadrepl dist/bin/; \
	else echo "Note: quadrepl not built (readline not found)"; fi
	@echo "Creating static libraries..."
	@$(call pack_archive,$(1)/lib/rt,librt_static.a,dist/lib/quadrate/librt.a) && echo "  librt.a"
	@$(call pack_archive,$(1)/lib/qd,libqd_static.a,dist/lib/quadrate/libqd.a) && echo "  libqd.a"
	@# libqc.a carries unresolved u8t symbols, so the parser is only linkable
	@# with u8t alongside it. Consumers link -lqc -lu8t. Repacked rather than
	@# copied: meson builds u8t as a thin archive that only references objects
	@# back in the build tree.
	@if [ -f $(1)/subprojects/u8t/libu8t.a ]; then \
		$(call pack_archive,$(1)/subprojects/u8t,libu8t.a,dist/lib/quadrate/libu8t.a) && echo "  libu8t.a"; \
	fi
	@for dir in $(filter-out rt qd,$(TOOLCHAIN_LIBS_WITH_C)); do \
		$(call pack_archive,$(1)/lib/$$dir,lib$$dir.a,dist/lib/quadrate/lib$$dir.a) && echo "  lib$$dir.a"; \
	done
	@for dir in $(STDLIB_LIBS_WITH_C); do \
		$(call pack_archive,$(1)/stdlib/$$dir,lib$$dir.a,dist/lib/quadrate/lib$$dir.a) && echo "  lib$$dir.a"; \
	done
	@for dir in thread http; do \
		if [ -f stdlib/$$dir/lib$$dir.deps ]; then cp stdlib/$$dir/lib$$dir.deps dist/lib/quadrate/; fi; \
	done
	@# meson writes this one: it names the directory OpenSSL is in when the linker would not look there
	@if [ -f $(1)/stdlib/tls/libtls.deps ]; then cp $(1)/stdlib/tls/libtls.deps dist/lib/quadrate/; fi
	@if [ "$$(uname -s)" = "Haiku" ]; then echo "-lnetwork" > dist/lib/quadrate/libnet.deps; fi
	@for dir in $(TOOLCHAIN_LIBS_WITH_HEADERS); do \
		cp -rf lib/$$dir/include/quadrate/$$dir dist/include/quadrate/; \
	done
	@for dir in $(STDLIB_LIBS_WITH_HEADERS); do \
		cp -rf stdlib/$$dir/include/quadrate/$$dir dist/include/quadrate/; \
	done
	@mkdir -p $(DIST_DATADIR)/quadrate
	@for mod in $(STDLIB_MODULES); do cp -r stdlib/*/qd/$$mod $(DIST_DATADIR)/quadrate/ 2>/dev/null || true; done
	@if [ -f completions/quad.bash ]; then \
		mkdir -p $(DIST_DATADIR)/bash-completion/completions; \
		cp -f completions/quad.bash $(DIST_DATADIR)/bash-completion/completions/quad; \
		for cmd in $(COMPLETION_LINKS); do \
			ln -sf quad $(DIST_DATADIR)/bash-completion/completions/$$cmd; \
		done; \
	fi
	@if [ -f completions/_quad ]; then \
		mkdir -p $(DIST_DATADIR)/zsh/site-functions; \
		cp -f completions/_quad $(DIST_DATADIR)/zsh/site-functions/_quad; \
	fi
	@if [ -f completions/quad.fish ]; then \
		mkdir -p $(DIST_DATADIR)/fish/vendor_completions.d; \
		cp -f completions/quad.fish $(DIST_DATADIR)/fish/vendor_completions.d/quad.fish; \
		for cmd in $(COMPLETION_LINKS); do \
			ln -sf quad.fish $(DIST_DATADIR)/fish/vendor_completions.d/$$cmd.fish; \
		done; \
	fi
	@echo "$(3)"
endef

debug:
	$(call do_build,$(BUILD_DIR_DEBUG),debug,Debug build complete - static libraries ready)

release:
	$(call do_build,$(BUILD_DIR_RELEASE),release,Release build complete - static libraries ready)
	@echo "Stripping binaries..."
	@for cmd in $(ALL_CMDS); do \
		if [ -f dist/bin/$$cmd ]; then strip dist/bin/$$cmd && echo "  $$cmd"; fi; \
	done
	@strip dist/lib/*.so 2>/dev/null || true
	@echo "Release binaries stripped"

# Docker-based builds (for ARM64 and reproducible builds)
# Requires: docker with buildx and QEMU for cross-platform builds
#
# Setup QEMU (once): docker run --rm --privileged multiarch/qemu-user-static --reset -p yes
#
docker-x64:
	@echo "Building x86_64 binaries in Docker..."
	docker build --platform linux/amd64 -f docker/Dockerfile.build -t quadrate-build-x64 .
	@mkdir -p dist/bin
	docker run --rm --platform linux/amd64 -v $(PWD)/dist/bin:/out quadrate-build-x64
	@echo "x86_64 build complete: dist/bin/"

docker-arm64:
	@echo "Building ARM64 binaries in Docker (this may take a while with QEMU)..."
	docker build --platform linux/arm64 -f docker/Dockerfile.build -t quadrate-build-arm64 .
	@mkdir -p dist/bin-arm64
	docker run --rm --platform linux/arm64 -v $(PWD)/dist/bin-arm64:/out quadrate-build-arm64
	@echo "ARM64 build complete: dist/bin-arm64/"

docker-all: docker-x64 docker-arm64
	@echo "All Docker builds complete"
	@ls -lh dist/bin/ dist/bin-arm64/

tests: debug
	@$(MAKE) examples --no-print-directory
	@bash tests/run_all.sh $(if $(TEST),--test $(TEST),) $(if $(SUITE),--suite $(SUITE),)

tests-failed: debug
	@$(MAKE) examples --no-print-directory
	@bash tests/run_all.sh --failed

tests-clear:
	@bash tests/run_all.sh --clear

valgrind: debug
	@$(MAKE) examples --no-print-directory
	@bash tests/run_all.sh --valgrind $(if $(TEST),--test $(TEST),) $(if $(SUITE),--suite $(SUITE),)

helgrind: debug
	@bash tests/run_all.sh --helgrind --suite stdlib $(if $(TEST),--test $(TEST),)

# ASAN (AddressSanitizer) build for memory error detection
# Note: Uses static linking for sanitizer runtime to avoid shared library issues
asan:
	meson setup build/asan --buildtype=debug -Db_sanitize=address -Db_lundef=false $(MESON_FLAGS) --reconfigure || meson setup build/asan --buildtype=debug -Db_sanitize=address -Db_lundef=false $(MESON_FLAGS)
	meson compile -C build/asan
	@echo "ASAN build complete. Run tests with: meson test -C build/asan --print-errorlogs"

# Fuzzing with libFuzzer (requires clang)
# Usage: make fuzz [TIME=60] [LEN=5000] [TARGET=fuzz_parser]
# TARGET is one of fuzz_parser, fuzz_formatter, fuzz_lsp_text; see tests/fuzz/README.md.
TIME ?= 60
LEN ?= 5000
TARGET ?= fuzz_parser
fuzz:
	@if ! which clang++ > /dev/null 2>&1; then echo "Error: clang++ required for fuzzing"; exit 1; fi
	@CC=clang CXX=clang++ meson setup build/fuzz --buildtype=debug -Dbuild_fuzz=true $(MESON_FLAGS) --reconfigure >/dev/null 2>&1 || CC=clang CXX=clang++ meson setup build/fuzz --buildtype=debug -Dbuild_fuzz=true $(MESON_FLAGS) >/dev/null 2>&1
	@meson compile -C build/fuzz tests/fuzz/$(TARGET) >/dev/null 2>&1
	@echo "Running $(TARGET) for $(TIME) seconds..."
	@./build/fuzz/tests/fuzz/$(TARGET) $(if $(filter fuzz_lsp_text,$(TARGET)),,tests/fuzz/corpus/) -max_len=$(LEN) -max_total_time=$(TIME) >/dev/null 2>&1 && echo "Done. No crashes found." || echo "Fuzzer crashed - check for crash-* files"

# Every example with a meson.build, found rather than listed: the list left out what was
# added after it. examples/kernel has none, on purpose: it is a freestanding x86_64 image,
# linked by its own Makefile with a GNU-style ld that writes x86_64 ELF, which macOS and
# other architectures do not have, and it runs in QEMU only.
EXAMPLES := $(foreach dir,$(patsubst examples/%/meson.build,%,$(wildcard examples/*/meson.build)),examples/$(dir)/$(dir))

examples: debug
	@mkdir -p dist/examples
	meson setup $(BUILD_DIR_DEBUG) --buildtype=debug --reconfigure -Dbuild_examples=true $(MESON_FLAGS)
	meson compile -C $(BUILD_DIR_DEBUG) examples/embed/embed_copy tests/embed/multi-module-test tests/embed/multi-module-test_copy tests/embed/native-functions-test tests/embed/native-functions-test_copy tests/embed/incremental-test tests/embed/incremental-test_copy tests/embed/typed-native-test tests/embed/typed-native-test_copy tests/embed/embed-comprehensive-test tests/embed/embed-comprehensive-test_copy tests/embed/cross-tier-test tests/embed/cross-tier-test_copy $(EXAMPLES)
	@echo "Copying shared libraries for embed examples..."
	@install -m 755 $(BUILD_DIR_DEBUG)/lib/qd/libqd.so dist/lib/
	@install -m 755 $(BUILD_DIR_DEBUG)/lib/rt/libqdrt.so dist/lib/

format: debug
	find cmd lib stdlib examples -type f \( -name '*.cc' -o -name '*.h' \) -exec clang-format -i {} +
	$(BUILD_DIR_DEBUG)/cmd/quadfmt/quadfmt -w lib stdlib examples

fmtcheck: release
	$(BUILD_DIR_RELEASE)/cmd/quadfmt/quadfmt -c lib stdlib examples

# Compile and run the examples embedded in the docs, and compare the results their `// 42`
# comments state with what they do. See tools/check_docs.py for how a result is written and the
# markers that opt a block out.
docscheck: debug
	LD_LIBRARY_PATH=$(CURDIR)/dist/lib python3 tools/check_docs.py --run

# Look up the pinned Meson wraps in public vulnerability databases. Needs network access.
wrapaudit:
	python3 tools/check_wrap_vulns.py

# Look up the Python packages pinned for the docs build, and for this audit itself, in public
# vulnerability databases. Needs network access. pip-audit need not be installed: the version
# pinned in docs/audit-requirements.lock goes into a virtual environment under build/.
DOCSAUDIT_VENV := build/docsaudit-venv
DOCSAUDIT_LOCKS := docs/requirements.lock docs/audit-requirements.lock

docsaudit: $(DOCSAUDIT_VENV)/.installed
	@# One run per lock: pip-audit rejects a package pinned in two files it is given together
	@status=0; for lock in $(DOCSAUDIT_LOCKS); do \
		echo "Auditing $$lock"; \
		$(DOCSAUDIT_VENV)/bin/pip-audit --disable-pip --require-hashes -r $$lock || status=1; \
	done; exit $$status

$(DOCSAUDIT_VENV)/.installed: docs/audit-requirements.lock
	python3 -m venv --clear $(DOCSAUDIT_VENV)
	$(DOCSAUDIT_VENV)/bin/pip install --quiet --disable-pip-version-check --require-hashes -r docs/audit-requirements.lock
	@touch $@

# Look up the playground's Go code, standard library included, in the Go vulnerability database.
# Needs network access and govulncheck (go install golang.org/x/vuln/cmd/govulncheck@latest).
# Also looks where `go install` puts it, which is often not on PATH.
playgroundaudit:
	@if ! command -v go >/dev/null 2>&1; then echo "Error: Go required for playgroundaudit"; exit 1; fi
	@gobin="$$(go env GOBIN)"; PATH="$$PATH:$${gobin:-$$(go env GOPATH)/bin}"; \
	if ! command -v govulncheck >/dev/null 2>&1; then echo "Error: govulncheck required: go install golang.org/x/vuln/cmd/govulncheck@latest"; exit 1; fi; \
	cd tools/playground && govulncheck ./...

# Build playground (web-based REPL) - requires Go and Docker
playground: release
	@if ! command -v go >/dev/null 2>&1; then echo "Error: Go required for playground"; exit 1; fi
	@if ! command -v docker >/dev/null 2>&1; then echo "Error: Docker required for playground"; exit 1; fi
	@echo "Building playground sandbox image..."
	@tools/playground/build-sandbox.sh
	@echo "Building playground server..."
	@cd tools/playground && go build -o ../../dist/bin/playground .
	@echo "Playground built: dist/bin/playground"

install:
	@if [ ! -f dist/bin/quadc ]; then echo "Error: Run 'make release' first"; exit 1; fi
	install -d $(DESTDIR)$(PREFIX)/bin
	install -d $(DESTDIR)$(PREFIX)/lib
	install -d $(DESTDIR)$(INCLUDEDIR)
	@for cmd in $(CMDS); do install -m 755 dist/bin/$$cmd $(DESTDIR)$(PREFIX)/bin/; done
	@if [ -f dist/bin/quadrepl ]; then install -m 755 dist/bin/quadrepl $(DESTDIR)$(PREFIX)/bin/; fi
	install -d $(DESTDIR)$(PREFIX)/lib/quadrate
	@for dir in $(LIBS_WITH_C); do \
		install -m 644 dist/lib/quadrate/lib$$dir.a $(DESTDIR)$(PREFIX)/lib/quadrate/; \
	done
	@if [ -f dist/lib/quadrate/libu8t.a ]; then install -m 644 dist/lib/quadrate/libu8t.a $(DESTDIR)$(PREFIX)/lib/quadrate/; fi
	@for deps in dist/lib/quadrate/*.deps; do if [ -f "$$deps" ]; then install -m 644 "$$deps" $(DESTDIR)$(PREFIX)/lib/quadrate/; fi; done
	install -m 755 dist/lib/libqdrt.so $(DESTDIR)$(PREFIX)/lib/
	install -m 755 dist/lib/libqd.so $(DESTDIR)$(PREFIX)/lib/
	install -d $(DESTDIR)$(INCLUDEDIR)/quadrate
	@for dir in $(LIBS_WITH_HEADERS); do \
		cp -r dist/include/quadrate/$$dir $(DESTDIR)$(INCLUDEDIR)/quadrate/; \
	done
	@find $(DESTDIR)$(INCLUDEDIR) -type f -exec chmod 644 {} +
	@find $(DESTDIR)$(INCLUDEDIR) -type d -exec chmod 755 {} +
	@echo "Installing Quadrate standard library modules to $(DESTDIR)$(DATADIR)/quadrate/"
	install -d $(DESTDIR)$(DATADIR)/quadrate
	@for mod in $(STDLIB_MODULES); do cp -r stdlib/*/qd/$$mod $(DESTDIR)$(DATADIR)/quadrate/ 2>/dev/null || true; done
	@find $(DESTDIR)$(DATADIR)/quadrate -type f -exec chmod 644 {} +
	@find $(DESTDIR)$(DATADIR)/quadrate -type d -exec chmod 755 {} +
	@echo "Installing API documentation to $(DESTDIR)$(DATADIR)/quadrate/docs/api/"
	install -d $(DESTDIR)$(DATADIR)/quadrate/docs/api
	@for json in docs/api/*.json; do install -m 644 "$$json" $(DESTDIR)$(DATADIR)/quadrate/docs/api/; done
	@echo "Installing bash completions to $(DESTDIR)$(DATADIR)/bash-completion/completions/"
	install -d $(DESTDIR)$(DATADIR)/bash-completion/completions
	install -m 644 completions/quad.bash $(DESTDIR)$(DATADIR)/bash-completion/completions/quad
	@for cmd in $(COMPLETION_LINKS); do ln -sf quad $(DESTDIR)$(DATADIR)/bash-completion/completions/$$cmd; done
	@echo "Installing zsh completions to $(DESTDIR)$(DATADIR)/zsh/site-functions/"
	install -d $(DESTDIR)$(DATADIR)/zsh/site-functions
	install -m 644 completions/_quad $(DESTDIR)$(DATADIR)/zsh/site-functions/_quad
	@echo "Installing fish completions to $(DESTDIR)$(DATADIR)/fish/vendor_completions.d/"
	install -d $(DESTDIR)$(DATADIR)/fish/vendor_completions.d
	install -m 644 completions/quad.fish $(DESTDIR)$(DATADIR)/fish/vendor_completions.d/quad.fish
	@for cmd in $(COMPLETION_LINKS); do ln -sf quad.fish $(DESTDIR)$(DATADIR)/fish/vendor_completions.d/$$cmd.fish; done

# Used by tests/run_cli_surface_test.sh to check that every tool gets a
# completion link, without the test restating the list.
.PHONY: print-completion-links
print-completion-links:
	@echo $(COMPLETION_LINKS)

uninstall:
	@for cmd in $(ALL_CMDS); do rm -f $(DESTDIR)$(PREFIX)/bin/$$cmd; done
	@# Tools no longer built: clear what an older install left behind.
	@for cmd in quadmcp quaduses; do \
		rm -f $(DESTDIR)$(PREFIX)/bin/$$cmd $(DESTDIR)$(DATADIR)/bash-completion/completions/$$cmd \
			$(DESTDIR)$(DATADIR)/fish/vendor_completions.d/$$cmd.fish; \
	done
	rm -rf $(DESTDIR)$(PREFIX)/lib/quadrate
	rm -f $(DESTDIR)$(PREFIX)/lib/libqdrt.so
	rm -f $(DESTDIR)$(PREFIX)/lib/libqd.so
	rm -rf $(DESTDIR)$(INCLUDEDIR)/quadrate
	@echo "Removing Quadrate standard library modules from $(DESTDIR)$(DATADIR)/quadrate/"
	rm -rf $(DESTDIR)$(DATADIR)/quadrate
	@echo "Removing bash completions from $(DESTDIR)$(DATADIR)/bash-completion/completions/"
	@for cmd in quad $(COMPLETION_LINKS); do rm -f $(DESTDIR)$(DATADIR)/bash-completion/completions/$$cmd; done
	@rm -f $(DESTDIR)$(DATADIR)/zsh/site-functions/_quad
	@for cmd in quad $(COMPLETION_LINKS); do rm -f $(DESTDIR)$(DATADIR)/fish/vendor_completions.d/$$cmd.fish; done

docs:
	@echo "=========================================="
	@echo "  Building documentation"
	@echo "=========================================="
	@cd docs && properdocs build --strict
	@echo ""
	@echo "Documentation built successfully!"
	@echo "To serve locally: cd docs && properdocs serve"

dist: release
	@VERSION=$$(git describe --tags --abbrev=0 2>/dev/null || echo 0.0.0-unknown) && \
	ARCH=$$(uname -m) && \
	OS=$$(uname -s | tr '[:upper:]' '[:lower:]') && \
	TARNAME="quadrate-$$VERSION-$$OS-$$ARCH" && \
	rm -rf "$$TARNAME" && \
	mkdir -p "$$TARNAME/bin" "$$TARNAME/lib" "$$TARNAME/share" && \
	cp -r dist/bin/* "$$TARNAME/bin/" && \
	cp -r dist/lib/* "$$TARNAME/lib/" && \
	cp -r dist/share/* "$$TARNAME/share/" 2>/dev/null || true && \
	cp -r dist/include "$$TARNAME/" 2>/dev/null || true && \
	cp completions/quad.bash completions/_quad completions/quad.fish "$$TARNAME/" && \
	cp LICENSE LICENSE-EXCEPTION LICENSE-STDLIB THIRD-PARTY-NOTICES README.md "$$TARNAME/" && \
	sha256sum "$$TARNAME"/bin/* > "$$TARNAME/SHA256SUMS" && \
	tar czf "$$TARNAME.tar.gz" "$$TARNAME" && \
	rm -rf "$$TARNAME" && \
	echo "Created $$TARNAME.tar.gz" && \
	sha256sum "$$TARNAME.tar.gz"

BUMP ?=
tag:
	@if [ -z "$(BUMP)" ]; then \
		echo "Usage: make tag BUMP=major|minor|patch"; \
		echo "Current version: $$(git describe --tags --abbrev=0 2>/dev/null || echo 0.0.0)"; \
		exit 1; \
	fi
	@VERSION=$$(git describe --tags --abbrev=0 2>/dev/null || echo 0.0.0) && \
	BASE=$$(echo "$$VERSION" | sed 's/-.*//' ) && \
	SUFFIX=$$(echo "$$VERSION" | sed -n 's/[0-9]*\.[0-9]*\.[0-9]*//p') && \
	MAJOR=$$(echo "$$BASE" | cut -d. -f1) && \
	MINOR=$$(echo "$$BASE" | cut -d. -f2) && \
	PATCH=$$(echo "$$BASE" | cut -d. -f3) && \
	case "$(BUMP)" in \
		major) MAJOR=$$((MAJOR + 1)); MINOR=0; PATCH=0; SUFFIX="" ;; \
		minor) MINOR=$$((MINOR + 1)); PATCH=0; SUFFIX="" ;; \
		patch) PATCH=$$((PATCH + 1)); SUFFIX="" ;; \
		*) echo "Error: BUMP must be major, minor, or patch"; exit 1 ;; \
	esac && \
	NEW="$$MAJOR.$$MINOR.$$PATCH$$SUFFIX" && \
	git tag -a "$$NEW" -m "Release $$NEW" && \
	echo "$$VERSION -> $$NEW" && \
	echo "Push with: git push origin $$NEW"

clean:
	rm -rf build
	rm -rf dist
