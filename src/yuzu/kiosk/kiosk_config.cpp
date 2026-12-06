// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yuzu/kiosk/kiosk_config.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>

namespace Kiosk {

namespace {

const QStringList kSwitchExt = {QStringLiteral(".nsp"), QStringLiteral(".xci"),
                                QStringLiteral(".nsz"), QStringLiteral(".xcz"),
                                QStringLiteral(".nup")};

bool IsSwitchFile(const QString& p) {
    const QString low = p.toLower();
    for (const auto& e : kSwitchExt) {
        if (low.endsWith(e)) {
            return true;
        }
    }
    return low.endsWith(QStringLiteral("/exefs/main")) || low.endsWith(QStringLiteral("\\exefs\\main"));
}

QString Str(const QJsonObject& o, const char* key, const QString& def = {}) {
    const auto v = o.value(QLatin1String(key));
    if (v.isString()) {
        return v.toString();
    }
    if (v.isDouble()) {
        return QString::number(v.toDouble());
    }
    return def;
}

bool Bool(const QJsonObject& o, const char* key, bool def) {
    const auto v = o.value(QLatin1String(key));
    return v.isBool() ? v.toBool() : def;
}

double Num(const QJsonObject& o, const char* key, double def) {
    const auto v = o.value(QLatin1String(key));
    if (v.isDouble()) {
        return v.toDouble();
    }
    if (v.isString()) {
        bool ok = false;
        const double d = v.toString().replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
        return ok ? d : def;
    }
    return def;
}

QColor Col(const QJsonObject& o, const char* key, const QColor& def) {
    const QColor c(Str(o, key));
    return c.isValid() ? c : def;
}

QStringList Args(const QJsonValue& v) {
    QStringList out;
    if (v.isArray()) {
        for (const auto& a : v.toArray()) {
            out << a.toString();
        }
    } else if (v.isString()) {
        // samma som Python-kiosken: delas på mellanslag, "citat" hålls ihop
        static const QRegularExpression re(QStringLiteral("\"([^\"]*)\"|(\\S+)"));
        auto it = re.globalMatch(v.toString());
        while (it.hasNext()) {
            const auto m = it.next();
            out << (m.captured(1).isEmpty() ? m.captured(2) : m.captured(1));
        }
    }
    return out;
}

} // namespace

QString ExpandEnv(const QString& s) {
    QString out = s;
    static const QRegularExpression re(QStringLiteral("%([^%]+)%"));
    auto it = re.globalMatch(s);
    while (it.hasNext()) {
        const auto m = it.next();
        const QByteArray val = qgetenv(m.captured(1).toLocal8Bit());
        if (!val.isEmpty()) {
            out.replace(m.captured(0), QString::fromLocal8Bit(val));
        }
    }
    if (out.startsWith(QLatin1Char('"')) && out.endsWith(QLatin1Char('"')) && out.size() > 1) {
        out = out.mid(1, out.size() - 2);
    }
    return out;
}

bool Game::IsSwitch() const {
    return !rom.isEmpty() || IsSwitchFile(path);
}

QString Game::SwitchFile() const {
    return ExpandEnv(rom.isEmpty() ? path : rom);
}

QString Config::FindConfigPath() {
    const QString exe_dir = QCoreApplication::applicationDirPath();
    const QString home = QDir::homePath();
    const QStringList candidates = {
        exe_dir + QStringLiteral("/games.json"),
        exe_dir + QStringLiteral("/Spelkiosk/games.json"),
        home + QStringLiteral("/Downloads/Spelkiosk/games.json"),
        home + QStringLiteral("/Hämtade filer/Spelkiosk/games.json"),
        home + QStringLiteral("/Desktop/Spelkiosk/games.json"),
        home + QStringLiteral("/Documents/Spelkiosk/games.json"),
    };
    for (const auto& c : candidates) {
        if (QFileInfo::exists(c)) {
            return QDir::toNativeSeparators(QFileInfo(c).absoluteFilePath());
        }
    }
    return {};
}

bool Config::Load(const QString& p) {
    path = p;
    folder = QFileInfo(p).absolutePath();
    error.clear();
    games.clear();
    raw = {};
    QFile f(p);
    if (!f.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("Kunde inte öppna %1").arg(QDir::toNativeSeparators(p));
        return false;
    }
    QJsonParseError pe{};
    const auto doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        error = QStringLiteral("games.json går inte att läsa: %1").arg(pe.errorString());
        return false;
    }
    raw = doc.object();

