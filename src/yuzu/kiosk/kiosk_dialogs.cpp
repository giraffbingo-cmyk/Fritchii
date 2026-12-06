// SPDX-FileCopyrightText: Copyright 2026 Witch
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yuzu/kiosk/kiosk_dialogs.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

#include "yuzu/kiosk/kiosk_config.h"
#include "yuzu/kiosk/kiosk_saves.h"
#include "yuzu/kiosk/kiosk_win.h"

namespace Kiosk {

namespace {

// ------------------------------------------------------------------ inställningarnas schema

enum class Kind { Text, Pin, Int, Float, Bool, Choice, Color, Image };

struct Field {
    QString key;
    QString label;
    Kind kind;
    QString help;
    QStringList choices;
    double min = 0, max = 0;
};

const QStringList kFonts = {
    QStringLiteral("Segoe UI"),    QStringLiteral("Bahnschrift"),   QStringLiteral("Arial"),
    QStringLiteral("Verdana"),     QStringLiteral("Trebuchet MS"),  QStringLiteral("Tahoma"),
    QStringLiteral("Georgia"),     QStringLiteral("Consolas"),      QStringLiteral("Courier New"),
    QStringLiteral("Comic Sans MS"), QStringLiteral("Impact")};

QString L(const char* s) {
    return QString::fromUtf8(s);
}

std::vector<std::pair<QString, std::vector<Field>>> Schema() {
    using K = Kind;
    return {
        {L("Allmänt"),
         {{L("columns"), L("Spel per rad"), K::Int,
           L("Hur många spel som får plats i bredd. Snabbändra i menyn med LB/RB."), {}, 1, 12},
          {L("rows"), L("Rader som syns på skärmen"), K::Int,
           L("0 = automatiskt. 1–8 = rutorna krymps så att så många rader får plats."), {}, 0, 8},
          {L("title"), L("Rubrik"), K::Text, L("Texten högst upp till vänster."), {}},
          {L("subtitle"), L("Underrubrik"), K::Text, {}, {}},
          {L("admin_pin"), L("PIN-kod"), K::Pin,
           L("Krävs för inställningar, att lägga till spel och att avsluta."), {}},
          {L("image_folder"), L("Mapp för omslagsbilder"), K::Text,
           L("Lämna tomt för Bilder\\Spelkiosk. Nya omslag sparas här."), {}}}},
        {L("Funktioner"),
         {{L("show_clock"), L("Visa klocka"), K::Bool, {}, {}},
          {L("show_hint"), L("Visa hjälptext längst ner"), K::Bool, {}, {}},
          {L("settings_button"), L("Visa knappen ⚙ Inställningar"), K::Bool,
           L("Dold knapp? Inställningarna nås alltid med Ctrl+Shift+F12."), {}},
          {L("settings_requires_pin"), L("Inställningar och Witch-menyerna kräver PIN-kod"), K::Bool, {}, {}},
          {L("add_button"), L("Visa knappen ＋ Lägg till spel"), K::Bool, {}, {}},
          {L("add_requires_pin"), L("Lägg till spel kräver PIN-kod"), K::Bool, {}, {}},
          {L("exit_button"), L("Visa knappen ⏻ Avsluta"), K::Bool, {}, {}},
          {L("exit_requires_pin"), L("Avsluta kräver PIN-kod"), K::Bool, {}, {}},
          {L("logging"), L("Logga spelpass i spellogg.csv"), K::Bool, {}, {}},
          {L("always_on_top"), L("Kiosken alltid överst"), K::Bool, {}, {}},
          {L("hide_windows"), L("Dölj Windows medan kiosken körs"), K::Bool,
           L("Döljer aktivitetsfältet, spärrar Windows-tangenten, Alt+Tab och Ctrl+Esc och stänger av "
             "aviseringar. Allt återställs när kiosken avslutas."), {}}}},
        {L("Speltid"),
         {{L("session_minutes"), L("Tidsgräns per spelpass (minuter)"), K::Int,
           L("0 = ingen tidsgräns. Kan ändras per spel."), {}, 0, 1440},
          {L("warn_minutes"), L("Varning innan tiden är slut (minuter)"), K::Int, {}, {}, 0, 60},
          {L("startup_grace_seconds"), L("Väntetid för Steam/Epic-spel (sekunder)"), K::Int,
           L("Hur länge kiosken väntar på att ett spel startar via en launcher."), {}, 5, 600}}},
        {L("Handkontroll"),
         {{L("controller.enabled"), L("Använd Xbox-kontroll i kiosken"), K::Bool, {}, {}},
          {L("controller.hide_gamebar"), L("Stäng av Windows Xbox Game Bar"), K::Bool,
           L("Xbox-knappen öppnar då bara kioskens meny. Återställs när kiosken avslutas."), {}},
          {L("controller.guide"), L("Xbox-knappen under spel"), K::Choice,
           L("Menyn frågar alltid innan ett spel stängs."),
           {L("Visa kiosken (spelet fortsätter)"), L("Av")}},
          {L("controller.mode"), L("Kontrollen styr"), K::Choice,
           L("Markeringen: spaken flyttar ramen, A startar. Muspekaren: spaken styr pekaren, A klickar."),
           {L("Markeringen"), L("Muspekaren")}},
          {L("controller.cursor_speed"), L("Pekarens hastighet"), K::Float, L("Standard 22."), {}, 1, 100},
          {L("controller.deadzone"), L("Dödzon för spaken"), K::Float,
           L("0–0.9. Höj om pekaren glider av sig själv."), {}, 0, 0.9}}},
        {L("Utseende"),
         {{L("layout"), L("Visning"), K::Choice,
           L("Rutnät: alla spel i rader. Karusell: bläddra åt sidan med stor fanart. Lista: med speltid m.m."),
           {L("Rutnät"), L("Karusell"), L("Lista")}},
          {L("sort_order"), L("Sortera spelen"), K::Choice, {},
           {L("Egen ordning"), L("Namn"), L("Mest spelad"), L("Senast spelad")}},
          {L("list_details"), L("Lista: visa detaljpanel till höger"), K::Bool, {}, {}},
          {L("fanart_bg"), L("Visa markerat spels fanart som bakgrund"), K::Bool, {}, {}},
          {L("theme.header"), L("Rubrikrad"), K::Color, {}, {}},
          {L("theme.tile"), L("Spelrutor"), K::Color, {}, {}},
          {L("theme.tile_text"), L("Text"), K::Color, {}, {}},
          {L("theme.accent"), L("Markering / knappar"), K::Color, {}, {}},
          {L("theme.muted"), L("Hjälptext"), K::Color, {}, {}},
          {L("font_family"), L("Typsnitt"), K::Choice, {}, kFonts},
          {L("text_size"), L("Textstorlek"), K::Choice, {},
           {L("Liten"), L("Normal"), L("Stor"), L("Extra stor")}},
          {L("tile_border"), L("Markeringens tjocklek"), K::Int, {}, {}, 1, 20},
          {L("show_names"), L("Visa spelnamn under omslagen"), K::Bool, {}, {}}}},
        {L("Bakgrund"),
         {{L("bg_mode"), L("Bakgrund"), K::Choice, {}, {L("Enfärgad"), L("Toning"), L("Bild")}},
          {L("theme.bg"), L("Färg (överst)"), K::Color, {}, {}},
          {L("theme.bg2"), L("Tona till (nederst)"), K::Color, {}, {}},
          {L("background_image"), L("Bakgrundsbild"), K::Image, {}, {}},
          {L("background_fit"), L("Bildens placering"), K::Choice, {},
           {L("Fyll skärmen"), L("Centrera")}}}},
    };
}

QJsonObject Defaults() {
    QJsonObject theme{{L("bg"), L("#0f1117")},     {L("bg2"), L("#1a2234")},
                      {L("header"), L("#161a23")}, {L("tile"), L("#1e2330")},
                      {L("tile_text"), L("#e8eaf0")}, {L("accent"), L("#4f8cff")},
                      {L("muted"), L("#8a90a2")}};
    QJsonObject pad{{L("enabled"), true},
                    {L("hide_gamebar"), true},
                    {L("mode"), L("Markeringen")},
                    {L("guide"), L("Visa kiosken (spelet fortsätter)")},
                    {L("cursor_speed"), 22},
                    {L("deadzone"), 0.24}};
    return QJsonObject{{L("title"), L("Spelkiosk")}, {L("subtitle"), L("Välj ett spel")},
                       {L("admin_pin"), L("1234")}, {L("image_folder"), L("")},
                       {L("columns"), 8}, {L("rows"), 0},
                       {L("show_clock"), true}, {L("show_hint"), true},
                       {L("settings_button"), true}, {L("settings_requires_pin"), true},
                       {L("add_button"), true}, {L("add_requires_pin"), true},
                       {L("exit_button"), true}, {L("exit_requires_pin"), true},
                       {L("logging"), true}, {L("always_on_top"), true},
                       {L("hide_windows"), true},
                       {L("session_minutes"), 0}, {L("warn_minutes"), 2},
                       {L("startup_grace_seconds"), 90}, {L("layout"), L("Rutnät")},
                       {L("sort_order"), L("Egen ordning")}, {L("list_details"), true},
                       {L("fanart_bg"), false}, {L("font_family"), L("Segoe UI")},
                       {L("text_size"), L("Normal")}, {L("tile_border"), 5},
                       {L("show_names"), true}, {L("bg_mode"), L("Toning")},
                       {L("background_image"), L("")}, {L("background_fit"), L("Fyll skärmen")},
                       {L("controller"), pad}, {L("theme"), theme}};
}

const std::vector<std::pair<QString, QStringList>>& Themes() {
    // ordning: bg, bg2, header, tile, tile_text, accent, muted
    static const std::vector<std::pair<QString, QStringList>> t = {
        {L("Midnatt"), {L("#0f1117"), L("#1a2234"), L("#161a23"), L("#1e2330"), L("#e8eaf0"), L("#4f8cff"), L("#8a90a2")}},
        {L("Neon"), {L("#0b0614"), L("#2a0b45"), L("#140a24"), L("#1f1135"), L("#f6ecff"), L("#ff2bd6"), L("#a38cc4")}},
        {L("C64"), {L("#352879"), L("#40318d"), L("#2a1f63"), L("#483aaa"), L("#c8c2ff"), L("#7abfc7"), L("#8c83d6")}},
        {L("Skog"), {L("#0f1a14"), L("#1d3a2a"), L("#14241b"), L("#1c3326"), L("#e6f2ea"), L("#5fd08a"), L("#86a493")}},
        {L("Solnedgång"), {L("#1a0f14"), L("#4a1f2c"), L("#2a1520"), L("#3a1d2a"), L("#ffeef0"), L("#ff7a45"), L("#c39aa6")}},
        {L("Is"), {L("#0c1620"), L("#163448"), L("#10202e"), L("#17303f"), L("#e8f6ff"), L("#4fd2ff"), L("#8fb1c4")}},
        {L("Ljust"), {L("#eef1f6"), L("#d9e2f1"), L("#ffffff"), L("#ffffff"), L("#1a1d26"), L("#2f6fed"), L("#6b7280")}},
        {L("Hög kontrast"), {L("#000000"), L("#000000"), L("#000000"), L("#000000"), L("#ffffff"), L("#ffff00"), L("#ffffff")}},
    };
    return t;
}

QJsonValue GetPath(const QJsonObject& root, const QString& key) {
    const QStringList parts = key.split(QLatin1Char('.'));
    QJsonValue v = root;
    for (const auto& part : parts) {
        v = v.toObject().value(part);
    }
    return v;
}

void SetPath(QJsonObject& root, const QStringList& parts, int i, const QJsonValue& value) {
    if (i == parts.size() - 1) {
        root.insert(parts[i], value);
        return;
    }
    QJsonObject child = root.value(parts[i]).toObject();
    SetPath(child, parts, i + 1, value);
    root.insert(parts[i], child);
}

void SetPath(QJsonObject& root, const QString& key, const QJsonValue& value) {
    SetPath(root, key.split(QLatin1Char('.')), 0, value);
}

QString SafeName(const QString& name) {
    QString out = name;
    out.remove(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}_\\- ]")));
    out = out.trimmed().replace(QLatin1Char(' '), QLatin1Char('_')).left(60);
    return out.isEmpty() ? QStringLiteral("omslag") : out;
}

QByteArray HttpGet(QNetworkAccessManager& net, const QUrl& url, int* status) {
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Mozilla/5.0 Witch-Spelkiosk"));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply* reply = net.get(req);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(15000);
    loop.exec();
    QByteArray body;
    *status = 0;
    if (reply->isFinished()) {
        *status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        body = reply->readAll();
    } else {
        reply->abort();
    }
    reply->deleteLater();
    return body;
}

QString SaveImage(const QByteArray& data, const QString& folder, const QString& file, int max_side) {
    QImage img;
    if (data.isEmpty() || !img.loadFromData(data) || img.width() < 64) {
        return {};
    }
    if (std::max(img.width(), img.height()) > max_side) {
        img = img.width() >= img.height()
                  ? img.scaledToWidth(max_side, Qt::SmoothTransformation)
                  : img.scaledToHeight(max_side, Qt::SmoothTransformation);
    }
    QDir().mkpath(folder);
    const QString path = QDir(folder).filePath(file);
    return img.save(path, "JPG", 90) ? QDir::toNativeSeparators(path) : QString{};
}

QString StripHtml(QString s) {
    s.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
    s.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    s.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    s.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
    return s.simplified();
}

} // namespace

