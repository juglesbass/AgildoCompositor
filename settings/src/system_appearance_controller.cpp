#include "system_appearance_controller.h"

#include <QColor>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHash>
#include <QIcon>
#include <QProcess>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <QVariantMap>

#include <algorithm>

namespace AgildoSettings
{

namespace
{

QString configBaseDir()
{
    const QString loc = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    return loc.isEmpty() ? (QDir::homePath() + QStringLiteral("/.config")) : loc;
}

QHash<QString, QString> readIniSection(const QString &filePath, const QString &targetSection)
{
    QHash<QString, QString> result;
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return result;
    }

    bool inSection = false;
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1Char(';'))) {
            continue;
        }
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            const QString sec = line.mid(1, line.size() - 2).trimmed();
            if (inSection) {
                break;
            }
            inSection = (sec.compare(targetSection, Qt::CaseInsensitive) == 0);
            continue;
        }
        if (!inSection) {
            continue;
        }
        const qsizetype eq = line.indexOf(QLatin1Char('='));
        if (eq > 0) {
            const QString k = line.left(eq).trimmed();
            const QString v = line.mid(eq + 1).trimmed();
            result.insert(k, v);
        }
    }
    return result;
}

bool updateIniKey(const QString &filePath, const QString &sectionName, const QString &key, const QString &value)
{
    QFileInfo fi(filePath);
    QDir().mkpath(fi.absolutePath());

    QStringList lines;
    if (QFile::exists(filePath)) {
        QFile in(filePath);
        if (in.open(QIODevice::ReadOnly | QIODevice::Text)) {
            while (!in.atEnd()) {
                QString ln = QString::fromUtf8(in.readLine());
                while (ln.endsWith(QLatin1Char('\n')) || ln.endsWith(QLatin1Char('\r'))) {
                    ln.chop(1);
                }
                lines.append(ln);
            }
        }
    }

    const QString header = QLatin1Char('[') + sectionName + QLatin1Char(']');
    qsizetype sectionIdx = -1;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (lines.at(i).trimmed().compare(header, Qt::CaseInsensitive) == 0) {
            sectionIdx = i;
            break;
        }
    }
    if (sectionIdx < 0) {
        if (!lines.isEmpty() && !lines.last().trimmed().isEmpty()) {
            lines.append(QString());
        }
        lines.append(header);
        sectionIdx = lines.size() - 1;
    }

    const QString prefix = key + QLatin1Char('=');
    bool replaced = false;
    qsizetype insertPos = lines.size();
    for (qsizetype i = sectionIdx + 1; i < lines.size(); ++i) {
        const QString trimmed = lines.at(i).trimmed();
        if (trimmed.startsWith(QLatin1Char('[')) && trimmed.endsWith(QLatin1Char(']'))) {
            insertPos = i;
            break;
        }
        const qsizetype eq = trimmed.indexOf(QLatin1Char('='));
        if (eq > 0 && trimmed.left(eq).trimmed() == key) {
            lines[i] = prefix + value;
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        lines.insert(insertPos, prefix + value);
    }

    QSaveFile out(filePath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    QTextStream ts(&out);
    for (const QString &ln : lines) {
        ts << ln << QLatin1Char('\n');
    }
    return out.commit();
}

void updateAllGtkSettingsKey(const QString &key, const QString &value)
{
    const QString base = configBaseDir();
    updateIniKey(base + QStringLiteral("/gtk-3.0/settings.ini"), QStringLiteral("Settings"), key, value);
    updateIniKey(base + QStringLiteral("/gtk-4.0/settings.ini"), QStringLiteral("Settings"), key, value);
}

void runGsettingsSet(const QString &key, const QString &value)
{
    const QString exe = QStandardPaths::findExecutable(QStringLiteral("gsettings"));
    if (exe.isEmpty()) {
        return;
    }
    QProcess::startDetached(exe, {QStringLiteral("set"), QStringLiteral("org.gnome.desktop.interface"), key, value});
}

void notifyKdeGlobalChange(int changeType)
{
    QDBusMessage msg = QDBusMessage::createSignal(QStringLiteral("/KGlobalSettings"),
                                                  QStringLiteral("org.kde.KGlobalSettings"),
                                                  QStringLiteral("notifyChange"));
    msg << changeType << 0;
    QDBusConnection::sessionBus().send(msg);
}

QColor parseKdeColor(const QString &raw, const QColor &fallback)
{
    const QStringList parts = raw.split(QLatin1Char(','));
    if (parts.size() < 3) {
        return fallback;
    }
    bool okR = false, okG = false, okB = false;
    const int r = parts.at(0).trimmed().toInt(&okR);
    const int g = parts.at(1).trimmed().toInt(&okG);
    const int b = parts.at(2).trimmed().toInt(&okB);
    if (!okR || !okG || !okB) {
        return fallback;
    }
    return QColor(qBound(0, r, 255), qBound(0, g, 255), qBound(0, b, 255));
}

QStringList iconSearchRoots()
{
    return {
        QDir::homePath() + QStringLiteral("/.local/share/icons"),
        QDir::homePath() + QStringLiteral("/.icons"),
        QStringLiteral("/usr/share/icons"),
    };
}

QStringList gtkThemeSearchRoots()
{
    return {
        QDir::homePath() + QStringLiteral("/.local/share/themes"),
        QDir::homePath() + QStringLiteral("/.themes"),
        QStringLiteral("/usr/share/themes"),
    };
}

QStringList colorSchemeSearchRoots()
{
    return {
        QDir::homePath() + QStringLiteral("/.local/share/color-schemes"),
        QStringLiteral("/usr/share/color-schemes"),
    };
}

} // namespace

