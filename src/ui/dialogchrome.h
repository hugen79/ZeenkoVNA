#pragma once
#include <QDialog>

// Give a popup dialog the same chrome as the main window: frameless body, our own title bar in the
// window colour (drag anywhere on it to move, X to close) and a 1 px outline drawn over everything.
// Call once from the constructor, after the dialog's own layout has been filled.
void installDialogChrome(QDialog *dlg);
