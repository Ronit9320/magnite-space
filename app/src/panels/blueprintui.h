#pragma once

// Internal helpers shared by blueprintpanel.cpp and conversationrunpanel.cpp. Not a public widget
// API: other panels have their own small builders.

#include <QColor>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

class BlueprintPreview;
class Button;
class QDialog;
class QDialogButtonBox;
class QFrame;
class QLabel;
class QLayout;
class QPlainTextEdit;
class QScrollArea;
class QVBoxLayout;
class QHBoxLayout;
class QWidget;

namespace BlueprintUi {

QString literalButtonText(QString text);
QLabel *label(const QString &text, const char *style = nullptr);
QLabel *wrapped(const QString &text, const char *style = "cardMeta");
Button *action(const QString &text, bool primary = false, bool flat = false);
Button *iconAction(const QString &icon, const QString &name);
void clear(QLayout *layout);
QJsonObject withoutEdge(QJsonObject graph, const QJsonObject &edge, bool *found = nullptr);
QFrame *rule();
QScrollArea *scroller(QVBoxLayout **body);
// A folder as people read it: the home folder shown as ~.
QString shownFolder(const QString &folder);
QJsonObject findById(const QJsonArray &array, const QString &id);
QString sampleText(const QJsonObject &sample);
void titleBar(QVBoxLayout *body, const QString &title);
QDialogButtonBox *dialogButtons(QDialog *dialog, QVBoxLayout *body, const QString &submit);
QColor statusTone(const QString &status);
QString statusIcon(const QString &status);
QLabel *statusLabel(const QString &status);
bool running(const QJsonObject &run);
QString runSource(const QJsonObject &run);
QString runTime(const QJsonObject &run);
QVBoxLayout *listSurface(QVBoxLayout *parent);
QHBoxLayout *listRow(QVBoxLayout *list, const QString &icon, const QColor &tone, const QString &title, const QString &detail);
QJsonArray decisionsFor(const QJsonObject &run);
QWidget *approvalView(BlueprintPreview *preview, const QJsonObject &run, const QJsonObject &decision);
void addWorkflowTrace(QVBoxLayout *details, const QJsonObject &step);
QString inputHint(const QJsonObject &contracts, bool nodeOnly);
QJsonObject collectInput(const QJsonObject &contracts, const QString &text, QString *error);
void fillCode(QVBoxLayout *layout, const QString &title, const QJsonValue &value);
// What a run returned: one block per output under its name, text as it reads and other values as JSON.
// A node test returns ports, which stay JSON.
void fillResult(QVBoxLayout *layout, const QJsonObject &run);

}  // namespace BlueprintUi
