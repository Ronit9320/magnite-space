#pragma once

#include <QString>

class BlueprintPreview;
class QWidget;

// Connections: every saved blueprint as a card and every Run blueprint or For each step as a link to the
// child revision it pins, laid out from callers (left) to children (right). From here a link can move to
// the child's latest revision or to another blueprint. Returns the id of a blueprint to open, if any.
QString openBlueprintConnections(BlueprintPreview &preview, QWidget *parent);
