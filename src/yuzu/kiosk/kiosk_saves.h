// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

// Sparningar i kiosken:
// - Switch- och PC-spel: kopior av spelets egna sparfiler, som kan läggas tillbaka.
// - Retrospel i VICE eller RetroArch: emulatorns egna lägessparningar (spara var som helst).

#pragma once

#include <vector>

#include <QDateTime>
#include <QString>
#include <QStringList>

namespace Kiosk::Saves {

enum class Kind {
    None,      // spelet har ingen känd sparmapp
    Files,     // Switch eller PC: kopior av sparfilerna
    Vice,      // C64 m.fl. i VICE: ögonblicksbilder (.vsf)
    RetroArch, // RetroArch: emulatorns sparplats
};

struct Entry {
    QString path; // mapp (kopia) eller fil (.vsf)
    QDateTime when;
    QString note;
};

/// Mappen för ett spels sparningar: <kioskmappen>/sparningar/<spel>.
QString Root(const QString& kiosk_folder, const QString& game_name);

/// Alla sparningar, nyast först.
std::vector<Entry> List(const QString& root);

/// Kopierar mapparna (relativa till base, "." = base själv) till en ny sparning. Returnerar dess mapp.
QString Backup(const QString& root, const QString& base, const QStringList& rel_dirs, const QString& note,
               QString* error);

/// Lägger tillbaka en sparning. base_override används för Switch (emulatorns NAND-mapp).
bool Restore(const QString& entry, const QString& base_override, QString* error);

/// VICE: skickar kommandon till emulatorns monitor (startad med -remotemonitor).
bool ViceSave(const QString& file, QString* error);
bool ViceLoad(const QString& file, QString* error);

/// RetroArch: nätverkskommandon (network_cmd_enable).
bool RetroArchCommand(const QString& command, QString* error);

/// Vilken emulator ett program är (efter filnamn).
bool IsVice(const QString& exe);
bool IsRetroArch(const QString& exe);

/// Startparametrar som gör att kiosken kan spara i emulatorn.
QStringList ViceArgs();
QStringList RetroArchArgs(const QString& kiosk_folder);

/// Gissar var ett PC-spel sparar (Dokument\My Games, Sparade spel, AppData m.fl.).
QString GuessPcSaveDir(const QString& game_name);

} // namespace Kiosk::Saves
