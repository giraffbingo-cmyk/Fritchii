// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

// Windows-delar av kiosken: starta PC-spel, bevaka och stänga deras processer, fönster.

#pragma once

#include <QSet>
#include <QString>
#include <QStringList>

namespace Kiosk {

struct Game;

namespace Win {

/// Startar ett PC-spel (exe, genväg, .url eller länk som steam://). Returnerar processens id,
/// eller 0 när Windows lämnade över till ett annat program (Steam, Epic, genväg). Tom error = ok.
quint32 Launch(const Game& g, QString* error);

/// Spelets installationsmapp (för att känna igen dess processer), eller tom sträng.
QString GameFolder(const Game& g);

/// Målet för en genväg (.lnk), eller tom sträng.
QString LnkTarget(const QString& lnk);

/// Alla processer som hör till spelet: samma programnamn, program i mappen, eller barn till dem.
QSet<quint32> GamePids(const QString& process, const QString& folder, quint32 root_pid);

/// Ber processernas fönster att stänga (som krysset). Kontrollera sedan med GamePids.
void PostClose(const QSet<quint32>& pids);
/// Stänger processerna tvingat. Sant om Windows tillät det för alla.
bool Terminate(const QSet<quint32>& pids);

/// Fönsterhantering
void MinimizeWindows(const QSet<quint32>& pids);
void RestoreWindows(const QSet<quint32>& pids);
void ForceForeground(quintptr hwnd);
void SetTopmost(quintptr hwnd, bool on);

/// Muspekaren
void MoveCursorBy(int dx, int dy);
void MouseButton(bool left, bool down);
void MouseWheel(int delta);
void ParkCursor(); // nedre högra hörnet

} // namespace Win
} // namespace Kiosk
