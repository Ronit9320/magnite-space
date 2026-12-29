#include "panels/blueprintautomation.h"

#include "panels/blueprintpreview.h"
#include "widgets/button.h"
#include "widgets/combobox.h"
#include "widgets/settingswindow.h"
#include "widgets/surface.h"
#include "widgets/toggleswitch.h"

#include <QDateTime>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScreen>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

namespace {
QLabel *text(const QString &value, const char *style = "cardMeta") {
    auto *label = new QLabel(value);
    label->setTextFormat(Qt::PlainText);
    label->setObjectName(style);
    label->setWordWrap(true);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}

Button *button(const QString &label, bool primary = false) {
    auto *result = new Button(label);
    result->setProperty("primary", primary);
    return result;
}

QVBoxLayout *header(QDialog *dialog, const QString &title, const QString &detail) {
    auto *body = new QVBoxLayout(dialog);
    body->setSpacing(7);
    body->addWidget(text(title, "headingLabel"));
    body->addWidget(text(detail));
    auto *divider = new QFrame;
    divider->setObjectName("blueprintRule");
    divider->setFixedHeight(1);
    body->addWidget(divider);
    return body;
}

QJsonArray inputNodes(const QJsonObject &graph) {
    QJsonArray result;
    for (const auto &value : graph["nodes"].toArray())
        if (BlueprintPreview::operationId(value.toObject()) == "input") result.append(value);
    return result;
}

QString pretty(const QJsonValue &value) {
    return value.isObject() ? QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Indented)).trimmed()
                            : QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Indented)).trimmed();
}

QString when(const QJsonValue &value) {
    const auto at = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    return at.isValid() ? QLocale().toString(at.toLocalTime(), QLocale::ShortFormat) : QString("never");
}

// --- Run automatically ---------------------------------------------------------------------------

