// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yuzu/kiosk/kiosk_pad.h"

#include <algorithm>
#include <cmath>

#include <QElapsedTimer>

#include "yuzu/kiosk/kiosk_win.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace Kiosk {

namespace {

constexpr quint16 kUp = 0x0001, kDown = 0x0002, kLeft = 0x0004, kRight = 0x0008;
constexpr quint16 kStart = 0x0010, kView = 0x0020, kLB = 0x0100, kRB = 0x0200;
constexpr quint16 kGuide = 0x0400, kA = 0x1000, kB = 0x2000, kX = 0x4000, kY = 0x8000;

#ifdef _WIN32
struct XGamepad {
    WORD wButtons;
    BYTE bLeftTrigger;
    BYTE bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
};
struct XState {
    DWORD dwPacketNumber;
    XGamepad Gamepad;
    DWORD reserved; // plats för XInputGetStateEx
};
using GetStateFn = DWORD(WINAPI*)(DWORD, XState*);
#endif

qint64 NowMs() {
    static QElapsedTimer t;
    if (!t.isValid()) {
        t.start();
    }
    return t.elapsed();
}

} // namespace

Pad::Pad() {
#ifdef _WIN32
    for (const wchar_t* dll : {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"}) {
        HMODULE m = LoadLibraryW(dll);
        if (!m) {
            continue;
        }
        // odokumenterade XInputGetStateEx (ordinal 100) ser även Xbox-knappen – samma som Steam
        FARPROC fn = GetProcAddress(m, MAKEINTRESOURCEA(100));
        if (!fn) {
            fn = GetProcAddress(m, "XInputGetState");
        }
        if (fn) {
            get_state = reinterpret_cast<void*>(fn);
            ok = true;
            break;
        }
    }
#endif
}

bool Pad::Read(int p) {
#ifdef _WIN32
    XState st{};
    if (reinterpret_cast<GetStateFn>(get_state)(DWORD(p), &st) != 0) {
        return false;
    }
    buttons = st.Gamepad.wButtons;
    lx = st.Gamepad.sThumbLX;
    ly = st.Gamepad.sThumbLY;
    ry = st.Gamepad.sThumbRY;
    lt = st.Gamepad.bLeftTrigger;
    rt = st.Gamepad.bRightTrigger;
    return true;
#else
    (void)p;
    return false;
#endif
}

void Pad::Release() {
    if (left_down) {
        Win::MouseButton(true, false);
        left_down = false;
    }
    if (right_down) {
        Win::MouseButton(false, false);
        right_down = false;
    }
}

QStringList Pad::Poll(bool active, bool pointer) {
    QStringList ev;
    if (!ok) {
        return ev;
    }
    if (port < 0) { // leta efter en kontroll varannan sekund
        if (scan_wait-- > 0) {
            return ev;
        }
        scan_wait = 120;
        for (int p = 0; p < 4; ++p) {
            if (Read(p)) {
                port = p;
                prev = buttons;
                break;
            }
        }
        if (port < 0) {
            return ev;
        }
    }
    if (!Read(port)) { // kontrollen kopplades bort
        port = -1;
        Release();
        return ev;
    }
    const quint16 b = buttons;
    const quint16 pressed = b & ~prev;
    prev = b;

    if (pressed & kGuide) {
        return {QStringLiteral("guide")};
    }
    // ⧉ + ☰ i 2 sekunder = tillbaka till kiosken (även under spel)
    if ((b & (kStart | kView)) == (kStart | kView)) {
        const qint64 now = NowMs();
        if (combo_start < 0) {
            combo_start = now;
            combo_done = false;
        } else if (!combo_done && now - combo_start >= 2000) {
            combo_done = true;
            return {QStringLiteral("back_combo")};
        }
    } else {
        combo_start = -1;
    }
    if (!active) {
        Release();
        held.clear();
        return ev;
    }

    if (pointer) {
        auto stick = [this](double x, double y, double* ox, double* oy) {
            x /= 32768.0;
            y /= 32768.0;
            const double mag = std::min(1.0, std::sqrt(x * x + y * y));
            if (mag < deadzone) {
                *ox = *oy = 0;
                return;
            }
            const double k = std::pow((mag - deadzone) / (1 - deadzone), 2) / mag;
            *ox = x * k;
            *oy = y * k;
        };
        double dx, dy;
        stick(lx, ly, &dx, &dy);
        if (dx != 0 || dy != 0) {
            const double mult = (1 + 1.5 * rt / 255.0) * (1 - 0.7 * lt / 255.0);
            fx += dx * speed * mult;
            fy -= dy * speed * mult;
            const int ix = int(fx), iy = int(fy);
            if (ix || iy) {
                Win::MoveCursorBy(ix, iy);
                fx -= ix;
                fy -= iy;
            }
        }
        double sx, sy;
        stick(0, ry, &sx, &sy);
        if (sy != 0) {
            scroll += sy * 30;
            const int n = int(scroll);
            if (n) {
                Win::MouseWheel(n);
                scroll -= n;
            }
        }
        const bool a = b & kA;
        if (a != left_down) {
            Win::MouseButton(true, a);
            left_down = a;
        }
        const bool r = b & kB;
        if (r != right_down) {
            Win::MouseButton(false, r);
            right_down = r;
        }
        if (pressed & kStart) {
            ev << QStringLiteral("menu");
        }
        if (pressed & kX) {
            ev << QStringLiteral("x");
        }
        if (pressed & kY) {
            ev << QStringLiteral("y");
        }
        return ev;
    }

    // markeringsläget: styrkors/spak flyttar markeringen (håll in = upprepa)
    QString dir;
    if (b & kUp) {
        dir = QStringLiteral("up");
    } else if (b & kDown) {
        dir = QStringLiteral("down");
    } else if (b & kLeft) {
        dir = QStringLiteral("left");
    } else if (b & kRight) {
        dir = QStringLiteral("right");
    } else {
        const double x = lx / 32768.0, y = ly / 32768.0;
        if (std::max(std::abs(x), std::abs(y)) > std::max(0.5, deadzone)) {
            dir = std::abs(x) >= std::abs(y) ? (x > 0 ? QStringLiteral("right") : QStringLiteral("left"))
                                             : (y > 0 ? QStringLiteral("up") : QStringLiteral("down"));
        }
    }
    const qint64 now = NowMs();
    if (dir != held) {
        held = dir;
        if (!dir.isEmpty()) {
            ev << dir;
            next_rep = now + 400;
        }
    } else if (!dir.isEmpty() && now >= next_rep) {
        ev << dir;
        next_rep = now + 130;
    }
    if (pressed & kA) {
        ev << QStringLiteral("a");
    }
    if (pressed & kB) {
        ev << QStringLiteral("b");
    }
    if (pressed & kX) {
        ev << QStringLiteral("x");
    }
    if (pressed & kY) {
        ev << QStringLiteral("y");
    }
    if ((pressed & kStart) && !(b & kView)) {
        ev << QStringLiteral("menu");
    }
    if ((pressed & kView) && !(b & kStart)) {
        ev << QStringLiteral("view");
    }
    if (pressed & kLB) {
        ev << QStringLiteral("lb");
    }
    if (pressed & kRB) {
        ev << QStringLiteral("rb");
    }
    if (!ev.isEmpty()) {
        ev << QStringLiteral("nav");
    }
    return ev;
}

} // namespace Kiosk
