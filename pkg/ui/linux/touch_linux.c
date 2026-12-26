// Fingers on a touchscreen, told to the host as what a mouse would do: a tap is a click, a long press the
// other button, a finger that moves scrolls and lets the page run on, and two fingers pinch, which is a
// scroll with Ctrl held as touchpads of other systems send it. All of it carries `UI_MOD_TOUCH`.
#ifndef UI_LINUX_SHELL_UNITY
#define _POSIX_C_SOURCE 200809L
#endif
#include "shell_linux.h"

#if defined(UI_LINUX_SHELL_UNITY) && UI_LINUX_HAS_SHELL
#define TOUCH_SLOP    8.0          // points a finger may shake and still tap
#define TOUCH_HOLD_NS 500000000uLL
#define TOUCH_STEP_NS 16000000uLL

static void touch_scroll(LinuxShell *s, uint32_t mods, double dx, double dy) {
    int32_t a = clamp_fp16(dx), b = clamp_fp16(dy);
    uint32_t end = a == 0 && b == 0 ? 5u << UI_WHEEL_PHASE_SHIFT : 0u; // a scroll of nothing is the end
    ui_linux_push(s, (HostEvent){ .kind = EV_SCROLL, .mods = mods | UI_WHEEL_PRECISE | UI_MOD_TOUCH | end, .a = a, .b = b, .t_ns = mono_ns() });
}

static void touch_click(LinuxShell *s, uint32_t button) {
    TouchFinger *f = &s->touch[0];
    push_point(s, EV_MOVE, xkb_mods(s->xkb_st), f->x, f->y);
    push_point(s, EV_DOWN, xkb_mods(s->xkb_st) | button, f->x, f->y);
    push_point(s, EV_UP, xkb_mods(s->xkb_st) | button, f->x, f->y);
}

static double touch_span(const LinuxShell *s) {
    return fmax(hypot(s->touch[0].x - s->touch[1].x, s->touch[0].y - s->touch[1].y), 1.0);
}

static void touch_stop_run(LinuxShell *s) {
    if (s->touch_doing == TOUCH_RUN) touch_scroll(s, 0u, 0.0, 0.0);
    s->touch_doing = TOUCH_NONE;
}

UI_LINUX_INTERNAL void ui_linux_touch_down(LinuxShell *s, int32_t id, double x, double y) {
    // A finger on something that still runs only stops it.
    bool ran = s->touch_doing == TOUCH_RUN;
    touch_stop_run(s);
    if (s->touch_n >= 2u) return;
    s->touch[s->touch_n++] = (TouchFinger){ .id = id, .x = x, .y = y };
    if (s->touch_n == 1u) {
        s->touch_doing = ran ? TOUCH_DONE : TOUCH_WAIT;
        s->touch_x = x;
        s->touch_y = y;
        s->touch_vx = s->touch_vy = 0.0;
        s->touch_ns = mono_ns();
        s->touch_next_ns = s->touch_ns + TOUCH_HOLD_NS;
        return;
    }
    if (s->touch_doing == TOUCH_SCROLL) touch_scroll(s, 0u, 0.0, 0.0);
    s->touch_doing = TOUCH_PINCH;
    s->touch_gap = touch_span(s);
    push_point(s, EV_MOVE, xkb_mods(s->xkb_st), (s->touch[0].x + s->touch[1].x) / 2.0, (s->touch[0].y + s->touch[1].y) / 2.0);
}