class TriggerDialog : public SettingsDetailDialog {
public:
    TriggerDialog(BlueprintPreview &preview, QWidget *parent, const QJsonObject &graph)
        : SettingsDetailDialog(parent), m_preview(preview), m_id(graph["id"].toString()) {
        setObjectName("blueprintTriggerDialog");
        setWindowTitle("Run automatically");
        auto *body = header(this, windowTitle(),
            "Runs the latest saved revision while Magnite is open. A schedule missed while the app was closed runs "
            "once when it starts.");
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto *page = new QWidget;
        auto *form = new QVBoxLayout(page);
        form->setContentsMargins(0, 0, 4, 0);
        form->setSpacing(5);
        scroll->setWidget(page);
        body->addWidget(scroll, 1);

        m_state = text("Loading…");
        form->addWidget(m_state);
        m_enabled = new ToggleSwitch("On");
        m_enabled->setChecked(true);
        form->addWidget(m_enabled);
        m_kind = new ComboBox;
        m_kind->addItem("On a schedule", "schedule");
        m_kind->addItem("When new files arrive in a folder", "folder");
        Surface::field(form, "Start", m_kind);

        m_schedule = new QWidget;
        auto *schedule = new QVBoxLayout(m_schedule);
        schedule->setContentsMargins(0, 0, 0, 0);
        schedule->setSpacing(5);
        m_every = new ComboBox;
        m_every->addItem("Every day at", "daily");
        m_every->addItem("Every few minutes", "minutes");
        Surface::field(schedule, "Repeat", m_every);
        m_time = new QLineEdit("07:00");
        m_time->setPlaceholderText("07:00");
        Surface::field(schedule, "Time (24-hour)", m_time);
        m_minutes = new QLineEdit("60");
        m_minutes->setPlaceholderText("5 to 1440");
        Surface::field(schedule, "Minutes between runs", m_minutes);
        form->addWidget(m_schedule);

        m_watch = new QWidget;
        auto *watch = new QVBoxLayout(m_watch);
        watch->setContentsMargins(0, 0, 0, 0);
        watch->setSpacing(5);
        m_folder = new QLineEdit;
        m_folder->setPlaceholderText("examples/inbox, or a full path");
        Surface::field(watch, "Folder to watch", withChoose(m_folder));
        m_pattern = new QLineEdit("*");
        Surface::field(watch, "Files", m_pattern);
        m_settle = new QLineEdit("30");
        m_settle->setPlaceholderText("Seconds a file must stay unchanged");
        Surface::field(watch, "Wait until unchanged for (seconds)", m_settle);
        m_folderInput = new ComboBox;
        m_namesInput = new ComboBox;
        m_namesInput->addItem("None: read the whole folder", "");
        for (const auto &value : inputNodes(graph)) {
            const auto node = value.toObject();
            m_folderInput->addItem(node["name"].toString(), node["id"].toString());
            m_namesInput->addItem(node["name"].toString(), node["id"].toString());
        }
        Surface::field(watch, "Input that receives the folder", m_folderInput);
        Surface::field(watch, "Input that receives the new file names", m_namesInput);
        m_allowRead = new ToggleSwitch("Read the watched folder without asking");
        watch->addWidget(m_allowRead);
        form->addWidget(m_watch);

        m_inputs = new QPlainTextEdit;
        m_inputs->setObjectName("blueprintCode");
        m_inputs->setFixedHeight(96);
        m_inputs->setTabChangesFocus(true);
        QStringList ids;
        for (const auto &value : inputNodes(graph)) ids << value.toObject()["id"].toString();
        m_inputs->setPlaceholderText(QString("{\"%1\": \"…\"}").arg(ids.value(0, "input")));
        Surface::field(form, "Values for the other Inputs (JSON, by Input id: " + ids.join(", ") + ")", m_inputs);
        m_allowWrite = new ToggleSwitch("Write files in one folder without asking");
        form->addWidget(m_allowWrite);
        m_writeFolder = new QLineEdit;
        m_writeFolder->setPlaceholderText("The working folder, or a folder inside it");
        form->addWidget(withChoose(m_writeFolder));
        form->addWidget(text("Commands, opening files and training always wait for you: an automatic run that "
                             "reaches one shows as Waiting in Run history for up to 12 hours."));
        form->addStretch();

        m_error = text({}, "blueprintError");
        m_error->hide();
        body->addWidget(m_error);
        auto *buttons = new QHBoxLayout;
        m_remove = button("Remove");
        m_remove->hide();
        buttons->addWidget(m_remove);
        buttons->addStretch();
        auto *cancel = button("Cancel");
        m_save = button("Save", true);
        buttons->addWidget(cancel);
        buttons->addWidget(m_save);
        body->addLayout(buttons);
        connect(cancel, &Button::clicked, this, &QDialog::reject);
        connect(m_save, &Button::clicked, this, [this] { save(); });
        connect(m_remove, &Button::clicked, this, [this] { remove(); });
        connect(m_kind, &ComboBox::currentIndexChanged, this, [this] { refresh(); });
        connect(m_every, &ComboBox::currentIndexChanged, this, [this] { refresh(); });
        connect(m_allowWrite, &QCheckBox::toggled, this, [this] { refresh(); });
        refresh();
        load();
        setMinimumWidth(520);
        const int available = parent && parent->screen() ? parent->screen()->availableGeometry().height() : 900;
        resize(560, qMin(720, int(available * .9)));
    }

private:
    QWidget *withChoose(QLineEdit *line) {
        auto *row = new QWidget;
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        layout->addWidget(line, 1);
        auto *choose = button("Choose…");
        layout->addWidget(choose);
        connect(choose, &Button::clicked, this, [this, line] {
            const auto folder = QFileDialog::getExistingDirectory(this, "Choose a folder", line->text());
            if (!folder.isEmpty()) line->setText(folder);
        });
        return row;
    }

    void refresh() {
        const bool folder = m_kind->currentData() == "folder";
        m_schedule->setVisible(!folder);
        m_watch->setVisible(folder);
        const bool daily = m_every->currentData() == "daily";
        m_time->setEnabled(daily);
        m_minutes->setEnabled(!daily);
        m_writeFolder->parentWidget()->setVisible(m_allowWrite->isChecked());
    }

    void load() {
        QPointer self(this);
        m_preview.api("GET", "/blueprints/" + m_id + "/trigger", {}, [self](const QJsonObject &trigger, const QString &error) {
            if (!self) return;
            if (!error.isEmpty() || trigger.isEmpty()) {
                self->m_state->setText("This blueprint does not run automatically yet.");
                return;
            }
            self->fill(trigger);
        });
    }

