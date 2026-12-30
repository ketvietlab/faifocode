#pragma once

#include <QStringList>

// The macOS system menu as AppKit holds it: one "Menu > Entry" line for every item with a
// title, without the separators.
QStringList nativeMenuEntries();
// Offers Command+`key` to the system menu, as a key press would; true when an item took it.
bool nativeMenuPressCommand(char key);
