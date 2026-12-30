include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

VERSION   := 1.0.0
BUILD_NUM := 1
FW_TAG    ?= 1360
FW_NAME    = $(if $(filter 4xx,$(FW_TAG)),4xx-,$(if $(filter 1360,$(FW_TAG)),, $(FW_TAG)-))
ELF       := dist/PS5-Save-Sync-$(FW_NAME)$(VERSION)-b$(BUILD_NUM).elf
BUILD     := build/ps5-$(FW_TAG)

CFLAGS    := -std=c11 -Wall -Wextra -O2 -Isrc $(if $(filter 4xx,$(FW_TAG)),-DPS5_FW4XX,)
LDLIBS    += -lSceHttp2 -lSceSsl -lSceNet -lSceSystemService -lkernel_sys -lpthread

SRCS := src/util.c src/crypto.c src/sfo.c src/config.c src/repo.c src/state.c \
        src/source.c src/titles_db.c src/http.c src/net_sock.c src/ftp.c src/sftp.c \
        src/remote.c src/sync.c src/app.c src/web.c src/main.c
OBJS := $(patsubst src/%.c,$(BUILD)/%.o,$(SRCS))
HEADERS := $(wildcard src/*.h)

$(ELF): src/dashboard_embed.h $(OBJS)
	@mkdir -p dist
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)
	@cp $@ dist/PS5-Save-Sync-$(FW_NAME)$(VERSION).elf
	@cp $@ dist/PS5-Save-Sync-$(if $(filter 4xx,$(FW_TAG)),4xx,standard).elf
	@echo "[+] Built successfully: $@"

src/dashboard_embed.h: www/index.html tools/embed.py
	python3 tools/embed.py www/index.html src/dashboard_embed.h

$(BUILD)/%.o: src/%.c $(HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -rf $(BUILD)
