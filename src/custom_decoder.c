#include "custom_decoder.h"
#include "core.h"
#include "../src/pls_http.h"
#include "../src/stb_image.h"

void *custom_decoder_create(struct state *state) {
  struct custom_decoder *decoder = arena_alloc(state->arena, &state->arena_pos,
                                               sizeof(struct custom_decoder));

  decoder->buffer_len = 0;
  decoder->cursor = decoder->network_buffer;
  decoder->recvd = 0;
  decoder->state = STATE_AWAITING_RESPONSE;

  return decoder;
}

bool custom_decoder_write_packet(void *data, struct state *state,
                                 const char *buffer, size_t size) {
  struct custom_decoder *dec = data;
  size_t leftover = dec->recvd - (dec->cursor - dec->network_buffer);
  printf("Tidy up leftovers\n");
  printf("%zu %zu\n", leftover, size);
  memmove(dec->network_buffer, dec->cursor, leftover);
  dec->cursor = dec->network_buffer;
  dec->recvd = size;
  printf("Copy packet\n");
  printf("  offset %td\n", dec->cursor - dec->network_buffer);
  memcpy(dec->cursor + leftover, buffer, size);
  printf("Packet copied\n");
  if (dec->recvd == 0) {
    printf("End of Server\n");
    return false;
  }
  dec->recvd += leftover;
  printf("SET NULLTERM offset %td\n", dec->cursor - dec->network_buffer);
  *(dec->cursor + leftover + size) = '\0';
  printf("NULLTERM\n");

state_loop:
  if (dec->state == STATE_AWAITING_RESPONSE) {
    print_log(LOG_INFO, "Reading response headers...");
    const char *key;
    uint32_t key_len;
    const char *value;
    uint32_t value_len;
    const char *header_state = NULL;

    // Skip the response line
    dec->cursor = strstr(dec->cursor, "\r\n") + 2;

    while (pls_http_headers_next(
               dec->cursor, (dec->recvd - (dec->cursor - dec->network_buffer)),
               &key, &key_len, &value, &value_len,
               &header_state) == PLS_HTTP_HEADERS_MORE) {
      print_log(LOG_INFO, "[Header] %.*s: %.*s", key_len, key, value_len,
                value);
      if (strncmp(key, PLS_HTTP_HEADER_CONTENT_TYPE, key_len) == 0) {
        const char *boundary_key = strstr(value, BOUNDARY_KEY);
        const char *boundary_value = boundary_key + strlen(BOUNDARY_KEY);
        uint32_t boundary_len = value + value_len - boundary_value;
        dec->boundary = malloc(boundary_len + 5);
        sprintf(dec->boundary, "--%.*s\r\n", boundary_len, boundary_value);
        dec->cursor = (char *)value + value_len;
        dec->state = STATE_AWAITING_BOUNDARY;
        goto state_loop;
      }
    }
  } else if (dec->state == STATE_AWAITING_BOUNDARY) {
    print_log(LOG_INFO, "Looking for boundary");
    char *found = strstr(dec->cursor, dec->boundary);
    if (found != NULL) {
      dec->state = STATE_AWAITING_HEADERS;
      dec->cursor = found + strlen(dec->boundary);
      goto state_loop;
    }
  } else if (dec->state == STATE_AWAITING_HEADERS) {
    print_log(LOG_INFO, "Reading frame headers...");
    const char *key;
    uint32_t key_len;
    const char *value;
    uint32_t value_len;
    const char *header_state = NULL;
    enum pls_http_result ret;

    while ((ret = pls_http_headers_next(
                dec->cursor, (dec->recvd - (dec->cursor - dec->network_buffer)),
                &key, &key_len, &value, &value_len, &header_state)) ==
           PLS_HTTP_HEADERS_MORE) {
      print_log(LOG_INFO, "[Header] %.*s: %.*s", key_len, key, value_len,
                value);
    }
    if (ret == PLS_HTTP_HEADERS_END) {
      dec->cursor = (char *)header_state;
      dec->state = STATE_AWAITING_DATA;
      dec->buffer_len = 0;
      goto state_loop;
    }
  } else if (dec->state == STATE_AWAITING_DATA) {
    printf("DATA\n");
    if (dec->cursor >= dec->network_buffer + dec->recvd)
      return true;
    size_t buf_len = dec->recvd - (dec->cursor - dec->network_buffer);
    char *found =
        memmem(dec->cursor, buf_len, dec->boundary, strlen(dec->boundary));
    if (found != NULL) {
      memcpy(dec->buffer + dec->buffer_len, dec->cursor, found - dec->cursor);
      free(state->pending_frame->data);
      state->pending_frame->data = stbi_load_from_memory(
          dec->buffer, dec->buffer_len + found - dec->cursor, &state->pending_frame->width,
          &state->pending_frame->height, &state->pending_frame->channels, 4);

      update_frame(state);
      dec->cursor = found + strlen(dec->boundary);
      dec->state = STATE_AWAITING_HEADERS;
      goto state_loop;
    }
    printf("DOING\n");
    // Not enough data left in the buffer to stitch 2 packets and get a
    // coherent potential boundary. Ask for more
    if (buf_len < strlen(dec->boundary)) {
      return true;
    }
    buf_len -= strlen(dec->boundary);
    if (dec->buffer_len + buf_len > JPEG_BUFFER_SIZE) {
      print_log(LOG_ERROR, "Buffer not big enough. Needed %d. limit is %d",
                dec->buffer_len + buf_len, JPEG_BUFFER_SIZE);
      return false;
    }
    memcpy(dec->buffer + dec->buffer_len, dec->cursor, buf_len);
    dec->buffer_len += buf_len;
    dec->cursor += buf_len;
    printf("DONE\n");
  } else {
    print_log(LOG_ERROR, "Unknown state %d", dec->state);
    return false;
  }
  return true;
}

const struct decoder custom_decoder = {
    .create = custom_decoder_create,
    .write_packet = custom_decoder_write_packet,
};
