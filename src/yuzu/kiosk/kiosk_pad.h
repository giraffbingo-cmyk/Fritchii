// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

// Xbox-kontrollen för kioskens menyer, läst direkt med XInput (även Xbox-knappen i mitten).

#pragma once

#include <QStringList>
#include <QtGlobal>

namespace Kiosk {

class Pad {
public:
    Pad();

    bool Available() const {
        return ok;
    }

    /// Anropas ~60 gånger/s. active = kiosken styrs (annars bara Xbox-knappen och ⧉+☰).
    /// pointer = spaken styr muspekaren och A/B klickar.
    /// Händelser: up down left right a b x y menu view lb rb guide back_combo nav
    QStringList Poll(bool active, bool pointer);

    void Release(); // släpp musknappar som hålls nere

    double deadzone = 0.24;
    double speed = 22;

private:
    bool Read(int port);

    bool ok = false;
    int port = -1;
    int scan_wait = 0;
    quint16 prev = 0;
    quint16 buttons = 0;
    qint16 lx = 0, ly = 0, ry = 0;
    quint8 lt = 0, rt = 0;
    QString held;
    qint64 next_rep = 0;
    qint64 combo_start = -1;
    bool combo_done = false;
    bool left_down = false, right_down = false;
    double fx = 0, fy = 0, scroll = 0;
    void* get_state = nullptr;
};

} // namespace Kiosk
