#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
#include <netdb.h>
#include <netinet/in.h>
#include <obs/obs-module.h>
#include <pthread.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include "core.h"

#ifdef DECODER_AVCODEC
#include "avcodec_decoder.h"
#elif defined DECODER_CUSTOM
#include "custom_decoder.h"
#endif

#define STB_IMAGE_IMPLEMENTATION
#include "./stb_image.h"

#define PLS_HTTP_IMPLEMENTATION
#include "./pls_http.h"

#define PLS_URI_IMPLEMENTATION
#include "./pls_uri.h"

static bool setup_connection(struct state *state);
static bool try_connect(struct state *state);
void create_texture(struct state *state, void *data, uint32_t width,
                    uint32_t height);

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

bool update_frame(struct state *state) {
  struct frame *c = state->current_frame;
  state->current_frame = state->pending_frame;
  state->pending_frame = c;

  return true;
}

void update_texture(struct state *state) {
  if (state->texture == NULL) {
    create_texture(state, state->current_frame->data,
                   state->current_frame->width, state->current_frame->height);
  } else if (gs_texture_get_width(state->texture) !=
                 state->current_frame->width ||
             gs_texture_get_height(state->texture) !=
                 state->current_frame->height) {
    gs_texture_destroy(state->texture);
    create_texture(state, state->current_frame->data,
                   state->current_frame->width, state->current_frame->height);
  } else {
    gs_texture_set_image(state->texture, state->current_frame->data,
                         state->current_frame->width * 4, false);
  }
}

static const char *get_name(void *data) { return "IP Cam"; }

static uint32_t get_width(void *data) {
  struct state *state = data;
  return state->current_frame->width;
}

static uint32_t get_height(void *data) {
  struct state *state = data;
  return state->current_frame->height;
}

void print_log(int log_level, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  blogva(log_level, fmt, ap);
  va_end(ap);
}

static bool try_connect(struct state *state) {
  print_log(LOG_INFO, "Trying to connect...");
  for (; state->current_addrinfo != NULL;
       state->current_addrinfo = state->current_addrinfo->ai_next) {
    int32_t res = connect(state->socket_fd, state->current_addrinfo->ai_addr,
                          state->current_addrinfo->ai_addrlen);
    if (res < 0) {
      if (errno == EINPROGRESS) {
        struct epoll_event event;
        event.events = EPOLLOUT | EPOLLERR | EPOLLHUP;
        event.data.fd = state->socket_fd;
        LIBC_CHECK(
            epoll_ctl(state->epoll_fd, EPOLL_CTL_ADD, state->socket_fd, &event),
            "epoll_ctl", false);
        return true;
      }
      perror("connect");
      continue;
    }
    return setup_connection(state);
  }
  print_log(LOG_INFO, "Could not connect to {}");
  return false;
}

static bool send_request(struct state *state) {
  char request[1024];

  sprintf(request,
          "GET %s HTTP/1.1\r\n"
          "Host: %s:%s\r\n"
          "\r\n",
          state->uri.path, state->uri.authority.host,
          state->uri.authority.port);

  LIBC_CHECK(write(state->socket_fd, request, sizeof(request)), "write", false)
  state->state = STATE_REQUEST_SENT;

  return true;
}

static bool setup_connection(struct state *state) {
  print_log(LOG_INFO, "Connected. Sending request");
  state->state = STATE_CONNECTED;

  int32_t res =
      epoll_ctl(state->epoll_fd, EPOLL_CTL_DEL, state->socket_fd, NULL);
  if (res < 0 && res != ENOENT) {
    perror("epoll_ctl");
    return false;
  }

  if (!send_request(state))
    return false;

  struct epoll_event event = {0};
  event.events = EPOLLIN;
  event.data.fd = state->socket_fd;

  LIBC_CHECK(
      epoll_ctl(state->epoll_fd, EPOLL_CTL_ADD, state->socket_fd, &event),
      "epoll_ctl", false)

  return true;
}

