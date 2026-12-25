#include "Language.h"

#include <QCoreApplication>
#include <QLocale>
#include <QTranslator>

#include <algorithm>

// Texts of Qt itself that people see here: dialog buttons, the menu of text boxes and
// the names of keys in menus.
[[maybe_unused]] static constexpr const char* kQtTexts[] = {
    QT_TRANSLATE_NOOP("QPlatformTheme", "OK"),      QT_TRANSLATE_NOOP("QPlatformTheme", "Save"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Discard"), QT_TRANSLATE_NOOP("QPlatformTheme", "Cancel"),
    QT_TRANSLATE_NOOP("QLineEdit", "&Undo"),        QT_TRANSLATE_NOOP("QLineEdit", "&Redo"),
    QT_TRANSLATE_NOOP("QLineEdit", "Cu&t"),         QT_TRANSLATE_NOOP("QLineEdit", "&Copy"),
    QT_TRANSLATE_NOOP("QLineEdit", "&Paste"),       QT_TRANSLATE_NOOP("QLineEdit", "Delete"),
    QT_TRANSLATE_NOOP("QLineEdit", "Select All"),   QT_TRANSLATE_NOOP("QShortcut", "Ctrl"),
    QT_TRANSLATE_NOOP("QShortcut", "Shift"),
};

const std::vector<std::pair<QString, QString>>& languages()
{
    static const std::vector<std::pair<QString, QString>> all{
        {QStringLiteral("en"), QStringLiteral("English")},
        {QStringLiteral("de"), QStringLiteral("Deutsch")},
        {QStringLiteral("es"), QStringLiteral("Español")},
        {QStringLiteral("fr"), QStringLiteral("Français")},
        {QStringLiteral("pt"), QStringLiteral("Português (Brasil)")},
        {QStringLiteral("uk"), QStringLiteral("Українська")},
    };
    return all;
}

void applyLanguage(const QString& code)
{
    const auto known = [](const QString& c) {
        return std::ranges::any_of(languages(), [&](const auto& l) { return l.first == c; });
    };
    QString use = code;
    if (!known(use)) {
        use = QStringLiteral("en");
        for (const QString& wanted : QLocale::system().uiLanguages()) {
            const QString c = wanted.section(u'-', 0, 0);
            if (known(c)) {
                use = c;
                break;
            }
        }
    }
    static QTranslator translator;
    QCoreApplication::removeTranslator(&translator);
    // Without a translation (English) every text is shown as it is in the source.
    if (use != u"en" && translator.load(QStringLiteral(":/i18n/pdfjord_%1.qm").arg(use)))
        QCoreApplication::installTranslator(&translator);
}
