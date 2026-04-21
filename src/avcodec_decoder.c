#include "avcodec_decoder.h"
#include "core.h"
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>

void *avcodec_create(struct state *state) {
  struct avcodec_decoder *decoder = arena_alloc(state->arena, &state->arena_pos,
                                                sizeof(struct avcodec_decoder));

  decoder->codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);

  if (decoder->codec == NULL) {
    return NULL;
  }

  decoder->parser = av_parser_init(decoder->codec->id);
  if (decoder->parser == NULL) {
    return NULL;
  }

  decoder->ctx = avcodec_alloc_context3(decoder->codec);
  if (decoder->ctx == NULL) {
    return NULL;
  }

  decoder->ctx->pix_fmt = AV_PIX_FMT_RGBA;

  if (avcodec_open2(decoder->ctx, decoder->codec, NULL) < 0) {
    return NULL;
  }

  decoder->frame = av_frame_alloc();
  decoder->pkt = av_packet_alloc();

  decoder->scale_ctx = NULL;
  decoder->out_frame = NULL;

  return decoder;
}

static void create_scale_context(struct avcodec_decoder *dec) {
  dec->scale_ctx =
      sws_getContext(dec->frame->width, dec->frame->height, dec->frame->format,
                     dec->frame->width, dec->frame->height, AV_PIX_FMT_RGBA,
                     SWS_BICUBIC, NULL, NULL, NULL);
}

static void create_out_frame(struct avcodec_decoder *dec) {
  dec->out_frame = av_frame_alloc();
  dec->out_frame->width = dec->frame->width;
  dec->out_frame->height = dec->frame->height;
  dec->out_frame->format = AV_PIX_FMT_RGBA;

  av_frame_get_buffer(dec->out_frame, 32);
}

static void update_scale_context(struct avcodec_decoder *dec) {
  bool has_changed = dec->scale_ctx != NULL && (dec->scale_ctx->dst_w != dec->frame->width ||
                     dec->scale_ctx->dst_h != dec->frame->height);
  if (dec->scale_ctx == NULL) {
    create_scale_context(dec);
  } else if (has_changed) {
    sws_freeContext(dec->scale_ctx);
    create_scale_context(dec);
  }
  if (dec->out_frame == NULL) {
    create_out_frame(dec);
  } else if (has_changed) {
    av_frame_free(&dec->out_frame);
    create_out_frame(dec);
  }
}

bool avcodec_decode(struct avcodec_decoder *dec, struct state *state) {
  int32_t ret = avcodec_send_packet(dec->ctx, dec->pkt);
  if (ret < 0) {
    return false;
  }

  while (ret >= 0) {
    ret = avcodec_receive_frame(dec->ctx, dec->frame);
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
      return true;
    } else if (ret < 0) {
      return false;
    }

    free(state->pending_frame->data);

    update_scale_context(dec);

    size_t size = av_image_get_buffer_size(AV_PIX_FMT_RGBA, dec->frame->width, dec->frame->height, 32);
    state->pending_frame->data = malloc(size);

    sws_scale(dec->scale_ctx, (const uint8_t *const *)dec->frame->data,
              dec->frame->linesize, 0, dec->frame->height, dec->out_frame->data,
              dec->out_frame->linesize);

    state->pending_frame->width = dec->frame->width;
    state->pending_frame->height = dec->frame->height;

    memcpy(state->pending_frame->data, dec->out_frame->data[0], size);

    update_frame(state);
  }

  return true;
}

bool avcodec_write_packet(void *user_data, struct state *state,
                          const char *buffer, size_t buffer_len) {

  struct avcodec_decoder *dec = user_data;
  memcpy(dec->inbuf, buffer, buffer_len);

  int32_t ret;
  void *data = dec->inbuf;

  while (buffer_len > 0) {
    ret = av_parser_parse2(dec->parser, dec->ctx, &dec->pkt->data,
                           &dec->pkt->size, data, buffer_len, AV_NOPTS_VALUE,
                           AV_NOPTS_VALUE, 0);
    if (ret < 0) {
      printf("ERROR WHILE PARSING\n");
      return false;
    }
    data += ret;
    buffer_len -= ret;
    if (dec->pkt->size) {
      avcodec_decode(dec, state);
    }
  }

  return true;
}

const struct decoder ipcam_decoder_avcodec = {
    .create = avcodec_create,
    .write_packet = avcodec_write_packet,
};