QString ImageFolder(const QJsonObject& settings) {
    const QString own = ExpandEnv(settings.value(QStringLiteral("image_folder")).toString().trimmed());
    if (!own.isEmpty()) {
        return own;
    }
    QString pics = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (pics.isEmpty()) {
        pics = QDir::homePath() + QStringLiteral("/Pictures");
    }
    return QDir::toNativeSeparators(pics + QStringLiteral("/Spelkiosk"));
}

SteamArt FetchSteamArt(const QString& name, const QString& path, const QString& folder) {
    SteamArt art;
    QNetworkAccessManager net;
    int status = 0;
    QString appid;
    static const QRegularExpression steam_re(QStringLiteral("steam://(?:rungameid|run)/(\\d+)"));
    const auto m = steam_re.match(path);
    if (m.hasMatch()) {
        appid = m.captured(1);
    } else {
        QUrl url(QStringLiteral("https://store.steampowered.com/api/storesearch/"));
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("term"), name);
        q.addQueryItem(QStringLiteral("l"), QStringLiteral("swedish"));
        q.addQueryItem(QStringLiteral("cc"), QStringLiteral("SE"));
        url.setQuery(q);
        const auto doc = QJsonDocument::fromJson(HttpGet(net, url, &status));
        const auto items = doc.object().value(QStringLiteral("items")).toArray();
        if (status != 200) {
            art.error = QStringLiteral("Kunde inte nå Steam (kontrollera internet).");
            return art;
        }
        if (items.isEmpty()) {
            art.error = QStringLiteral("Hittade inget spel som heter ”%1” på Steam.").arg(name);
            return art;
        }
        appid = QString::number(items.first().toObject().value(QStringLiteral("id")).toInteger());
    }
    QStringList covers, fans;
    const auto details = QJsonDocument::fromJson(HttpGet(
        net, QUrl(QStringLiteral("https://store.steampowered.com/api/appdetails?appids=%1&l=swedish").arg(appid)),
        &status));
    const QJsonObject info =
        details.object().value(appid).toObject().value(QStringLiteral("data")).toObject();
    for (const char* k : {"header_image", "capsule_imagev5", "capsule_image"}) {
        const QString u = info.value(QLatin1String(k)).toString();
        if (!u.isEmpty()) {
            covers << u;
        }
    }
    for (const char* k : {"background_raw", "background"}) {
        const QString u = info.value(QLatin1String(k)).toString();
        if (!u.isEmpty()) {
            fans << u;
        }
    }
    for (const char* host : {"https://shared.cloudflare.steamstatic.com/store_item_assets/steam/apps",
                             "https://cdn.cloudflare.steamstatic.com/steam/apps"}) {
        covers << QStringLiteral("%1/%2/header.jpg").arg(QLatin1String(host), appid);
        fans.prepend(QStringLiteral("%1/%2/library_hero.jpg").arg(QLatin1String(host), appid));
    }
    art.description = StripHtml(info.value(QStringLiteral("short_description")).toString()).left(600);
    QStringList devs;
    for (const auto& d : info.value(QStringLiteral("developers")).toArray()) {
        devs << d.toString();
    }
    art.developer = devs.mid(0, 2).join(QStringLiteral(", "));
    static const QRegularExpression year_re(QStringLiteral("(19|20)\\d\\d"));
    const auto ym = year_re.match(
        info.value(QStringLiteral("release_date")).toObject().value(QStringLiteral("date")).toString());
    if (ym.hasMatch()) {
        art.year = ym.captured(0);
    }
    QStringList genres;
    for (const auto& gv : info.value(QStringLiteral("genres")).toArray()) {
        genres << gv.toObject().value(QStringLiteral("description")).toString();
    }
    art.genre = genres.mid(0, 3).join(QStringLiteral(", "));

    const QString base = SafeName(name);
    for (const auto& u : covers) {
        art.cover = SaveImage(HttpGet(net, QUrl(u), &status), folder, base + QStringLiteral(".jpg"), 960);
        if (!art.cover.isEmpty()) {
            break;
        }
    }
    for (const auto& u : fans) {
        art.fanart = SaveImage(HttpGet(net, QUrl(u), &status), folder,
                               base + QStringLiteral("_fanart.jpg"), 1920);
        if (!art.fanart.isEmpty()) {
            break;
        }
    }
    if (art.cover.isEmpty() && art.fanart.isEmpty()) {
        art.error = QStringLiteral("Steam hade inga bilder för spelet.");
    }
    return art;
}