    const QJsonObject st = raw.value(QStringLiteral("settings")).toObject();
    s.title = Str(st, "title", s.title);
    s.subtitle = Str(st, "subtitle", s.subtitle);
    s.admin_pin = Str(st, "admin_pin", s.admin_pin);
    s.columns = qBound(1, int(Num(st, "columns", s.columns)), 12);
    s.rows = qBound(0, int(Num(st, "rows", s.rows)), 8);
    s.show_clock = Bool(st, "show_clock", s.show_clock);
    s.show_hint = Bool(st, "show_hint", s.show_hint);
    s.show_names = Bool(st, "show_names", s.show_names);
    s.exit_button = Bool(st, "exit_button", s.exit_button);
    s.exit_requires_pin = Bool(st, "exit_requires_pin", s.exit_requires_pin);
    s.settings_button = Bool(st, "settings_button", s.settings_button);
    s.settings_requires_pin = Bool(st, "settings_requires_pin", s.settings_requires_pin);
    s.add_button = Bool(st, "add_button", s.add_button);
    s.add_requires_pin = Bool(st, "add_requires_pin", s.add_requires_pin);
    s.layout = Str(st, "layout", s.layout);
    s.sort_order = Str(st, "sort_order", s.sort_order);
    s.list_details = Bool(st, "list_details", s.list_details);
    s.background_fit = Str(st, "background_fit", s.background_fit);
    s.logging = Bool(st, "logging", s.logging);
    s.fanart_bg = Bool(st, "fanart_bg", s.fanart_bg);
    s.always_on_top = Bool(st, "always_on_top", s.always_on_top);
    s.hide_windows = Bool(st, "hide_windows", s.hide_windows);
    s.display_resolution = Str(st, "display_resolution");
    s.display_refresh = int(Num(st, "display_refresh", 0));
    s.bg_mode = Str(st, "bg_mode", s.bg_mode);
    s.background_image = ExpandEnv(Str(st, "background_image"));
    s.font_family = Str(st, "font_family", s.font_family);
    const QString ts = Str(st, "text_size", QStringLiteral("Normal"));
    s.text_scale = ts == QStringLiteral("Liten")        ? 0.85
                   : ts == QStringLiteral("Stor")       ? 1.2
                   : ts == QStringLiteral("Extra stor") ? 1.45
                                                        : 1.0;
    s.tile_border = qBound(1, int(Num(st, "tile_border", s.tile_border)), 20);
    s.session_minutes = Num(st, "session_minutes", s.session_minutes);
    s.warn_minutes = Num(st, "warn_minutes", s.warn_minutes);
    s.startup_grace_seconds = Num(st, "startup_grace_seconds", s.startup_grace_seconds);

    const QJsonObject pad = st.value(QStringLiteral("controller")).toObject();
    s.pad_enabled = Bool(pad, "enabled", s.pad_enabled);
    s.pad_pointer = Str(pad, "mode") == QStringLiteral("Muspekaren");
    s.guide_action = Str(pad, "guide", s.guide_action);
    s.cursor_speed = Num(pad, "cursor_speed", s.cursor_speed);
    s.deadzone = Num(pad, "deadzone", s.deadzone);
    s.hide_gamebar = Bool(pad, "hide_gamebar", s.hide_gamebar);

    const QJsonObject th = st.value(QStringLiteral("theme")).toObject();
    s.theme.bg = Col(th, "bg", s.theme.bg);
    s.theme.bg2 = Col(th, "bg2", s.theme.bg2);
    s.theme.header = Col(th, "header", s.theme.header);
    s.theme.tile = Col(th, "tile", s.theme.tile);
    s.theme.tile_text = Col(th, "tile_text", s.theme.tile_text);
    s.theme.accent = Col(th, "accent", s.theme.accent);
    s.theme.muted = Col(th, "muted", s.theme.muted);

    for (const auto& v : raw.value(QStringLiteral("games")).toArray()) {
        const QJsonObject o = v.toObject();
        Game g;
        g.name = Str(o, "name");
        g.path = Str(o, "path");
        if (g.name.isEmpty() || g.path.isEmpty()) {
            continue;
        }
        g.args = Args(o.value(QStringLiteral("args")));
        g.process = Str(o, "process");
        g.workdir = ExpandEnv(Str(o, "workdir"));
        g.image = ExpandEnv(Str(o, "image"));
        g.fanart = ExpandEnv(Str(o, "fanart"));
        g.rom = Str(o, "rom");
        g.system = Str(o, "system");
        g.color = Str(o, "color");
        g.genre = Str(o, "genre");
        g.year = Str(o, "year");
        g.developer = Str(o, "developer");
        g.description = Str(o, "description");
        g.savedir = ExpandEnv(Str(o, "savedir"));
        g.session_minutes = o.contains(QStringLiteral("session_minutes"))
                                ? Num(o, "session_minutes", -1)
                                : -1;
        // relativa bildsökvägar räknas från kioskmappen
        for (QString* img : {&g.image, &g.fanart}) {
            if (!img->isEmpty() && QFileInfo(*img).isRelative()) {
                *img = folder + QLatin1Char('/') + *img;
            }
        }
        // Gamla Switch-poster: emulatorn som program och spelfilen efter -g
        if (g.rom.isEmpty()) {
            const int gi = g.args.indexOf(QStringLiteral("-g"));
            if (gi >= 0 && gi + 1 < g.args.size() && IsSwitchFile(g.args[gi + 1])) {
                g.rom = g.args[gi + 1];
            }
        }
        games.push_back(g);
    }
    return true;
}

