PS5_HOST ?= 192.168.1.22
PS5_PORT ?= 9021
CC ?= cc
BUILD := build

.PHONY: all ps5 ps5-4xx send clean test host-test dashboard

all: ps5

src/dashboard_embed.h: www/index.html tools/embed.py
	python3 tools/embed.py www/index.html src/dashboard_embed.h

dashboard: src/dashboard_embed.h

ps5:
ifndef PS5_PAYLOAD_SDK
	$(error PS5_PAYLOAD_SDK is undefined. Please export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk)
endif
	$(MAKE) -f ps5.mk FW_TAG=1360

ps5-4xx:
ifndef PS5_PAYLOAD_SDK
	$(error PS5_PAYLOAD_SDK is undefined. Please export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk)
endif
	$(MAKE) -f ps5.mk FW_TAG=4xx

send: ps5
	@echo "[*] Envoi du payload vers PS5 $(PS5_HOST):$(PS5_PORT)..."
	python3 -c "import socket,glob; f=open(sorted(glob.glob('dist/PS5-Save-Sync-*-b*.elf'))[0],'rb').read(); s=socket.create_connection(('$(PS5_HOST)', $(PS5_PORT)), timeout=5); s.sendall(f); s.close(); print('[+] Payload envoye!')"

CORE_SRCS := src/util.c src/crypto.c src/sfo.c src/config.c src/repo.c src/state.c src/source.c src/titles_db.c src/http.c src/net_sock.c src/ftp.c src/sftp.c src/remote.c src/sync.c
HOST_CFLAGS := -std=c11 -O2 -Wall -Wextra -D_GNU_SOURCE -Isrc

host-test: test
test: src/dashboard_embed.h
	@mkdir -p $(BUILD)
	$(CC) $(HOST_CFLAGS) tests/test_core.c src/util.c src/crypto.c src/sfo.c src/config.c src/repo.c src/state.c src/source.c src/titles_db.c -o $(BUILD)/test_core -lpthread
	./$(BUILD)/test_core
	$(CC) $(HOST_CFLAGS) tests/test_sync.c $(CORE_SRCS) -o $(BUILD)/test_sync -lpthread
	./$(BUILD)/test_sync
	$(CC) $(HOST_CFLAGS) tests/test_remote.c $(CORE_SRCS) -o $(BUILD)/test_remote -lpthread
	./$(BUILD)/test_remote
	$(CC) $(HOST_CFLAGS) tests/test_ftp.c $(CORE_SRCS) -o $(BUILD)/test_ftp -lpthread
	./$(BUILD)/test_ftp
	$(CC) $(HOST_CFLAGS) tests/test_app.c $(CORE_SRCS) src/app.c src/web.c -o $(BUILD)/test_app -lpthread
	./$(BUILD)/test_app

clean:
	rm -rf $(BUILD) dist
	rm -f src/dashboard_embed.h