// ------------------------------------------------------------------ spel

GameDialog::GameDialog(const QJsonObject& game_, const QJsonObject& settings_, QWidget* parent)
    : QDialog(parent), game(game_), settings(settings_) {
    setWindowTitle(game.isEmpty() ? QStringLiteral("Lägg till spel") : QStringLiteral("Redigera spel"));
    setMinimumWidth(760);
    auto* form = new QFormLayout;
    struct Row {
        const char* key;
        const char* label;
        const char* help;
        int browse; // 0 = ingen, 1 = spelfil, 2 = bild, 3 = mapp
    };
    const Row rows[] = {
        {"name", "Namn *", "Det som visas på rutan.", 0},
        {"path", "Spelfil eller länk *",
         "En .exe-fil, en genväg, steam://rungameid/730 – eller ett Switch-spel (.nsp, .xci, .nup).", 1},
        {"process", "Processnamn", "T.ex. cs2.exe. Behövs för spel som startar via Steam/Epic.", 0},
        {"args", "Startparametrar", "Valfritt, t.ex. -fullscreen", 0},
        {"image", "Omslagsbild", "", 2},
        {"fanart", "Fanart", "Stor bakgrundsbild som visas när spelet är markerat.", 2},
        {"savedir", "Sparmapp (PC-spel)",
         "Där spelet sparar, så att kiosken kan göra sparkopior. Behövs inte för Switch- och retrospel.", 3},
        {"session_minutes", "Tidsgräns (min)", "Tomt = vanliga inställningen. 0 = obegränsat.", 0},
        {"genre", "Genre", "", 0},
        {"year", "År", "", 0},
        {"developer", "Utvecklare", "", 0},
    };
    for (const auto& r : rows) {
        const QString key = QLatin1String(r.key);
        auto* edit = new QLineEdit;
        QJsonValue v = game.value(key);
        if (key == QStringLiteral("path") && !game.value(QStringLiteral("rom")).toString().isEmpty()) {
            v = game.value(QStringLiteral("rom")); // Switch-spel: visa spelfilen
        }
        if (v.isArray()) {
            QStringList parts;
            for (const auto& a : v.toArray()) {
                parts << a.toString();
            }
            edit->setText(parts.join(QLatin1Char(' ')));
        } else if (v.isDouble()) {
            edit->setText(QString::number(v.toDouble()));
        } else {
            edit->setText(v.toString());
        }
        edits[key] = edit;
        auto* row = new QHBoxLayout;
        row->addWidget(edit, 1);
        if (r.browse == 3) {
            auto* b = new QPushButton(QStringLiteral("Bläddra…"));
            connect(b, &QPushButton::clicked, this, [this, edit] {
                const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("Välj sparmappen"),
                                                                    edit->text());
                if (!d.isEmpty()) {
                    edit->setText(QDir::toNativeSeparators(d));
                }
            });
            auto* guess = new QPushButton(QStringLiteral("🔍 Hitta"));
            connect(guess, &QPushButton::clicked, this, [this, edit] {
                const QString d = Saves::GuessPcSaveDir(edits[QStringLiteral("name")]->text());
                if (d.isEmpty()) {
                    status->setText(QStringLiteral("Hittade ingen sparmapp. Välj den med Bläddra."));
                } else {
                    edit->setText(d);
                    status->setText(QStringLiteral("Kontrollera att mappen stämmer: %1").arg(d));
                }
            });
            row->addWidget(b);
            row->addWidget(guess);
        } else if (r.browse) {
            auto* b = new QPushButton(QStringLiteral("Bläddra…"));
            const bool is_image = r.browse == 2;
            connect(b, &QPushButton::clicked, this, [this, edit, is_image, key] {
                const QString f = QFileDialog::getOpenFileName(
                    this, is_image ? QStringLiteral("Välj bild") : QStringLiteral("Välj spelet"),
                    QFileInfo(edit->text()).absolutePath(),
                    is_image ? QStringLiteral("Bilder (*.png *.jpg *.jpeg *.bmp *.webp *.gif);;Alla filer (*.*)")
                             : QStringLiteral("Spel (*.exe *.lnk *.url *.bat *.nsp *.xci *.nsz *.xcz *.nup "
                                              "main);;Alla filer (*.*)"));
                if (f.isEmpty()) {
                    return;
                }
                edit->setText(QDir::toNativeSeparators(f));
                if (key == QStringLiteral("path")) {
                    auto* name = edits[QStringLiteral("name")];
                    if (name->text().trimmed().isEmpty()) {
                        QString base = QFileInfo(f).completeBaseName();
                        base.remove(QRegularExpression(QStringLiteral("\\[[^\\]]*\\]|\\([^)]*\\)")));
                        name->setText(base.replace(QLatin1Char('_'), QLatin1Char(' ')).simplified());
                    }
                    if (f.toLower().endsWith(QStringLiteral(".exe")) &&
                        edits[QStringLiteral("process")]->text().isEmpty()) {
                        edits[QStringLiteral("process")]->setText(QFileInfo(f).fileName());
                    }
                }
            });
            row->addWidget(b);
            if (key == QStringLiteral("image")) {
                auto* fetch = new QPushButton(QStringLiteral("⬇ Hämta från Steam"));
                connect(fetch, &QPushButton::clicked, this, &GameDialog::FetchArt);
                row->addWidget(fetch);
            }
        }
        auto* box = new QVBoxLayout;
        box->addLayout(row);
        if (*r.help) {
            auto* h = new QLabel(QString::fromUtf8(r.help));
            h->setStyleSheet(QStringLiteral("color: gray;"));
            h->setWordWrap(true);
            box->addWidget(h);
        }
        form->addRow(QString::fromUtf8(r.label), box);
    }
    description = new QPlainTextEdit(game.value(QStringLiteral("description")).toString());
    description->setFixedHeight(90);
    form->addRow(QStringLiteral("Beskrivning"), description);

    status = new QLabel;
    status->setWordWrap(true);
    auto* save = new QPushButton(QStringLiteral("Spara spel"));
    save->setDefault(true);
    auto* cancel = new QPushButton(QStringLiteral("Avbryt"));
    connect(save, &QPushButton::clicked, this, &GameDialog::Save);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(status, 1);
    buttons->addWidget(save);
    buttons->addWidget(cancel);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addLayout(buttons);
}

