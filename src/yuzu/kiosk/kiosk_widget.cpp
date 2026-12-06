// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yuzu/kiosk/kiosk_widget.h"

#include <algorithm>
#include <cmath>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QTime>
#include <QWheelEvent>

#include "yuzu/kiosk/kiosk_dialogs.h"
#include "yuzu/kiosk/kiosk_saves.h"
#include "yuzu/kiosk/kiosk_win.h"

namespace Kiosk {

namespace {

const QStringList kPinKeys = {QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"),
                              QStringLiteral("4"), QStringLiteral("5"), QStringLiteral("6"),
                              QStringLiteral("7"), QStringLiteral("8"), QStringLiteral("9"),
                              QStringLiteral("C"), QStringLiteral("0"), QStringLiteral("⌫"),
                              QStringLiteral("ok"), QStringLiteral("cancel")};

qint64 NowMs() {
    return QDateTime::currentMSecsSinceEpoch();
}

QString FmtMin(double m) {
    if (m <= 0) {
        return QStringLiteral("–");
    }
    if (m < 1) {
        return QStringLiteral("< 1 min");
    }
    const int total = int(std::lround(m));
    if (total < 60) {
        return QStringLiteral("%1 min").arg(total);
    }
    const int h = total / 60, mm = total % 60;
    return mm ? QStringLiteral("%1 h %2 min").arg(h).arg(mm) : QStringLiteral("%1 h").arg(h);
}

QString FmtLast(const QString& last) {
    if (last.isEmpty()) {
        return QStringLiteral("Aldrig");
    }
    const QDateTime d = QDateTime::fromString(last.left(16), QStringLiteral("yyyy-MM-dd HH:mm"));
    if (!d.isValid()) {
        return last.left(10);
    }
    const qint64 days = d.date().daysTo(QDate::currentDate());
    const QString hm = d.toString(QStringLiteral("HH:mm"));
    return days == 0   ? QStringLiteral("Idag %1").arg(hm)
           : days == 1 ? QStringLiteral("Igår %1").arg(hm)
           : days < 7  ? QStringLiteral("%1 dagar sedan").arg(days)
                       : last.left(10);
}

QRect Fit(const QSize& img, const QRect& box, bool cover) {
    if (img.isEmpty() || box.isEmpty()) {
        return box;
    }
    const double sx = double(box.width()) / img.width();
    const double sy = double(box.height()) / img.height();
    const double k = cover ? std::max(sx, sy) : std::min(sx, sy);
    const int w = int(img.width() * k), h = int(img.height() * k);
    return QRect(box.x() + (box.width() - w) / 2, box.y() + (box.height() - h) / 2, w, h);
}

} // namespace

KioskWidget::KioskWidget(Host host_, QWidget* parent) : QWidget(parent), host(std::move(host_)) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    LoadConfig();

    pad.deadzone = cfg.s.deadzone;
    pad.speed = cfg.s.cursor_speed;
    Win::Lock(cfg.s.hide_windows, cfg.s.hide_gamebar, LockBackup());
    ApplyDisplay();
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        Win::Unlock(LockBackup());
        if (display_changed) {
            Win::RestoreDisplayMode();
        }
    });
    QTimer::singleShot(600, this, [this] { // kiosken överst från start
        if (state == State::Menu) {
            BringFront();
        }
    });

    connect(&pad_timer, &QTimer::timeout, this, &KioskWidget::PollPad);
    if (cfg.s.pad_enabled) {
        pad_timer.start(16);
    }
    connect(&watch_timer, &QTimer::timeout, this, &KioskWidget::Watch);
    watch_timer.start(1000);
    connect(&clock_timer, &QTimer::timeout, this, [this] {
        if (isVisible() && state == State::Menu) {
            update();
        }
    });
    clock_timer.start(5000);
    message_timer.setSingleShot(true);
    connect(&message_timer, &QTimer::timeout, this, [this] {
        message.clear();
        update();
    });
}

KioskWidget::~KioskWidget() {
    pad.Release();
    Win::Unlock(LockBackup());
}

void KioskWidget::ApplyDisplay() {
    const QStringList parts = cfg.s.display_resolution.split(QLatin1Char('x'));
    const int w = parts.size() == 2 ? parts[0].toInt() : 0;
    const int h = parts.size() == 2 ? parts[1].toInt() : 0;
    if (w == 0 && cfg.s.display_refresh == 0) {
        if (display_changed) {
            Win::RestoreDisplayMode();
            display_changed = false;
        }
    } else {
        QString err;
        if (Win::SetDisplayMode(w, h, cfg.s.display_refresh, &err)) {
            display_changed = true;
        } else {
            Flash(err, QColor(0xff, 0x6b, 0x6b));
        }
    }
    QTimer::singleShot(500, this, [this] { // fönstret följer den nya skärmstorleken
        host.enter_fullscreen();
        EnsureVisible();
        update();
    });
}

QString KioskWidget::LockBackup() const {
    const QString dir = cfg.folder.isEmpty() ? QCoreApplication::applicationDirPath() : cfg.folder;
    return dir + QStringLiteral("/.bildcache/witch_windows_backup.json");
}

void KioskWidget::LoadConfig() {
    const QString p = Config::FindConfigPath();
    if (p.isEmpty()) {
        cfg.error = QStringLiteral("Hittar ingen games.json. Lägg den bredvid Witch.exe, "
                                   "eller i mappen Hämtade filer\\Spelkiosk.");
    } else {
        cfg.Load(p);
    }
    stats = cfg.ReadStats();
    SortGames();
    selected = std::clamp(selected, 0, std::max(0, int(cfg.games.size()) - 1));
}

void KioskWidget::SortGames() {
    const QString how = cfg.s.sort_order;
    auto st = [this](const Game& g) {
        const auto it = stats.find(g.name);
        return it == stats.end() ? Stats{} : it->second;
    };
    if (how == QStringLiteral("Namn")) {
        std::stable_sort(cfg.games.begin(), cfg.games.end(), [](const Game& a, const Game& b) {
            return QString::localeAwareCompare(a.name, b.name) < 0;
        });
    } else if (how == QStringLiteral("Mest spelad")) {
        std::stable_sort(cfg.games.begin(), cfg.games.end(),
                         [&st](const Game& a, const Game& b) { return st(a).minutes > st(b).minutes; });
    } else if (how == QStringLiteral("Senast spelad")) {
        std::stable_sort(cfg.games.begin(), cfg.games.end(),
                         [&st](const Game& a, const Game& b) { return st(a).last > st(b).last; });
    }
}

void KioskWidget::ApplySettings() {
    pad.deadzone = cfg.s.deadzone;
    pad.speed = cfg.s.cursor_speed;
    if (cfg.s.pad_enabled && !pad_timer.isActive()) {
        pad_timer.start(16);
    } else if (!cfg.s.pad_enabled) {
        pad_timer.stop();
    }
    images.clear();
    Win::Unlock(LockBackup());
    Win::Lock(cfg.s.hide_windows, cfg.s.hide_gamebar, LockBackup());
    Win::SetTopmost(WindowHandle(), cfg.s.always_on_top);
    EnsureVisible();
    update();
}

quintptr KioskWidget::WindowHandle() const {
    return quintptr(window()->winId());
}

// ------------------------------------------------------------------ starta spel

void KioskWidget::Launch(int index) {
    if (state != State::Menu || index < 0 || index >= int(cfg.games.size())) {
        return;
    }
    Select(index);
    const Game& g = cfg.games[size_t(index)];
    if (g.IsSwitch()) {
        LaunchSwitch(g);
    } else {
        LaunchPc(g);
    }
}

void KioskWidget::LaunchSwitch(const Game& g) {
    const QString file = g.SwitchFile();
    if (!QFileInfo::exists(file)) {
        Flash(QStringLiteral("Spelfilen för %1 hittades inte: %2").arg(g.name, file),
              QColor(0xff, 0x6b, 0x6b));
        return;
    }
    run = std::make_unique<Running>();
    run->game = g;
    run->is_switch = true;
    run->start_ms = NowMs();
    run->limit_minutes = g.session_minutes >= 0 ? g.session_minutes : cfg.s.session_minutes;
    run->save_kind = int(Saves::Kind::Files);
    state = State::Switch;
    setVisible(false); // Witch visar sin laddningsbild och sedan spelet
    host.boot_switch(file);
    if (!host.emu_running()) {
        run.reset();
        state = State::Menu;
        setVisible(true);
        setFocus();
        Flash(QStringLiteral("%1 kunde inte startas.").arg(g.name), QColor(0xff, 0x6b, 0x6b));
    }
}

void KioskWidget::LaunchPc(Game g) {
    const Game original = g;
    // genvägar: ta reda på vilket program den startar, så att kiosken ser när spelet stängs
    if (g.process.isEmpty() && g.path.toLower().endsWith(QStringLiteral(".lnk"))) {
        const QString target = Win::LnkTarget(ExpandEnv(g.path));
        if (target.toLower().endsWith(QStringLiteral(".exe"))) {
            g.process = QFileInfo(target).fileName();
            cfg.SetGameField(g, QStringLiteral("process"), g.process);
            cfg.games[size_t(selected)].process = g.process;
        }
    }
    // retrospel i VICE eller RetroArch: starta emulatorn så att kiosken kan spara läget
    int save_kind = g.savedir.isEmpty() ? int(Saves::Kind::None) : int(Saves::Kind::Files);
    {
        QString exe = ExpandEnv(g.path), lnk_args, lnk_dir;
        if (exe.toLower().endsWith(QStringLiteral(".lnk"))) {
            exe = Win::LnkTarget(exe, &lnk_args, &lnk_dir);
        }
        const bool vice = Saves::IsVice(exe), ra = Saves::IsRetroArch(exe);
        if (vice || ra) {
            QStringList args = vice ? Saves::ViceArgs() : Saves::RetroArchArgs(cfg.folder);
            static const QRegularExpression split(QStringLiteral("\"([^\"]*)\"|(\\S+)"));
            auto it = split.globalMatch(lnk_args);
            while (it.hasNext()) {
                const auto m = it.next();
                args << (m.captured(1).isEmpty() ? m.captured(2) : m.captured(1));
            }
            args += g.args;
            g.path = exe;
            g.args = args;
            if (!lnk_dir.isEmpty()) {
                g.workdir = lnk_dir;
            }
            if (g.process.isEmpty()) {
                g.process = QFileInfo(exe).fileName();
            }
            save_kind = vice ? int(Saves::Kind::Vice) : int(Saves::Kind::RetroArch);
        }
    }
    const QString folder = Win::GameFolder(g);
    const QSet<quint32> already =
        (g.process.isEmpty() && folder.isEmpty()) ? QSet<quint32>{} : Win::GamePids(g.process, folder, 0);
    quint32 pid = 0;
    if (already.isEmpty()) {
        QString err;
        pid = Win::Launch(g, &err);
        if (!err.isEmpty()) {
            Flash(err, QColor(0xff, 0x6b, 0x6b));
            return;
        }
    }
    run = std::make_unique<Running>();
    run->game = original;
    run->start_ms = NowMs();
    run->root_pid = pid;
    run->process = g.process;
    run->folder = folder;
    run->seen = !already.isEmpty();
    run->limit_minutes = g.session_minutes >= 0 ? g.session_minutes : cfg.s.session_minutes;
    run->save_kind = save_kind;
    state = State::Pc;
    cover_title = QStringLiteral("Startar %1 …").arg(g.name);
    cover_sub = QStringLiteral("Spelet visas strax.");
    LowerWindow(); // kiosken ligger kvar bakom spelet, så att skrivbordet aldrig syns
    if (!already.isEmpty()) {
        Win::RestoreWindows(already);
    }
    update();
}

