// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yuzu/kiosk/kiosk_saves.h"

#include <algorithm>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QThread>
#include <QUdpSocket>

namespace Kiosk::Saves {

namespace {

constexpr quint16 kVicePort = 6510;
constexpr quint16 kRetroArchPort = 55355;

QString Safe(const QString& name) {
    QString out = name;
    out.remove(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}_\\- ]")));
    out = out.simplified();
    return out.isEmpty() ? QStringLiteral("spel") : out.left(60);
}

bool CopyTree(const QString& from, const QString& to, QString* error) {
    QDir().mkpath(to);
    QDirIterator it(from, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString src = it.next();
        const QString rel = QDir(from).relativeFilePath(src);
        const QString dst = QDir(to).filePath(rel);
        QDir().mkpath(QFileInfo(dst).absolutePath());
        QFile::remove(dst);
        if (!QFile::copy(src, dst)) {
            *error = QStringLiteral("Kunde inte kopiera %1").arg(QDir::toNativeSeparators(src));
            return false;
        }
    }
    return true;
}

QString Norm(const QString& s) {
    QString out;
    for (const QChar c : s.toLower()) {
        if (c.isLetterOrNumber()) {
            out += c;
        }
    }
    return out;
}

} // namespace

QString Root(const QString& kiosk_folder, const QString& game_name) {
    return QDir(kiosk_folder).filePath(QStringLiteral("sparningar/") + Safe(game_name));
}

std::vector<Entry> List(const QString& root) {
    std::vector<Entry> out;
    const QDir dir(root);
    for (const QFileInfo& fi : dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot)) {
        Entry e;
        e.path = fi.absoluteFilePath();
        if (fi.isDir()) {
            QFile mf(QDir(e.path).filePath(QStringLiteral("manifest.json")));
            if (!mf.open(QIODevice::ReadOnly)) {
                continue;
            }
            const QJsonObject m = QJsonDocument::fromJson(mf.readAll()).object();
            e.when = QDateTime::fromString(m.value(QStringLiteral("when")).toString(), Qt::ISODate);
            e.note = m.value(QStringLiteral("note")).toString();
        } else if (fi.suffix().toLower() == QStringLiteral("vsf")) {
            e.when = fi.lastModified();
        } else {
            continue;
        }
        out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return a.when > b.when; });
    return out;
}