void GameDialog::FetchArt() {
    const QString name = edits[QStringLiteral("name")]->text().trimmed();
    if (name.isEmpty()) {
        status->setText(QStringLiteral("Skriv spelets namn först."));
        return;
    }
    status->setText(QStringLiteral("Hämtar från Steam …"));
    status->repaint();
    const SteamArt art = FetchSteamArt(name, edits[QStringLiteral("path")]->text(), ImageFolder(settings));
    if (!art.cover.isEmpty()) {
        edits[QStringLiteral("image")]->setText(art.cover);
    }
    if (!art.fanart.isEmpty()) {
        edits[QStringLiteral("fanart")]->setText(art.fanart);
    }
    for (const auto& [key, val] : {std::pair{QStringLiteral("genre"), art.genre},
                                   std::pair{QStringLiteral("year"), art.year},
                                   std::pair{QStringLiteral("developer"), art.developer}}) {
        if (!val.isEmpty() && edits[key]->text().isEmpty()) {
            edits[key]->setText(val);
        }
    }
    if (!art.description.isEmpty() && description->toPlainText().isEmpty()) {
        description->setPlainText(art.description);
    }
    status->setText(art.error.isEmpty() ? QStringLiteral("Klart – omslag och fanart är hämtade.") : art.error);
}