SystemAppearanceController::SystemAppearanceController(QObject *parent) : QObject(parent)
{
    QDBusConnection::sessionBus().connect(QStringLiteral("org.freedesktop.portal.Desktop"),
                                          QStringLiteral("/org/freedesktop/portal/desktop"),
                                          QStringLiteral("org.freedesktop.portal.Settings"),
                                          QStringLiteral("SettingChanged"), this,
                                          SLOT(onPortalSettingChanged(QString,QString,QDBusVariant)));

    refreshCatalogs();
    refreshAppearanceState();
    refreshWallpapers();
}

void SystemAppearanceController::refreshCatalogs()
{
    auto sortByName = [](const QVariant &a, const QVariant &b) {
        return a.toMap().value(QStringLiteral("name")).toString().compare(
                   b.toMap().value(QStringLiteral("name")).toString(), Qt::CaseInsensitive) < 0;
    };

    QVariantList nextCursors;
    QSet<QString> seenCursors;
    QVariantList nextIcons;
    QSet<QString> seenIcons;

    for (const QString &root : iconSearchRoots()) {
        QDir dir(root);
        if (!dir.exists()) {
            continue;
        }
        const QFileInfoList entries = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &fi : entries) {
            const QString id = fi.fileName();
            if (id == QLatin1String("default") || id == QLatin1String("hicolor") ||
                id == QLatin1String("locolor")) {
                continue;
            }
            const QString indexPath = fi.absoluteFilePath() + QStringLiteral("/index.theme");
            QString displayName = id;
            bool hasDirectories = false;
            bool isHidden = false;
            if (QFileInfo::exists(indexPath)) {
                const auto grp = readIniSection(indexPath, QStringLiteral("Icon Theme"));
                if (grp.contains(QStringLiteral("Name")) && !grp.value(QStringLiteral("Name")).isEmpty()) {
                    displayName = grp.value(QStringLiteral("Name"));
                }
                hasDirectories = !grp.value(QStringLiteral("Directories")).trimmed().isEmpty();
                const QString hiddenVal = grp.value(QStringLiteral("Hidden")).trimmed().toLower();
                isHidden = (hiddenVal == QLatin1String("true") || hiddenVal == QLatin1String("1"));
            }
            if (isHidden) {
                continue;
            }
            if (QDir(fi.absoluteFilePath() + QStringLiteral("/cursors")).exists() && !seenCursors.contains(id)) {
                seenCursors.insert(id);
                QVariantMap m;
                m.insert(QStringLiteral("id"), id);
                m.insert(QStringLiteral("name"), displayName);
                nextCursors.append(m);
            }
            if (hasDirectories && !seenIcons.contains(id)) {
                seenIcons.insert(id);
                QVariantMap m;
                m.insert(QStringLiteral("id"), id);
                m.insert(QStringLiteral("name"), displayName);
                nextIcons.append(m);
            }
        }
    }
    std::sort(nextCursors.begin(), nextCursors.end(), sortByName);
    std::sort(nextIcons.begin(), nextIcons.end(), sortByName);

    QVariantList nextGtkThemes;
    QSet<QString> seenGtk;
    for (const QString &root : gtkThemeSearchRoots()) {
        QDir dir(root);
        if (!dir.exists()) {
            continue;
        }
        const QFileInfoList entries = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &fi : entries) {
            const QString id = fi.fileName();
            if (id == QLatin1String("Default") || id == QLatin1String("Emacs") || seenGtk.contains(id)) {
                continue;
            }
            const bool hasGtk3 = QDir(fi.absoluteFilePath() + QStringLiteral("/gtk-3.0")).exists();
            const bool hasGtk4 = QDir(fi.absoluteFilePath() + QStringLiteral("/gtk-4.0")).exists();
            if (!hasGtk3 && !hasGtk4) {
                continue;
            }
            seenGtk.insert(id);
            QVariantMap m;
            m.insert(QStringLiteral("id"), id);
            m.insert(QStringLiteral("name"), id);
            nextGtkThemes.append(m);
        }
    }
    std::sort(nextGtkThemes.begin(), nextGtkThemes.end(), sortByName);

    QVariantList nextSchemes;
    QSet<QString> seenSchemes;
    for (const QString &root : colorSchemeSearchRoots()) {
        QDir dir(root);
        if (!dir.exists()) {
            continue;
        }
        const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.colors")}, QDir::Files, QDir::Name);
        for (const QFileInfo &fi : files) {
            const QString id = fi.completeBaseName();
            if (seenSchemes.contains(id)) {
                continue;
            }
            seenSchemes.insert(id);
            const auto gen = readIniSection(fi.absoluteFilePath(), QStringLiteral("General"));
            const auto win = readIniSection(fi.absoluteFilePath(), QStringLiteral("Colors:Window"));
            const auto sel = readIniSection(fi.absoluteFilePath(), QStringLiteral("Colors:Selection"));

            const QString displayName = gen.value(QStringLiteral("Name"), id);
            const QColor bg = parseKdeColor(win.value(QStringLiteral("BackgroundNormal")), QColor(36, 39, 46));
            const QColor accent = parseKdeColor(sel.value(QStringLiteral("BackgroundNormal")), QColor(61, 174, 233));

            QVariantMap m;
            m.insert(QStringLiteral("id"), id);
            m.insert(QStringLiteral("name"), displayName.isEmpty() ? id : displayName);
            m.insert(QStringLiteral("isDark"), bg.lightness() < 128);
            m.insert(QStringLiteral("bgColor"), bg.name(QColor::HexRgb));
            m.insert(QStringLiteral("accentColor"), accent.name(QColor::HexRgb));
            nextSchemes.append(m);
        }
    }
    std::sort(nextSchemes.begin(), nextSchemes.end(), sortByName);

    const QStringList allFonts = QFontDatabase::families(QFontDatabase::Latin);
    QStringList filteredFonts;
    filteredFonts.reserve(allFonts.size());
    for (const QString &fam : allFonts) {
        if (!fam.isEmpty() && !fam.startsWith(QLatin1String("Noto Sans Mono")) &&
            !fam.startsWith(QLatin1String("Noto Color Emoji"))) {
            filteredFonts.append(fam);
        }
    }

    m_cursorThemes = std::move(nextCursors);
    m_iconThemes = std::move(nextIcons);
    m_gtkThemes = std::move(nextGtkThemes);
    m_colorSchemes = std::move(nextSchemes);
    m_fontFamilies = std::move(filteredFonts);
    Q_EMIT catalogsChanged();
}