QSet<quint32> KioskWidget::RunningPids() const {
    if (!run || run->is_switch) {
        return {};
    }
    return Win::GamePids(run->process, run->folder, run->root_pid);
}

bool KioskWidget::Tracked() const {
    return run && (run->is_switch || !run->process.isEmpty() || !run->folder.isEmpty() ||
                   run->root_pid != 0);
}

void KioskWidget::Watch() {
    if (!run || run->closing) {
        return;
    }
    const qint64 elapsed = NowMs() - run->start_ms;
    if (!run->is_switch && Tracked()) {
        const QSet<quint32> pids = RunningPids();
        if (!pids.isEmpty()) {
            if (!run->seen || (state == State::Pc && elapsed < 20000 && Win::IsForeground(WindowHandle()))) {
                Win::RestoreWindows(pids); // spelet fram, framför kiosken
            }
            if (!run->seen) {
                cover_title = QStringLiteral("%1 körs").arg(run->game.name);
                cover_sub = QStringLiteral("Tryck på Xbox-knappen för menyn.");
                update();
            }
            run->seen = true;
        } else if (run->seen || elapsed > qint64(cfg.s.startup_grace_seconds * 1000)) {
            Finish(QStringLiteral("spelare"));
            return;
        }
    }
    if (run->limit_minutes > 0 && elapsed >= qint64(run->limit_minutes * 60000)) {
        CloseRunning(QStringLiteral("tidsgräns"));
    }
}

void KioskWidget::CloseRunning(const QString& reason) {
    if (!run || run->closing) {
        return;
    }
    run->closing = true;
    run->close_reason = reason;
    if (run->is_switch) {
        cover_title = QStringLiteral("Avslutar %1 …").arg(run->game.name);
        cover_sub.clear();
        state = State::Stopping;
        host.show_emu_menus(false);
        host.show_render(false);
        setVisible(true);
        update();
        host.stop_emu(); // Witch meddelar OnEmulationStopped när spelet har stängts
        return;
    }
    if (!Tracked()) {
        Finish(reason);
        return;
    }
    if (state == State::Paused) {
        Flash(QStringLiteral("Stänger %1 …").arg(run->game.name));
    }
    Win::PostClose(RunningPids());
    QTimer::singleShot(3000, this, [this] {
        if (!run) {
            return;
        }
        const auto left = RunningPids();
        if (!left.isEmpty()) {
            Win::Terminate(left);
        }
        QTimer::singleShot(700, this, [this] {
            if (!run) {
                return;
            }
            if (RunningPids().isEmpty()) {
                Finish(run->close_reason);
                return;
            }
            run->closing = false;
            if (state != State::Paused) {
                ShowPause();
            }
            Flash(QStringLiteral("%1 kunde inte stängas. Det körs kanske som administratör.")
                      .arg(run->game.name),
                  QColor(0xff, 0x6b, 0x6b));
        });
    });
}

void KioskWidget::Finish(const QString& reason) {
    if (pending_load && reason == QStringLiteral("ladda")) { // lägg tillbaka sparningen och starta om
        auto pl = std::move(pending_load);
        if (run) {
            cfg.LogSession(run->game, run->start_ms, NowMs(), reason);
            run.reset();
        }
        QString err;
        const bool ok = Saves::Restore(pl->entry, pl->game.IsSwitch() ? host.nand_dir() : QString{}, &err);
        state = State::Menu;
        setVisible(true);
        if (!ok) {
            BringFront();
            Flash(err, QColor(0xff, 0x6b, 0x6b));
            return;
        }
        pl->game.IsSwitch() ? LaunchSwitch(pl->game) : LaunchPc(pl->game);
        return;
    }
    pending_load.reset();
    const bool was_running = bool(run);
    if (was_running && display_changed) {
        ApplyDisplay(); // ett spel kan ha bytt upplösning
    }
    if (run) {
        cfg.LogSession(run->game, run->start_ms, NowMs(), reason);
        run.reset();
        stats = cfg.ReadStats();
    }
    if (pointer_override) {
        pad.Release();
        pointer_override = false;
    }
    state = State::Menu;
    setVisible(true);
    BringFront();
    if (reason == QStringLiteral("tidsgräns")) {
        Flash(QStringLiteral("Tiden för spelpasset är slut. Välj ett nytt spel för att fortsätta."),
              QColor(0xff, 0xcc, 0x33));
    } else if (was_running) {
        message.clear();
    }
    update();
}

void KioskWidget::OnEmulationStopped() {
    host.show_emu_menus(false);
    if (run && run->is_switch) {
        Finish(run->closing ? run->close_reason : QStringLiteral("spelare"));
        return;
    }
    state = State::Menu;
    setVisible(true);
    BringFront();
}

void KioskWidget::OnExternalBoot() {
    if (run) {
        return;
    }
    if (pointer_override) { // startat från Witch-menyerna
        pad.Release();
        pointer_override = false;
        host.show_emu_menus(false);
    }
    run = std::make_unique<Running>();
    run->game.name = QStringLiteral("Switch-spel");
    run->is_switch = true;
    run->start_ms = NowMs();
    state = State::Switch;
    setVisible(false);
}

// ------------------------------------------------------------------ paus och Witchs menyer

void KioskWidget::ShowPause() {
    if (!run) {
        return;
    }
    state = State::Paused;
    pause_focus = 0;
    if (run->is_switch) {
        host.pause_emu();
        host.show_render(false);
        setVisible(true);
        setFocus();
    } else {
        BringFront(); // kiosken överst, spelet ligger kvar bakom
    }
    update();
}

void KioskWidget::Resume() {
    if (!run) {
        state = State::Menu;
        update();
        return;
    }
    if (run->is_switch) {
        state = State::Switch;
        setVisible(false);
        host.show_render(true);
        host.resume_emu();
    } else {
        state = State::Pc;
        LowerWindow();
        Win::RestoreWindows(RunningPids());
        update();
    }
}

void KioskWidget::OpenEmuMenus() {
    if (!run || !run->is_switch) {
        return;
    }
    state = State::EmuMenus;
    setVisible(false);
    host.show_render(true);
    host.show_emu_menus(true); // spelet är fortfarande pausat; Emulering → Fortsätt i menyn
    pointer_override = true;
}

void KioskWidget::LeaveEmuMenus() {
    pad.Release();
    pointer_override = false;
    host.show_emu_menus(false);
    if (!run) { // menyerna öppnades från kioskmenyn
        state = State::Menu;
        message.clear();
        setFocus();
        update();
        return;
    }
    state = State::Switch;
    host.resume_emu();
    Win::ParkCursor();
}

// ------------------------------------------------------------------ fönstret

void KioskWidget::LowerWindow() {
    Win::SetTopmost(WindowHandle(), false); // fönstret döljs aldrig: det är bakgrunden bakom spelet
}

void KioskWidget::BringFront() {
    QWidget* w = window();
    w->show();
    host.enter_fullscreen();
    if (cfg.s.always_on_top) {
        Win::SetTopmost(WindowHandle(), true);
    }
    Win::ForceForeground(WindowHandle());
    w->activateWindow();
    w->raise();
    setFocus();
    // Windows låter ibland spelet ta tillbaka skärmen: försök igen en stund
    for (const int ms : {300, 900}) {
        QTimer::singleShot(ms, this, [this] {
            if (state == State::Menu || state == State::Paused || state == State::Pin) {
                Win::ForceForeground(WindowHandle());
            }
        });
    }
}

// ------------------------------------------------------------------ PIN

void KioskWidget::AskExit() {
    if (cfg.s.exit_requires_pin) {
        AskPin(QStringLiteral("quit"));
        return;
    }
    AskConfirm(QStringLiteral("quit")); // fråga alltid först: ett knapptryck ska aldrig stänga kiosken
}

void KioskWidget::AskConfirm(const QString& action) {
    confirm_action = action;
    state = State::Confirm;
    confirm_focus = 1; // Avbryt är förvalt
    update();
}

void KioskWidget::AskPin(const QString& action) {
    pin_action = action;
    header_focus = -1;
    pin_return = state;
    state = State::Pin;
    pin_text.clear();
    pin_error.clear();
    pin_focus = 0;
    update();
}

void KioskWidget::PinPress(const QString& key) {
    if (key == QStringLiteral("cancel")) {
        state = pin_return;
    } else if (key == QStringLiteral("ok")) {
        if (pin_text == cfg.s.admin_pin) {
            state = State::Menu;
            pin_text.clear();
            RunAction(pin_action);
            return;
        }
        pin_error = QStringLiteral("Fel PIN-kod");
        pin_text.clear();
    } else if (key == QStringLiteral("C")) {
        pin_text.clear();
    } else if (key == QStringLiteral("⌫")) {
        pin_text.chop(1);
    } else if (pin_text.size() < 12) {
        pin_text += key;
        pin_error.clear();
    }
    update();
}