void GameDialog::Save() {
    const QString name = edits[QStringLiteral("name")]->text().trimmed();
    QString path = edits[QStringLiteral("path")]->text().trimmed();
    if (path.startsWith(QLatin1Char('"')) && path.endsWith(QLatin1Char('"')) && path.size() > 1) {
        path = path.mid(1, path.size() - 2);
    }
    if (name.isEmpty() || path.isEmpty()) {
        status->setText(QStringLiteral("Fyll i namn och spelfil."));
        return;
    }
    QJsonObject g = game;
    g.insert(QStringLiteral("name"), name);
    const QString low = path.toLower();
    const bool sw = low.endsWith(QStringLiteral(".nsp")) || low.endsWith(QStringLiteral(".xci")) ||
                    low.endsWith(QStringLiteral(".nsz")) || low.endsWith(QStringLiteral(".xcz")) ||
                    low.endsWith(QStringLiteral(".nup")) || low.endsWith(QStringLiteral("\\exefs\\main")) ||
                    low.endsWith(QStringLiteral("/exefs/main"));
    if (sw) { // Switch-spel körs i Witch
        g.insert(QStringLiteral("path"), path);
        g.insert(QStringLiteral("rom"), path);
        g.insert(QStringLiteral("system"), QStringLiteral("Nintendo – Switch"));
        g.remove(QStringLiteral("args"));
        g.remove(QStringLiteral("process"));
    } else {
        g.insert(QStringLiteral("path"), path);
        g.remove(QStringLiteral("rom"));
        if (g.value(QStringLiteral("system")).toString().contains(QStringLiteral("Switch"))) {
            g.remove(QStringLiteral("system"));
        }
        QString proc = edits[QStringLiteral("process")]->text().trimmed();
        if (!proc.isEmpty() && !proc.toLower().endsWith(QStringLiteral(".exe"))) {
            proc += QStringLiteral(".exe");
        }
        proc.isEmpty() ? (void)g.remove(QStringLiteral("process"))
                       : (void)g.insert(QStringLiteral("process"), proc);
        const QString args = edits[QStringLiteral("args")]->text().trimmed();
        if (args.isEmpty()) {
            g.remove(QStringLiteral("args"));
        } else {
            QJsonArray arr;
            for (const auto& a : args.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
                arr.append(a);
            }
            g.insert(QStringLiteral("args"), arr);
        }
    }
    const QString mins = edits[QStringLiteral("session_minutes")]->text().trimmed().replace(
        QLatin1Char(','), QLatin1Char('.'));
    if (mins.isEmpty()) {
        g.remove(QStringLiteral("session_minutes"));
    } else {
        bool ok = false;
        const double m = mins.toDouble(&ok);
        if (!ok || m < 0) {
            status->setText(QStringLiteral("Tidsgränsen måste vara ett tal, t.ex. 30."));
            return;
        }
        g.insert(QStringLiteral("session_minutes"), m);
    }
    for (const char* k : {"image", "fanart", "genre", "year", "developer", "savedir"}) {
        const QString key = QLatin1String(k);
        const QString val = edits[key]->text().trimmed();
        val.isEmpty() ? (void)g.remove(key) : (void)g.insert(key, val);
    }
    const QString desc = description->toPlainText().trimmed();
    desc.isEmpty() ? (void)g.remove(QStringLiteral("description"))
                   : (void)g.insert(QStringLiteral("description"), desc);
    result = g;
    accept();
}

