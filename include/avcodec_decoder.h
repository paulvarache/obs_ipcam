#pragma once

#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>

#define BUFFER_SIZE 4096

struct avcodec_decoder {
  const AVCodec *codec;
  AVCodecParserContext *parser;
  AVCodecContext *ctx;
  AVFrame *frame;
  AVFrame *out_frame;
  AVPacket *pkt;
  SwsContext *scale_ctx;
  uint8_t inbuf[BUFFER_SIZE + AV_INPUT_BUFFER_PADDING_SIZE];
};

extern const struct decoder ipcam_decoder_avcodec;

