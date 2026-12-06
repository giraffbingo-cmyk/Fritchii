// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

// Windows-delar av kiosken: starta PC-spel, bevaka och stänga deras processer, fönster.

#pragma once

#include <QList>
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
QString LnkTarget(const QString& lnk, QString* args = nullptr, QString* workdir = nullptr);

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

/// Är fönstret det som har fokus just nu?
bool IsForeground(quintptr hwnd);

/// Låsning medan kiosken körs. Allt återställs med Unlock, även efter en krasch (nästa start).
/// hide_windows: dölj aktivitetsfältet, spärra Windows-tangenten/Alt+Tab/Ctrl+Esc, inga aviseringar.
/// hide_gamebar: Xbox-knappen öppnar inte Windows egen Xbox Game Bar.
void Lock(bool hide_windows, bool hide_gamebar, const QString& backup_file);
void Unlock(const QString& backup_file);

/// Skärmens upplösning och uppdateringsfrekvens (huvudskärmen).
QStringList DisplayModes();                       // "1920x1080", störst först
QList<int> RefreshRates(int width, int height);   // Hz som går för upplösningen
QString CurrentDisplayMode(int* hz);              // "1920x1080" och nuvarande Hz
/// Byter läge medan kiosken körs (Windows egen inställning ändras inte). 0 = behåll.
bool SetDisplayMode(int width, int height, int hz, QString* error);
void RestoreDisplayMode();                        // tillbaka till Windows inställning

/// Muspekaren
void MoveCursorBy(int dx, int dy);
void MouseButton(bool left, bool down);
void MouseWheel(int delta);
void ParkCursor(); // nedre högra hörnet

} // namespace Win
} // namespace Kiosk