static bool check_connection(struct state *state) {
  print_log(LOG_INFO, "Checking connection status");
  int32_t error;
  socklen_t result_len = sizeof(error);
  LIBC_CHECK(
      getsockopt(state->socket_fd, SOL_SOCKET, SO_ERROR, &error, &result_len),
      "getsockopt", false);

  if (error != 0) {
    printf("Failed to connect: %s\n", strerror(error));
    state->current_addrinfo = state->current_addrinfo->ai_next;
    return try_connect(state);
  }

  return setup_connection(state);
}

static bool read_packet(struct state *state) {

  char buffer[4096];

  size_t recvd = read(state->socket_fd, buffer, 4095);
  if (recvd == 0) {
    return false;
  }

  buffer[recvd] = '\0';

  state->decoder->write_packet(state->decoder_data, state, buffer, recvd);
  return true;
}

static void *thread_start(void *data) {
  print_log(LOG_INFO, "Thread start");
  struct state *state = data;
  state->state = STATE_CONNECTING;

  state->epoll_fd = epoll_create1(0);

  LIBC_CHECK_GOTO(state->epoll_fd, "epoll_create1", end_thread);

  state->event_fd = eventfd(1, 0);

  LIBC_CHECK_GOTO(state->event_fd, "eventfd", end_thread);

  struct epoll_event event = {0};
  event.events = EPOLLIN;
  event.data.fd = state->event_fd;

  LIBC_CHECK_GOTO(
      epoll_ctl(state->epoll_fd, EPOLL_CTL_ADD, state->event_fd, &event),
      "epoll_ctl", end_thread);

  state->socket_fd = socket(AF_INET, SOCK_STREAM, 0);
  LIBC_CHECK_GOTO(state->socket_fd, "socket", end_thread)

  LIBC_CHECK_GOTO(fcntl(state->socket_fd, F_SETFL, O_NONBLOCK), "fcntl",
                  end_thread);

  print_log(LOG_INFO, "Socket");

  struct addrinfo hints = {
      .ai_family = AF_INET,
      .ai_protocol = 0,
      .ai_socktype = SOCK_STREAM,
  };

  uint32_t addr_res =
      getaddrinfo(state->uri.authority.host, state->uri.authority.port, &hints,
                  &state->addrinfo);
  if (addr_res != 0) {
    printf("getaddrinfo error: %s\n", gai_strerror(addr_res));
    goto end_thread;
  }

  state->current_addrinfo = state->addrinfo;

  if (!try_connect(state)) {
    goto end_thread;
  }

  while (state->active) {
    int32_t nfds = epoll_wait(state->epoll_fd, state->events, 8, -1);
    LIBC_CHECK_GOTO(nfds, "epoll_wait", end_thread)
    for (uint32_t i = 0; i < nfds; ++i) {
      if (state->events[i].data.fd == state->socket_fd) {
        if (state->state == STATE_CONNECTING) {
          if (!check_connection(state))
            goto end_thread;
        } else if (state->state >= STATE_REQUEST_SENT) {
          if (!read_packet(state))
            goto end_thread;
        }
      } else if (state->events[i].data.fd == state->event_fd) {
        uint64_t val;
        read(state->event_fd, &val, sizeof(val));
      }
    }
  }

end_thread:
  print_log(LOG_INFO, "Ending thread");
  if (state->addrinfo != NULL) {
    freeaddrinfo(state->addrinfo);
  }
  close(state->epoll_fd);
  gs_texture_destroy(state->texture);

  return NULL;
}

static void connect_to_server(struct state *state) {
  if (state->active)
    return;
  state->active = true;
  pthread_create(&state->thread_id, NULL, thread_start, state);
}

static void disconnect_from_server(struct state *state) {
  if (!state->active)
    return;
  state->active = false;
  uint64_t val = 1;
  write(state->event_fd, &val, sizeof(val));
  close(state->socket_fd);
  pthread_join(state->thread_id, NULL);
}