void KioskWidget::RunAction(const QString& action) {
    if (action == QStringLiteral("quit")) {
        host.quit();
    } else if (action == QStringLiteral("settings")) {
        OpenSettings();
    } else if (action == QStringLiteral("add")) {
        OpenAddGame();
    } else if (action == QStringLiteral("witch")) {
        OpenWitchMenus();
    }
    update();
}

void KioskWidget::OpenSettings() {
    if (run) {
        return;
    }
    state = State::Dialog;
    header_focus = -1;
    pointer_override = true; // kontrollen styr muspekaren i fönstret
    UpdateCursor(false);
    SettingsDialog d(cfg, window());
    const int result = d.exec();
    pad.Release();
    pointer_override = false;
    state = State::Menu;
    if (d.QuitRequested()) {
        host.quit();
        return;
    }
    if (result == QDialog::Accepted) {
        const QString old_res = cfg.s.display_resolution;
        const int old_hz = cfg.s.display_refresh;
        LoadConfig();
        ApplySettings();
        Flash(QStringLiteral("Inställningarna är sparade."));
        if (old_res != cfg.s.display_resolution || old_hz != cfg.s.display_refresh) {
            ApplyDisplay();
            // som i Windows: godkänn inom 15 sekunder, annars tillbaka
            QMessageBox box(QMessageBox::Question, QStringLiteral("Skärm"),
                            QStringLiteral("Vill du behålla den nya upplösningen?\nDen återställs om "
                                           "15 sekunder om du inte svarar."),
                            QMessageBox::Yes | QMessageBox::No, window());
            box.setDefaultButton(QMessageBox::No);
            QTimer::singleShot(15000, &box, [&box] { box.done(QMessageBox::No); });
            pointer_override = true;
            state = State::Dialog;
            const int keep = box.exec();
            pad.Release();
            pointer_override = false;
            state = State::Menu;
            if (keep != QMessageBox::Yes) {
                QJsonObject st = cfg.raw.value(QStringLiteral("settings")).toObject();
                st.insert(QStringLiteral("display_resolution"), old_res);
                st.insert(QStringLiteral("display_refresh"), old_hz);
                cfg.raw.insert(QStringLiteral("settings"), st);
                cfg.Save();
                LoadConfig();
                ApplyDisplay();
                Flash(QStringLiteral("Skärmen är återställd."));
            }
        }
    }
    setFocus();
    update();
}

void KioskWidget::OpenAddGame() {
    if (run) {
        return;
    }
    state = State::Dialog;
    header_focus = -1;
    pointer_override = true;
    UpdateCursor(false);
    GameDialog d(QJsonObject{}, cfg.raw.value(QStringLiteral("settings")).toObject(), window());
    const int result = d.exec();
    pad.Release();
    pointer_override = false;
    state = State::Menu;
    if (result == QDialog::Accepted) {
        QJsonArray arr = cfg.raw.value(QStringLiteral("games")).toArray();
        arr.append(d.Result());
        cfg.raw.insert(QStringLiteral("games"), arr);
        cfg.Save();
        const QString name = d.Result().value(QStringLiteral("name")).toString();
        LoadConfig();
        for (int i = 0; i < int(cfg.games.size()); ++i) {
            if (cfg.games[size_t(i)].name == name) {
                Select(i);
            }
        }
        Flash(QStringLiteral("”%1” har lagts till.").arg(name));
    }
    setFocus();
    update();
}

void KioskWidget::OpenWitchMenus() {
    if (run) {
        return;
    }
    state = State::EmuMenus;
    header_focus = -1;
    pointer_override = true;
    UpdateCursor(false);
    host.show_emu_menus(true);
    Flash(QStringLiteral("Witch-menyerna visas högst upp. Xbox-knappen eller ☰ stänger dem."));
}

void KioskWidget::Activate(const QString& id) {
    if (id == QStringLiteral("exit")) {
        AskExit();
    } else if (id == QStringLiteral("settings")) {
        cfg.s.settings_requires_pin ? AskPin(id) : OpenSettings();
    } else if (id == QStringLiteral("add")) {
        cfg.s.add_requires_pin ? AskPin(id) : OpenAddGame();
    } else if (id == QStringLiteral("witch")) {
        cfg.s.settings_requires_pin ? AskPin(id) : OpenWitchMenus();
    } else if (id == QStringLiteral("confirm:quit")) {
        state = State::Menu;
        host.quit();
    } else if (id == QStringLiteral("confirm:cancel")) {
        state = confirm_action == QStringLiteral("close")  ? State::Paused
                : confirm_action == QStringLiteral("load") ? State::SaveList
                                                           : State::Menu;
        update();
    } else if (id == QStringLiteral("resume")) {
        Resume();
    } else if (id == QStringLiteral("close")) {
        AskConfirm(QStringLiteral("close"));
    } else if (id == QStringLiteral("confirm:close")) {
        state = State::Paused;
        Tracked() ? CloseRunning(QStringLiteral("stängd i kiosken"))
                  : Finish(QStringLiteral("stängd i kiosken"));
    } else if (id == QStringLiteral("emu")) {
        OpenEmuMenus();
    } else if (id == QStringLiteral("save")) {
        SaveNow();
    } else if (id == QStringLiteral("load")) {
        OpenLoadList();
    } else if (id.startsWith(QStringLiteral("entry:"))) {
        list_focus = id.mid(6).toInt();
        AskConfirm(QStringLiteral("load"));
    } else if (id == QStringLiteral("confirm:load")) {
        LoadChosen();
    } else if (id == QStringLiteral("list:back")) {
        state = State::Paused;
        update();
    } else if (id.startsWith(QStringLiteral("pin:"))) {
        PinPress(id.mid(4));
    }
}

void KioskWidget::Flash(const QString& text, const QColor& color) {
    message = text;
    message_color = color.isValid() ? color : cfg.s.theme.accent;
    message_timer.start(8000);
    update();
}

// ------------------------------------------------------------------ inmatning

void KioskWidget::PollPad() {
    const bool active = state == State::Menu || state == State::Paused || state == State::Pin ||
                        state == State::Confirm || state == State::EmuMenus ||
                        state == State::Dialog || state == State::SaveList;
    const bool pointer = pointer_override || (cfg.s.pad_pointer && state == State::Menu);
    const QStringList ev = pad.Poll(active, pointer);
    if (!ev.isEmpty()) {
        // Köas, så att fönster som öppnas av en knapptryckning (inställningar, spel, frågor) inte
        // stoppar kontrollen: Qt kör aldrig samma timer igen medan den fortfarande arbetar.
        QMetaObject::invokeMethod(this, [this, ev] { HandleEvents(ev); }, Qt::QueuedConnection);
    }
}

void KioskWidget::HandleEvents(const QStringList& ev) {
    const auto has = [&ev](const char* name) { return ev.contains(QLatin1String(name)); };
    if (has("guide") || has("back_combo")) {
        switch (state) {
        case State::Pc:
        case State::Switch:
            // Xbox-knappen stänger aldrig något själv: den visar menyn, som frågar först
            if (!(cfg.s.guide_action == QStringLiteral("Av") && has("guide"))) {
                ShowPause();
            }
            break;
        case State::Paused:
            Resume();
            break;
        case State::EmuMenus:
            LeaveEmuMenus();
            break;
        case State::Menu:
            break;
        default:
            break;
        }
        return;
    }
    if (has("nav")) {
        UpdateCursor(true);
    }
    if (state == State::EmuMenus && !run && has("menu")) {
        LeaveEmuMenus();
        return;
    }
    if (state == State::Menu && header_focus >= 0) { // knapparna i rubrikraden
        const int n = int(header_ids.size());
        if (n == 0 || has("b") || has("view") || has("down")) {
            header_focus = -1;
        } else if (has("left")) {
            header_focus = (header_focus + n - 1) % n;
        } else if (has("right")) {
            header_focus = (header_focus + 1) % n;
        } else if (has("a")) {
            const QString id = header_ids[std::min(header_focus, n - 1)];
            header_focus = -1;
            Activate(id);
            return;
        }
        update();
        return;
    }
    switch (state) {
    case State::Menu:
        for (const auto& e : ev) {
            if (e == QStringLiteral("up") || e == QStringLiteral("down") ||
                e == QStringLiteral("left") || e == QStringLiteral("right")) {
                Nav(e);
            } else if (e == QStringLiteral("a") || e == QStringLiteral("menu")) {
                Launch(selected);
                return;
            } else if (e == QStringLiteral("lb") || e == QStringLiteral("rb")) {
                ChangeColumns(e == QStringLiteral("rb") ? 1 : -1);
                return;
            } else if (e == QStringLiteral("view")) {
                header_focus = header_ids.isEmpty() ? -1 : 0;
                update();
                return;
            }
        }
        break;
    case State::Paused: {
        const QStringList ids = PauseIds();
        const int n = int(ids.size());
        if (has("left") || has("up")) {
            pause_focus = (pause_focus + n - 1) % n;
        } else if (has("right") || has("down")) {
            pause_focus = (pause_focus + 1) % n;
        } else if (has("a")) {
            Activate(ids[std::min(pause_focus, n - 1)]);
            return;
        } else if (has("b")) {
            Resume();
            return;
        } else if (has("y")) {
            AskConfirm(QStringLiteral("close"));
            return;
        } else if ((has("x") || has("menu")) && run && run->is_switch) {
            OpenEmuMenus();
            return;
        }
        update();
        break;
    }
    case State::SaveList: {
        const int n = int(load_entries.size());
        if (has("up") && n) {
            list_focus = (list_focus + n - 1) % n;
        } else if (has("down") && n) {
            list_focus = (list_focus + 1) % n;
        } else if (has("a") && n) {
            AskConfirm(QStringLiteral("load"));
            return;
        } else if (has("b")) {
            state = State::Paused;
        }
        update();
        break;
    }
    case State::Confirm:
        if (has("left") || has("right")) {
            confirm_focus = 1 - confirm_focus;
        } else if (has("a")) {
            Activate(confirm_focus == 0 ? QStringLiteral("confirm:") + confirm_action
                                        : QStringLiteral("confirm:cancel"));
            return;
        } else if (has("b") || has("view")) {
            Activate(QStringLiteral("confirm:cancel"));
            return;
        }
        update();
        break;
    case State::Pin: {
        // tangentbordet: 4 rader × 3 och sist OK / Avbryt
        int row = pin_focus < 12 ? pin_focus / 3 : 4;
        int col = pin_focus < 12 ? pin_focus % 3 : pin_focus - 12;
        if (has("up")) {
            row = std::max(0, row - 1);
        } else if (has("down")) {
            row = std::min(4, row + 1);
        } else if (has("left")) {
            col = std::max(0, col - 1);
        } else if (has("right")) {
            col = std::min(row == 4 ? 1 : 2, col + 1);
        } else if (has("a")) {
            PinPress(kPinKeys[pin_focus]);
            return;
        } else if (has("b")) {
            PinPress(QStringLiteral("cancel"));
            return;
        }
        if (row == 4) {
            pin_focus = 12 + std::min(col, 1);
        } else {
            pin_focus = row * 3 + std::min(col, 2);
        }
        update();
        break;
    }
    default:
        break;
    }
}