void SystemAppearanceController::refreshAppearanceState()
{
    const QString base = configBaseDir();
    const QString kdeGlobalsPath = base + QStringLiteral("/kdeglobals");
    const QString gtk3Path = base + QStringLiteral("/gtk-3.0/settings.ini");

    const auto kdeGen = readIniSection(kdeGlobalsPath, QStringLiteral("General"));
    const auto kdeIcons = readIniSection(kdeGlobalsPath, QStringLiteral("Icons"));
    const auto gtkSettings = readIniSection(gtk3Path, QStringLiteral("Settings"));

    m_activeColorScheme = kdeGen.value(QStringLiteral("ColorScheme"));
    m_activeIconTheme = kdeIcons.value(QStringLiteral("Theme"));
    if (m_activeIconTheme.isEmpty()) {
        m_activeIconTheme = gtkSettings.value(QStringLiteral("gtk-icon-theme-name"));
    }
    m_activeGtkTheme = gtkSettings.value(QStringLiteral("gtk-theme-name"));

    const QString fontRaw = kdeGen.value(QStringLiteral("font"));
    if (!fontRaw.isEmpty()) {
        const QStringList parts = fontRaw.split(QLatin1Char(','));
        if (!parts.isEmpty() && !parts.first().trimmed().isEmpty()) {
            m_activeFontFamily = parts.first().trimmed();
        }
        if (parts.size() >= 2) {
            bool ok = false;
            const int pt = qRound(parts.at(1).trimmed().toDouble(&ok));
            if (ok && pt >= 7 && pt <= 24) {
                m_activeFontSize = pt;
            }
        }
    }

    bool nextDark = true;
    const QString gtkDark = gtkSettings.value(QStringLiteral("gtk-application-prefer-dark-theme")).trimmed().toLower();
    if (!gtkDark.isEmpty()) {
        nextDark = (gtkDark == QLatin1String("true") || gtkDark == QLatin1String("1"));
    } else if (!m_activeColorScheme.isEmpty()) {
        for (const QVariant &v : std::as_const(m_colorSchemes)) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("id")).toString().compare(m_activeColorScheme, Qt::CaseInsensitive) == 0 ||
                m.value(QStringLiteral("name")).toString().compare(m_activeColorScheme, Qt::CaseInsensitive) == 0) {
                nextDark = m.value(QStringLiteral("isDark")).toBool();
                break;
            }
        }
    }
    m_preferDark = nextDark;
    Q_EMIT appearanceChanged();
}