    void fill(const QJsonObject &trigger) {
        const auto settings = trigger["settings"].toObject();
        m_remove->show();
        m_enabled->setChecked(settings["enabled"].toBool(true));
        m_kind->setCurrentIndex(qMax(0, m_kind->findData(settings["kind"].toString())));
        const auto schedule = settings["schedule"].toObject();
        if (schedule.contains("every_minutes") && !schedule["every_minutes"].isNull()) {
            m_every->setCurrentIndex(1);
            m_minutes->setText(QString::number(schedule["every_minutes"].toInt()));
        } else if (schedule["daily_at"].isString()) {
            m_time->setText(schedule["daily_at"].toString());
        }
        const auto watch = settings["watch"].toObject();
        if (!watch.isEmpty()) {
            m_folder->setText(watch["folder"].toString());
            m_pattern->setText(watch["pattern"].toString("*"));
            m_settle->setText(QString::number(watch["settle_s"].toInt(30)));
        }
        m_folderInput->setCurrentIndex(qMax(0, m_folderInput->findData(settings["folder_input"].toString())));
        m_namesInput->setCurrentIndex(qMax(0, m_namesInput->findData(settings["names_input"].toString())));
        m_allowRead->setChecked(settings["allow_read"].toBool());
        m_allowWrite->setChecked(settings["allow_write_in"].isString());
        m_writeFolder->setText(settings["allow_write_in"].toString());
        if (!settings["inputs"].toObject().isEmpty()) m_inputs->setPlainText(pretty(settings["inputs"]));
        QString state = QString("Last run: %1.").arg(when(trigger["last_run_at"]));
        if (trigger["last_error"].isString()) state += " Last problem: " + trigger["last_error"].toString();
        m_state->setText(state);
        refresh();
    }

    void save() {
        QJsonObject settings{{"kind", m_kind->currentData().toString()}, {"enabled", m_enabled->isChecked()}};
        const auto raw = m_inputs->toPlainText().trimmed();
        if (!raw.isEmpty()) {
            const auto doc = QJsonDocument::fromJson(raw.toUtf8());
            if (!doc.isObject()) return fail("Write the Input values as a JSON object, such as {\"note\": \"hi\"}.");
            settings["inputs"] = doc.object();
        }
        if (settings["kind"] == "schedule") {
            settings["schedule"] = m_every->currentData() == "daily"
                ? QJsonObject{{"daily_at", m_time->text().trimmed()}}
                : QJsonObject{{"every_minutes", m_minutes->text().trimmed().toInt()}};
        } else {
            settings["watch"] = QJsonObject{{"folder", m_folder->text().trimmed()}, {"pattern", m_pattern->text().trimmed()},
                                            {"settle_s", m_settle->text().trimmed().toInt()}};
            settings["folder_input"] = m_folderInput->currentData().toString();
            if (!m_namesInput->currentData().toString().isEmpty())
                settings["names_input"] = m_namesInput->currentData().toString();
            settings["allow_read"] = m_allowRead->isChecked();
        }
        if (m_allowWrite->isChecked()) settings["allow_write_in"] = m_writeFolder->text().trimmed();
        m_save->setEnabled(false);
        QPointer self(this);
        m_preview.api("PUT", "/blueprints/" + m_id + "/trigger", settings, [self](const QJsonObject &, const QString &error) {
            if (!self) return;
            self->m_save->setEnabled(true);
            if (!error.isEmpty()) return self->fail(error);
            self->accept();
        });
    }

    void remove() {
        QPointer self(this);
        m_preview.api("DELETE", "/blueprints/" + m_id + "/trigger", {}, [self](const QJsonObject &, const QString &error) {
            if (!self) return;
            if (!error.isEmpty()) return self->fail(error);
            self->accept();
        });
    }

    void fail(const QString &message) {
        m_error->setText(message);
        m_error->show();
    }

    BlueprintPreview &m_preview;
    QString m_id;
    QLabel *m_state, *m_error;
    ToggleSwitch *m_enabled, *m_allowRead, *m_allowWrite;
    ComboBox *m_kind, *m_every, *m_folderInput, *m_namesInput;
    QWidget *m_schedule, *m_watch;
    QLineEdit *m_time, *m_minutes, *m_folder, *m_pattern, *m_settle, *m_writeFolder;
    QPlainTextEdit *m_inputs;
    Button *m_remove, *m_save;
};

// --- Evaluate ------------------------------------------------------------------------------------

QString percent(const QJsonObject &report) {
    const int done = report["done"].toInt();
    return done ? QString("%1%").arg(qRound(100.0 * report["passed"].toInt() / done)) : QString("–");
}

