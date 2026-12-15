// A virtual keyboard and an input method that stay plugged in, for tests/pointer_integration.sh in a headless sway:
// keys as a keyboard gives them, and text as an input method gives it, composing first and then committed.
// Commands on stdin, one per line:
//   key [ctrl+][shift+]NAME   presses and lets go of the key with that keysym name (Return, Tab, s, ...)
//   preedit TEXT              shows TEXT as the text being composed in the focused text field
//   commit TEXT               puts TEXT in the focused text field, ending any composing
//   wait MS                   sleeps
// Prints "ok" after each command once the compositor has seen it; "inactive" when no text field took the text.
#define _GNU_SOURCE
#include "input-method-unstable-v2-client-protocol.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"

#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

static struct wl_seat* seat;
static struct zwp_virtual_keyboard_manager_v1* keyboards;
static struct zwp_input_method_manager_v2* methods;
static struct xkb_keymap* keymap;
static bool active;
static bool pendingActive;
static uint32_t serial;

static void global(void* data, struct wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
  (void)data;
  (void)version;
  if (strcmp(interface, wl_seat_interface.name) == 0 && !seat) {
    seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
  } else if (strcmp(interface, zwp_virtual_keyboard_manager_v1_interface.name) == 0) {
    keyboards = wl_registry_bind(registry, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
  } else if (strcmp(interface, zwp_input_method_manager_v2_interface.name) == 0) {
    methods = wl_registry_bind(registry, name, &zwp_input_method_manager_v2_interface, 1);
  }
}
static void global_remove(void* data, struct wl_registry* registry, uint32_t name) {
  (void)data;
  (void)registry;
  (void)name;
}
static const struct wl_registry_listener registryListener = {global, global_remove};

static void activate(void* data, struct zwp_input_method_v2* method) {
  (void)data;
  (void)method;
  pendingActive = true;
}
static void deactivate(void* data, struct zwp_input_method_v2* method) {
  (void)data;
  (void)method;
  pendingActive = false;
}
static void
surrounding(void* data, struct zwp_input_method_v2* method, const char* text, uint32_t cursor, uint32_t anchor) {
  (void)data;
  (void)method;
  (void)text;
  (void)cursor;
  (void)anchor;
}
static void cause(void* data, struct zwp_input_method_v2* method, uint32_t why) {
  (void)data;
  (void)method;
  (void)why;
}
static void contentType(void* data, struct zwp_input_method_v2* method, uint32_t hint, uint32_t purpose) {
  (void)data;
  (void)method;
  (void)hint;
  (void)purpose;
}
static void done(void* data, struct zwp_input_method_v2* method) {
  (void)data;
  (void)method;
  active = pendingActive;
  ++serial;
}
static void unavailable(void* data, struct zwp_input_method_v2* method) {
  (void)data;
  (void)method;
  fprintf(stderr, "another input method is running\n");
  exit(1);
}
static const struct zwp_input_method_v2_listener methodListener = {
    activate, deactivate, surrounding, cause, contentType, done, unavailable,
};

static uint32_t nowMs(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

// The evdev code of the key that gives `sym` on the first level, or with Shift on the second; -1 when none does.
static int keycode(xkb_keysym_t sym, bool* shifted) {
  for (xkb_keycode_t code = xkb_keymap_min_keycode(keymap); code <= xkb_keymap_max_keycode(keymap); ++code) {
    for (xkb_level_index_t level = 0; level < 2; ++level) {
      const xkb_keysym_t* syms = NULL;
      const int count = xkb_keymap_key_get_syms_by_level(keymap, code, 0, level, &syms);
      for (int i = 0; i < count; ++i) {
        if (syms[i] == sym) {
          *shifted = level == 1;
          return (int)code - 8;
        }
      }
    }
  }
  return -1;
}

static uint32_t modifier(const char* name) {
  const xkb_mod_index_t index = xkb_keymap_mod_get_index(keymap, name);
  return index == XKB_MOD_INVALID ? 0 : 1U << index;
}

// Reads what the compositor says until it has been quiet for `quietMs`, at most a second. The commit serial counts
// its done events, and a text field answers each change with one more: a commit sent before that answer comes is
// ignored as out of date.
static void settle(struct wl_display* display, int quietMs) {
  for (int waited = 0; waited < 1000;) {
    wl_display_flush(display);
    struct pollfd fd = {.fd = wl_display_get_fd(display), .events = POLLIN};
    if (poll(&fd, 1, quietMs) <= 0) {
      return;
    }
    wl_display_dispatch(display);
    waited += 10;
  }
}

// Waits up to a second for a text field to take the input method.
static bool waitActive(struct wl_display* display) {
  for (int i = 0; i < 100 && !active; ++i) {
    wl_display_flush(display);
    struct pollfd fd = {.fd = wl_display_get_fd(display), .events = POLLIN};
    if (poll(&fd, 1, 10) > 0) {
      wl_display_dispatch(display);
    } else {
      wl_display_dispatch_pending(display);
    }
  }
  return active;
}

int main(void) {
  struct wl_display* display = wl_display_connect(NULL);
  if (!display) {
    fprintf(stderr, "no wayland display\n");
    return 1;
  }
  struct wl_registry* registry = wl_display_get_registry(display);
  wl_registry_add_listener(registry, &registryListener, NULL);
  wl_display_roundtrip(display);
  if (!seat || !keyboards || !methods) {
    fprintf(stderr, "no seat, virtual keyboard manager or input method manager\n");
    return 1;
  }
  struct xkb_context* context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  const struct xkb_rule_names names = {.layout = "us"};
  keymap = xkb_keymap_new_from_names(context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
  char* text = keymap ? xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1) : NULL;
  if (!text) {
    fprintf(stderr, "no keymap\n");
    return 1;
  }
  const size_t size = strlen(text) + 1;
  const int fd = memfd_create("virtual-input-keymap", MFD_CLOEXEC);
  if (fd < 0 || write(fd, text, size) != (ssize_t)size) {
    fprintf(stderr, "cannot share the keymap\n");
    return 1;
  }
  struct zwp_virtual_keyboard_v1* keyboard = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(keyboards, seat);
  zwp_virtual_keyboard_v1_keymap(keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)size);
  struct zwp_input_method_v2* method = zwp_input_method_manager_v2_get_input_method(methods, seat);
  zwp_input_method_v2_add_listener(method, &methodListener, NULL);
  wl_display_roundtrip(display);
  printf("ready\n");
  fflush(stdout);
  const uint32_t ctrl = modifier(XKB_MOD_NAME_CTRL);
  const uint32_t shift = modifier(XKB_MOD_NAME_SHIFT);
  char line[1024];
  while (fgets(line, sizeof line, stdin)) {
    line[strcspn(line, "\n")] = '\0';
    wl_display_dispatch_pending(display);
    bool ok = true;
    int ms = 0;
    if (strncmp(line, "key ", 4) == 0) {
      const char* name = line + 4;
      uint32_t mods = 0;
      for (bool more = true; more;) {
        more = false;
        if (strncmp(name, "ctrl+", 5) == 0) {
          mods |= ctrl;
          name += 5;
          more = true;
        } else if (strncmp(name, "shift+", 6) == 0) {
          mods |= shift;
          name += 6;
          more = true;
        }
      }
      bool shifted = false;
      const int code = keycode(xkb_keysym_from_name(name, XKB_KEYSYM_NO_FLAGS), &shifted);
      if (code < 0) {
        fprintf(stderr, "no key for %s\n", name);
        ok = false;
      } else {
        mods |= shifted ? shift : 0;
        zwp_virtual_keyboard_v1_modifiers(keyboard, mods, 0, 0, 0);
        zwp_virtual_keyboard_v1_key(keyboard, nowMs(), (uint32_t)code, WL_KEYBOARD_KEY_STATE_PRESSED);
        zwp_virtual_keyboard_v1_key(keyboard, nowMs(), (uint32_t)code, WL_KEYBOARD_KEY_STATE_RELEASED);
        zwp_virtual_keyboard_v1_modifiers(keyboard, 0, 0, 0, 0);
      }
    } else if (strncmp(line, "preedit ", 8) == 0 || strncmp(line, "commit ", 7) == 0) {
      const bool composing = line[0] == 'p';
      const char* body = line + (composing ? 8 : 7);
      settle(display, 150);
      if (!waitActive(display)) {
        ok = false;
      } else if (composing) {
        const int32_t end = (int32_t)strlen(body);
        zwp_input_method_v2_set_preedit_string(method, body, end, end);
        zwp_input_method_v2_commit(method, serial);
      } else {
        zwp_input_method_v2_commit_string(method, body);
        zwp_input_method_v2_commit(method, serial);
      }
    } else if (sscanf(line, "wait %d", &ms) == 1) {
      usleep((useconds_t)ms * 1000);
    }
    wl_display_roundtrip(display);
    settle(display, 150);
    printf(ok ? "ok\n" : "inactive\n");
    fflush(stdout);
  }
  zwp_input_method_v2_destroy(method);
  zwp_virtual_keyboard_v1_destroy(keyboard);
  wl_display_roundtrip(display);
  wl_display_disconnect(display);
  free(text);
  return 0;
}