void KioskWidget::keyPressEvent(QKeyEvent* event) {
    UpdateCursor(true);
    const int k = event->key();
    if (k == Qt::Key_F12 && (event->modifiers() & Qt::ControlModifier) &&
        (event->modifiers() & Qt::ShiftModifier) && state == State::Menu) {
        Activate(QStringLiteral("settings"));
        return;
    }
    switch (state) {
    case State::Menu:
        if (k == Qt::Key_Left) {
            Nav(QStringLiteral("left"));
        } else if (k == Qt::Key_Right) {
            Nav(QStringLiteral("right"));
        } else if (k == Qt::Key_Up) {
            Nav(QStringLiteral("up"));
        } else if (k == Qt::Key_Down) {
            Nav(QStringLiteral("down"));
        } else if (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Space) {
            Launch(selected);
        } else if (k == Qt::Key_Plus) {
            ChangeColumns(1);
        } else if (k == Qt::Key_Minus) {
            ChangeColumns(-1);
        }
        break;
    case State::Paused:
        if (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Space || k == Qt::Key_Escape) {
            Resume();
        }
        break;
    case State::Confirm:
        if (k == Qt::Key_Left || k == Qt::Key_Right) {
            confirm_focus = 1 - confirm_focus;
            update();
        } else if (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Space) {
            Activate(confirm_focus == 0 ? QStringLiteral("confirm:") + confirm_action
                                        : QStringLiteral("confirm:cancel"));
        } else if (k == Qt::Key_Escape) {
            Activate(QStringLiteral("confirm:cancel"));
        }
        break;
    case State::Pin:
        if (k >= Qt::Key_0 && k <= Qt::Key_9) {
            PinPress(QString::number(k - Qt::Key_0));
        } else if (k == Qt::Key_Backspace) {
            PinPress(QStringLiteral("⌫"));
        } else if (k == Qt::Key_Return || k == Qt::Key_Enter) {
            PinPress(QStringLiteral("ok"));
        } else if (k == Qt::Key_Escape) {
            PinPress(QStringLiteral("cancel"));
        }
        break;
    default:
        break;
    }
}

void KioskWidget::mousePressEvent(QMouseEvent* event) {
    UpdateCursor(false);
    const QPoint pos = event->position().toPoint();
    for (const auto& b : buttons) {
        if (b.rect.contains(pos)) {
            Activate(b.id);
            return;
        }
    }
    if (state != State::Menu) {
        return;
    }
    const Layout l = ComputeLayout();
    if (!l.grid.contains(pos)) {
        return;
    }
    if (cfg.s.layout == QStringLiteral("Karusell")) {
        for (const auto& [i, r] : CarouselRects(l)) {
            if (r.contains(pos)) {
                i == selected ? Launch(i) : Select(i);
                return;
            }
        }
        return;
    }
    if (cfg.s.layout == QStringLiteral("Lista")) {
        if (!ListArea(l).contains(pos)) {
            return;
        }
        for (int i = 0; i < int(cfg.games.size()); ++i) {
            if (ListRow(l, i).contains(pos)) {
                i == selected ? Launch(i) : Select(i);
                return;
            }
        }
        return;
    }
    for (int i = 0; i < int(cfg.games.size()); ++i) {
        if (TileRect(l, i).contains(pos)) {
            Launch(i);
            return;
        }
    }
}

void KioskWidget::mouseMoveEvent(QMouseEvent*) {
    UpdateCursor(false);
}

void KioskWidget::wheelEvent(QWheelEvent* event) {
    if (state != State::Menu) {
        return;
    }
    if (cfg.s.layout == QStringLiteral("Karusell")) {
        Select(selected + (event->angleDelta().y() < 0 ? 1 : -1));
        return;
    }
    const Layout l = ComputeLayout();
    if (cfg.s.layout == QStringLiteral("Lista")) {
        const int row_h = int(58 * cfg.s.text_scale) + 6;
        const int content = int(40 * cfg.s.text_scale) + 6 + int(cfg.games.size()) * row_h + 16;
        scroll_y = std::clamp(scroll_y - event->angleDelta().y(), 0,
                              std::max(0, content - ListArea(l).height()));
        update();
        return;
    }
    scroll_y = std::clamp(scroll_y - event->angleDelta().y(), 0,
                        std::max(0, l.content_h - l.grid.height()));
    update();
}

void KioskWidget::resizeEvent(QResizeEvent*) {
    EnsureVisible();
}

void KioskWidget::showEvent(QShowEvent*) {
    setFocus();
}

void KioskWidget::UpdateCursor(bool from_pad) {
    if (from_pad && !cursor_hidden && !(cfg.s.pad_pointer || pointer_override)) {
        setCursor(Qt::BlankCursor);
        cursor_hidden = true;
    } else if (!from_pad && cursor_hidden) {
        unsetCursor();
        cursor_hidden = false;
    }
}

void KioskWidget::Select(int index) {
    if (cfg.games.empty()) {
        return;
    }
    selected = std::clamp(index, 0, int(cfg.games.size()) - 1);
    EnsureVisible();
    update();
}

void KioskWidget::Nav(const QString& dir) {
    const bool horizontal = dir == QStringLiteral("left") || dir == QStringLiteral("right");
    const int step = (dir == QStringLiteral("left") || dir == QStringLiteral("up")) ? -1 : 1;
    if (cfg.s.layout == QStringLiteral("Karusell")) {
        if (horizontal) {
            Select(selected + step);
        } else if (dir == QStringLiteral("up")) {
            header_focus = header_ids.isEmpty() ? -1 : 0;
            update();
        }
        return;
    }
    if (cfg.s.layout == QStringLiteral("Lista")) {
        if (!horizontal) {
            Select(selected + step);
        }
        return;
    }
    const int c = std::max(1, cfg.s.columns);
    if (dir == QStringLiteral("left")) {
        Select(selected - 1);
    } else if (dir == QStringLiteral("right")) {
        Select(selected + 1);
    } else if (dir == QStringLiteral("up")) {
        Select(selected - c);
    } else {
        Select(selected + c);
    }
}

void KioskWidget::ChangeColumns(int delta) {
    const int n = std::clamp(cfg.s.columns + delta, 1, 12);
    if (n == cfg.s.columns) {
        return;
    }
    cfg.s.columns = n;
    QJsonObject st = cfg.raw.value(QStringLiteral("settings")).toObject();
    st.insert(QStringLiteral("columns"), n);
    cfg.raw.insert(QStringLiteral("settings"), st);
    cfg.Save();
    EnsureVisible();
    Flash(QStringLiteral("%1 spel per rad").arg(n));
}

void KioskWidget::EnsureVisible() {
    if (cfg.games.empty()) {
        scroll_y = 0;
        return;
    }
    const Layout l = ComputeLayout();
    if (cfg.s.layout == QStringLiteral("Karusell")) {
        scroll_y = 0;
        return;
    }
    if (cfg.s.layout == QStringLiteral("Lista")) {
        const QRect area = ListArea(l);
        const int head = int(40 * cfg.s.text_scale);
        const QRect r = ListRow(l, selected);
        if (r.top() < area.top() + head) {
            scroll_y -= area.top() + head - r.top();
        } else if (r.bottom() > area.bottom() - 8) {
            scroll_y += r.bottom() - (area.bottom() - 8);
        }
        const int row_h = int(58 * cfg.s.text_scale) + 6;
        const int content = head + 6 + int(cfg.games.size()) * row_h + 16;
        scroll_y = std::clamp(scroll_y, 0, std::max(0, content - area.height()));
        return;
    }
    const QRect r = TileRect(l, selected);
    if (r.top() < l.grid.top() + l.margin) {
        scroll_y -= l.grid.top() + l.margin - r.top();
    } else if (r.bottom() > l.grid.bottom() - l.margin) {
        scroll_y += r.bottom() - (l.grid.bottom() - l.margin);
    }
    scroll_y = std::clamp(scroll_y, 0, std::max(0, l.content_h - l.grid.height()));
}

// ------------------------------------------------------------------ ritning

KioskWidget::Layout KioskWidget::ComputeLayout() const {
    Layout l;
    const int W = width(), H = height();
    const double sc = cfg.s.text_scale;
    const int header_h = std::max(56, int(H * 0.09));
    const int footer_h = int(40 * sc);
    l.header = QRect(0, 0, W, header_h);
    l.footer = QRect(0, H - footer_h, W, footer_h);
    l.grid = QRect(0, header_h, W, H - header_h - footer_h);
    l.cols = std::max(1, cfg.s.columns);
    const double ns = l.cols > 6 ? 0.8 : l.cols > 4 ? 0.9 : 1.0;
    const int fluid = std::clamp(int(W * 0.022), 14, 36);
    l.gap = l.cols > 6 ? 12 : l.cols > 4 ? 20 : fluid;
    l.margin = l.cols > 6 ? 14 : fluid;
    l.tile_w = std::max(40, (W - 2 * l.margin - l.gap * (l.cols - 1)) / l.cols);
    const double name_px = std::clamp(W * 0.012, 11.0, 15.0) * sc * ns;
    l.name_h = cfg.s.show_names ? int(name_px * 1.5) + 8 : 0;
    l.img_h = (l.tile_w - 16) * 9 / 16;
    l.tile_h = 8 + l.img_h + l.name_h + 10;
    l.x0 = 0;
    if (cfg.s.rows > 0) { // krymp rutorna så att så många rader syns utan att skrolla
        const int avail = l.grid.height() - 2 * l.margin - l.gap * (cfg.s.rows - 1);
        const int th = avail / cfg.s.rows;
        if (l.tile_h > th && th > l.name_h + 40) {
            l.img_h = th - l.name_h - 18;
            l.tile_w = l.img_h * 16 / 9 + 16;
            l.tile_h = th;
            const int used = l.cols * l.tile_w + (l.cols - 1) * l.gap;
            l.x0 = (W - 2 * l.margin - used) / 2;
        }
    }
    const int nrows = (int(cfg.games.size()) + l.cols - 1) / l.cols;
    l.content_h = 2 * l.margin + nrows * l.tile_h + std::max(0, nrows - 1) * l.gap;
    return l;
}

