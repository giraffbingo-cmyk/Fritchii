// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

// Spelkiosken i Witch: helskärmsmeny med spelen ur games.json. PC-spel startas som egna program,
// Switch-spel körs direkt i Witch. Styrs med Xbox-kontroll, tangentbord eller mus.

#pragma once

#include <functional>
#include <map>
#include <memory>

#include <QHash>
#include <QPixmap>
#include <QRect>
#include <QSet>
#include <QTimer>
#include <QWidget>

#include "yuzu/kiosk/kiosk_config.h"
#include "yuzu/kiosk/kiosk_pad.h"

namespace Kiosk {

/// Det kiosken behöver av Witchs huvudfönster.
struct Host {
    std::function<void(const QString&)> boot_switch; // starta en Switch-spelfil
    std::function<bool()> emu_running;
    std::function<void()> pause_emu;
    std::function<void()> resume_emu;
    std::function<void()> stop_emu;
    std::function<void(bool)> show_render;    // spelets bild
    std::function<void(bool)> show_emu_menus; // Witchs menyrad (inställningar m.m.)
    std::function<void()> enter_fullscreen;   // huvudfönstret i helskärm, utan ram
    std::function<void()> quit;               // stäng Witch
    std::function<QString()> nand_dir;               // emulatorns NAND-mapp
    std::function<QStringList()> switch_save_dirs;   // det körande spelets sparmappar, relativt nand_dir
};

class KioskWidget : public QWidget {
    Q_OBJECT

public:
    explicit KioskWidget(Host host, QWidget* parent = nullptr);
    ~KioskWidget() override;

    /// Witch meddelar att Switch-spelet har stoppats (av spelet, menyn eller kiosken).
    void OnEmulationStopped();
    /// Ett Switch-spel startades utanför kiosken (t.ex. med -g): kiosken håller sig undan.
    void OnExternalBoot();

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    enum class State {
        Menu,     // spelmenyn
        Starting, // laddningsskärm medan ett spel startar
        Pc,       // ett PC-spel körs, kiosken är dold
        Switch,   // ett Switch-spel körs i Witch, kiosken är dold
        Paused,   // Xbox-knappen: pausrutan över kiosken
        EmuMenus, // Witchs egna menyer visas (Switch-spel)
        Stopping, // spelet stängs
        Pin,      // PIN-kod för att avsluta
        Confirm,  // ”Vill du avsluta kiosken?”
        Dialog,   // inställningar eller spel öppet
        SaveList, // välj en sparning att ladda
    };

    struct Running {
        Game game;
        bool is_switch = false;
        qint64 start_ms = 0;
        quint32 root_pid = 0;
        QString process;
        QString folder;
        bool seen = false;
        double limit_minutes = 0;
        bool warned = false;
        bool closing = false;
        QString close_reason;
        int save_kind = 0; // Saves::Kind
    };

    struct Button {
        QRect rect;
        QString id;
    };

    void LoadConfig();
    void Launch(int index);
    void LaunchSwitch(const Game& g);
    void LaunchPc(Game g);
    void Watch();
    void PollPad();
    void HandleEvents(const QStringList& events);
    void Finish(const QString& reason);
    void ShowPause();
    void Resume();
    void CloseRunning(const QString& reason);
    void OpenEmuMenus();
    void LeaveEmuMenus();
    void AskPin(const QString& action);
    void RunAction(const QString& action);
    void OpenSettings();
    void OpenAddGame();
    void OpenWitchMenus();
    void ApplySettings();
    void SortGames();
    void AskExit();
    void DrawConfirm(QPainter& p);
    void PinPress(const QString& key);
    void Activate(const QString& id);
    void Flash(const QString& text, const QColor& color = {});
    void BringFront();
    void LowerWindow();
    void AskConfirm(const QString& action);
    void SaveNow();
    void OpenLoadList();
    void LoadChosen();
    void DrawSaveList(QPainter& p);
    QStringList PauseIds() const;
    QString SavesRoot() const;
    void Select(int index);
    void Nav(const QString& dir);
    void ChangeColumns(int delta);
    void EnsureVisible();
    void UpdateCursor(bool from_pad);
    QSet<quint32> RunningPids() const;
    bool Tracked() const;
    quintptr WindowHandle() const;
    QString LockBackup() const;
    void ApplyDisplay();

    // ritning
    struct Layout {
        QRect header, grid, footer;
        int cols = 1, x0 = 0, tile_w = 0, tile_h = 0, img_h = 0, name_h = 0, gap = 0, margin = 0;
        int content_h = 0;
    };
    Layout ComputeLayout() const;
    QRect TileRect(const Layout& l, int index) const;
    const QPixmap& Image(const QString& path);
    QFont Font(double px, bool bold = false) const;
    void DrawBackground(QPainter& p);
    void DrawHeader(QPainter& p, const Layout& l);
    void DrawGrid(QPainter& p, const Layout& l);
    void DrawFooter(QPainter& p, const Layout& l);
    void DrawCover(QPainter& p);
    void DrawPause(QPainter& p);
    void DrawPin(QPainter& p);
    void DrawCarousel(QPainter& p, const Layout& l);
    void DrawList(QPainter& p, const Layout& l);
    void DrawDetails(QPainter& p, const QRect& r);
    std::vector<std::pair<int, QRect>> CarouselRects(const Layout& l) const;
    QRect ListArea(const Layout& l) const;
    QRect ListRow(const Layout& l, int index) const;
    QString PlatformOf(const Game& g) const;
    QRect DrawButton(QPainter& p, const QRect& r, const QString& text, const QString& id,
                     bool primary, bool danger = false);

    Host host;
    Config cfg;
    Pad pad;
    std::map<QString, Stats> stats;
    std::unique_ptr<Running> run;
    State state = State::Menu;
    State pin_return = State::Menu;
    int selected = 0;
    int scroll_y = 0;
    int pin_focus = 0;
    int pause_focus = 0;
    int confirm_focus = 1; // Avbryt är förvalt
    QString confirm_action;
    int list_focus = 0;
    std::vector<std::pair<QString, QString>> load_entries; // sökväg, text
    struct PendingLoad {
        Game game;
        QString entry;
    };
    std::unique_ptr<PendingLoad> pending_load;
    QString pin_text;
    QString pin_action;
    int header_focus = -1; // ⧉ på kontrollen: knapparna i rubrikraden
    QStringList header_ids;
    QString pin_error;
    QString cover_title, cover_sub;
    QString message;
    QColor message_color;
    QTimer message_timer;
    QTimer pad_timer;
    QTimer watch_timer;
    QTimer clock_timer;
    QHash<QString, QPixmap> images;
    QList<Button> buttons;
    bool pointer_override = false; // muspekarläge i Witchs menyer
    bool cursor_hidden = false;
    bool display_changed = false;
};

} // namespace Kiosk
