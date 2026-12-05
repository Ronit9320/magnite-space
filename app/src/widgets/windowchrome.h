#pragma once

#include <QString>

class QApplication;
class QWidget;

// Install before creating windows. Dialogs receive compact app-owned controls;
// the main window can place its controls in the existing workspace masthead.
namespace WindowChrome {
void install(QApplication &application);
void attachMainWindow(QWidget *window, QWidget *masthead);
// File pickers are the system's own (with Downloads, Desktop and recent places) on every
// desktop platform; headless plugins keep Qt's picker so automated runs never wait on a
// system window.
inline bool usesNativeFileDialogs(const QString &platform) {
    return platform != QStringLiteral("offscreen") && platform != QStringLiteral("minimal");
}
}
