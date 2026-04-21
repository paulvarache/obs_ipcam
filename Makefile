CC = gcc

SRC_DIR = src
BIN_DIR = bin

MKDIR_P = mkdir -p
RM_RF = rm -rf
LN_S = ln -s

DECODER = AVCODEC

ifeq ($(DECODER), AVCODEC)
	DECODER_SRC = $(SRC_DIR)/avcodec_decoder.c
else ifeq ($(DECODER), CUSTOM)
	DECODER_SRC = $(SRC_DIR)/custom_decoder.c
endif

.PHONY:
	all
	plugin
	install
	clean

all: plugin

install: ~/.config/obs-studio/plugins/ipcam/bin/64bit/libipcam.so

~/.config/obs-studio/plugins/ipcam/bin/64bit/libipcam.so: $(BIN_DIR)/obs_ipcam.so
	$(MKDIR_P) $(@D)
	cp $(realpath $<) $@

plugin: $(BIN_DIR)/obs_ipcam.so

$(BIN_DIR)/obs_ipcam.so: $(SRC_DIR)/main.c $(DECODER_SRC)
	$(MKDIR_P) $(@D)
	$(CC) -o $@ -DDECODER_$(DECODER) -Iinclude -shared -fPIC $^

clean:
	$(RM_RF) $(BIN_DIR)