void *arena_alloc(char *arena, size_t *pos, size_t sz) {
  void *ptr = arena + *pos;

  *pos += sz;

  memset(ptr, 0, sz);

  return ptr;
}

char *arena_strndup(char *arena, size_t *pos, const char *str, size_t sz) {
  char *dup = arena_alloc(arena, pos, sz + 1);

  memcpy(dup, str, sz);
  dup[sz] = '\0';

  return dup;
}

void *create(obs_data_t *data, obs_source_t *source) {
  char *arena = calloc(1, MEGABYTES(32));
  size_t arena_pos = 0;
  struct state *state = arena_alloc(arena, &arena_pos, sizeof(struct state));
  state->arena = arena;
  state->arena_pos = arena_pos;
  state->source = source;

#ifdef DECODER_AVCODEC
  state->decoder = &ipcam_decoder_avcodec;
#elif defined DECODER_CUSTOM
  state->decoder = &custom_decoder;
#endif

  state->decoder_data = state->decoder->create(state);

  state->pending_frame =
      arena_alloc(arena, &state->arena_pos, sizeof(struct frame));
  state->current_frame =
      arena_alloc(arena, &state->arena_pos, sizeof(struct frame));

  state->texture = NULL;

  return state;
}

void destroy(void *data) {
  print_log(LOG_INFO, "destroy");
  struct state *state = data;
  disconnect_from_server(state);
  free(state->arena);
}

void create_texture(struct state *state, void *data, uint32_t width,
                    uint32_t height) {
  state->texture =
      gs_texture_create(width, height, GS_RGBA, 1, (void *)&data, GS_DYNAMIC);
}

void render(void *data, gs_effect_t *effect) {
  struct state *state = data;

  if (state->current_frame->data == NULL)
    return;

  update_texture(state);

  gs_eparam_t *image = gs_effect_get_param_by_name(effect, "image");
  gs_effect_set_texture(image, state->texture);
  gs_draw_sprite(state->texture, 0, gs_texture_get_width(state->texture),
                 gs_texture_get_height(state->texture));
}

static void activate(void *data) {
  struct state *state = data;
  print_log(LOG_INFO, "Activate");
  connect_to_server(state);
}

static void deactivate(void *data) {
  struct state *state = data;
  print_log(LOG_INFO, "De-activate");
  disconnect_from_server(state);
}

static obs_properties_t *get_properties(void *data) {
  obs_properties_t *props = obs_properties_create();

  obs_properties_add_text(props, URL_SETTING, "Url", OBS_TEXT_DEFAULT);

  return props;
}

static void reload_data(struct state *state, obs_data_t *settings) {
  bool was_active = state->active;

  disconnect_from_server(state);

  const char *url = obs_data_get_string(settings, URL_SETTING);

  pls_uri_free(&state->uri);

  enum pls_uri_result res = pls_uri_parse(url, strlen(url), &state->uri);

  if (res != PLS_URI_OK) {
    printf("Invalid URI: %s\n", pls_uri_str_result(res));
    return;
  }

  if (was_active) {
    connect_to_server(state);
  }
}

static void save(void *data, obs_data_t *settings) {
  print_log(LOG_INFO, "save");
  struct state *state = data;
  reload_data(state, settings);
}

static void load(void *data, obs_data_t *settings) {
  print_log(LOG_INFO, "load");
  struct state *state = data;
  reload_data(state, settings);
}

struct obs_source_info ipcam_source = {
    .id = "ipcam",
    .type = OBS_SOURCE_TYPE_INPUT,
    .output_flags = OBS_SOURCE_VIDEO,
    .get_name = get_name,
    .create = create,
    .destroy = destroy,
    .video_render = render,
    .get_width = get_width,
    .get_height = get_height,
    .get_properties = get_properties,
    .activate = activate,
    .deactivate = deactivate,
    .save = save,
    .load = load,
};

bool obs_module_load() {
  obs_register_source(&ipcam_source);
  return true;
}
