#include "ui/MacTitleBar.h"

namespace ketplus::mac_title_bar {

bool supported() { return false; }
void placeWindowButtons(QWindow*, double) {}
double windowButtonsRight() { return 0; }
void doubleClicked(QWindow*) {}

} // namespace ketplus::mac_title_bar
