// A pretend window for reader_test.py: feeds pkg/ui/linux/a11y_linux.c the trees named on its input
// and prints what a reader presses. Without a reader it must stay one thread with no libdbus.
#include "../../../pkg/ui/linux/ui_linux.h"
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

void ui_linux_a11y_act(uint64_t host, uint32_t act, uint64_t id) { printf("act %llu %u %llu\n", (unsigned long long)host, act, (unsigned long long)id); fflush(stdout); }

static UiA11yNode g[16];
static uint32_t n, at;
static char text[1024];

static void put(uint64_t id, uint64_t up, uint8_t role, uint8_t flags, const char *name, const char *value, uint32_t a, uint32_t b) {
    g[n] = (UiA11yNode){ .id = id, .parent = up, .x = 10, .y = 10, .w = 100, .h = 20, .role = role, .flags = flags, .pos_in_set = a, .set_size = b };
    g[n].label_at = at; g[n].label_len = (uint32_t)strlen(name); memcpy(text + at, name, strlen(name)); at += (uint32_t)strlen(name);
    g[n].value_at = at; g[n].value_len = (uint32_t)strlen(value); memcpy(text + at, value, strlen(value)); at += (uint32_t)strlen(value);
    n++;
}

static void tree(int step) {
    n = at = 0;
    put(1, 0, UI_A11Y_ROLE_GROUP, 0, "", "", 0, 0);
    put(2, 1, UI_A11Y_ROLE_BUTTON, 0, "Back", "", 0, 0);
    put(3, 1, UI_A11Y_ROLE_SWITCH, step ? UI_A11Y_FLAG_CHECKED : 0, "Dark", "", 0, 0);
    put(4, 1, UI_A11Y_ROLE_TEXT_FIELD, 0, "Address", step ? "h\xc3\xa9llo" : "h", step ? 6 : 1, step ? 6 : 1);
    // A field that is handed over by mistake with what it holds, and a name that is not UTF-8.
    put(5, 1, UI_A11Y_ROLE_PASSWORD, 0, "Password", "hunter2", 0, 0);
    if (step) put(6, 1, UI_A11Y_ROLE_BUTTON, 0, "bad \xff\xc3 name", "", 0, 0);
    ui_linux_a11y_update(7, UI_LINUX_A11Y_WINDOW, g, n, (const uint8_t *)text, at, step ? 4 : 2);
}

int main(void) {
    bool told = false;
    for (;;) {
        int fd = ui_linux_a11y_fd();
        struct pollfd w[2] = { { .fd = 0, .events = POLLIN }, { .fd = fd, .events = POLLIN } };
        poll(w, 2, -1);
        if (w[1].revents) ui_linux_a11y_ready();
        bool on = ui_linux_a11y_on();
        if (on != told) { told = on; puts(on ? "on" : "off"); fflush(stdout); if (on) { ui_linux_a11y_window(7, "A page", true, 0, 0); tree(0); } }
        if (w[0].revents) {
            char line[64];
            ssize_t got = read(0, line, sizeof line);
            if (got <= 0) return 0;
            if (line[0] == '1') tree(1);
            if (line[0] == 's') ui_linux_a11y_announce(7, (const uint8_t *)"Saved", 5, true);
        }
    }
}
