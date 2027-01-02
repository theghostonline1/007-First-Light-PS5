# bond-server: 007 First Light (PS5) online. In-memory game patch plus the whole backend (local.c,
# game content built in from content/); a backend on a computer still works as upstream.
#
#   make                 PS5 payload, bond-server.elf (ps5-payload-sdk v0.43+ with the jansson port)
#   make host            the same server for macOS/Linux, build/bond-server-host
#   make test            the built-in backend end to end, on this computer
#
# A payload only starts on firmwares its SDK knows (scripts/check-firmware.py). 14.xx needs ps5-payload-sdk newer than
# v0.50: its master at dfcd88c5 or the first release after it, with the ports linked in.

# The payload links the SDK's ported jansson, so use the first SDK that has it.
SDK_CANDIDATES := $(PS5_PAYLOAD_SDK) $(HOME)/ps5sdk-projects/ps5-payload-sdk /opt/ps5-payload-sdk
PS5_SDK ?= $(patsubst %/target/user/homebrew/include/jansson.h,%,$(firstword \
             $(foreach s,$(SDK_CANDIDATES),$(wildcard $(s)/target/user/homebrew/include/jansson.h))))
LLVM_CONFIG     ?= $(firstword $(wildcard /opt/homebrew/opt/llvm/bin/llvm-config /usr/local/opt/llvm/bin/llvm-config) llvm-config)
export LLVM_CONFIG

ELF  := bond-server.elf
HOST := build/bond-server-host

SRCS := src/main.c src/config.c src/log.c src/util.c src/http.c src/proxy.c src/local.c src/app.c src/patcher.c src/builds.c src/findbuild.c src/diag.c
# The local backend's game content, built into the payload.
CONTENT ?= content
SRCS += build/content_blob.c
DEPS := $(SRCS) src/hs.h src/diag.h src/builds.h src/x86stub.h

CFLAGS ?= -O2 -g
# Build paths stay out of the binaries (debug info would otherwise carry the builder's home dir).
PREFIX_MAP := -ffile-prefix-map=$(HOME)=~ -ffile-prefix-map=$(abspath $(CURDIR)/..)=.
CFLAGS += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Werror -Isrc -Ibuild $(PREFIX_MAP)

# Host libraries: SQLite from the system, jansson from Homebrew or the distro.
HOST_CFLAGS  ?= $(shell pkg-config --cflags jansson 2>/dev/null || echo -I/opt/homebrew/include)
HOST_LDFLAGS ?= $(shell pkg-config --libs-only-L jansson 2>/dev/null || echo -L/opt/homebrew/lib)

all: $(ELF)

build/content_blob.c: ../tools/embed_content.py $(wildcard $(CONTENT)/*.json)
	@test -f $(CONTENT)/menucontent.json || { echo "no game content in $(CONTENT)"; exit 1; }
	@mkdir -p build
	python3 -I ../tools/embed_content.py $(CONTENT) $@

$(ELF): $(DEPS)
	@test -n "$(PS5_SDK)" || { echo "no ps5-payload-sdk with the jansson port; set PS5_SDK"; exit 1; }
	$(PS5_SDK)/bin/prospero-clang $(CFLAGS) -isystem $(PS5_SDK)/target/user/homebrew/include \
	  -o $@ $(SRCS) -ljansson -lSceUserService -lSceSystemService

host: $(HOST)

$(HOST): $(DEPS)
	$(CC) $(CFLAGS) $(HOST_CFLAGS) -o $@ $(SRCS) $(HOST_LDFLAGS) -ljansson -lpthread

build/builds_test: test/builds_test.c src/builds.c src/findbuild.c src/builds.h src/hs.h src/diag.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(HOST_CFLAGS) -o $@ test/builds_test.c src/builds.c src/findbuild.c $(HOST_LDFLAGS) -ljansson

# BOND_EBOOTS: eboots of your own dumps to check as well, VERSION=PATH separated by spaces.
test: $(HOST) build/builds_test
	python3 -I ../tests/builds_test.py
	python3 -I test/diag_test.py $(HOST)
	python3 -I ../tests/ps5_e2e.py --local

clean:
	rm -rf build $(ELF)

.PHONY: all host test clean