void SystemAppearanceController::refreshWallpapers()
{
    const QStringList searchDirs = {
        QDir::homePath() + QStringLiteral("/Imagens/Wallpapers"),
        QDir::homePath() + QStringLiteral("/Pictures/Wallpapers"),
        QDir::homePath() + QStringLiteral("/Imagens"),
        QDir::homePath() + QStringLiteral("/Pictures"),
        QStringLiteral("/usr/share/wallpapers/cachyos-wallpapers"),
        QStringLiteral("/usr/share/wallpapers/Next/contents/images"),
        QStringLiteral("/usr/share/backgrounds"),
    };
    const QStringList filters = {
        QStringLiteral("*.png"),
        QStringLiteral("*.jpg"),
        QStringLiteral("*.jpeg"),
        QStringLiteral("*.webp"),
        QStringLiteral("*.bmp"),
    };

    QVariantList nextList;
    QSet<QString> seenPaths;
    constexpr int kMaxWallpapers = 64;

    for (const QString &dirPath : searchDirs) {
        QDir dir(dirPath);
        if (!dir.exists()) {
            continue;
        }
        const QFileInfoList files = dir.entryInfoList(filters, QDir::Files | QDir::Readable, QDir::Name);
        for (const QFileInfo &fi : files) {
            const QString canon = fi.canonicalFilePath();
            if (canon.isEmpty() || seenPaths.contains(canon)) {
                continue;
            }
            seenPaths.insert(canon);
            QVariantMap item;
            item.insert(QStringLiteral("path"), canon);
            item.insert(QStringLiteral("name"), fi.completeBaseName());
            item.insert(QStringLiteral("fileUrl"), QUrl::fromLocalFile(canon).toString());
            nextList.append(item);
            if (nextList.size() >= kMaxWallpapers) {
                break;
            }
        }
        if (nextList.size() >= kMaxWallpapers) {
            break;
        }
    }

    m_wallpapers = std::move(nextList);
    Q_EMIT wallpapersChanged();
}

