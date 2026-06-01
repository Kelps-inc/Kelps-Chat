CC ?= gcc
PYTHON ?= python3
CFLAGS ?= -std=c11 -Wall -Wextra -pedantic -O2
CPPFLAGS ?= -Isrc/common
BUILD_DIR := build

COMMON_SRC := src/common/net.c src/common/thread.c src/common/protocol.c
SERVER_SRC := src/server/main.c src/server/server.c
CLIENT_SRC := src/client/main.c

UNAME_S := $(shell uname -s)
ifeq ($(OS),Windows_NT)
	LIBS := -lws2_32
	EXE := .exe
else
	LIBS := -pthread
	EXE :=
endif

.PHONY: all clean server client macos-app python-app

all: server client

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

server: $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(SERVER_SRC) $(COMMON_SRC) $(LIBS) -o $(BUILD_DIR)/server$(EXE)

client: $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(CLIENT_SRC) $(COMMON_SRC) $(LIBS) -o $(BUILD_DIR)/client$(EXE)

macos-app:
	./scripts/build_macos_app.sh

python-app:
	$(PYTHON) scripts/build_python_app.py

clean:
	rm -rf $(BUILD_DIR)
