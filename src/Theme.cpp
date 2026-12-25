#include "Theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleHints>

namespace {
const Theme kLight{QT_TRANSLATE_NOOP("MainWindow", "Daylight"), 0xeceef2, 0x22252b, 0x5f6775, 0xa3abb8, 0xe2e5ea, 0xf2f5fa, 0xc9ced6,
                   0xeceef2,   0xffffff, 0x0b6e66, 0xffffff, 0xb4e4de, 0x12141a, 0xb3261e};
const Theme kDark{QT_TRANSLATE_NOOP("MainWindow", "Midnight"), 0x1b1d23, 0xd7dae1, 0x8d95a3, 0x5a616f, 0x22252c, 0x2c313b, 0x343945,
                  0x1e2128,   0x1e2128, 0x4fd1c5, 0x0c1a1a, 0x1f5a57, 0xf0f3f8, 0xf2867f};
const Theme* g_theme = nullptr;

QPalette paletteFor(const Theme& t)
{
    QPalette p(t.panel, t.window);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText}) {
        p.setColor(role, t.text);
        p.setColor(QPalette::Disabled, role, t.disabled);
    }
    p.setColor(QPalette::Base, t.input);
    p.setColor(QPalette::AlternateBase, t.hover);
    p.setColor(QPalette::ToolTipBase, t.panel);
    p.setColor(QPalette::PlaceholderText, t.muted);
    p.setColor(QPalette::BrightText, t.warning);
    p.setColor(QPalette::Highlight, t.selection);
    p.setColor(QPalette::HighlightedText, t.selectionText);
    p.setColor(QPalette::Accent, t.accent);
    p.setColor(QPalette::Link, t.accent);
    return p;
}

QString sheetFor(const Theme& t)
{
    QString s = QStringLiteral(R"(
QMenuBar { background: @panel; color: @text; border-bottom: 1px solid @border; }
QMenuBar::item { background: transparent; padding: 5px 10px; }
QMenuBar::item:selected { background: @accent; color: @onAccent; }
QMenu { background: @panel; color: @text; border: 1px solid @border; padding: 4px; }
QMenu::item { padding: 5px 26px 5px 22px; }
QMenu::item:selected { background: @accent; color: @onAccent; }
QMenu::item:disabled { background: transparent; color: @disabled; }
QMenu::separator { height: 1px; background: @border; margin: 4px 6px; }
QWidget#toolbar { background: @panel; border-bottom: 1px solid @border; }
QWidget#separator { background: @border; }
QToolButton { background: transparent; color: @text; border: 1px solid transparent; border-radius: 4px; padding: 4px 8px; }
QToolButton:hover { background: @hover; border-color: @border; }
QToolButton:checked { background: @hover; border-color: @border; color: @accent; }
QToolButton:pressed { background: @border; }
QToolButton#toggle { border-color: @border; }
QToolButton:disabled { background: transparent; color: @disabled; }
QWidget#statusbar { background: @panel; border-top: 1px solid @border; }
QWidget#statusbar QLabel { color: @muted; padding: 0 8px; }
QWidget#statusbar QLabel#form { color: @accent; }
QWidget#statusbar QToolButton { padding: 3px 8px; }
QLabel[warning="true"], QWidget#statusbar QLabel[warning="true"] { color: @warning; }
QLabel#notice { background: @panel; color: @text; border: 1px solid @border; border-radius: 4px; padding: 6px 12px; }
QWidget#findbar { background: @panel; border-top: 1px solid @border; }
QWidget#tabs { background: @panel; }
QWidget#tab { background: @canvas; border: 1px solid @border; border-top: 2px solid @accent; border-left: none; border-bottom: none; }
QWidget#tab QLabel { color: @accent; }
QToolButton#tabClose { border: none; border-radius: 8px; padding: 0; }
QToolButton#tabClose:hover { background: @border; }
QTreeView { background: @canvas; color: @text; border: none; outline: none; }
QTreeView::item { padding: 3px 2px; }
QTreeView::item:hover { background: @hover; }
QTreeView::item:selected { background: @selection; color: @onSelection; }
QSplitter::handle { background: @border; }
QLineEdit { background: @input; color: @text; border: 1px solid @border; border-radius: 4px; padding: 3px 6px; selection-background-color: @selection; selection-color: @onSelection; }
QLineEdit:focus { border-color: @accent; }
QLineEdit:disabled { color: @disabled; }
QPushButton { background: @panel; color: @text; border: 1px solid @border; border-radius: 4px; padding: 4px 12px; }
QPushButton:hover, QPushButton:focus, QPushButton:default { border-color: @accent; }
QPushButton:pressed { background: @accent; color: @onAccent; }
QToolTip { background: @panel; color: @text; border: 1px solid @border; padding: 3px; }
QScrollBar { background: @canvas; margin: 0; }
QScrollBar:vertical { width: 12px; }
QScrollBar:horizontal { height: 12px; }
QScrollBar::handle { background: @thumb; border-radius: 4px; margin: 2px; }
QScrollBar::handle:hover { background: @muted; }
QScrollBar::handle:disabled { background: transparent; }
QScrollBar::handle:vertical { min-height: 28px; }
QScrollBar::handle:horizontal { min-width: 28px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QAbstractScrollArea::corner { background: @canvas; border: none; }
)");
    const std::pair<const char*, QColor> names[]{
        {"@panel", t.panel},       {"@text", t.text},           {"@muted", t.muted},
        {"@disabled", t.disabled}, {"@border", t.border},       {"@canvas", t.canvas},
        {"@hover", t.hover},       {"@accent", t.accent},       {"@onAccent", t.accentText},
        {"@warning", t.warning},   {"@selection", t.selection}, {"@onSelection", t.selectionText},
        {"@thumb", t.disabled},    {"@input", t.input},
    };
    for (const auto& [name, color] : names)
        s.replace(QLatin1StringView(name), color.name());
    return s;
}
}

const Theme& theme()
{
    return g_theme ? *g_theme : kLight;
}

void applyTheme(ThemeChoice choice)
{
    // Also colours the title bar and the Windows dialogs.
    QStyleHints* hints = QGuiApplication::styleHints();
    hints->setColorScheme(choice == ThemeChoice::System ? Qt::ColorScheme::Unknown
                              : choice == ThemeChoice::Dark ? Qt::ColorScheme::Dark
                                                            : Qt::ColorScheme::Light);
    const bool dark = choice == ThemeChoice::System ? hints->colorScheme() == Qt::ColorScheme::Dark
                                                    : choice == ThemeChoice::Dark;
    const Theme* wanted = dark ? &kDark : &kLight;
    if (std::exchange(g_theme, wanted) == wanted)
        return;
    QApplication::setPalette(paletteFor(*wanted));
    qApp->setStyleSheet(sheetFor(*wanted));
}

ThemeChoice themeFromSetting(const QString& value)
{
    return value == u"light" ? ThemeChoice::Light : value == u"dark" ? ThemeChoice::Dark : ThemeChoice::System;
}

QString themeToSetting(ThemeChoice choice)
{
    return choice == ThemeChoice::Light ? QStringLiteral("light")
        : choice == ThemeChoice::Dark   ? QStringLiteral("dark")
                                        : QStringLiteral("system");
}