void SystemAppearanceController::setDarkMode(bool dark)
{
    m_preferDark = dark;
    updateAllGtkSettingsKey(QStringLiteral("gtk-application-prefer-dark-theme"),
                            dark ? QStringLiteral("true") : QStringLiteral("false"));
    runGsettingsSet(QStringLiteral("color-scheme"),
                    dark ? QStringLiteral("prefer-dark") : QStringLiteral("prefer-light"));

    if (m_activeGtkTheme.isEmpty() || m_activeGtkTheme.startsWith(QLatin1String("adw-gtk3"))) {
        setGtkTheme(dark ? QStringLiteral("adw-gtk3-dark") : QStringLiteral("adw-gtk3"));
    }

    bool curMatches = false;
    QString fallbackId;
    for (const QVariant &v : std::as_const(m_colorSchemes)) {
        const QVariantMap m = v.toMap();
        const QString id = m.value(QStringLiteral("id")).toString();
        const bool isDark = m.value(QStringLiteral("isDark")).toBool();
        if (isDark == dark && fallbackId.isEmpty()) {
            fallbackId = id;
        }
        if (id.compare(m_activeColorScheme, Qt::CaseInsensitive) == 0 ||
            m.value(QStringLiteral("name")).toString().compare(m_activeColorScheme, Qt::CaseInsensitive) == 0) {
            curMatches = (isDark == dark);
        }
    }
    if (!curMatches && !fallbackId.isEmpty()) {
        applyColorScheme(fallbackId);
        return;
    }

    Q_EMIT appearanceChanged();
}

void SystemAppearanceController::applyColorScheme(const QString &schemeId)
{
    const QString trimmed = schemeId.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }

    bool targetDark = m_preferDark;
    for (const QVariant &v : std::as_const(m_colorSchemes)) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == trimmed) {
            targetDark = m.value(QStringLiteral("isDark")).toBool();
            break;
        }
    }

    m_activeColorScheme = trimmed;
    m_preferDark = targetDark;
    updateAllGtkSettingsKey(QStringLiteral("gtk-application-prefer-dark-theme"),
                            targetDark ? QStringLiteral("true") : QStringLiteral("false"));
    runGsettingsSet(QStringLiteral("color-scheme"),
                    targetDark ? QStringLiteral("prefer-dark") : QStringLiteral("prefer-light"));

    const QString applyExe = QStandardPaths::findExecutable(QStringLiteral("plasma-apply-colorscheme"));
    if (!applyExe.isEmpty()) {
        auto *proc = new QProcess(this);
        connect(proc, &QProcess::finished, this, [this, proc](int, QProcess::ExitStatus) {
            proc->deleteLater();
            QTimer::singleShot(100, this, &SystemAppearanceController::refreshAppearanceState);
        });
        proc->start(applyExe, {trimmed});
    } else {
        updateIniKey(configBaseDir() + QStringLiteral("/kdeglobals"), QStringLiteral("General"),
                     QStringLiteral("ColorScheme"), trimmed);
        notifyKdeGlobalChange(0);
    }

    Q_EMIT appearanceChanged();
}

void SystemAppearanceController::setGtkTheme(const QString &themeId)
{
    const QString trimmed = themeId.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }

    m_activeGtkTheme = trimmed;
    updateAllGtkSettingsKey(QStringLiteral("gtk-theme-name"), trimmed);
    runGsettingsSet(QStringLiteral("gtk-theme"), trimmed);
    Q_EMIT appearanceChanged();
}

