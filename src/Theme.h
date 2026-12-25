#pragma once
#include <QColor>

// The two looks of MarkPad++, with teal in place of its blue and violet.
// No colour of the interface is written down anywhere else.
struct Theme {
    const char* name;
    QColor window, text, muted, disabled, panel, hover, border;
    QColor canvas; // behind the pages
    QColor input; // text boxes
    QColor accent, accentText, selection, selectionText, warning;
};

enum class ThemeChoice { System, Light, Dark };

const Theme& theme();
void applyTheme(ThemeChoice choice);

ThemeChoice themeFromSetting(const QString& value);
QString themeToSetting(ThemeChoice choice);
