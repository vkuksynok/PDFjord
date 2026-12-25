#pragma once
#include <QIcon>

enum class Glyph { Open, Save, Print, ZoomOut, ZoomIn, FitWidth, FitPage, Find, Outline, Menu, Previous, Next, Close, Down };

// Icons are drawn from code: no image files or image plugins at startup, and
// sharp at every display scaling.
QIcon glyphIcon(Glyph g);