QRect KioskWidget::TileRect(const Layout& l, int index) const {
    const int r = index / l.cols, c = index % l.cols;
    return QRect(l.x0 + l.margin + c * (l.tile_w + l.gap),
                 l.grid.top() + l.margin + r * (l.tile_h + l.gap) - scroll_y, l.tile_w, l.tile_h);
}

const QPixmap& KioskWidget::Image(const QString& path) {
    auto it = images.find(path);
    if (it == images.end()) {
        QPixmap pm;
        if (!path.isEmpty() && QFileInfo::exists(path)) {
            pm.load(path);
            if (pm.width() > 1920) {
                pm = pm.scaledToWidth(1920, Qt::SmoothTransformation);
            }
        }
        it = images.insert(path, pm);
    }
    return it.value();
}

QFont KioskWidget::Font(double px, bool bold) const {
    QFont f(cfg.s.font_family);
    f.setPixelSize(std::max(1, int(px)));
    f.setBold(bold);
    return f;
}

void KioskWidget::DrawBackground(QPainter& p) {
    const Theme& t = cfg.s.theme;
    const QRect r = rect();
    if ((cfg.s.fanart_bg || cfg.s.layout == QStringLiteral("Karusell")) && !cfg.games.empty() &&
        state != State::Starting &&
        state != State::Stopping) {
        const Game& g = cfg.games[size_t(selected)];
        const QPixmap& fan = Image(g.fanart.isEmpty() ? g.image : g.fanart);
        if (!fan.isNull()) {
            p.fillRect(r, t.bg);
            p.drawPixmap(Fit(fan.size(), r, true), fan);
            return;
        }
    }
    if (cfg.s.bg_mode == QStringLiteral("Bild") && !cfg.s.background_image.isEmpty()) {
        const QPixmap& bg = Image(cfg.s.background_image);
        if (!bg.isNull()) {
            p.fillRect(r, t.bg);
            p.drawPixmap(Fit(bg.size(), r, cfg.s.background_fit != QStringLiteral("Centrera")), bg);
            return;
        }
    }
    if (cfg.s.bg_mode == QStringLiteral("Toning")) {
        QLinearGradient grad(r.topLeft(), r.bottomLeft());
        grad.setColorAt(0, t.bg);
        grad.setColorAt(1, t.bg2);
        p.fillRect(r, grad);
    } else {
        p.fillRect(r, t.bg);
    }
}

QRect KioskWidget::DrawButton(QPainter& p, const QRect& r, const QString& text, const QString& id,
                              bool primary, bool danger) {
    const Theme& t = cfg.s.theme;
    QColor bg = primary ? t.accent : t.tile;
    QColor fg = primary ? QColor(Qt::white) : t.tile_text;
    if (danger) {
        bg = primary ? QColor(0xc0, 0x39, 0x2b) : QColor(0x3a, 0x20, 0x26);
        fg = primary ? QColor(Qt::white) : QColor(0xff, 0xb3, 0xb3);
    }
    p.fillRect(r, bg);
    p.setPen(fg);
    p.drawText(r, Qt::AlignCenter, text);
    buttons.append({r, id});
    return r;
}

void KioskWidget::DrawHeader(QPainter& p, const Layout& l) {
    const Theme& t = cfg.s.theme;
    const double sc = cfg.s.text_scale;
    p.fillRect(l.header, t.header);
    const int pad_x = std::clamp(int(width() * 0.025), 14, 40);
    int x = pad_x;
    p.setPen(t.tile_text);
    p.setFont(Font(std::clamp(width() * 0.022, 18.0, 28.0) * sc, true));
    const int tw = p.fontMetrics().horizontalAdvance(cfg.s.title);
    p.drawText(QRect(x, l.header.top(), tw + 4, l.header.height()), Qt::AlignVCenter, cfg.s.title);
    x += tw + 16;
    p.setPen(t.muted);
    p.setFont(Font(std::clamp(width() * 0.011, 12.0, 14.0) * sc));
    p.drawText(QRect(x, l.header.top(), width() / 2, l.header.height()), Qt::AlignVCenter,
               cfg.s.subtitle);

    int right = width() - pad_x;
    if (cfg.s.show_clock) {
        p.setPen(t.tile_text);
        p.setFont(Font(std::clamp(width() * 0.019, 18.0, 24.0) * sc));
        const QString clock = QTime::currentTime().toString(QStringLiteral("HH:mm"));
        const int cw = p.fontMetrics().horizontalAdvance(clock);
        p.drawText(QRect(right - cw, l.header.top(), cw + 2, l.header.height()), Qt::AlignVCenter,
                   clock);
        right -= cw + 20;
    }
    struct HeaderButton {
        QString id, label;
        bool danger;
    };
    std::vector<HeaderButton> hb;
    if (cfg.s.add_button) {
        hb.push_back({QStringLiteral("add"), QStringLiteral("＋  Lägg till spel"), false});
    }
    if (cfg.s.settings_button) {
        hb.push_back({QStringLiteral("settings"), QStringLiteral("⚙  Inställningar"), false});
        hb.push_back({QStringLiteral("witch"), QStringLiteral("☰  Witch"), false});
    }
    if (cfg.s.exit_button) {
        hb.push_back({QStringLiteral("exit"), QStringLiteral("⏻  Avsluta"), true});
    }
    header_ids.clear();
    for (const auto& b : hb) {
        header_ids << b.id;
    }
    p.setFont(Font(std::clamp(width() * 0.01, 12.0, 14.0) * sc, true));
    const int bh = std::max(38, int(l.header.height() * 0.55));
    for (int i = int(hb.size()) - 1; i >= 0; --i) {
        const auto& b = hb[size_t(i)];
        const int bw = p.fontMetrics().horizontalAdvance(b.label) + 28;
        const QRect r(right - bw, l.header.center().y() - bh / 2, bw, bh);
        const bool focused = state == State::Menu && header_focus == i;
        DrawButton(p, r, b.label, b.id, focused, b.danger);
        if (focused) {
            p.setPen(QPen(t.tile_text, 2));
            p.setBrush(Qt::NoBrush);
            p.drawRect(r.adjusted(-3, -3, 2, 2));
            p.setFont(Font(std::clamp(width() * 0.01, 12.0, 14.0) * sc, true));
        }
        right -= bw + 8;
    }
}

void KioskWidget::DrawGrid(QPainter& p, const Layout& l) {
    const Theme& t = cfg.s.theme;
    p.save();
    p.setClipRect(l.grid);
    if (cfg.games.empty()) {
        p.setPen(t.muted);
        p.setFont(Font(18 * cfg.s.text_scale));
        const QString text = cfg.error.isEmpty() ? QStringLiteral("Inga spel ännu.") : cfg.error;
        p.drawText(l.grid.adjusted(40, 0, -40, 0), Qt::AlignCenter | Qt::TextWordWrap, text);
        p.restore();
        return;
    }
    if (cfg.s.layout == QStringLiteral("Karusell")) {
        DrawCarousel(p, l);
        p.restore();
        return;
    }
    if (cfg.s.layout == QStringLiteral("Lista")) {
        DrawList(p, l);
        p.restore();
        return;
    }
    const double ns = l.cols > 6 ? 0.8 : l.cols > 4 ? 0.9 : 1.0;
    const QFont name_font =
        Font(std::clamp(width() * 0.012, 11.0, 15.0) * cfg.s.text_scale * ns, true);
    for (int i = 0; i < int(cfg.games.size()); ++i) {
        const QRect r = TileRect(l, i);
        if (r.bottom() < l.grid.top() || r.top() > l.grid.bottom()) {
            continue;
        }
        const Game& g = cfg.games[size_t(i)];
        const QColor own(g.color);
        p.fillRect(r, own.isValid() ? own : t.tile);
        const QRect img_r(r.x() + 8, r.y() + 8, r.width() - 16, l.img_h);
        const QPixmap& pm = Image(g.image);
        if (!pm.isNull()) {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawPixmap(Fit(pm.size(), img_r, false), pm);
        } else {
            p.setPen(t.accent);
            p.setFont(Font(std::min(64.0, img_r.width() * 0.28), true));
            p.drawText(img_r, Qt::AlignCenter, g.name.left(1).toUpper());
        }
        if (cfg.s.show_names) {
            p.setPen(t.tile_text);
            p.setFont(name_font);
            const QRect nr(r.x() + 6, img_r.bottom() + 4, r.width() - 12, l.name_h);
            p.drawText(nr, Qt::AlignHCenter | Qt::AlignTop,
                       p.fontMetrics().elidedText(g.name, Qt::ElideRight, nr.width()));
        }
        if (i == selected && state == State::Menu) {
            const int bw = cfg.s.tile_border;
            p.setPen(QPen(t.accent, bw));
            p.setBrush(Qt::NoBrush);
            p.drawRect(r.adjusted(bw / 2, bw / 2, -(bw + 1) / 2, -(bw + 1) / 2));
        }
    }
    p.restore();
}

QString KioskWidget::PlatformOf(const Game& g) const {
    if (g.IsSwitch()) {
        return QStringLiteral("Switch");
    }
    if (!g.system.isEmpty()) {
        return g.system.section(QStringLiteral("–"), -1).trimmed();
    }
    const QString p = g.path.toLower();
    return p.contains(QStringLiteral("steam"))        ? QStringLiteral("Steam")
           : p.contains(QStringLiteral("epicgames")) ? QStringLiteral("Epic")
                                                      : QStringLiteral("PC");
}

