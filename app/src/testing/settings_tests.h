#pragma once
#include <QString>
class BackendClient;
int runSettingsChecks(BackendClient* client, const QString& captures);
// Settings after a theme switch: every card and heading takes the new theme, on pages that were on screen, hidden or never opened.
int runSettingsThemeChecks(const QString& captures);
// Settings is drawn inside the workspace window (nothing for a window manager to frame) and still behaves as a modal dialog.
int runSettingsFrameChecks(const QString& captures);
