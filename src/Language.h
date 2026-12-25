#pragma once
#include <QString>

#include <utility>
#include <vector>

// Interface languages: the code kept in the settings and the language's own name.
const std::vector<std::pair<QString, QString>>& languages();

// `code` is one of languages(); anything else follows the language of Windows,
// or English when there is no translation into it.
void applyLanguage(const QString& code);