std::vector<std::pair<int, QRect>> KioskWidget::CarouselRects(const Layout& l) const {
    std::vector<std::pair<int, QRect>> out;
    const int n = std::max(1, cfg.s.columns);
    const int half = n / 2;
    const int count = 2 * half + 1;
    const double base = (width() - 24.0 * (count + 1)) / (count + 0.4);
    std::vector<int> widths;
    int total = 0;
    for (int k = -half; k <= half; ++k) {
        const int w = int(k == 0 ? base * 1.4 : base);
        widths.push_back(w);
        total += w;
    }
    total += 24 * (count - 1);
    int x = (width() - total) / 2;
    const int bottom = l.grid.bottom() - 28;
    for (int k = -half; k <= half; ++k) {
        const int w = widths[size_t(k + half)];
        const int h = 8 + (w - 16) * 9 / 16 + 10;
        const int i = selected + k;
        if (i >= 0 && i < int(cfg.games.size())) {
            out.emplace_back(i, QRect(x, bottom - h, w, h));
        }
        x += w + 24;
    }
    return out;
}

void KioskWidget::DrawCarousel(QPainter& p, const Layout& l) {
    const Theme& t = cfg.s.theme;
    const double sc = cfg.s.text_scale;
    int strip_top = l.grid.bottom();
    for (const auto& [i, r] : CarouselRects(l)) {
        const Game& g = cfg.games[size_t(i)];
        const QColor own(g.color);
        p.fillRect(r, own.isValid() ? own : t.tile);
        const QRect img_r = r.adjusted(8, 8, -8, -10);
        const QPixmap& pm = Image(g.image);
        if (!pm.isNull()) {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawPixmap(Fit(pm.size(), img_r, false), pm);
        } else {
            p.setPen(t.accent);
            p.setFont(Font(std::min(64.0, img_r.width() * 0.28), true));
            p.drawText(img_r, Qt::AlignCenter, g.name.left(1).toUpper());
        }
        if (i == selected && state == State::Menu) {
            const int bw = cfg.s.tile_border;
            p.setPen(QPen(t.accent, bw));
            p.setBrush(Qt::NoBrush);
            p.drawRect(r.adjusted(bw / 2, bw / 2, -(bw + 1) / 2, -(bw + 1) / 2));
        }
        strip_top = std::min(strip_top, r.top());
    }
    const Game& g = cfg.games[size_t(selected)];
    const int left = std::clamp(int(width() * 0.04), 16, 48);
    auto shadow_text = [&p](const QRect& r, int flags, const QString& text, const QColor& col) {
        p.setPen(QColor(0, 0, 0));
        p.drawText(r.translated(3, 3), flags, text);
        p.setPen(col);
        p.drawText(r, flags, text);
    };
    const QString line2 = [&] {
        const auto it = stats.find(g.name);
        QString s2;
        if (it != stats.end()) {
            s2 = QStringLiteral("Spelat %1 · senast %2      ")
                     .arg(FmtMin(it->second.minutes), FmtLast(it->second.last).toLower());
        }
        return s2 + QStringLiteral("%1 / %2      ◀ ▶ bläddra      Enter / A spela")
                        .arg(selected + 1)
                        .arg(cfg.games.size());
    }();
    p.setFont(Font(13 * sc));
    shadow_text(QRect(left, strip_top - 46, width() - 2 * left, 26), Qt::AlignLeft | Qt::AlignVCenter,
                line2, t.muted);
    if (cfg.s.show_names) {
        p.setFont(Font(std::clamp(width() * 0.034, 24.0, 44.0) * sc, true));
        const int h = p.fontMetrics().height();
        shadow_text(QRect(left, strip_top - 50 - h, width() - 2 * left, h),
                    Qt::AlignLeft | Qt::AlignBottom, g.name, t.tile_text);
    }
}

QRect KioskWidget::ListArea(const Layout& l) const {
    const bool details = cfg.s.list_details && width() > 1000;
    const int w = details ? int(width() * 0.66) : width();
    return QRect(l.grid.left(), l.grid.top(), w, l.grid.height());
}

QRect KioskWidget::ListRow(const Layout& l, int index) const {
    const QRect area = ListArea(l);
    const double sc = cfg.s.text_scale;
    const int head = int(40 * sc);
    const int row_h = int(58 * sc);
    return QRect(area.left() + 12, area.top() + head + 6 + index * (row_h + 6) - scroll_y,
                 area.width() - 24, row_h);
}

void KioskWidget::DrawList(QPainter& p, const Layout& l) {
    const Theme& t = cfg.s.theme;
    const double sc = cfg.s.text_scale;
    const QRect area = ListArea(l);
    const int head = int(40 * sc);
    // kolumner: bild, namn (resten), plattform, speltid, senast, gånger
    const int w_th = int(92 * sc), w_pl = int(100 * sc), w_ti = int(110 * sc), w_la = int(140 * sc),
              w_co = int(70 * sc);
    const bool narrow = area.width() < 900;
    auto cols = [&](const QRect& r) {
        std::vector<QRect> c;
        int x = r.left() + 8;
        const int name_w = r.width() - 16 - w_th - w_pl - w_ti -
                           (narrow ? 0 : w_la + w_co) - 50;
        c.emplace_back(x, r.top(), w_th, r.height());
        x += w_th + 10;
        c.emplace_back(x, r.top(), name_w, r.height());
        x += name_w + 10;
        c.emplace_back(x, r.top(), w_pl, r.height());
        x += w_pl + 10;
        c.emplace_back(x, r.top(), w_ti, r.height());
        x += w_ti + 10;
        if (!narrow) {
            c.emplace_back(x, r.top(), w_la, r.height());
            x += w_la + 10;
            c.emplace_back(x, r.top(), w_co, r.height());
        }
        return c;
    };
    p.save();
    p.setClipRect(area.adjusted(0, head, 0, 0));
    p.setFont(Font(12 * sc));
    for (int i = 0; i < int(cfg.games.size()); ++i) {
        const QRect r = ListRow(l, i);
        if (r.bottom() < area.top() + head || r.top() > area.bottom()) {
            continue;
        }
        const Game& g = cfg.games[size_t(i)];
        const QColor own(g.color);
        p.fillRect(r, own.isValid() ? own : t.tile);
        const auto c = cols(r);
        const QPixmap& pm = Image(g.image);
        const QRect th = c[0].adjusted(0, 6, 0, -6);
        if (!pm.isNull()) {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawPixmap(Fit(pm.size(), th, false), pm);
        } else {
            p.setPen(t.accent);
            p.setFont(Font(20, true));
            p.drawText(th, Qt::AlignCenter, g.name.left(1).toUpper());
        }
        const auto it = stats.find(g.name);
        const Stats st = it == stats.end() ? Stats{} : it->second;
        p.setPen(t.tile_text);
        p.setFont(Font(14 * sc, true));
        p.drawText(c[1], Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText(g.name, Qt::ElideRight, c[1].width()));
        p.setPen(t.muted);
        p.setFont(Font(12 * sc));
        p.drawText(c[2], Qt::AlignVCenter, PlatformOf(g));
        p.drawText(c[3], Qt::AlignVCenter, FmtMin(st.minutes));
        if (!narrow) {
            p.drawText(c[4], Qt::AlignVCenter, FmtLast(st.last));
            p.drawText(c[5], Qt::AlignVCenter, st.count ? QString::number(st.count) : QStringLiteral("–"));
        }
        if (i == selected && state == State::Menu) {
            const int bw = std::max(2, cfg.s.tile_border / 2 + 1);
            p.setPen(QPen(t.accent, bw));
            p.setBrush(Qt::NoBrush);
            p.drawRect(r.adjusted(bw / 2, bw / 2, -(bw + 1) / 2, -(bw + 1) / 2));
        }
    }
    p.restore();
    // rubrikrad
    const QRect hr(area.left(), area.top(), area.width(), head);
    p.fillRect(hr, t.header);
    const auto hc = cols(QRect(area.left() + 12, area.top(), area.width() - 24, head));
    const QStringList titles = {QString{}, QStringLiteral("Namn"), QStringLiteral("Plattform"),
                                QStringLiteral("Speltid"), QStringLiteral("Senast spelad"),
                                QStringLiteral("Gånger")};
    p.setFont(Font(12 * sc, true));
    for (size_t k = 0; k < hc.size(); ++k) {
        const bool on = (k == 1 && cfg.s.sort_order == QStringLiteral("Namn")) ||
                        (k == 3 && cfg.s.sort_order == QStringLiteral("Mest spelad")) ||
                        (k == 4 && cfg.s.sort_order == QStringLiteral("Senast spelad"));
        p.setPen(on ? t.accent : t.muted);
        p.drawText(hc[k], Qt::AlignVCenter, titles[qsizetype(k)] + (on ? QStringLiteral(" ▼") : QString{}));
    }
    if (cfg.s.list_details && width() > 1000) {
        DrawDetails(p, QRect(area.right() + 1, l.grid.top(), width() - area.width(), l.grid.height()));
    }
}

