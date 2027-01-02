#pragma once

#include <QString>

int runBlueprintChecks(const QString &captures = {});
int runLiveBlueprintChecks(const QString &captures = {});
// Ask my documents from the New project window to an answer, with the real backend and a real model.
int runAskDocumentsCheck(const QString &captures = {});