// ------------------------------------------------------------------ inställningar

SettingsDialog::SettingsDialog(Config& cfg_, QWidget* parent) : QDialog(parent), cfg(cfg_) {
    setWindowTitle(QStringLiteral("⚙ Inställningar"));
    resize(980, 700);
    settings = cfg.raw.value(QStringLiteral("settings")).toObject();
    games = cfg.raw.value(QStringLiteral("games")).toArray();
    const QJsonObject defaults = Defaults();
    auto value_of = [this, &defaults](const QString& key) {
        const QJsonValue v = GetPath(settings, key);
        return v.isUndefined() || v.isNull() ? GetPath(defaults, key) : v;
    };

    auto* tabs = new QTabWidget;
    bool games_added = false;
    for (const auto& [tab, fields] : Schema()) {
        if (!games_added && tab == QStringLiteral("Funktioner")) {
            tabs->addTab(BuildGamesPage(), QStringLiteral("Spel"));
            games_added = true;
        }
        auto* page = new QWidget;
        auto* form = new QFormLayout(page);
        for (const auto& f : fields) {
            const QJsonValue v = value_of(f.key);
            QWidget* w = nullptr;
            switch (f.kind) {
            case Kind::Text:
            case Kind::Pin: {
                auto* e = new QLineEdit(v.isDouble() ? QString::number(v.toDouble()) : v.toString());
                if (f.kind == Kind::Pin) {
                    e->setEchoMode(QLineEdit::Password);
                    e->setMaximumWidth(160);
                }
                getters[f.key] = [e] { return QJsonValue(e->text().trimmed()); };
                setters[f.key] = [e](const QJsonValue& x) { e->setText(x.toString()); };
                w = e;
                break;
            }
            case Kind::Int: {
                auto* sp = new QSpinBox;
                sp->setRange(int(f.min), int(f.max));
                sp->setValue(v.toInt());
                sp->setMaximumWidth(120);
                getters[f.key] = [sp] { return QJsonValue(sp->value()); };
                setters[f.key] = [sp](const QJsonValue& x) { sp->setValue(x.toInt()); };
                w = sp;
                break;
            }
            case Kind::Float: {
                auto* sp = new QDoubleSpinBox;
                sp->setRange(f.min, f.max);
                sp->setDecimals(f.max <= 1 ? 2 : 1);
                sp->setSingleStep(f.max <= 1 ? 0.02 : 1);
                sp->setValue(v.toDouble());
                sp->setMaximumWidth(120);
                getters[f.key] = [sp] { return QJsonValue(sp->value()); };
                setters[f.key] = [sp](const QJsonValue& x) { sp->setValue(x.toDouble()); };
                w = sp;
                break;
            }
            case Kind::Bool: {
                auto* c = new QCheckBox(f.label);
                c->setChecked(v.toBool());
                getters[f.key] = [c] { return QJsonValue(c->isChecked()); };
                setters[f.key] = [c](const QJsonValue& x) { c->setChecked(x.toBool()); };
                w = c;
                break;
            }
            case Kind::Choice: {
                auto* cb = new QComboBox;
                cb->addItems(f.choices);
                const int idx = cb->findText(v.toString());
                cb->setCurrentIndex(idx >= 0 ? idx : 0);
                getters[f.key] = [cb] { return QJsonValue(cb->currentText()); };
                setters[f.key] = [cb](const QJsonValue& x) {
                    const int i = cb->findText(x.toString());
                    if (i >= 0) {
                        cb->setCurrentIndex(i);
                    }
                };
                w = cb;
                break;
            }
            case Kind::Color: {
                auto* b = new QPushButton;
                b->setFixedWidth(120);
                auto paint = [b](const QString& c) {
                    b->setProperty("color", c);
                    b->setText(c);
                    b->setStyleSheet(QStringLiteral("background:%1; color:%2;")
                                         .arg(c, QColor(c).lightness() > 128 ? QStringLiteral("#000")
                                                                              : QStringLiteral("#fff")));
                };
                paint(v.toString());
                connect(b, &QPushButton::clicked, this, [this, b, paint] {
                    const QColor c = QColorDialog::getColor(QColor(b->property("color").toString()), this);
                    if (c.isValid()) {
                        paint(c.name());
                    }
                });
                getters[f.key] = [b] { return QJsonValue(b->property("color").toString()); };
                setters[f.key] = [paint](const QJsonValue& x) { paint(x.toString()); };
                w = b;
                break;
            }
            case Kind::Image: {
                auto* box = new QWidget;
                auto* row = new QHBoxLayout(box);
                row->setContentsMargins(0, 0, 0, 0);
                auto* e = new QLineEdit(v.toString());
                auto* b = new QPushButton(QStringLiteral("Bläddra…"));
                connect(b, &QPushButton::clicked, this, [this, e] {
                    const QString file = QFileDialog::getOpenFileName(
                        this, QStringLiteral("Välj bild"), QString{},
                        QStringLiteral("Bilder (*.png *.jpg *.jpeg *.bmp *.webp *.gif)"));
                    if (!file.isEmpty()) {
                        e->setText(QDir::toNativeSeparators(file));
                    }
                });
                row->addWidget(e, 1);
                row->addWidget(b);
                getters[f.key] = [e] { return QJsonValue(e->text().trimmed()); };
                setters[f.key] = [e](const QJsonValue& x) { e->setText(x.toString()); };
                w = box;
                break;
            }
            }
            auto* cell = new QWidget;
            auto* col = new QVBoxLayout(cell);
            col->setContentsMargins(0, 0, 0, 4);
            col->addWidget(w);
            if (!f.help.isEmpty()) {
                auto* h = new QLabel(f.help);
                h->setWordWrap(true);
                h->setStyleSheet(QStringLiteral("color: gray;"));
                col->addWidget(h);
            }
            if (f.kind == Kind::Bool) {
                form->addRow(cell);
            } else {
                form->addRow(f.label, cell);
            }
        }
        if (tab == QStringLiteral("Utseende")) {
            auto* themes = new QWidget;
            auto* grid = new QHBoxLayout(themes);
            grid->setContentsMargins(0, 0, 0, 0);
            for (const auto& [name, colors] : Themes()) {
                auto* b = new QPushButton(name);
                b->setStyleSheet(QStringLiteral("background:%1; color:%2; border:3px solid %3; padding:6px;")
                                     .arg(colors[3], colors[4], colors[5]));
                const QStringList c = colors;
                connect(b, &QPushButton::clicked, this, [this, c] {
                    const char* keys[] = {"theme.bg", "theme.bg2", "theme.header", "theme.tile",
                                          "theme.tile_text", "theme.accent", "theme.muted"};
                    for (int i = 0; i < 7; ++i) {
                        const QString key = QLatin1String(keys[i]);
                        if (setters.count(key)) {
                            setters[key](c[i]);
                        } else {
                            SetPath(settings, key, c[i]);
                        }
                    }
                    if (status) {
                        status->setText(QStringLiteral("Temat är valt. Klicka Spara."));
                    }
                });
                grid->addWidget(b);
            }
            form->addRow(QStringLiteral("Färdiga teman"), themes);
        }
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setWidget(page);
        tabs->addTab(scroll, tab);
    }

    // ---- fliken Skärm: upplösning och uppdateringsfrekvens
    {
        auto* page = new QWidget;
        auto* form = new QFormLayout(page);
        const QString windows_default = QStringLiteral("Som i Windows");
        int cur_hz = 0;
        const QString cur = Win::CurrentDisplayMode(&cur_hz);
        auto* res = new QComboBox;
        res->addItem(windows_default);
        res->addItems(Win::DisplayModes());
        const QString saved_res = settings.value(QStringLiteral("display_resolution")).toString();
        res->setCurrentIndex(std::max(0, res->findText(saved_res)));
        auto* hz = new QComboBox;
        auto fill_hz = [hz, res, windows_default](int keep) {
            hz->clear();
            hz->addItem(windows_default, 0);
            int w = 0, h = 0;
            const QStringList parts = res->currentText().split(QLatin1Char('x'));
            if (parts.size() == 2) {
                w = parts[0].toInt();
                h = parts[1].toInt();
            }
            for (const int r : Win::RefreshRates(w, h)) {
                hz->addItem(QStringLiteral("%1 Hz").arg(r), r);
            }
            const int i = hz->findData(keep);
            hz->setCurrentIndex(i >= 0 ? i : 0);
        };
        fill_hz(settings.value(QStringLiteral("display_refresh")).toInt());
        connect(res, &QComboBox::currentIndexChanged, this, [fill_hz, hz] { fill_hz(hz->currentData().toInt()); });
        getters[QStringLiteral("display_resolution")] = [res, windows_default] {
            return QJsonValue(res->currentText() == windows_default ? QString{} : res->currentText());
        };
        getters[QStringLiteral("display_refresh")] = [hz] { return QJsonValue(hz->currentData().toInt()); };
        form->addRow(QStringLiteral("Upplösning"), res);
        form->addRow(QStringLiteral("Uppdateringsfrekvens"), hz);
        auto* info = new QLabel(
            QStringLiteral("Just nu: %1 i %2 Hz.\n\nGäller medan kiosken körs – Windows egen inställning "
                           "ändras inte och kommer tillbaka när kiosken avslutas. När du sparar får du "
                           "15 sekunder att godkänna, annars går skärmen tillbaka av sig själv.")
                .arg(cur)
                .arg(cur_hz));
        info->setWordWrap(true);
        info->setStyleSheet(QStringLiteral("color: gray;"));
        form->addRow(info);
        tabs->addTab(page, QStringLiteral("Skärm"));
    }

    status = new QLabel;
    status->setWordWrap(true);
    auto* quit = new QPushButton(QStringLiteral("⏻  Avsluta kiosken"));
    auto* save = new QPushButton(QStringLiteral("Spara"));
    save->setDefault(true);
    auto* cancel = new QPushButton(QStringLiteral("Avbryt"));
    connect(quit, &QPushButton::clicked, this, [this] {
        quit_requested = true;
        reject();
    });
    connect(save, &QPushButton::clicked, this, &SettingsDialog::Save);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    auto* foot = new QHBoxLayout;
    foot->addWidget(quit);
    foot->addWidget(status, 1);
    foot->addWidget(save);
    foot->addWidget(cancel);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(tabs, 1);
    layout->addLayout(foot);
}