void KioskWidget::DrawDetails(QPainter& p, const QRect& r) {
    const Theme& t = cfg.s.theme;
    const double sc = cfg.s.text_scale;
    p.fillRect(r, t.header);
    if (cfg.games.empty()) {
        return;
    }
    const Game& g = cfg.games[size_t(selected)];
    const QRect fan_r(r.left(), r.top(), r.width(), int(r.width() / 2.1));
    p.fillRect(fan_r, t.tile);
    const QPixmap& fan = Image(g.fanart.isEmpty() ? g.image : g.fanart);
    if (!fan.isNull()) {
        p.save();
        p.setClipRect(fan_r);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawPixmap(Fit(fan.size(), fan_r, true), fan);
        p.restore();
    }
    const int x = r.left() + 22, w = r.width() - 44;
    int y = fan_r.bottom() + 16;
    p.setPen(t.tile_text);
    p.setFont(Font(22 * sc, true));
    const QRect name_r = p.fontMetrics().boundingRect(QRect(x, y, w, 200), Qt::TextWordWrap, g.name);
    p.drawText(QRect(x, y, w, name_r.height()), Qt::TextWordWrap, g.name);
    y += name_r.height() + 6;
    QStringList sub = {PlatformOf(g)};
    if (!g.year.isEmpty()) {
        sub << g.year;
    }
    if (!g.genre.isEmpty()) {
        sub << g.genre;
    }
    p.setPen(t.accent);
    p.setFont(Font(13 * sc));
    p.drawText(QRect(x, y, w, 20), Qt::AlignLeft, sub.join(QStringLiteral(" · ")));
    y += 22;
    if (!g.developer.isEmpty()) {
        p.setPen(t.muted);
        p.setFont(Font(12 * sc));
        p.drawText(QRect(x, y, w, 20), Qt::AlignLeft, QStringLiteral("Utvecklare: %1").arg(g.developer));
        y += 22;
    }
    const auto it = stats.find(g.name);
    const Stats st = it == stats.end() ? Stats{} : it->second;
    const double lim = g.session_minutes >= 0 ? g.session_minutes : cfg.s.session_minutes;
    const std::vector<std::pair<QString, QString>> rows = {
        {QStringLiteral("Speltid"), FmtMin(st.minutes)},
        {QStringLiteral("Spelat"), st.count ? QStringLiteral("%1 %2").arg(st.count).arg(
                                                  st.count == 1 ? QStringLiteral("gång")
                                                                : QStringLiteral("gånger"))
                                            : QStringLiteral("Aldrig")},
        {QStringLiteral("Senast"), FmtLast(st.last)},
        {QStringLiteral("Tidsgräns"), lim > 0 ? QStringLiteral("%1 min").arg(lim) : QStringLiteral("Ingen")},
    };
    y += 8;
    p.setFont(Font(13 * sc));
    for (const auto& [k, v] : rows) {
        p.setPen(t.muted);
        p.drawText(QRect(x, y, 110, 22), Qt::AlignLeft, k);
        p.setPen(t.tile_text);
        p.drawText(QRect(x + 110, y, w - 110, 22), Qt::AlignLeft, v);
        y += 22;
    }
    y += 12;
    p.setPen(g.description.isEmpty() ? t.muted : t.tile_text);
    p.drawText(QRect(x, y, w, r.bottom() - y - 10), Qt::TextWordWrap,
               g.description.isEmpty()
                   ? QStringLiteral("Ingen beskrivning ännu – hämtas från Steam med ⬇ Hämta omslag.")
                   : g.description);
}

void KioskWidget::DrawFooter(QPainter& p, const Layout& l) {
    const Theme& t = cfg.s.theme;
    QString text = message;
    QColor col = message_color;
    if (text.isEmpty() && cfg.s.show_hint) {
        text = QStringLiteral("Välj med piltangenterna eller kontrollen, starta med Enter / A");
        if (cfg.s.pad_enabled) {
            text += QStringLiteral("   ·   ⧉ = knapparna   ·   Xbox-knappen under spel: paus och meny");
        }
        if (cfg.s.session_minutes > 0) {
            text += QStringLiteral("   ·   Speltid per pass: %1 min").arg(cfg.s.session_minutes);
        }
        col = t.muted;
    }
    if (text.isEmpty()) {
        return;
    }
    p.setPen(col);
    p.setFont(Font(std::clamp(width() * 0.01, 11.0, 13.0) * cfg.s.text_scale * 1.1,
                   !message.isEmpty()));
    p.drawText(l.footer, Qt::AlignCenter, text);
}

void KioskWidget::DrawCover(QPainter& p) {
    QRadialGradient grad(QPointF(width() / 2.0, height() * 0.4), std::max(width(), height()) * 0.7);
    grad.setColorAt(0, QColor(0x1d, 0x2a, 0x44));
    grad.setColorAt(1, QColor(0x06, 0x08, 0x0c));
    p.fillRect(rect(), grad);
    p.setPen(QColor(0xe8, 0xea, 0xf0));
    p.setFont(Font(std::clamp(width() * 0.025, 22.0, 40.0), true));
    const QRect top(0, int(height() * 0.38), width(), int(height() * 0.1));
    p.drawText(top, Qt::AlignCenter, cover_title);
    if (!cover_sub.isEmpty()) {
        p.setPen(QColor(0x8a, 0x90, 0xa2));
        p.setFont(Font(16));
        p.drawText(QRect(0, top.bottom() + 8, width(), 40), Qt::AlignCenter, cover_sub);
    }
}

void KioskWidget::DrawPause(QPainter& p) {
    const Theme& t = cfg.s.theme;
    p.fillRect(rect(), QColor(0, 0, 0, 160));
    const bool sw = run && run->is_switch;
    const int bw = std::min(width() - 40, 1180);
    const int bh = sw ? 350 : 320;
    const QRect box(width() / 2 - bw / 2, height() / 2 - bh / 2, bw, bh);
    p.fillRect(box, t.header);
    p.setPen(QPen(t.accent, 3));
    p.drawRect(box.adjusted(1, 1, -2, -2));
    const QString name = run ? run->game.name : QString{};
    p.setPen(t.tile_text);
    p.setFont(Font(26, true));
    p.drawText(QRect(box.x(), box.y() + 24, box.width(), 40), Qt::AlignCenter,
               sw ? QStringLiteral("⏸  %1 är pausat").arg(name)
                  : QStringLiteral("🎮  %1 körs fortfarande").arg(name));
    const double mins = run ? (NowMs() - run->start_ms) / 60000.0 : 0;
    p.setPen(t.muted);
    p.setFont(Font(15));
    p.drawText(QRect(box.x() + 20, box.y() + 72, box.width() - 40, 44),
               Qt::AlignCenter | Qt::TextWordWrap,
               QStringLiteral("Spelat %1 min hittills. Bara ett spel i taget – fortsätt spela, "
                              "eller stäng spelet för att välja ett annat.")
                   .arg(int(mins)));
    const QStringList ids = PauseIds();
    QStringList labels;
    for (const auto& id : ids) {
        labels << (id == QStringLiteral("resume") ? QStringLiteral("▶  Fortsätt   (A)")
                   : id == QStringLiteral("save") ? QStringLiteral("💾  Spara")
                   : id == QStringLiteral("load") ? QStringLiteral("📂  Ladda")
                   : id == QStringLiteral("close") ? QStringLiteral("✖  Stäng   (Y)")
                                                   : QStringLiteral("⚙  Witch   (X)"));
    }
    p.setFont(Font(16, true));
    const int n = int(labels.size());
    const int gap = 12;
    const int each = std::min(230, (box.width() - 40 - gap * (n - 1)) / n);
    const int total = each * n + gap * (n - 1);
    int x = box.center().x() - total / 2;
    const int y = box.y() + 140;
    for (int i = 0; i < n; ++i) {
        const QRect r(x, y, each, 54);
        DrawButton(p, r, labels[i], ids[i], i == pause_focus, ids[i] == QStringLiteral("close"));
        if (i == pause_focus) {
            p.setPen(QPen(t.tile_text, 2));
            p.setBrush(Qt::NoBrush);
            p.drawRect(r.adjusted(-4, -4, 3, 3));
        }
        x += each + gap;
    }
    const int kind = run ? run->save_kind : 0;
    p.setPen(t.muted);
    p.setFont(Font(13));
    const QString help =
        kind == int(Saves::Kind::Vice) || kind == int(Saves::Kind::RetroArch)
            ? QStringLiteral("Spara: sparar exakt där du är just nu. Ladda: hoppar tillbaka dit.")
        : kind == int(Saves::Kind::Files)
            ? QStringLiteral("Spara: gör en kopia av spelets senaste sparning (spara först i spelet). "
                             "Ladda: startar om spelet från en kopia.")
            : QStringLiteral("Spara och Ladda: ange spelets sparmapp under ⚙ Inställningar → Spel → "
                             "Redigera.");
    p.drawText(QRect(box.x() + 20, y + 66, box.width() - 40, 44), Qt::AlignCenter | Qt::TextWordWrap,
               sw ? help + QStringLiteral("\nWitch: emulatorns menyer. Xbox-knappen = tillbaka till spelet.")
                  : help);
    if (!message.isEmpty()) { // t.ex. ”Sparat 18:40”
        p.setPen(message_color);
        p.setFont(Font(15, true));
        p.drawText(QRect(box.x() + 20, box.bottom() - 54, box.width() - 40, 40),
                   Qt::AlignCenter | Qt::TextWordWrap, message);
    }
}

QStringList KioskWidget::PauseIds() const {
    QStringList ids = {QStringLiteral("resume"), QStringLiteral("save"), QStringLiteral("load"),
                       QStringLiteral("close")};
    if (run && run->is_switch) {
        ids << QStringLiteral("emu");
    }
    return ids;
}

QString KioskWidget::SavesRoot() const {
    const QString base = cfg.folder.isEmpty() ? QCoreApplication::applicationDirPath() : cfg.folder;
    return Saves::Root(base, run ? run->game.name : QString{});
}

void KioskWidget::SaveNow() {
    if (!run) {
        return;
    }
    QString err;
    const QString root = SavesRoot();
    const QString when = QTime::currentTime().toString(QStringLiteral("HH:mm"));
    switch (Saves::Kind(run->save_kind)) {
    case Saves::Kind::Vice:
        if (Saves::ViceSave(QDir(root).filePath(QDateTime::currentDateTime().toString(
                                QStringLiteral("yyyy-MM-dd_HH-mm-ss")) +
                                                QStringLiteral(".vsf")),
                            &err)) {
            Flash(QStringLiteral("Sparat %1 – exakt där du är.").arg(when));
        }
        break;
    case Saves::Kind::RetroArch:
        if (Saves::RetroArchCommand(QStringLiteral("SAVE_STATE"), &err)) {
            Flash(QStringLiteral("Sparat %1 – exakt där du är.").arg(when));
        }
        break;
    case Saves::Kind::Files:
        if (run->is_switch) {
            const QStringList dirs = host.switch_save_dirs();
            if (dirs.isEmpty()) {
                err = QStringLiteral("Spelet har inte sparat något än. Spara i spelet först.");
            } else if (!Saves::Backup(root, host.nand_dir(), dirs, QString{}, &err).isEmpty()) {
                Flash(QStringLiteral("Kopia sparad %1.").arg(when));
            }
        } else if (!Saves::Backup(root, run->game.savedir, {QStringLiteral(".")}, QString{}, &err)
                        .isEmpty()) {
            Flash(QStringLiteral("Kopia sparad %1.").arg(when));
        }
        break;
    case Saves::Kind::None:
        err = QStringLiteral("Kiosken vet inte var spelet sparar. Ange sparmappen under ⚙ Inställningar "
                             "→ Spel → Redigera.");
        break;
    }
    if (!err.isEmpty()) {
        Flash(err, QColor(0xff, 0x6b, 0x6b));
    }
    update();
}

