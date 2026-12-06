// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

// Kioskens fönster för inställningar och för att lägga till/redigera spel.

#pragma once

#include <functional>
#include <map>

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

class QLineEdit;
class QPlainTextEdit;
class QListWidget;
class QLabel;
class QWidget;

namespace Kiosk {

class Config;
struct Settings;

/// Mappen där nya omslag sparas: inställningen, annars Bilder\Spelkiosk.
QString ImageFolder(const QJsonObject& settings);

/// Bilder och info från Steam för ett spel.
struct SteamArt {
    QString cover;  // sparad fil
    QString fanart; // sparad fil
    QString description, developer, year, genre;
    QString error;
};
SteamArt FetchSteamArt(const QString& name, const QString& path, const QString& folder);

class GameDialog : public QDialog {
    Q_OBJECT
public:
    GameDialog(const QJsonObject& game, const QJsonObject& settings, QWidget* parent);
    QJsonObject Result() const {
        return result;
    }

private:
    void Save();
    void FetchArt();

    QJsonObject game;
    QJsonObject result;
    QJsonObject settings;
    std::map<QString, QLineEdit*> edits;
    QPlainTextEdit* description = nullptr;
    QLabel* status = nullptr;
};

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    SettingsDialog(Config& cfg, QWidget* parent);
    bool QuitRequested() const {
        return quit_requested;
    }

private:
    QWidget* BuildGamesPage();
    void RefreshGames(int select);
    void Save();

    Config& cfg;
    QJsonObject settings;
    QJsonArray games;
    QListWidget* game_list = nullptr;
    QLabel* status = nullptr;
    std::map<QString, std::function<QJsonValue()>> getters;
    std::map<QString, std::function<void(const QJsonValue&)>> setters;
    bool quit_requested = false;
};

} // namespace Kiosk
