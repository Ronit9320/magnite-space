#pragma once

#include <QJsonObject>

class BlueprintPreview;
class QWidget;

// "Run automatically": a schedule or a watched folder, the values for the blueprint's Inputs, and the
// standing approvals its unattended runs may use. Saved beside the blueprint (not in its graph).
void openBlueprintTrigger(BlueprintPreview &preview, QWidget *parent, const QJsonObject &graph);

// "Evaluate": labeled cases for the blueprint, an evaluation of the saved revision, and its report
// beside the last report for a different revision.
void openBlueprintEvaluation(BlueprintPreview &preview, QWidget *parent, const QJsonObject &graph);
