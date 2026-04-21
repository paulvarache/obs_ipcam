#pragma once

#include <stddef.h>
#include <stdio.h>

#define BUFFER_SIZE 6096
#define JPEG_BUFFER_SIZE 1024 * 512

enum custom_decoder_state {
  STATE_AWAITING_RESPONSE,
  STATE_AWAITING_BOUNDARY,
  STATE_AWAITING_HEADERS,
  STATE_AWAITING_DATA,
};

struct custom_decoder {
  enum custom_decoder_state state;

  char *boundary;

  char network_buffer[BUFFER_SIZE];
  char *cursor;
  ssize_t recvd;

  unsigned char buffer[JPEG_BUFFER_SIZE];
  size_t buffer_len;
};

extern const struct decoder custom_decoder;