QString Backup(const QString& root, const QString& base, const QStringList& rel_dirs, const QString& note,
               QString* error) {
    error->clear();
    const QDateTime now = QDateTime::currentDateTime();
    QString dir = QDir(root).filePath(now.toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")));
    for (int n = 2; QFileInfo::exists(dir); ++n) {
        dir = QDir(root).filePath(now.toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")) +
                                  QStringLiteral("_%1").arg(n));
    }
    QJsonArray dirs;
    for (const auto& rel : rel_dirs) {
        const QString src = rel == QStringLiteral(".") ? base : QDir(base).filePath(rel);
        if (!QFileInfo(src).isDir()) {
            continue;
        }
        if (!CopyTree(src, QDir(dir).filePath(QStringLiteral("files/") + (rel == QStringLiteral(".")
                                                                               ? QStringLiteral("_")
                                                                               : rel)),
                      error)) {
            QDir(dir).removeRecursively();
            return {};
        }
        dirs.append(rel);
    }
    if (dirs.isEmpty()) {
        *error = QStringLiteral("Spelet har inga sparfiler att kopiera än. Spara i spelet först.");
        return {};
    }
    QJsonObject m{{QStringLiteral("when"), now.toString(Qt::ISODate)},
                  {QStringLiteral("base"), base},
                  {QStringLiteral("dirs"), dirs},
                  {QStringLiteral("note"), note}};
    QSaveFile mf(QDir(dir).filePath(QStringLiteral("manifest.json")));
    if (!mf.open(QIODevice::WriteOnly)) {
        *error = QStringLiteral("Kunde inte spara i %1").arg(QDir::toNativeSeparators(dir));
        return {};
    }
    mf.write(QJsonDocument(m).toJson());
    mf.commit();
    return dir;
}

bool Restore(const QString& entry, const QString& base_override, QString* error) {
    error->clear();
    QFile mf(QDir(entry).filePath(QStringLiteral("manifest.json")));
    if (!mf.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Sparningen är trasig (manifest.json saknas).");
        return false;
    }
    const QJsonObject m = QJsonDocument::fromJson(mf.readAll()).object();
    const QString base = base_override.isEmpty() ? m.value(QStringLiteral("base")).toString() : base_override;
    for (const auto& v : m.value(QStringLiteral("dirs")).toArray()) {
        const QString rel = v.toString();
        const QString target = rel == QStringLiteral(".") ? base : QDir(base).filePath(rel);
        const QString src = QDir(entry).filePath(QStringLiteral("files/") +
                                                 (rel == QStringLiteral(".") ? QStringLiteral("_") : rel));
        QDir(target).removeRecursively(); // spelets nuvarande filer (en kopia togs innan)
        if (!CopyTree(src, target, error)) {
            return false;
        }
    }
    return true;
}

namespace {

bool ViceMonitor(const QByteArray& command, QString* error) {
    QTcpSocket s;
    s.connectToHost(QHostAddress::LocalHost, kVicePort);
    if (!s.waitForConnected(1500)) {
        *error = QStringLiteral("Får ingen kontakt med VICE. Starta spelet från kiosken igen, så kan "
                                "det sparas.");
        return false;
    }
    s.waitForReadyRead(300); // monitorns prompt
    s.readAll();
    s.write(command + "\n");
    s.waitForBytesWritten(1000);
    s.waitForReadyRead(3000); // svaret när filen är skriven/läst
    s.readAll();
    s.write("x\n"); // lämna monitorn: spelet fortsätter
    s.waitForBytesWritten(1000);
    s.disconnectFromHost();
    return true;
}

} // namespace

bool ViceSave(const QString& file, QString* error) {
    QDir().mkpath(QFileInfo(file).absolutePath());
    const QString p = QDir::fromNativeSeparators(file);
    if (!ViceMonitor(QStringLiteral("dump \"%1\"").arg(p).toUtf8(), error)) {
        return false;
    }
    for (int i = 0; i < 20 && !QFileInfo::exists(file); ++i) {
        QThread::msleep(100);
    }
    if (!QFileInfo::exists(file)) {
        *error = QStringLiteral("VICE sparade inte. Försök igen.");
        return false;
    }
    return true;
}

bool ViceLoad(const QString& file, QString* error) {
    return ViceMonitor(QStringLiteral("undump \"%1\"").arg(QDir::fromNativeSeparators(file)).toUtf8(), error);
}

bool RetroArchCommand(const QString& command, QString* error) {
    QUdpSocket s;
    if (s.writeDatagram(command.toUtf8(), QHostAddress::LocalHost, kRetroArchPort) < 0) {
        *error = QStringLiteral("Får ingen kontakt med RetroArch.");
        return false;
    }
    return true;
}

bool IsVice(const QString& exe) {
    static const QRegularExpression re(
        QStringLiteral("^(x64sc|x64|x64dtv|x128|xvic|xpet|xplus4|xcbm2|xcbm5x0|xscpu64)\\.exe$"),
        QRegularExpression::CaseInsensitiveOption);
    return re.match(QFileInfo(exe).fileName()).hasMatch();
}

bool IsRetroArch(const QString& exe) {
    return QFileInfo(exe).fileName().compare(QStringLiteral("retroarch.exe"), Qt::CaseInsensitive) == 0;
}

QStringList ViceArgs() {
    return {QStringLiteral("-remotemonitor"), QStringLiteral("-remotemonitoraddress"),
            QStringLiteral("ip4://127.0.0.1:%1").arg(kVicePort)};
}

QStringList RetroArchArgs(const QString& kiosk_folder) {
    const QString cfg = QDir(kiosk_folder).filePath(QStringLiteral(".bildcache/witch_retroarch.cfg"));
    QDir().mkpath(QFileInfo(cfg).absolutePath());
    QSaveFile f(cfg);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QStringLiteral("network_cmd_enable = \"true\"\nnetwork_cmd_port = \"%1\"\n")
                    .arg(kRetroArchPort)
                    .toUtf8());
        f.commit();
    }
    return {QStringLiteral("--appendconfig"), QDir::toNativeSeparators(cfg)};
}

QString GuessPcSaveDir(const QString& game_name) {
    const QString want = Norm(game_name);
    if (want.size() < 3) {
        return {};
    }
    const QString home = QDir::homePath();
    const QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    QStringList roots = {docs + QStringLiteral("/My Games"), home + QStringLiteral("/Saved Games"),
                         docs, home + QStringLiteral("/AppData/Roaming"),
                         home + QStringLiteral("/AppData/Local"), home + QStringLiteral("/AppData/LocalLow")};
    // AppData\LocalLow och Roaming har ofta utgivaren som mellannivå
    QStringList second;
    for (const char* sub : {"/AppData/LocalLow", "/AppData/Roaming", "/AppData/Local"}) {
        for (const auto& pub : QDir(home + QLatin1String(sub)).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            second << home + QLatin1String(sub) + QLatin1Char('/') + pub;
        }
    }
    roots += second;
    QString best;
    int best_score = 0;
    for (const auto& root : roots) {
        for (const auto& name : QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString n = Norm(name);
            if (n.size() < 3) {
                continue;
            }
            const int score = n == want ? 3 : (want.startsWith(n) || n.startsWith(want)) ? 2 : 0;
            if (score > best_score) {
                best_score = score;
                best = QDir(root).filePath(name);
            }
        }
    }
    return QDir::toNativeSeparators(best);
}

} // namespace Kiosk::Saves