QString reportText(const QJsonObject &report, const QJsonObject &previous) {
    QStringList lines;
    const auto status = report["status"].toString();
    lines << QString("Revision %1: %2 of %3 cases passed (%4)%5").arg(report["revision"].toInt())
        .arg(report["passed"].toInt()).arg(report["done"].toInt()).arg(percent(report))
        .arg(status == "running" ? QString(", %1 of %2 done…").arg(report["done"].toInt()).arg(report["total"].toInt())
             : status == "finished" ? QString(".") : QString(", %1.").arg(status));
    if (!previous.isEmpty())
        lines << QString("Revision %1 before it: %2 of %3 (%4).").arg(previous["revision"].toInt())
            .arg(previous["passed"].toInt()).arg(previous["done"].toInt()).arg(percent(previous));
    if (report["error"].isString()) lines << report["error"].toString();
    const auto fields = report["fields"].toObject();
    const auto before = previous["fields"].toObject();
    if (!fields.isEmpty()) {
        lines << "" << "By field";
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            const auto score = it.value().toObject();
            auto line = QString("  %1: %2 of %3").arg(it.key()).arg(score["passed"].toInt()).arg(score["total"].toInt());
            if (before.contains(it.key())) {
                const auto old = before[it.key()].toObject();
                line += QString(" (was %1 of %2)").arg(old["passed"].toInt()).arg(old["total"].toInt());
            }
            lines << line;
        }
    }
    QStringList failing;
    for (const auto &value : report["cases"].toArray()) {
        const auto result = value.toObject();
        if (result["passed"].toBool()) continue;
        QString line = "  " + result["id"].toString() + ": ";
        if (result["error"].isString()) {
            line += result["error"].toString();
        } else {
            QStringList wrong;
            for (const auto &item : result["fields"].toArray()) {
                const auto field = item.toObject();
                if (field["passed"].toBool()) continue;
                const auto show = [](const QJsonValue &v) {
                    return v.isString() ? "\"" + v.toString() + "\"" : v.isNull() ? QString("nothing")
                        : QString::fromUtf8(QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact)).mid(1).chopped(1);
                };
                wrong << QString("%1 is %2, expected %3").arg(field["path"].toString(), show(field["actual"]),
                                                            show(field["expected"]));
            }
            line += wrong.join("; ");
        }
        failing << line;
    }
    if (!failing.isEmpty()) lines << "" << "Failing cases" << failing;
    return lines.join('\n');
}

class EvaluationDialog : public SettingsDetailDialog {
public:
    EvaluationDialog(BlueprintPreview &preview, QWidget *parent, const QJsonObject &graph)
        : SettingsDetailDialog(parent), m_preview(preview), m_id(graph["id"].toString()),
          m_revision(graph["revision"].toInteger()) {
        setObjectName("blueprintEvaluationDialog");
        setWindowTitle("Evaluate");
        auto *body = header(this, windowTitle(),
            "Run the saved revision once per labeled case and compare its Outputs with what you expect. Text is "
            "compared without case or surrounding spaces.");
        m_cases = new QPlainTextEdit;
        m_cases->setObjectName("blueprintCode");
        m_cases->setTabChangesFocus(true);
        QStringList inputs, outputs;
        for (const auto &value : graph["nodes"].toArray()) {
            const auto node = value.toObject();
            const auto code = BlueprintPreview::operationId(node);
            if (code == "input") inputs << node["id"].toString();
            if (code == "output") outputs << node["id"].toString();
        }
        m_cases->setPlaceholderText(QString("[\n  {\"id\": \"case-1\", \"inputs\": {\"%1\": …},\n   \"expected\": {\"%2\": {\"field\": …}}}\n]")
            .arg(inputs.value(0, "input"), outputs.value(0, "output")));
        Surface::field(body, "Cases (JSON)", m_cases);
        body->setStretchFactor(m_cases, 1);
        m_report = text("No evaluation yet.");
        m_report->setObjectName("blueprintCode");
        m_report->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_report->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidget(m_report);
        Surface::field(body, "Report", scroll);
        body->setStretchFactor(scroll, 1);
        m_error = text({}, "blueprintError");
        m_error->hide();
        body->addWidget(m_error);
        auto *buttons = new QHBoxLayout;
        buttons->addStretch();
        auto *close = button("Close");
        m_run = button(QString("Evaluate revision %1").arg(m_revision), true);
        m_run->setEnabled(m_revision > 0 && !graph["dirty"].toBool());
        if (!m_run->isEnabled()) {
            m_error->setText("Save a revision before evaluating it.");
            m_error->show();
        }
        m_cancel = button("Cancel evaluation");
        m_cancel->hide();
        buttons->addWidget(close);
        buttons->addWidget(m_cancel);
        buttons->addWidget(m_run);
        body->addLayout(buttons);
        connect(close, &Button::clicked, this, &QDialog::accept);
        connect(m_run, &Button::clicked, this, [this] { start(); });
        connect(m_cancel, &Button::clicked, this, [this] { cancel(); });
        m_poll.setInterval(500);
        connect(&m_poll, &QTimer::timeout, this, [this] { poll(); });
        load();
        setMinimumWidth(560);
        const int available = parent && parent->screen() ? parent->screen()->availableGeometry().height() : 900;
        resize(620, qMin(760, int(available * .9)));
    }

private:
    void load() {
        QPointer self(this);
        m_preview.api("GET", "/blueprints/" + m_id + "/evaluation-cases", {}, [self](const QJsonObject &doc, const QString &) {
            if (!self) return;
            const auto cases = doc["cases"].toArray();
            if (!cases.isEmpty()) self->m_cases->setPlainText(pretty(cases));
        });
        m_preview.api("GET", "/blueprints/" + m_id + "/evaluations", {}, [self](const QJsonObject &doc, const QString &) {
            if (!self) return;
            self->m_history = doc["items"].toArray();
            if (self->m_history.isEmpty() || !self->m_current.isEmpty()) return;
            const auto latest = self->m_history.first().toObject();
            self->showReport(latest);
            // Closing the dialog leaves an evaluation running: follow it again.
            if (latest["status"] == "running") {
                self->m_history.removeFirst();
                self->follow(latest["id"].toString());
            }
        });
    }

