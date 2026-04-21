#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/epoll.h>
#include <obs/obs-module.h>
#include "../src/pls_uri.h"

#define LIBC_CHECK(X, N, R)                                                    \
  if ((X) < 0) {                                                               \
    print_log(LOG_ERROR, "%s: %s", (N), strerror(errno));                      \
    return (R);                                                                \
  }

#define LIBC_CHECK_GOTO(X, N, R)                                               \
  if ((X) < 0) {                                                               \
    print_log(LOG_ERROR, "%s: %s", (N), strerror(errno));                      \
    goto R;                                                                    \
  }

#define KILOBYTES(X) ((X) * 1024)
#define MEGABYTES(X) KILOBYTES((X) * 1024)

#define URL_SETTING "Url"
#define BOUNDARY_KEY "boundary="

struct state;
struct decoder;

struct decoder {
  void *(*create)(struct state *state);
  bool (*write_packet)(void *data, struct state *state, const char *buffer,
                       size_t size);
};

enum client_state {
  STATE_CONNECTING,
  STATE_CONNECTED,
  STATE_REQUEST_SENT,
};

struct frame {
  unsigned char *data;
  int32_t width;
  int32_t height;
  int32_t channels;
};

struct state {
  int epoll_fd;
  struct epoll_event events[8];

  int event_fd;

  int socket_fd;
  struct addrinfo *addrinfo;
  struct addrinfo *current_addrinfo;

  pthread_t thread_id;
  enum client_state state;
  bool active;

  struct pls_uri uri;

  const struct decoder *decoder;
  void *decoder_data;

  char *arena;
  size_t arena_pos;

  obs_source_t *source;

  gs_texture_t *texture;
  struct frame *current_frame;
  struct frame *pending_frame;
};

void print_log(int log_level, const char *fmt, ...);
void *arena_alloc(char *arena, size_t *pos, size_t sz);
bool update_frame(struct state *state);

