# bond-server: 007 First Light (PS5) online bridge (in-memory patch + proxy to Octopussy).
#
#   make                 PS5 payload, bond-server.elf (ps5-payload-sdk v0.43+ with the jansson port)
#   make host            the same server for macOS/Linux, build/bond-server-host

# The payload links the SDK's ported jansson, so use the first SDK that has it.
SDK_CANDIDATES := $(PS5_PAYLOAD_SDK) $(HOME)/ps5sdk/opt/ps5-payload-sdk
PS5_SDK ?= $(patsubst %/target/user/homebrew/include/jansson.h,%,$(firstword \
             $(foreach s,$(SDK_CANDIDATES),$(wildcard $(s)/target/user/homebrew/include/jansson.h))))
LLVM_CONFIG     ?= $(firstword $(wildcard /opt/homebrew/opt/llvm/bin/llvm-config /usr/local/opt/llvm/bin/llvm-config) llvm-config)
export LLVM_CONFIG

ELF  := bond-server.elf
HOST := build/bond-server-host

SRCS := src/main.c src/config.c src/log.c src/util.c src/http.c src/proxy.c src/app.c src/patcher.c
DEPS := $(SRCS) src/hs.h src/x86stub.h

CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Werror -Isrc -Ibuild

# Host libraries: SQLite from the system, jansson from Homebrew or the distro.
HOST_CFLAGS  ?= $(shell pkg-config --cflags jansson 2>/dev/null || echo -I/opt/homebrew/include)
HOST_LDFLAGS ?= $(shell pkg-config --libs-only-L jansson 2>/dev/null || echo -L/opt/homebrew/lib)

all: $(ELF)

$(ELF): $(DEPS)
	@test -n "$(PS5_SDK)" || { echo "no ps5-payload-sdk with the jansson port; set PS5_SDK"; exit 1; }
	$(PS5_SDK)/bin/prospero-clang $(CFLAGS) -isystem $(PS5_SDK)/target/user/homebrew/include \
	  -o $@ $(SRCS) -ljansson -lSceUserService

host: $(HOST)

$(HOST): $(DEPS)
	$(CC) $(CFLAGS) $(HOST_CFLAGS) -o $@ $(SRCS) $(HOST_LDFLAGS) -ljansson -lpthread

clean:
	rm -rf build $(ELF)

.PHONY: all host clean