    QJsonObject previousFor(const QJsonObject &report) const {
        for (const auto &value : m_history) {
            const auto item = value.toObject();
            if (item["revision"] != report["revision"] && item["status"] == "finished") return item;
        }
        return {};
    }

    void showReport(const QJsonObject &report) { m_report->setText(reportText(report, previousFor(report))); }

    void start() {
        const auto doc = QJsonDocument::fromJson(m_cases->toPlainText().toUtf8());
        if (!doc.isArray() || doc.array().isEmpty())
            return fail("Write the cases as a JSON array with at least one case.");
        m_error->hide();
        m_run->setEnabled(false);
        QPointer self(this);
        m_preview.api("PUT", "/blueprints/" + m_id + "/evaluation-cases", QJsonObject{{"cases", doc.array()}},
            [self](const QJsonObject &, const QString &error) {
            if (!self) return;
            if (!error.isEmpty()) {
                self->m_run->setEnabled(true);
                return self->fail(error);
            }
            self->m_preview.api("POST", "/blueprints/" + self->m_id + "/evaluations",
                QJsonObject{{"revision", self->m_revision}}, [self](const QJsonObject &report, const QString &error) {
                if (!self) return;
                if (!error.isEmpty()) {
                    self->m_run->setEnabled(true);
                    return self->fail(error);
                }
                self->showReport(report);
                self->follow(report["id"].toString());
            });
        });
    }

    void follow(const QString &id) {
        m_current = id;
        m_run->setEnabled(false);
        m_cancel->setText("Cancel evaluation");
        m_cancel->setEnabled(true);
        m_cancel->show();
        m_poll.start();
    }

    void cancel() {
        // The report turns to cancelled once the case in progress ends; polling shows it.
        m_error->hide();
        m_cancel->setText("Cancelling…");
        m_cancel->setEnabled(false);
        QPointer self(this);
        m_preview.api("POST", "/blueprints/evaluations/" + m_current + "/cancel", {},
            [self](const QJsonObject &, const QString &error) {
            if (!self || error.isEmpty() || !self->m_poll.isActive()) return;
            self->m_cancel->setText("Cancel evaluation");
            self->m_cancel->setEnabled(true);
            self->fail(error);
        });
    }

    void poll() {
        if (m_polling) return;  // The last check has not answered yet.
        m_polling = true;
        QPointer self(this);
        m_preview.api("GET", "/blueprints/evaluations/" + m_current, {}, [self](const QJsonObject &report, const QString &) {
            if (!self) return;
            self->m_polling = false;
            if (report.isEmpty()) return;
            self->showReport(report);
            if (report["status"] != "running") {
                self->m_poll.stop();
                self->m_cancel->hide();
                self->m_run->setEnabled(true);
                self->m_history.prepend(report);
            }
        });
    }

    void fail(const QString &message) {
        m_error->setText(message);
        m_error->show();
    }

    BlueprintPreview &m_preview;
    QString m_id, m_current;
    qint64 m_revision;
    QPlainTextEdit *m_cases;
    QLabel *m_report, *m_error;
    Button *m_run, *m_cancel;
    QTimer m_poll;
    bool m_polling = false;
    QJsonArray m_history;
};
}  // namespace

void openBlueprintTrigger(BlueprintPreview &preview, QWidget *parent, const QJsonObject &graph) {
    TriggerDialog dialog(preview, parent, graph);
    dialog.exec();
}

void openBlueprintEvaluation(BlueprintPreview &preview, QWidget *parent, const QJsonObject &graph) {
    EvaluationDialog dialog(preview, parent, graph);
    dialog.exec();
}