QWidget* SettingsDialog::BuildGamesPage() {
    auto* page = new QWidget;
    auto* row = new QHBoxLayout(page);
    game_list = new QListWidget;
    row->addWidget(game_list, 1);
    auto* side = new QVBoxLayout;
    auto add_button = [side](const QString& text) {
        auto* b = new QPushButton(text);
        b->setStyleSheet(QStringLiteral("text-align:left; padding:6px 10px;"));
        side->addWidget(b);
        return b;
    };
    auto edit_at = [this](int i) {
        if (i < 0 || i >= games.size()) {
            return;
        }
        GameDialog d(games[i].toObject(), settings, this);
        if (d.exec() == QDialog::Accepted) {
            games[i] = d.Result();
            RefreshGames(i);
        }
    };
    connect(add_button(QStringLiteral("＋  Lägg till")), &QPushButton::clicked, this, [this] {
        GameDialog d(QJsonObject{}, settings, this);
        if (d.exec() == QDialog::Accepted) {
            games.append(d.Result());
            RefreshGames(int(games.size()) - 1);
        }
    });
    connect(add_button(QStringLiteral("✎  Redigera")), &QPushButton::clicked, this,
            [this, edit_at] { edit_at(game_list->currentRow()); });
    connect(game_list, &QListWidget::itemDoubleClicked, this,
            [this, edit_at](QListWidgetItem*) { edit_at(game_list->currentRow()); });
    connect(add_button(QStringLiteral("🗑  Ta bort")), &QPushButton::clicked, this, [this] {
        const int i = game_list->currentRow();
        if (i < 0) {
            return;
        }
        const QString name = games[i].toObject().value(QStringLiteral("name")).toString();
        if (QMessageBox::question(this, QStringLiteral("Ta bort spel"),
                                  QStringLiteral("Ta bort ”%1” ur kiosken?\nSjälva spelet på datorn "
                                                 "påverkas inte.")
                                      .arg(name)) == QMessageBox::Yes) {
            games.removeAt(i);
            RefreshGames(std::min(i, int(games.size()) - 1));
        }
    });
    for (const int dir : {-1, 1}) {
        connect(add_button(dir < 0 ? QStringLiteral("▲  Flytta upp") : QStringLiteral("▼  Flytta ner")),
                &QPushButton::clicked, this, [this, dir] {
                    const int i = game_list->currentRow();
                    const int j = i + dir;
                    if (i < 0 || j < 0 || j >= games.size()) {
                        return;
                    }
                    const QJsonValue tmp = games[i];
                    games[i] = games[j];
                    games[j] = tmp;
                    RefreshGames(j);
                });
    }
    side->addSpacing(16);
    auto* fetch = add_button(QStringLiteral("⬇  Hämta omslag som saknas"));
    connect(fetch, &QPushButton::clicked, this, [this] {
        int done = 0, failed = 0;
        for (int i = 0; i < games.size(); ++i) {
            QJsonObject g = games[i].toObject();
            if (!g.value(QStringLiteral("image")).toString().isEmpty() &&
                !g.value(QStringLiteral("fanart")).toString().isEmpty()) {
                continue;
            }
            status->setText(QStringLiteral("Hämtar %1 …").arg(g.value(QStringLiteral("name")).toString()));
            status->repaint();
            const SteamArt art = FetchSteamArt(g.value(QStringLiteral("name")).toString(),
                                               g.value(QStringLiteral("path")).toString(),
                                               ImageFolder(settings));
            if (g.value(QStringLiteral("image")).toString().isEmpty() && !art.cover.isEmpty()) {
                g.insert(QStringLiteral("image"), art.cover);
            }
            if (g.value(QStringLiteral("fanart")).toString().isEmpty() && !art.fanart.isEmpty()) {
                g.insert(QStringLiteral("fanart"), art.fanart);
            }
            for (const auto& [key, val] :
                 {std::pair{QStringLiteral("description"), art.description},
                  std::pair{QStringLiteral("developer"), art.developer},
                  std::pair{QStringLiteral("year"), art.year},
                  std::pair{QStringLiteral("genre"), art.genre}}) {
                if (!val.isEmpty() && g.value(key).toString().isEmpty()) {
                    g.insert(key, val);
                }
            }
            games[i] = g;
            art.error.isEmpty() ? ++done : ++failed;
        }
        RefreshGames(game_list->currentRow());
        status->setText(QStringLiteral("Klart: %1 spel fick bilder, %2 hittades inte på Steam. Klicka Spara.")
                            .arg(done)
                            .arg(failed));
    });
    side->addStretch(1);
    row->addLayout(side);
    RefreshGames(0);
    return page;
}

void SettingsDialog::RefreshGames(int select) {
    game_list->clear();
    for (const auto& v : games) {
        const QJsonObject g = v.toObject();
        QString text = g.value(QStringLiteral("name")).toString();
        if (!g.value(QStringLiteral("rom")).toString().isEmpty() ||
            g.value(QStringLiteral("system")).toString().contains(QStringLiteral("Switch"))) {
            text += QStringLiteral("   (Switch)");
        }
        game_list->addItem(text);
    }
    if (select >= 0 && select < game_list->count()) {
        game_list->setCurrentRow(select);
    }
}

void SettingsDialog::Save() {
    for (const auto& [key, get] : getters) {
        SetPath(settings, key, get());
    }
    const QString pin = settings.value(QStringLiteral("admin_pin")).toString();
    if (pin.isEmpty()) {
        status->setText(QStringLiteral("PIN-koden får inte vara tom."));
        return;
    }
    cfg.raw.insert(QStringLiteral("settings"), settings);
    cfg.raw.insert(QStringLiteral("games"), games);
    if (!cfg.Save()) {
        status->setText(QStringLiteral("Kunde inte spara games.json."));
        return;
    }
    accept();
}

} // namespace Kiosk