void Config::SetGameField(const Game& g, const QString& key, const QString& value) {
    QJsonArray arr = raw.value(QStringLiteral("games")).toArray();
    for (int i = 0; i < arr.size(); ++i) {
        QJsonObject o = arr[i].toObject();
        if (o.value(QStringLiteral("name")).toString() == g.name &&
            o.value(QStringLiteral("path")).toString() == g.path) {
            o.insert(key, value);
            arr[i] = o;
        }
    }
    raw.insert(QStringLiteral("games"), arr);
    Save();
}

bool Config::Save() const {
    if (path.isEmpty()) {
        return false;
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        return false;
    }
    f.write(QJsonDocument(raw).toJson(QJsonDocument::Indented));
    return f.commit();
}

void Config::LogSession(const Game& g, qint64 start_ms, qint64 end_ms,
                        const QString& reason) const {
    if (!s.logging || folder.isEmpty()) {
        return;
    }
    const QString log_path = folder + QStringLiteral("/spellogg.csv");
    const bool fresh = !QFileInfo::exists(log_path);
    QFile f(log_path);
    if (!f.open(QIODevice::Append)) {
        return;
    }
    const auto st = QDateTime::fromMSecsSinceEpoch(start_ms);
    const auto en = QDateTime::fromMSecsSinceEpoch(end_ms);
    auto cell = [](QString v) {
        if (v.contains(QLatin1Char(';')) || v.contains(QLatin1Char('"'))) {
            v.replace(QStringLiteral("\""), QStringLiteral("\"\""));
            v = QLatin1Char('"') + v + QLatin1Char('"');
        }
        return v;
    };
    QByteArray out;
    if (fresh) {
        out += QByteArray("\xEF\xBB\xBF") + "datum;spel;start;slut;minuter;avslutat\r\n";
    }
    const double mins = qRound((end_ms - start_ms) / 6000.0) / 10.0;
    const QString row = QStringList{st.toString(QStringLiteral("yyyy-MM-dd")), cell(g.name),
                                    st.toString(QStringLiteral("HH:mm:ss")),
                                    en.toString(QStringLiteral("HH:mm:ss")),
                                    QString::number(mins, 'f', 1), cell(reason)}
                            .join(QLatin1Char(';'));
    out += row.toUtf8() + "\r\n";
    f.write(out);
}

std::map<QString, Stats> Config::ReadStats() const {
    std::map<QString, Stats> out;
    QFile f(folder + QStringLiteral("/spellogg.csv"));
    if (!f.open(QIODevice::ReadOnly)) {
        return out;
    }
    QTextStream in(&f);
    in.setEncoding(QStringConverter::Utf8);
    bool first = true;
    while (!in.atEnd()) {
        QString line = in.readLine();
        if (first) {
            first = false;
            continue;
        }
        // enkel CSV med ; och "citat"
        QStringList cols;
        QString cur;
        bool quoted = false;
        for (int i = 0; i < line.size(); ++i) {
            const QChar c = line[i];
            if (quoted) {
                if (c == QLatin1Char('"') && i + 1 < line.size() && line[i + 1] == QLatin1Char('"')) {
                    cur += c;
                    ++i;
                } else if (c == QLatin1Char('"')) {
                    quoted = false;
                } else {
                    cur += c;
                }
            } else if (c == QLatin1Char('"')) {
                quoted = true;
            } else if (c == QLatin1Char(';')) {
                cols << cur;
                cur.clear();
            } else {
                cur += c;
            }
        }
        cols << cur;
        if (cols.size() < 5) {
            continue;
        }
        Stats& stat = out[cols[1]];
        stat.minutes += QString(cols[4]).replace(QLatin1Char(','), QLatin1Char('.')).toDouble();
        stat.count += 1;
        const QString when = cols[0] + QLatin1Char(' ') + cols[2];
        if (when > stat.last) {
            stat.last = when;
        }
    }
    return out;
}

} // namespace Kiosk
