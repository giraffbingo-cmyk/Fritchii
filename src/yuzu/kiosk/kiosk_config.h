// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

// Spelkiosk inbyggd i Witch: games.json, inställningar och spellogg.
// Samma filformat som den gamla Python-kiosken, så att samma games.json fungerar i båda.

#pragma once

#include <map>
#include <QColor>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <vector>

namespace Kiosk {

struct Game {
    QString name;
    QString path;      // .exe, .lnk, .url, steam://… – eller emulatorn för gamla Switch-poster
    QStringList args;
    QString process;   // processnamn att bevaka, t.ex. game.exe
    QString workdir;
    QString image;     // omslag
    QString fanart;    // stor bakgrundsbild
    QString rom;       // Switch-spel: spelfilen (.nsp/.xci/.nup/exefs\main)
    QString system;
    QString color;     // egen rutfärg
    QString genre, year, developer, description;
    QString savedir; // PC-spel: mappen där spelet sparar (för sparkopior)
    double session_minutes = -1; // -1 = använd den vanliga inställningen

    bool IsSwitch() const;
    QString SwitchFile() const; // spelfilen som ska startas i Witch
};

struct Theme {
    QColor bg{0x0f, 0x11, 0x17};
    QColor bg2{0x1a, 0x22, 0x34};
    QColor header{0x16, 0x1a, 0x23};
    QColor tile{0x1e, 0x23, 0x30};
    QColor tile_text{0xe8, 0xea, 0xf0};
    QColor accent{0x4f, 0x8c, 0xff};
    QColor muted{0x8a, 0x90, 0xa2};
};

struct Settings {
    QString title = QStringLiteral("Spelkiosk");
    QString subtitle = QStringLiteral("Välj ett spel");
    QString admin_pin = QStringLiteral("1234");
    int columns = 8;
    int rows = 0;
    bool show_clock = true;
    bool show_hint = true;
    bool show_names = true;
    bool exit_button = true;
    bool exit_requires_pin = true;
    bool settings_button = true;
    bool settings_requires_pin = true;
    bool add_button = true;
    bool add_requires_pin = true;
    QString layout = QStringLiteral("Rutnät"); // Rutnät, Karusell, Lista
    QString sort_order = QStringLiteral("Egen ordning");
    bool list_details = true;
    QString background_fit = QStringLiteral("Fyll skärmen");
    bool logging = true;
    bool fanart_bg = false;
    bool always_on_top = true;
    bool hide_windows = true; // aktivitetsfält, Windows-tangent, Alt+Tab, aviseringar
    bool hide_gamebar = true; // Xbox-knappen öppnar inte Windows Xbox Game Bar
    QString display_resolution; // "1920x1080", tomt = som i Windows
    int display_refresh = 0;    // Hz, 0 = som i Windows
    QString bg_mode = QStringLiteral("Toning"); // Enfärgad, Toning, Bild
    QString background_image;
    QString font_family = QStringLiteral("Segoe UI");
    double text_scale = 1.0;
    int tile_border = 5;
    double session_minutes = 0;
    double warn_minutes = 2;
    double startup_grace_seconds = 90;
    // handkontroll
    bool pad_enabled = true;
    bool pad_pointer = false; // ”Muspekaren” i stället för ”Markeringen”
    QString guide_action = QStringLiteral("Visa kiosken (spelet fortsätter)");
    double cursor_speed = 22;
    double deadzone = 0.24;
    Theme theme;
};

struct Stats {
    double minutes = 0;
    int count = 0;
    QString last; // "yyyy-MM-dd HH:mm:ss"
};

class Config {
public:
    /// Letar upp games.json: bredvid Witch.exe, i en Spelkiosk-mapp bredvid den, eller i
    /// Hämtade filer\Spelkiosk. Returnerar tom sträng om ingen finns.
    static QString FindConfigPath();

    bool Load(const QString& path);
    bool Save() const; // skriver tillbaka ändringar i spelen (t.ex. inlärda processnamn)

    QString path;   // games.json
    QString folder; // mappen den ligger i (där spellogg.csv också finns)
    QString error;
    Settings s;
    std::vector<Game> games;
    QJsonObject raw; // hela filen, så att okända fält bevaras

    void SetGameField(const Game& g, const QString& key, const QString& value);

    // spellogg.csv
    void LogSession(const Game& g, qint64 start_ms, qint64 end_ms, const QString& reason) const;
    std::map<QString, Stats> ReadStats() const;
};

QString ExpandEnv(const QString& s);

} // namespace Kiosk