void SystemAppearanceController::setIconTheme(const QString &themeId)
{
    const QString trimmed = themeId.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }

    m_activeIconTheme = trimmed;
    const QString base = configBaseDir();
    updateIniKey(base + QStringLiteral("/kdeglobals"), QStringLiteral("Icons"), QStringLiteral("Theme"), trimmed);

    for (const QString &qtct : {QStringLiteral("/qt6ct/qt6ct.conf"), QStringLiteral("/qt5ct/qt5ct.conf")}) {
        const QString fullPath = base + qtct;
        if (QFileInfo::exists(fullPath)) {
            updateIniKey(fullPath, QStringLiteral("Appearance"), QStringLiteral("icon_theme"), trimmed);
        }
    }

    updateAllGtkSettingsKey(QStringLiteral("gtk-icon-theme-name"), trimmed);
    runGsettingsSet(QStringLiteral("icon-theme"), trimmed);
    QIcon::setThemeName(trimmed);
    notifyKdeGlobalChange(4);
    Q_EMIT appearanceChanged();
}

void SystemAppearanceController::setSystemFont(const QString &family, int pointSize)
{
    const QString cleanFamily = family.trimmed().isEmpty() ? m_activeFontFamily : family.trimmed();
    const int clampedSize = qBound(7, pointSize, 24);
    m_activeFontFamily = cleanFamily;
    m_activeFontSize = clampedSize;

    const QString base = configBaseDir();
    const QString kdeFont = QStringLiteral("%1,%2,-1,5,400,0,0,0,0,0,0,0,0,0,0,1").arg(cleanFamily).arg(clampedSize);
    updateIniKey(base + QStringLiteral("/kdeglobals"), QStringLiteral("General"), QStringLiteral("font"), kdeFont);

    for (const QString &qtct : {QStringLiteral("/qt6ct/qt6ct.conf"), QStringLiteral("/qt5ct/qt5ct.conf")}) {
        const QString fullPath = base + qtct;
        if (QFileInfo::exists(fullPath)) {
            updateIniKey(fullPath, QStringLiteral("Fonts"), QStringLiteral("general"),
                         QStringLiteral("\"%1,%2,-1,5,400,0,0,0,0,0,0,0,0,0,0,1\"").arg(cleanFamily).arg(clampedSize));
        }
    }

    updateAllGtkSettingsKey(QStringLiteral("gtk-font-name"), QStringLiteral("%1,  %2").arg(cleanFamily).arg(clampedSize));
    runGsettingsSet(QStringLiteral("font-name"), QStringLiteral("%1 %2").arg(cleanFamily).arg(clampedSize));
    notifyKdeGlobalChange(1);
    Q_EMIT appearanceChanged();
}

void SystemAppearanceController::syncCursorToToolkits(const QString &theme, int size)
{
    const QString cleanTheme = theme.trimmed();
    const int clampedSize = qBound(16, size, 64);

    const QString kcminput = configBaseDir() + QStringLiteral("/kcminputrc");
    if (!cleanTheme.isEmpty()) {
        updateIniKey(kcminput, QStringLiteral("Mouse"), QStringLiteral("cursorTheme"), cleanTheme);
        updateAllGtkSettingsKey(QStringLiteral("gtk-cursor-theme-name"), cleanTheme);
        runGsettingsSet(QStringLiteral("cursor-theme"), cleanTheme);
    }
    updateIniKey(kcminput, QStringLiteral("Mouse"), QStringLiteral("cursorSize"), QString::number(clampedSize));
    updateAllGtkSettingsKey(QStringLiteral("gtk-cursor-theme-size"), QString::number(clampedSize));
    runGsettingsSet(QStringLiteral("cursor-size"), QString::number(clampedSize));
    notifyKdeGlobalChange(5);
}

QString SystemAppearanceController::localPathFromUrl(const QUrl &url) const
{
    if (url.isLocalFile()) {
        return url.toLocalFile();
    }
    return url.toString();
}

void SystemAppearanceController::onPortalSettingChanged(const QString &ns, const QString &key,
                                                        const QDBusVariant &value)
{
    if (ns == QLatin1String("org.freedesktop.appearance") && key == QLatin1String("color-scheme")) {
        const uint scheme = value.variant().toUInt();
        if (scheme == 1 || scheme == 2) {
            const bool isDark = (scheme == 1);
            if (m_preferDark != isDark) {
                m_preferDark = isDark;
                Q_EMIT appearanceChanged();
            }
        }
    }
}

} // namespace AgildoSettings