UI_LINUX_INTERNAL void ui_linux_touch_move(LinuxShell *s, int32_t id, double x, double y) {
    for (uint32_t i = 0u; i < s->touch_n; i++) if (s->touch[i].id == id) { s->touch[i].x = x; s->touch[i].y = y; }
    if (s->touch_doing == TOUCH_PINCH && s->touch_n == 2u) {
        // 100 points stand for a picture 2.7 times as large, so that steps add up however fine they are.
        double gap = touch_span(s), by = 100.0 * log(gap / s->touch_gap);
        if (fabs(by) < 0.5) return;
        s->touch_gap = gap;
        touch_scroll(s, MOD_PRIMARY, 0.0, by);
        return;
    }
    if (s->touch_n == 0u || id != s->touch[0].id) return;
    double dx = x - s->touch_x, dy = y - s->touch_y;
    if (s->touch_doing == TOUCH_WAIT) {
        if (hypot(dx, dy) < TOUCH_SLOP) return;
        push_point(s, EV_MOVE, xkb_mods(s->xkb_st), s->touch_x, s->touch_y);
        s->touch_doing = TOUCH_SCROLL;
    }
    if (s->touch_doing != TOUCH_SCROLL || (dx == 0.0 && dy == 0.0)) return;
    uint64_t now = mono_ns();
    double dt = fmax((double)(now - s->touch_ns) / 1e9, 0.001), keep = exp(-dt / 0.04);
    s->touch_vx = s->touch_vx * keep + dx / dt * (1.0 - keep);
    s->touch_vy = s->touch_vy * keep + dy / dt * (1.0 - keep);
    s->touch_ns = now;
    s->touch_x = x;
    s->touch_y = y;
    touch_scroll(s, 0u, dx, dy);
}

UI_LINUX_INTERNAL void ui_linux_touch_up(LinuxShell *s, int32_t id) {
    uint32_t at = 0u;
    while (at < s->touch_n && s->touch[at].id != id) at++;
    if (at == s->touch_n) return;
    int doing = s->touch_doing;
    if (doing == TOUCH_WAIT) touch_click(s, 0u);
    if (doing == TOUCH_PINCH) touch_scroll(s, MOD_PRIMARY, 0.0, 0.0);
    if (at == 0u) s->touch[0] = s->touch[1];
    s->touch_n--;
    s->touch_doing = s->touch_n > 0u ? TOUCH_DONE : TOUCH_NONE;
    if (doing != TOUCH_SCROLL || s->touch_n > 0u) return;
    // Sideways it ends at once: there a swipe is waiting to hear that it was let go.
    uint64_t now = mono_ns();
    if (now - s->touch_ns < 60000000uLL && fabs(s->touch_vy) > 150.0 && fabs(s->touch_vy) > fabs(s->touch_vx)) {
        s->touch_doing = TOUCH_RUN;
        s->touch_ns = now;
        s->touch_next_ns = now + TOUCH_STEP_NS;
    } else touch_scroll(s, 0u, 0.0, 0.0);
}

UI_LINUX_INTERNAL void ui_linux_touch_cancel(LinuxShell *s) {
    if (s->touch_doing == TOUCH_SCROLL) touch_scroll(s, 0u, 0.0, 0.0);
    if (s->touch_doing == TOUCH_PINCH) touch_scroll(s, MOD_PRIMARY, 0.0, 0.0);
    touch_stop_run(s);
    s->touch_n = 0u;
}

// Whether something happens by itself at `touch_next_ns`: a press becomes a long one, or what was flung runs on.
UI_LINUX_INTERNAL bool ui_linux_touch_due(const LinuxShell *s) {
    return s->touch_doing == TOUCH_WAIT || s->touch_doing == TOUCH_RUN;
}

UI_LINUX_INTERNAL void ui_linux_touch_tick(LinuxShell *s, uint64_t now) {
    if (!ui_linux_touch_due(s) || now < s->touch_next_ns) return;
    if (s->touch_doing == TOUCH_WAIT) {
        s->touch_doing = TOUCH_DONE;
        touch_click(s, 1u << 16);
        return;
    }
    double dt = fmin((double)(now - s->touch_ns) / 1e9, 0.1);
    s->touch_vy *= exp(-dt / 0.35);
    s->touch_ns = now;
    s->touch_next_ns = now + TOUCH_STEP_NS;
    if (fabs(s->touch_vy) < 30.0) { touch_stop_run(s); return; }
    touch_scroll(s, 0u, 0.0, s->touch_vy * dt);
}
#else
typedef int ui_linux_touch_stub_t;
#endif
