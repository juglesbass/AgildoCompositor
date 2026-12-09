#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>

class QDBusVariant;

namespace AgildoSettings
{

class SystemAppearanceController : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool preferDark READ preferDark NOTIFY appearanceChanged)
    Q_PROPERTY(QString activeColorScheme READ activeColorScheme NOTIFY appearanceChanged)
    Q_PROPERTY(QString activeGtkTheme READ activeGtkTheme NOTIFY appearanceChanged)
    Q_PROPERTY(QString activeIconTheme READ activeIconTheme NOTIFY appearanceChanged)
    Q_PROPERTY(QString activeFontFamily READ activeFontFamily NOTIFY appearanceChanged)
    Q_PROPERTY(int activeFontSize READ activeFontSize NOTIFY appearanceChanged)

    Q_PROPERTY(QVariantList colorSchemes READ colorSchemes NOTIFY catalogsChanged)
    Q_PROPERTY(QVariantList gtkThemes READ gtkThemes NOTIFY catalogsChanged)
    Q_PROPERTY(QVariantList iconThemes READ iconThemes NOTIFY catalogsChanged)
    Q_PROPERTY(QVariantList cursorThemes READ cursorThemes NOTIFY catalogsChanged)
    Q_PROPERTY(QStringList fontFamilies READ fontFamilies NOTIFY catalogsChanged)
    Q_PROPERTY(QVariantList wallpapers READ wallpapers NOTIFY wallpapersChanged)

public:
    explicit SystemAppearanceController(QObject *parent = nullptr);
    ~SystemAppearanceController() override = default;

    bool preferDark() const { return m_preferDark; }
    QString activeColorScheme() const { return m_activeColorScheme; }
    QString activeGtkTheme() const { return m_activeGtkTheme; }
    QString activeIconTheme() const { return m_activeIconTheme; }
    QString activeFontFamily() const { return m_activeFontFamily; }
    int activeFontSize() const { return m_activeFontSize; }

    QVariantList colorSchemes() const { return m_colorSchemes; }
    QVariantList gtkThemes() const { return m_gtkThemes; }
    QVariantList iconThemes() const { return m_iconThemes; }
    QVariantList cursorThemes() const { return m_cursorThemes; }
    QStringList fontFamilies() const { return m_fontFamilies; }
    QVariantList wallpapers() const { return m_wallpapers; }

    Q_INVOKABLE void refreshCatalogs();
    Q_INVOKABLE void refreshAppearanceState();
    Q_INVOKABLE void refreshWallpapers();

    Q_INVOKABLE void setDarkMode(bool dark);
    Q_INVOKABLE void applyColorScheme(const QString &schemeId);
    Q_INVOKABLE void setGtkTheme(const QString &themeId);
    Q_INVOKABLE void setIconTheme(const QString &themeId);
    Q_INVOKABLE void setSystemFont(const QString &family, int pointSize);
    Q_INVOKABLE void syncCursorToToolkits(const QString &theme, int size);
    Q_INVOKABLE QString localPathFromUrl(const QUrl &url) const;

Q_SIGNALS:
    void appearanceChanged();
    void catalogsChanged();
    void wallpapersChanged();

private Q_SLOTS:
    void onPortalSettingChanged(const QString &ns, const QString &key, const QDBusVariant &value);

private:
    bool m_preferDark = true;
    QString m_activeColorScheme;
    QString m_activeGtkTheme;
    QString m_activeIconTheme;
    QString m_activeFontFamily = QStringLiteral("Sans Serif");
    int m_activeFontSize = 10;

    QVariantList m_colorSchemes;
    QVariantList m_gtkThemes;
    QVariantList m_iconThemes;
    QVariantList m_cursorThemes;
    QStringList m_fontFamilies;
    QVariantList m_wallpapers;
};

} // namespace AgildoSettings
