#pragma once

#include <QString>

// Tool mode failure cases against a fake local service. ``only`` picks one group.
int runToolModeChecks(const QString &only = {});