void KioskWidget::OpenLoadList() {
    if (!run) {
        return;
    }
    load_entries.clear();
    if (run->save_kind == int(Saves::Kind::RetroArch)) {
        load_entries.emplace_back(QStringLiteral("retroarch"), QStringLiteral("Senaste sparningen"));
    } else if (run->save_kind == int(Saves::Kind::None)) {
        Flash(QStringLiteral("Kiosken vet inte var spelet sparar. Ange sparmappen under ⚙ Inställningar "
                             "→ Spel → Redigera."),
              QColor(0xff, 0x6b, 0x6b));
        return;
    } else {
        for (const auto& e : Saves::List(SavesRoot())) {
            QString text = e.when.toString(QStringLiteral("yyyy-MM-dd   HH:mm"));
            if (!e.note.isEmpty()) {
                text += QStringLiteral("   (") + e.note + QLatin1Char(')');
            }
            load_entries.emplace_back(e.path, text);
        }
    }
    if (load_entries.empty()) {
        Flash(QStringLiteral("Inga sparningar än. Välj 💾 Spara först."), QColor(0xff, 0xcc, 0x33));
        return;
    }
    list_focus = 0;
    state = State::SaveList;
    update();
}

void KioskWidget::LoadChosen() {
    if (!run || list_focus < 0 || list_focus >= int(load_entries.size())) {
        state = State::Paused;
        update();
        return;
    }
    const QString entry = load_entries[size_t(list_focus)].first;
    QString err;
    switch (Saves::Kind(run->save_kind)) {
    case Saves::Kind::Vice:
        state = State::Paused;
        if (Saves::ViceLoad(entry, &err)) {
            Resume();
            return;
        }
        break;
    case Saves::Kind::RetroArch:
        state = State::Paused;
        if (Saves::RetroArchCommand(QStringLiteral("LOAD_STATE"), &err)) {
            Resume();
            return;
        }
        break;
    case Saves::Kind::Files: {
        // först en kopia av läget just nu, så att inget går förlorat
        if (run->is_switch) {
            const QStringList dirs = host.switch_save_dirs();
            if (!dirs.isEmpty()) {
                Saves::Backup(SavesRoot(), host.nand_dir(), dirs, QStringLiteral("före laddning"), &err);
            }
        } else {
            Saves::Backup(SavesRoot(), run->game.savedir, {QStringLiteral(".")},
                          QStringLiteral("före laddning"), &err);
        }
        err.clear();
        pending_load = std::make_unique<PendingLoad>();
        pending_load->game = run->game;
        pending_load->entry = entry;
        state = State::Paused;
        cover_title = QStringLiteral("Laddar sparningen …");
        CloseRunning(QStringLiteral("ladda")); // Finish lägger tillbaka filerna och startar spelet
        return;
    }
    case Saves::Kind::None:
        break;
    }
    state = State::Paused;
    if (!err.isEmpty()) {
        Flash(err, QColor(0xff, 0x6b, 0x6b));
    }
    update();
}

void KioskWidget::DrawSaveList(QPainter& p) {
    const Theme& t = cfg.s.theme;
    p.fillRect(rect(), QColor(0, 0, 0, 170));
    const int rows = std::min(8, int(load_entries.size()));
    const QRect box(width() / 2 - 330, height() / 2 - (130 + rows * 58) / 2, 660, 130 + rows * 58);
    p.fillRect(box, t.header);
    p.setPen(QPen(t.accent, 3));
    p.drawRect(box.adjusted(1, 1, -2, -2));
    p.setPen(t.tile_text);
    p.setFont(Font(22, true));
    p.drawText(QRect(box.x(), box.y() + 14, box.width(), 36), Qt::AlignCenter,
               QStringLiteral("📂  Välj sparning – %1").arg(run ? run->game.name : QString{}));
    const int first = std::clamp(list_focus - rows + 1, 0, std::max(0, int(load_entries.size()) - rows));
    p.setFont(Font(16, true));
    for (int k = 0; k < rows; ++k) {
        const int i = first + k;
        const QRect r(box.x() + 30, box.y() + 60 + k * 58, box.width() - 60, 50);
        DrawButton(p, r, load_entries[size_t(i)].second, QStringLiteral("entry:%1").arg(i), i == list_focus);
    }
    p.setFont(Font(14, true));
    DrawButton(p, QRect(box.center().x() - 90, box.bottom() - 58, 180, 44), QStringLiteral("Tillbaka   (B)"),
               QStringLiteral("list:back"), false);
}

void KioskWidget::DrawPin(QPainter& p) {
    const Theme& t = cfg.s.theme;
    p.fillRect(rect(), QColor(0, 0, 0, 160));
    const QRect box(width() / 2 - 170, height() / 2 - 260, 340, 520);
    p.fillRect(box, t.header);
    p.setPen(t.tile_text);
    p.setFont(Font(22, true));
    const QString title = pin_action == QStringLiteral("settings") ? QStringLiteral("Inställningar")
                          : pin_action == QStringLiteral("add")    ? QStringLiteral("Lägg till spel")
                          : pin_action == QStringLiteral("witch")  ? QStringLiteral("Witch-menyer")
                                                                   : QStringLiteral("Avsluta kiosken");
    p.drawText(QRect(box.x(), box.y() + 16, box.width(), 34), Qt::AlignCenter, title);
    p.setPen(t.muted);
    p.setFont(Font(14));
    p.drawText(QRect(box.x(), box.y() + 52, box.width(), 22), Qt::AlignCenter,
               QStringLiteral("Ange PIN-kod"));
    p.fillRect(QRect(box.x() + 70, box.y() + 82, 200, 44), QColor(Qt::white));
    p.setPen(QColor(0x11, 0x11, 0x11));
    p.setFont(Font(26, true));
    p.drawText(QRect(box.x() + 70, box.y() + 82, 200, 44), Qt::AlignCenter,
               QString(pin_text.size(), QChar(0x2022)));
    p.setPen(QColor(0xff, 0x6b, 0x6b));
    p.setFont(Font(13));
    p.drawText(QRect(box.x(), box.y() + 130, box.width(), 22), Qt::AlignCenter, pin_error);
    p.setFont(Font(20, true));
    for (int i = 0; i < 12; ++i) {
        const QRect r(box.x() + 60 + (i % 3) * 76, box.y() + 160 + (i / 3) * 64, 68, 56);
        DrawButton(p, r, kPinKeys[i], QStringLiteral("pin:") + kPinKeys[i], i == pin_focus);
    }
    p.setFont(Font(15, true));
    DrawButton(p, QRect(box.x() + 60, box.y() + 424, 106, 50), QStringLiteral("OK"),
               QStringLiteral("pin:ok"), pin_focus == 12);
    DrawButton(p, QRect(box.x() + 174, box.y() + 424, 106, 50), QStringLiteral("Avbryt"),
               QStringLiteral("pin:cancel"), pin_focus == 13);
}

void KioskWidget::DrawConfirm(QPainter& p) {
    const Theme& t = cfg.s.theme;
    p.fillRect(rect(), QColor(0, 0, 0, 160));
    const QRect box(width() / 2 - 260, height() / 2 - 110, 520, 220);
    p.fillRect(box, t.header);
    p.setPen(QPen(t.accent, 3));
    p.drawRect(box.adjusted(1, 1, -2, -2));
    p.setPen(t.tile_text);
    p.setFont(Font(24, true));
    const bool closing_game = confirm_action == QStringLiteral("close");
    const QString name = run ? run->game.name : QString{};
    const bool loading = confirm_action == QStringLiteral("load");
    p.drawText(QRect(box.x() + 10, box.y() + 22, box.width() - 20, 40), Qt::AlignCenter,
               closing_game ? QStringLiteral("Vill du stänga %1?").arg(name)
               : loading    ? QStringLiteral("Ladda den här sparningen?")
                            : QStringLiteral("Vill du avsluta kiosken?"));
    if (closing_game || loading) {
        const bool restart = loading && run && run->save_kind == int(Saves::Kind::Files);
        p.setPen(t.muted);
        p.setFont(Font(14));
        p.drawText(QRect(box.x() + 10, box.y() + 62, box.width() - 20, 50),
                   Qt::AlignCenter | Qt::TextWordWrap,
                   closing_game ? QStringLiteral("Det som inte är sparat i spelet kan försvinna.")
                   : restart    ? QStringLiteral("Spelet startas om från sparningen. Det du gjort sedan "
                                                 "dess sparas först som en egen kopia.")
                                : QStringLiteral("Spelet hoppar tillbaka till det sparade läget."));
    }
    p.setFont(Font(17, true));
    const QRect quit_r(box.x() + 40, box.y() + 120, 210, 54);
    const QRect cancel_r(box.right() - 250, box.y() + 120, 210, 54);
    DrawButton(p, quit_r,
               closing_game ? QStringLiteral("✖  Stäng spelet")
               : loading    ? QStringLiteral("📂  Ladda")
                            : QStringLiteral("⏻  Avsluta"),
               QStringLiteral("confirm:") + confirm_action, confirm_focus == 0, !loading);
    DrawButton(p, cancel_r, QStringLiteral("Avbryt   (B)"), QStringLiteral("confirm:cancel"),
               confirm_focus == 1);
    p.setPen(QPen(t.tile_text, 2));
    p.setBrush(Qt::NoBrush);
    p.drawRect((confirm_focus == 0 ? quit_r : cancel_r).adjusted(-4, -4, 3, 3));
}

void KioskWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    buttons.clear();
    if (state == State::Starting || state == State::Stopping || state == State::Pc ||
        (state == State::Confirm && run)) {
        DrawCover(p); // bakom ett PC-spel: aldrig skrivbordet
        if (state == State::Confirm) {
            DrawConfirm(p);
        }
        return;
    }
    const Layout l = ComputeLayout();
    DrawBackground(p);
    DrawHeader(p, l);
    DrawGrid(p, l);
    DrawFooter(p, l);
    if (state == State::SaveList) {
        buttons.clear();
        DrawSaveList(p);
    } else if (state == State::Paused) {
        buttons.clear(); // bara pausrutans knappar går att klicka
        DrawPause(p);
    } else if (state == State::Pin) {
        buttons.clear();
        DrawPin(p);
    } else if (state == State::Confirm) {
        buttons.clear();
        DrawConfirm(p);
    }
}

} // namespace Kiosk
