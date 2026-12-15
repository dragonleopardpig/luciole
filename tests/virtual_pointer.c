// A virtual pointer that stays plugged in, for tests/pointer_integration.sh in a headless sway. One pointer for the
// whole run: a pointer made per click comes and goes with the seat's pointer capability, racing the client's bind.
// Commands on stdin, one per line:
//   move X Y W H      absolute motion to X,Y in a W x H output
//   press | release   left button
//   rpress | rrelease right button
//   wait MS           sleep
// Prints "ok" after each command, once the compositor has seen it.
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

static struct wl_seat* seat;
static struct zwlr_virtual_pointer_manager_v1* manager;

static void global(void* data, struct wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
  (void)data;
  (void)version;
  if (strcmp(interface, wl_seat_interface.name) == 0 && !seat) {
    seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
  } else if (strcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
    manager = wl_registry_bind(registry, name, &zwlr_virtual_pointer_manager_v1_interface, 1);
  }
}
static void global_remove(void* data, struct wl_registry* registry, uint32_t name) {
  (void)data;
  (void)registry;
  (void)name;
}
static const struct wl_registry_listener listener = {global, global_remove};

static uint32_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

int main(void) {
  struct wl_display* display = wl_display_connect(NULL);
  if (!display) {
    fprintf(stderr, "no wayland display\n");
    return 1;
  }
  struct wl_registry* registry = wl_display_get_registry(display);
  wl_registry_add_listener(registry, &listener, NULL);
  wl_display_roundtrip(display);
  if (!seat || !manager) {
    fprintf(stderr, "no seat or virtual pointer manager\n");
    return 1;
  }
  struct zwlr_virtual_pointer_v1* pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager, seat);
  wl_display_roundtrip(display);
  printf("ready\n");
  fflush(stdout);
  char line[256];
  while (fgets(line, sizeof line, stdin)) {
    int x, y, w, h, ms;
    if (sscanf(line, "move %d %d %d %d", &x, &y, &w, &h) == 4) {
      zwlr_virtual_pointer_v1_motion_absolute(pointer, now_ms(), (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
      zwlr_virtual_pointer_v1_frame(pointer);
    } else if (strncmp(line, "press", 5) == 0 || strncmp(line, "release", 7) == 0) {
      zwlr_virtual_pointer_v1_button(pointer, now_ms(), BTN_LEFT, line[0] == 'p');
      zwlr_virtual_pointer_v1_frame(pointer);
    } else if (strncmp(line, "rpress", 6) == 0 || strncmp(line, "rrelease", 8) == 0) {
      zwlr_virtual_pointer_v1_button(pointer, now_ms(), BTN_RIGHT, line[1] == 'p');
      zwlr_virtual_pointer_v1_frame(pointer);
    } else if (sscanf(line, "wait %d", &ms) == 1) {
      usleep((useconds_t)ms * 1000);
    }
    wl_display_roundtrip(display);
    printf("ok\n");
    fflush(stdout);
  }
  zwlr_virtual_pointer_v1_destroy(pointer);
  wl_display_roundtrip(display);
  wl_display_disconnect(display);
  return 0;
}
