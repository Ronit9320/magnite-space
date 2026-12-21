#include "testing/modelhub_tests.h"
#include "testing/dialogchrome.h"
#include "testing/textfit.h"
#include "panels/modelhubpanel.h"
#include "panels/hubfilterdialog.h"
#include "panels/downloadspanel.h"
#include "download_manager.h"
#include "backend_client.h"
#include "theme.h"
#include "modelfacts.h"
#include "panels/hubui.h"
#include "widgets/button.h"
#include "widgets/toggleswitch.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QTableWidget>

#include <QApplication>
#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QProgressBar>
#include <QDialog>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QSettings>
#include <QUrl>
#include <QUrlQuery>
#include <climits>
#include <cstdio>

namespace {
void pump(int milliseconds = 70) {
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

bool waitFor(const std::function<bool()> &predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 3000) pump(20);
    return predicate();
}

class HubFixture : public QTcpServer {
public:
    QStringList requests;
    QStringList targets;   // path and query of every request
    QString pullState = "running";
    int detailStatus = 200;
    int telemetryStatus = 200;
    const QString thirdRepo = "test/a-long-model-name-with-extra-architecture-and-instruction-metadata-for-comparison-layout";
    QPointer<QTcpSocket> heldDetail;
    bool holdNextDetail = false;

    HubFixture() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                auto *socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                    auto buffer = socket->property("buffer").toByteArray() + socket->readAll();
                    socket->setProperty("buffer", buffer);
                    if (!buffer.contains("\r\n\r\n") || socket->property("responded").toBool()) return;
                    const auto firstLine = buffer.left(buffer.indexOf("\r\n"));
                    const QUrl url("http://fixture" + QString::fromUtf8(firstLine.split(' ').value(1)));
                    const QString path = url.path();
                    requests << path;
                    targets << path + "?" + url.query(QUrl::FullyDecoded);
                    socket->setProperty("responded", true);
                    int code = 200;
                    QJsonDocument response;
                    if (path == "/training/telemetry") {
                        code = telemetryStatus;
                        response = QJsonDocument(QJsonObject{{"device", "Test GPU"}, {"kind", "gpu"}, {"accelerator", "CUDA"}, {"total_bytes", 16e9}, {"used_bytes", 2e9}, {"cpu_count", 16}, {"cpu_percent", 24}, {"utilization_percent", 15}});
                    } else if (path == "/models/discover") {
                        QJsonArray results;
                        for (int i = 0; i < 3; ++i) results.append(QJsonObject{
                            {"repo_id", i == 2 ? thirdRepo : QString("test/model-%1").arg(i)}, {"downloads", 100 - i}, {"likes", 10},
                            {"pipeline_tag", i == 2 ? "feature-extraction" : "text-generation"},
                            {"license", i == 1 ? "a-very-long-publisher-license-with-additional-terms" : "apache-2.0"}, {"parameters", 7e9}, {"context_length", 32768},
                            {"formats", QJsonArray{"gguf"}}, {"architecture", "qwen2"}, {"languages", QJsonArray{"en", "fr"}}, {"downloaded", i == 0},
                            {"last_modified", i == 0 ? QDateTime::currentDateTimeUtc().addDays(-15).toString(Qt::ISODate) : i == 1 ? QDateTime::currentDateTimeUtc().addDays(-100).toString(Qt::ISODate) : QString()}});
                        response = QJsonDocument(results);
                    } else if (path == "/models/sizes") {
                        response = QJsonDocument(QJsonObject{{"test/model-0", 4e9}, {"test/model-1", 5e9}, {"test/model-2", QJsonValue()}});
                    } else if (path == "/models/hub-detail") {
                        if (holdNextDetail) {
                            holdNextDetail = false;
                            heldDetail = socket;
                            return;
                        }
                        code = detailStatus;
                        const QString repo = QUrlQuery(url).queryItemValue("repo");
                        response = QJsonDocument(QJsonObject{
                            {"repo_id", repo}, {"pipeline_tag", "text-generation"}, {"architecture", "qwen2"}, {"languages", QJsonArray{"en", "fr"}}, {"downloads", 100}, {"parameters", 7e9}, {"context_length", 32768}, {"license", "apache-2.0"},
                            {"downloaded", repo == "test/model-0"}, {"layers", 32}, {"hidden_size", 4096}, {"attention_heads", 32}, {"kv_heads", 8},
                            {"total_bytes", 5e9}, {"file_count", 1}, {"revision", "fixture123"},
                            {"files", QJsonArray{QJsonObject{{"path", "model.Q4_K_M.gguf"}, {"size_bytes", 5e9}}}},
                            {"detail", "Metadata temporarily unavailable"}});
                    } else if (path == "/models/pull") {
                        code = 202;
                        response = QJsonDocument(QJsonObject{{"id", "hub-job"}});
                    } else if (path.endsWith("/cancel")) {
                        pullState = "cancelled";
                        code = 202;
                        response = QJsonDocument(QJsonObject{});
                    } else if (path == "/models/partials") {
                        response = QJsonDocument(QJsonArray{QJsonObject{{"repo", "test/interrupted"}, {"bytes", 2.4e9}, {"files", 1},
                                                                        {"modified", "2026-11-30T18:00:00Z"}, {"has_complete_files", false}}});
                    } else if (path == "/models/pull/hub-job") {
                        QJsonObject status{{"status", pullState}, {"progress", 30}, {"bytes_done", 1e9}, {"bytes_total", 5e9}};
                        if (pullState == "error") {
                            status["error"] = "Your Hugging Face account doesn't have access to this model yet.";
                            status["error_kind"] = "access_required";
                            status["error_url"] = "https://huggingface.co/test/gated";
                        }
                        response = QJsonDocument(status);
                    } else {
                        code = 404;
                        response = QJsonDocument(QJsonObject{});
                    }
                    send(socket, response.toJson(QJsonDocument::Compact), code);
                });
            }
        });
    }

    static void send(QTcpSocket *socket, const QByteArray &body, int code = 200) {
        socket->write("HTTP/1.1 " + QByteArray::number(code) + " Fixture\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        socket->disconnectFromHost();
    }
};
}

int runModelHubChecks(const QString &directory) {
    int failures = 0;
    auto check = [&failures](bool value, const QString &message) {
        if (!value) { ++failures; fprintf(stderr, "[modelhub] FAIL: %s\n", qUtf8Printable(message)); }
    };
    HubFixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost)) { check(false, "fixture listens on loopback"); return failures; }
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    ModelHubPanel hub;
    hub.resize(1180, 850);
    hub.setBackendClient(&client);
    hub.show();
    auto *filter = hub.findChild<QPushButton *>("hubFilters");
    auto rows = [&hub] {
        int count = 0;
        for (auto *frame : hub.findChildren<QWidget *>("hubModelRow")) if (!frame->isHidden()) ++count;
        return count;
    };
    const auto rowFor = [&hub](const QString &repo) -> QWidget * {
        for (auto *frame : hub.findChildren<QWidget *>("hubModelRow"))
            if (!frame->isHidden() && frame->property("repo").toString() == repo) return frame;
        return nullptr;
    };
    const auto rowTexts = [&](const QString &repo) {
        QStringList texts;
        if (auto *row = rowFor(repo)) for (auto *label : row->findChildren<QLabel *>()) texts << label->text();
        return texts;
    };
    check(waitFor([&] { return rows() == 3; }), "Hub loads models from the backend");
    {
        // Toolbar (Task 5.2): Models | Datasets, live search without a Search button, sort, Filters with a count.
        auto *kind = hub.findChild<QWidget *>("hubKind");
        QStringList kinds;
        if (kind) for (auto *button : kind->findChildren<QPushButton *>()) kinds << button->text();
        check(kinds == QStringList{"Models", "Datasets"}, "Discover's toolbar switches between Models and Datasets: " + kinds.join(", "));
        bool searchButton = false;
        for (auto *button : hub.findChildren<QPushButton *>()) searchButton |= button->isVisibleTo(&hub) && button->text() == "Search";
        check(!searchButton && hub.findChild<QLineEdit *>("hubSearch") && hub.findChild<QComboBox *>("hubSort") && filter,
              "Discover has a search field, a sort and Filters, and no Search button");
        auto *search = hub.findChild<QLineEdit *>("hubSearch");
        const int before = fixture.targets.filter("/models/discover").size();
        if (search) { search->setText("qw"); search->setText("qwen"); }
        pump(120);
        const int early = fixture.targets.filter("/models/discover").size();
        check(waitFor([&] { return fixture.targets.filter("/models/discover").size() == before + 1; }) && early == before,
              QString("search runs once, shortly after typing stops (%1 before, %2 at 120 ms, %3 after): ").arg(before).arg(early)
                  .arg(fixture.targets.filter("/models/discover").size()) + fixture.targets.filter("/models/discover").join(" | "));
        check(fixture.targets.filter("/models/discover").last().contains("q=qwen"), "the search asks the Hub for what was typed");
        if (search) search->clear();
        waitFor([&] { return fixture.targets.filter("/models/discover").size() == before + 2; });
        waitFor([&] { return rows() == 3; });
        check(!hub.findChild<QComboBox *>("hubPublisherFilter") && !hub.findChild<QWidget *>("hubFiltersPanel") &&
              !hub.findChild<QPushButton *>("hubFiltersToggle"), "the old filter column is gone");
    }
    {
        // A row carries what the card used to: params, context, format, downloads, likes, fit, In library.
        const auto texts = rowTexts("test/model-0");
        check(texts.contains("7B") && texts.contains("32K") && texts.contains("GGUF") && texts.contains("100") && texts.contains("10")
              && texts.contains("In library") && texts.join(" ").contains("test · Text generation · apache-2.0"),
              "a row shows params, context, format, downloads, likes, In library and publisher · task · license: " + texts.join(" | "));
        check(!rowTexts("test/model-1").contains("In library"), "a model that is not downloaded has no In library tag");
        {   // Updated: how long ago the repository last changed, as the Hub reports it.
            QStringList updated;
            for (const auto &repo : {"test/model-0", "test/model-1"})
                if (auto *row = rowFor(repo)) for (auto *value : row->findChildren<QLabel *>("hubRowValue")) if (value->property("column") == "updated") updated << value->text() + "|" + value->toolTip();
            check(updated.size() == 2 && updated[0].startsWith("2w ago|") && updated[0].size() > 8 && updated[1].startsWith("3mo ago|"),
                  "rows show how long ago the model was updated, the date in the tooltip: " + updated.join(", "));
        }
        {   // A name that fits still names its publisher in the tooltip, after any resize.
            // Rows can be rebuilt while the window resizes (a late reply), so find the label afterwards.
            hub.resize(1100, 850);
            pump(80);
            QLabel *shortName = nullptr;
            if (auto *row = rowFor("test/model-1")) shortName = row->findChild<QLabel *>("hubModelName");
            check(shortName && shortName->text() == "model-1" && shortName->toolTip() == "test/model-1",
                  "a short row name keeps the repository id in its tooltip: " + (shortName ? shortName->text() + " / " + shortName->toolTip() : QString("no label")));
            hub.resize(1180, 850);
            pump(80);
        }
        hub.resize(900, 850);   // Review Focus 3: a long id at a common width
        pump(120);
        QLabel *longName = nullptr;
        if (auto *row = rowFor(fixture.thirdRepo)) longName = row->findChild<QLabel *>("hubModelName");
        check(longName && longName->text().endsWith(QChar(0x2026)) && longName->toolTip().contains(fixture.thirdRepo.section('/', 1)),
              "a long repo id elides in its row and keeps the whole name in the tooltip");
        for (int width : {900, 1010}) {
            // D7: the elided name ends well clear of Params (a gutter), not right against it.
            hub.resize(width, 850);
            pump(120);
            QWidget *row = rowFor(fixture.thirdRepo);
            QLabel *name = row ? row->findChild<QLabel *>("hubModelName") : nullptr;
            QLabel *params = nullptr;
            for (auto *value : row ? row->findChildren<QLabel *>("hubRowValue") : QList<QLabel *>{})
                if (!params || value->x() < params->x()) params = value;
            const int textEnd = name ? name->mapTo(row, QPoint(name->contentsRect().left() + name->fontMetrics().horizontalAdvance(name->text()), 0)).x() : 0;
            const int gap = params ? params->x() - textEnd : -1;
            check(name && params && name->text().endsWith(QChar(0x2026)) && gap >= 16,
                  QString("at %1px a long Discover name elides and stops %2px before Params (needs 16)").arg(width).arg(gap));
        }
        hub.resize(1180, 850);
        pump(120);
    }
    {
        // Filters open a dialog; its button counts what it would show; the badge counts what is set.
        auto *badge = hub.findChild<QLabel *>("hubFiltersBadge");
        check(filter && filter->text() == "Filters" && badge && badge->isHidden(), "Filters shows no count while nothing is set");
        QString showText;
        bool dialogSeen = false;
        QTimer::singleShot(80, &hub, [&] {
            auto *dialog = qobject_cast<HubFilterDialog *>(QApplication::activeModalWidget());
            dialogSeen = dialog && dialog->objectName() == "hubFilterDialog";
            if (!dialog) return;
            QStringList groups;
            for (auto *title : dialog->findChildren<QLabel *>("hubFilterGroup")) groups << title->text();
            check(groups == QStringList{"Task", "Format", "Size", "License"}, "the filter dialog groups Task, Format, Size and License: " + groups.join(", "));
            check(dialog->findChild<ToggleSwitch *>("hubFilterFits") != nullptr, "the filter dialog offers Only models that fit this computer");
            {
                const QString chrome = DialogChrome::problem(dialog, dialog->findChild<QLabel *>("hubDialogTitle"), dialog->findChild<QPushButton *>("hubFilterShow"));
                check(chrome.isEmpty(), "Filter models has a small title and dividers under the header and above the footer: " + chrome);
            }
            {   // E8 (F2–F4): outlined chips, the selected one in an accent outline with no fill; the fit card; the footer.
                const QImage image = dialog->grab().toImage(); const qreal dpr = image.devicePixelRatio();
                const auto closeTo = [](const QColor &a, const QColor &b, int tol) { return qAbs(a.red() - b.red()) < tol && qAbs(a.green() - b.green()) < tol && qAbs(a.blue() - b.blue()) < tol; };
                const auto pixel = [&](QWidget *w, QPoint at) { const QPoint p = w->mapTo(dialog, at); return image.pixelColor(int(p.x() * dpr), int(p.y() * dpr)); };
                QPushButton *on = nullptr, *off = nullptr;
                for (auto *chip : dialog->findChildren<QPushButton *>("hubFilterChip")) { if (chip->isChecked()) on = chip; else if (!off) off = chip; }
                const QColor page = on ? pixel(on->parentWidget(), QPoint(1, 1)) : QColor();
                const bool offBorder = off && closeTo(pixel(off, QPoint(off->width() / 2, 0)), QColor(Theme::controlBorder()), 30);
                const bool onBorder = on && closeTo(pixel(on, QPoint(on->width() / 2, 0)), QColor(Theme::accentLabel()), 30);
                const bool onFlat = on && closeTo(pixel(on, QPoint(4, on->height() / 2)), page, 6);
                check(offBorder && onBorder && onFlat, "chips have a 1px outline; the selected one an accent outline and text with no fill (F2)");
                auto *card = dialog->findChild<QFrame *>("hubFilterFitCard");
                auto *fits = dialog->findChild<ToggleSwitch *>("hubFilterFits");
                auto *device = dialog->findChild<QPushButton *>("hubFilterDevice");
                check(card && fits && device && fits->parentWidget() == card && fits->geometry().right() >= card->width() - 20 &&
                      device->geometry().left() < card->width() / 2 && device->text().contains("Test GPU"),
                      "Only models that fit is a bordered card, the hardware under its label and the switch at the right (F3)");
                auto *reset = dialog->findChild<QPushButton *>("hubFilterReset");
                auto *cancel = dialog->findChild<QPushButton *>("hubFilterCancel");
                auto *showButton = dialog->findChild<QPushButton *>("hubFilterShow");
                check(reset && cancel && showButton && reset->property("outlined").toBool() && cancel->property("outlined").toBool() &&
                      showButton->property("primary").toBool() && reset->x() < cancel->x() && cancel->x() < showButton->x(),
                      "the footer has Reset (outlined) on the left, Cancel (outlined) and the orange Show on the right (F4)");
                check(showButton && closeTo(pixel(showButton, QPoint(6, showButton->height() / 2)), QColor(Theme::accentPrimary()), 8),
                      "Show uses the same orange as every primary button, not the lighter hover orange (F4): " +
                      (showButton ? pixel(showButton, QPoint(6, showButton->height() / 2)).name() : QString()));
                QStringList tasks;
                for (auto *chip : dialog->findChildren<QPushButton *>("hubFilterChip")) if (chip->property("filterGroup") == "Task") tasks << chip->text();
                check(tasks.contains("Text to image") && !tasks.contains("Code"),
                      "Task keeps Text to image: the Hub has no code task to filter on (F5): " + tasks.join(", "));
            }
            for (auto *chip : dialog->findChildren<QPushButton *>("hubFilterChip")) if (chip->text() == "Safetensors") chip->click();
            auto *show = dialog->findChild<QPushButton *>("hubFilterShow");
            showText = show ? show->text() : QString();
            if (show) show->click();
        });
        if (filter) filter->click();
        pump(120);
        check(dialogSeen, "Filters opens the filter dialog");
        check(showText == "Show 0 models", "the dialog's button counts the models its choices keep: " + showText);
        check(rows() == 0 && badge && !badge->isHidden() && badge->text() == "1", "the Filters badge counts the active filters");
        QTimer::singleShot(80, &hub, [&] {
            auto *dialog = QApplication::activeModalWidget();
            if (!dialog) return;
            if (auto *reset = dialog->findChild<QPushButton *>("hubFilterReset")) reset->click();
            if (auto *show = dialog->findChild<QPushButton *>("hubFilterShow")) show->click();
        });
        if (filter) filter->click();
        pump(120);
        check(rows() == 3 && badge && badge->isHidden(), "Reset in the dialog brings every model back");
    }
    {
        // Text-fit guard: the discovery page at every interface size, wide and small window.
        QSettings guardSettings;
        const QVariant storedSize = guardSettings.value("appearance/interfaceSize");
        const QSize before = hub.size();
        for (int size : {1, 0, 2})
            for (int width : {1180, 800}) {
                guardSettings.setValue("appearance/interfaceSize", size);
                Theme::applyPreferences();
                hub.resize(width, 850);
                pump(150);
                const auto found = TextFit::clippedText(&hub);
                const QByteArray message = TextFit::describe(TextFit::sizeName(size), QString("model hub, %1px wide").arg(width), found).toUtf8();
                check(found.isEmpty(), message.constData());
            }
        if (storedSize.isValid()) guardSettings.setValue("appearance/interfaceSize", storedSize);
        else guardSettings.remove("appearance/interfaceSize");
        Theme::applyPreferences();
        hub.resize(before);
        pump(120);
    }
    {   // Each row's values sit under their column heads.
        QStringList heads;
        int misaligned = 0;
        auto *header = hub.findChild<QWidget *>("hubListHeader");
        QWidget *row = rowFor("test/model-0");
        QList<QLabel *> headLabels, values;
        if (header) for (auto *head : header->findChildren<QLabel *>("hubColumnHead")) { headLabels << head; heads << head->accessibleName(); }
        if (row) for (auto *value : row->findChildren<QLabel *>()) if (value->objectName() == "hubRowValue" || value->property("hubFit").toBool()) values << value;
        std::sort(headLabels.begin(), headLabels.end(), [](QWidget *a, QWidget *b) { return a->x() < b->x(); });
        std::sort(values.begin(), values.end(), [&hub](QWidget *a, QWidget *b) { return a->mapTo(&hub, QPoint()).x() < b->mapTo(&hub, QPoint()).x(); });
        QStringList offsets;
        for (int i = 1; i < headLabels.size() && i - 1 < values.size(); ++i) {
            // On this PC is right-aligned (D5): its badge's right edge meets its heading's right edge.
            const bool right = i == headLabels.size() - 1;
            const int offset = right ? headLabels[i]->mapTo(&hub, QPoint(headLabels[i]->width(), 0)).x() - values[i - 1]->mapTo(&hub, QPoint(values[i - 1]->width(), 0)).x()
                                     : headLabels[i]->mapTo(&hub, QPoint()).x() - values[i - 1]->mapTo(&hub, QPoint()).x();
            misaligned += qAbs(offset) > 1;
            offsets << QString::number(offset);
        }
        heads << QString("values %1, offsets %2").arg(values.size()).arg(offsets.join(" "));
        check(heads.mid(0, 8) == QStringList{"Model", "Params", "Context", "Format", "Downloads", "Likes", "Updated", "On this PC"} && values.size() == 7 && misaligned == 0,
              qUtf8Printable("row values line up under Model, Params, Context, Format, Downloads, Likes, Updated, On this PC: " + heads.join(", ")));
    }
    {   // E6, E7 (D1–D9): divider lines, a bordered Models | Datasets group, the toolbar's words, the summary line, the rows.
        const auto bottomOf = [&hub](QWidget *w) { return w ? w->mapTo(&hub, QPoint(0, w->height())).y() : -99; };
        const auto lineAt = [&hub](int y, int minWidth) {
            for (auto *line : hub.findChildren<QFrame *>("hairline"))
                if (line->isVisibleTo(&hub) && line->width() >= minWidth && qAbs(line->mapTo(&hub, QPoint()).y() - y) <= 1) return true;
            return false;
        };
        auto *toolbar = hub.findChild<QWidget *>("hubToolbar");
        auto *header = hub.findChild<QWidget *>("hubListHeader");
        check(lineAt(bottomOf(toolbar), hub.width() - 1) && lineAt(bottomOf(header), hub.width() - 30),
              "full-width divider lines run under the toolbar and under the column heads (D1)");
        bool divided = true; int rows = 0;
        for (auto *row : hub.findChildren<QFrame *>("hubModelRow")) if (row->isVisibleTo(&hub)) { ++rows; divided &= row->property("rowDivider").toBool(); }
        check(rows > 0 && divided, "every Discover row has a divider under it (D1)");
        auto *kind = hub.findChild<QWidget *>("hubKind");
        bool bordered = false;
        if (kind) {
            const QImage image = hub.grab().toImage(); const qreal dpr = image.devicePixelRatio();
            // The 1px top edge at any scale: one of the first device rows is the border colour.
            const QPoint at = kind->mapTo(&hub, QPoint(kind->width() / 2, 0));
            const QColor want(Theme::controlBorder());
            for (int dy = 0; dy < qMax(2, int(2 * dpr)); ++dy) {
                const QColor edge = image.pixelColor(int(at.x() * dpr), int(at.y() * dpr) + dy);
                bordered |= qAbs(edge.red() - want.red()) < 30 && qAbs(edge.green() - want.green()) < 30 && qAbs(edge.blue() - want.blue()) < 30;
            }
        }
        auto *search = hub.findChild<QLineEdit *>("hubSearch");
        auto *filters = hub.findChild<QPushButton *>("hubFilters");
        check(bordered, "Models | Datasets sits in a bordered group (D2)");
        check(search && search->placeholderText() == "Search Hugging Face models: qwen, llama, coder…" && hub.findChild<QComboBox *>("hubSort") &&
              filters && filters->property("themeIcon").toString() == "list-filter",
              "the toolbar has the Hugging Face search, the sort and Filters with a filter icon (D2)");
        auto *count = hub.findChild<QLabel *>("hubActiveFilters");
        QLabel *total = nullptr;
        for (auto *label : hub.findChildren<QLabel *>()) if (label->accessibleName() == "Result count") total = label;
        auto *strip = hub.findChild<QWidget *>("hubDeviceStrip");
        check(count && total && strip && !strip->isVisibleTo(&hub) &&
              total->mapTo(&hub, QPoint(total->width(), 0)).x() >= hub.width() - 40 && count->mapTo(&hub, QPoint()).x() <= 40,
              "the summary line holds the active filters on the left and the count on the right, with no hardware strip (D3): " + (total ? total->text() : QString()));
        QWidget *libraryRow = rowFor("test/model-0");
        auto *name = libraryRow ? libraryRow->findChild<QLabel *>("hubModelName") : nullptr;
        auto *local = libraryRow ? libraryRow->findChild<QLabel *>("hubLocalPill") : nullptr;
        check(name && local && local->isVisibleTo(&hub) && local->mapTo(libraryRow, QPoint()).x() - name->mapTo(libraryRow, QPoint(name->width(), 0)).x() <= 12,
              "In library sits right after the model's name (D6)");
        QLabel *fit = nullptr;
        if (libraryRow) for (auto *label : libraryRow->findChildren<QLabel *>()) if (label->property("hubFit").toBool()) fit = label;
        check(fit && fit->objectName() == "statusBadge" && fit->text() == "Fits" && fit->property("tone").toString() == "ok" &&
              fit->parentWidget() && fit->geometry().right() >= fit->parentWidget()->width() - 2,
              "On this PC is an outlined badge at the right of its column: Fits green (D5)");
        check(HubUi::countLabel(3400) == "3.4k" && HubUi::countLabel(980000) == "980k" && HubUi::countLabel(2100000) == "2.1M" && HubUi::countLabel(870) == "870",
              "counts read 3.4k, 980k, 2.1M and 870 (D8)");
        auto *discovery = hub.findChild<QWidget *>("hubListHeader") ? hub.findChild<QWidget *>("hubListHeader")->parentWidget() : nullptr;
        check(discovery && discovery->layout() && discovery->layout()->contentsMargins().bottom() >= 12,
              "the list keeps room under its last row (D9)");
    }
    auto capture = [&hub, &directory](const QString &name) {
        if (directory.isEmpty()) return;
        pump(100);
        QDir().mkpath(directory);
        hub.grab().save(QDir(directory).filePath(name + (Theme::isDark() ? "-dark" : "-light") + ".png"));
    };
    capture("modelhub-discover");
    check(hub.findChildren<QCheckBox *>("hubCardCompare").isEmpty() && hub.findChildren<QPushButton *>("hubCardCompare").isEmpty(),
          "rows have no Compare button; Compare lives on the model's page (D4)");
    // Compare from a model's page: open it, press Compare, come back to the list.
    const auto compareFromPage = [&hub](const QString &repo) {
        hub.revealRepositoryFrom(repo, QString());
        // Let the page finish loading (its replies would otherwise land on a later page of the same model).
        waitFor([&] { auto *download = hub.findChild<QPushButton *>("hubDownloadModel"); return download && download->isEnabled() && hub.findChild<QPushButton *>("hubDetailCompare"); });
        waitFor([&] { auto *note = hub.findChild<QLabel *>("hubSimilarNote"); return note && !note->text().contains("Finding"); });
        pump(300);
        if (auto *compare = hub.findChild<QPushButton *>("hubDetailCompare")) compare->click();
        pump(40);
        if (auto *back = hub.findChild<QPushButton *>("hubBack")) back->click();
        pump(120);
    };
    for (auto *tag : hub.findChildren<QLabel *>("hubLocalPill")) {
        if (tag->isVisibleTo(&hub)) check(!tag->wordWrap() && tag->height() < 28 && tag->text() == tag->toolTip(), "In library stays compact and readable on one line");
    }
    QTimer::singleShot(80, &hub, [&] {
        auto *dialog = QApplication::activeModalWidget();
        if (!dialog) return;
        if (!directory.isEmpty()) dialog->grab().save(QDir(directory).filePath(QString("modelhub-filters-") + (Theme::isDark() ? "dark" : "light") + ".png"));
        check(TextFit::clippedText(dialog).isEmpty(), "the filter dialog shows every chip whole");
        dialog->close();
    });
    if (filter) filter->click();
    pump(120);
    check(hub.findChild<QProgressBar *>("hubDeviceUsage")->value() > 0, "device summary includes measured memory usage");
    QTimer::singleShot(80, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        check(dialog && dialog->objectName() == "hubDeviceDialog", "device details opens a native utility window");
        if (!dialog) return;
        bool closeText = false;
        for (auto *button : dialog->findChildren<QPushButton *>()) closeText = closeText || button->text() == "Close";
        check(!closeText && dialog->findChild<QPushButton *>("hubRefreshDevice"),
              "device details closes from its heading × only; Refresh readings stays");
        const auto popup = dialog->grab().toImage();
        check(popup.pixelColor(0, 0).alpha() == 0 && popup.pixelColor(popup.width()/2, popup.height()/2).alpha() > 0, "popup has transparent rounded corners and an opaque body");
        auto *refresh = dialog->findChild<QPushButton *>("hubRefreshDevice");
        check(waitFor([&] { return refresh->isEnabled(); }), "device readings finish refreshing");
        if (!directory.isEmpty()) dialog->grab().save(QDir(directory).filePath(QString("modelhub-device-") + (Theme::isDark() ? "dark" : "light") + ".png"));
        if (auto *scroll = dialog->findChild<QScrollArea *>()) {
            // Sized to its rows: every row shows without scrolling, and no empty band sits above the buttons.
            // On a screen too short for every row (the offscreen screen at 2x is 400 px) it stops at the
            // room it has and scrolls; that is the only case a scrollbar is allowed.
            const int spare = scroll->viewport()->height() - scroll->widget()->sizeHint().height();
            const int room = std::min(hub.window()->height(), dialog->screen()->availableGeometry().height()) - 60;
            const bool fits = scroll->verticalScrollBar()->maximum() == 0 && spare <= 8;
            const bool capped = spare < 0 && dialog->height() >= room - 2;
            check(fits || capped, QString("device details fits its rows without a gap, or fills the room it has and scrolls (spare %1, height %2 of %3)")
                                      .arg(spare).arg(dialog->height()).arg(room).toUtf8().constData());
        }
        fixture.telemetryStatus = 503;
        refresh->click();
        check(waitFor([&] { return refresh->isEnabled(); }), "failed device refresh allows retry");
        check(hub.findChild<QProgressBar *>("hubDeviceUsage")->isHidden(), "unavailable measurements do not display a stale device meter");
        fixture.telemetryStatus = 200;
        refresh->click();
        check(waitFor([&] { return refresh->isEnabled() && !hub.findChild<QProgressBar *>("hubDeviceUsage")->isHidden(); }), "device meter recovers after retry");
        dialog->reject();
    });
    hub.findChild<QPushButton *>("hubDeviceDetails")->click();
    compareFromPage("test/model-0");
    compareFromPage(fixture.thirdRepo);
    check(hub.findChild<QPushButton *>("hubCompareModels")->isEnabled(), "two selected cards enable comparison");
    capture("modelhub-selected");
    QTimer::singleShot(80, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        check(dialog && dialog->objectName() == "hubCompareDialog", "comparison opens its themed native window");
        if (!dialog) return;
        const auto popup = dialog->grab().toImage();
        check(popup.pixelColor(0, 0).alpha() == 0 && popup.pixelColor(popup.width()/2, popup.height()/2).alpha() > 0, "popup has transparent rounded corners and an opaque body");
        auto *scroll = dialog->findChild<QScrollArea *>("hubComparisonScroll");
        check(scroll && scroll->horizontalScrollBar()->maximum() == 0, "comparison columns fit the dialog width");
        check(dialog->findChildren<QPushButton *>("hubComparisonModelName").size() == 2, "comparison has clickable model headers");
        {   // The header row is as tall as its contents, and its divider starts where the table rows start.
            const auto heads = dialog->findChildren<QFrame *>("hubComparisonHeader");
            const auto cells = dialog->findChildren<QFrame *>("hubComparisonCell");
            bool compact = !heads.isEmpty() && !cells.isEmpty();
            int left = INT_MAX;
            int needed = 0;
            for (auto *head : heads) {
                needed = qMax(needed, head->hasHeightForWidth() ? head->heightForWidth(head->width()) : head->sizeHint().height());
                left = qMin(left, head->mapTo(dialog, QPoint()).x());
            }
            for (auto *head : heads) compact &= head->height() <= needed + 4;
            check(compact && !cells.isEmpty() && left == cells.first()->mapTo(dialog, QPoint()).x(), "comparison header row is compact and its divider spans the table");
        }
        if (!directory.isEmpty()) dialog->grab().save(QDir(directory).filePath(QString("modelhub-compare-") + (Theme::isDark() ? "dark" : "light") + ".png"));
        dialog->reject();
    });
    hub.findChild<QPushButton *>("hubCompareModels")->click();
    compareFromPage("test/model-1");
    QTimer::singleShot(80, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) { check(false, "three-model comparison opens"); return; }
        const auto headers = dialog->findChildren<QPushButton *>("hubComparisonModelName");
        auto *scroll = dialog->findChild<QScrollArea *>("hubComparisonScroll");
        check(headers.size() == 3 && scroll && scroll->horizontalScrollBar()->maximum() == 0, "three comparison columns fit without horizontal scrolling");
        if (!directory.isEmpty()) dialog->grab().save(QDir(directory).filePath(QString("modelhub-compare-three-") + (Theme::isDark() ? "dark" : "light") + ".png"));
        for (auto *header : headers) {
            if (header->property("hubRepo").toString() == "test/model-1") { header->click(); return; }
        }
        check(false, "comparison exposes the selected model link");
        dialog->reject();
    });
    hub.findChild<QPushButton *>("hubCompareModels")->click();
    check(waitFor([&] { return hub.findChild<QPushButton *>("hubBack") != nullptr; }), "comparison model name opens the dedicated page");
    if (auto *back = hub.findChild<QPushButton *>("hubBack")) back->click();
    const auto clickOn = [](QWidget *target, QPoint local = QPoint(-1, -1)) {
        if (local.x() < 0) local = QPoint(target->width() / 2, target->height() / 2);
        const QPoint global = target->mapToGlobal(local);
        QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(target, &press);
        QApplication::sendEvent(target, &release);
    };
    auto details = [&](const QString &repo) {
        if (auto *row = rowFor(repo)) { clickOn(row, QPoint(20, row->height() / 2)); return true; }
        return false;
    };
    check(details("test/model-1"), "clicking a model row opens its dedicated page");
    check(waitFor([&] { auto *button = hub.findChild<QPushButton *>("hubDownloadModel"); return button && button->isEnabled(); }), "metadata enables repository download");
    pump(500);   // the page shows cached metadata first; let the fresh reply land (it rebuilds the page) before holding its tabs
    {   // Similar models is the page's last tab, and never lists the open model.
        auto *tabs = hub.findChild<QTabWidget *>("hubDetailTabs");
        if (tabs) tabs->setCurrentIndex(tabs->count() - 1);
        const auto similarRepos = [&hub] {
            QStringList repos;
            for (auto *card : hub.findChildren<QWidget *>("hubSimilarCard"))
                if (card->isVisibleTo(&hub)) repos << card->property("repo").toString();
            return repos;
        };
        check(tabs && tabs->tabText(tabs->count() - 1) == "Similar models" && waitFor([&] { return !similarRepos().isEmpty(); }),
              "a model page lists similar models in its Similar models tab");
        const auto repos = similarRepos();
        check(!repos.contains("test/model-1") && repos.contains("test/model-0"),
              "similar models leave out the open model: " + repos.join(", "));
        auto *note = hub.findChild<QLabel *>("hubSimilarNote");
        check(note && note->isVisibleTo(&hub) && !note->text().isEmpty() && !note->text().contains("Finding"),
              "the similar list says what it is: " + (note ? note->text() : QString()));
        capture("modelhub-similar");
        if (tabs) tabs->setCurrentIndex(0);
        pump(60);
    }
    {
        // The detail page (Task 5.2): header actions, five tabs, an Overview with variants, uses and facts.
        auto *tabs = hub.findChild<QTabWidget *>("hubDetailTabs");
        QStringList names;
        for (int i = 0; tabs && i < tabs->count(); ++i) names << tabs->tabText(i);
        check(names == QStringList{"Overview", "Files and variants", "Specifications", "Evaluations", "Similar models"},
              "a model page has Overview, Files and variants, Specifications, Evaluations and Similar models: " + names.join(", "));
        auto *openHub = hub.findChild<QPushButton *>("hubOpenHub");
        auto *compareAction = hub.findChild<QPushButton *>("hubDetailCompare");
        // The header's orange action is the chosen file's Download (or the repository's own action).
        QPushButton *download = hub.findChild<QPushButton *>("hubDownloadVariant");
        if (!download || !download->isVisibleTo(&hub)) download = hub.findChild<QPushButton *>("hubDownloadModel");
        auto *variant = hub.findChild<QComboBox *>("hubEstimateWeight");
        const auto top = [&hub](QWidget *w) { return w ? w->mapTo(&hub, QPoint()).y() + w->height() / 2 : -1; };
        check(openHub && openHub->text() == "Hugging Face" && compareAction && compareAction->text() == "Compare" && download &&
              variant && variant->isVisibleTo(&hub) && download->isVisibleTo(&hub) && download->property("primary").toBool() &&
              qAbs(top(openHub) - top(download)) <= 2 && qAbs(top(compareAction) - top(download)) <= 2 && qAbs(top(variant) - top(download)) <= 2 &&
              openHub->property("themeIcon").toString() == "external-link" && download->text().startsWith("Download  "),
              "the page header has Hugging Face, Compare, the variant picker and \"Download  <size>\" in one row (MD2): " + (download ? download->text() : QString()));
        {   // MD1, MD3, MD4, MD7.
            auto *toolbar = hub.findChild<QWidget *>("hubToolbar");
            auto *back = hub.findChild<QPushButton *>("hubBack");
            auto *title = hub.findChild<QLabel *>("hubDetailTitle");
            auto *meta = hub.findChild<QLabel *>("hubDetailMeta");
            check(toolbar && !toolbar->isVisibleTo(&hub) && back && back->text() == "Results" && !back->icon().isNull(),
                  "a model's page hides the Models | Datasets switch and goes back with ‹ Results (MD1)");
            QLabel *fit = nullptr;
            for (auto *badge : hub.findChildren<QLabel *>("statusBadge")) if (badge->isVisibleTo(&hub) && title && badge->parentWidget() == title->parentWidget()) fit = badge;
            check(title && QFontInfo(title->font()).pixelSize() <= 26 && fit && meta && meta->accessibleName().contains("updated 3mo ago"),
                  "the title is page-title size with an outlined fit badge, and the meta line ends with when it was updated (MD3): " +
                  (meta ? meta->accessibleName() : QString()));
            bool setupCard = false;
            for (auto *label : hub.findChildren<QLabel *>()) setupCard |= label->isVisibleTo(&hub) && label->text() == "Your local setup";
            check(!setupCard && tabs && tabs->property("fullRule").toBool(), "no Your local setup card, and the tabs sit on a full-width divider (MD4, MD7)");
            auto *estimate = hub.findChild<QLabel *>("hubMemoryEstimate");
            auto *verdict = hub.findChild<QLabel *>("hubEstimateStatus");
            auto *variantTable = hub.findChild<QTableWidget *>("hubVariantTable");
            const auto below = [&](QWidget *w) { return w && variantTable && w->mapTo(&hub, QPoint()).y() >= variantTable->mapTo(&hub, QPoint(0, variantTable->height())).y(); };
            check(estimate && verdict && estimate->isVisibleTo(&hub) && verdict->isVisibleTo(&hub) && !estimate->text().isEmpty() && !verdict->text().isEmpty() &&
                  below(estimate) && below(verdict) && estimate->width() >= estimate->fontMetrics().horizontalAdvance(estimate->text()) &&
                  verdict->width() >= verdict->fontMetrics().horizontalAdvance(verdict->text()),
                  QString("the variant card says the chosen variant's memory verdict and total under its table (MD7): %1 / %2 at %3,%4 h%5")
                      .arg(verdict ? verdict->text() : QString(), estimate ? estimate->text() : QString())
                      .arg(estimate ? estimate->mapTo(&hub, QPoint()).y() : -1).arg(variantTable ? variantTable->mapTo(&hub, QPoint(0, variantTable->height())).y() : -1)
                      .arg(estimate ? estimate->height() : -1));
        }
        if (tabs) tabs->setCurrentIndex(0);
        pump(60);
        auto *variants = hub.findChild<QTableWidget *>("hubVariantTable");
        QStringList headers;
        for (int i = 0; variants && i < variants->columnCount(); ++i) headers << variants->horizontalHeaderItem(i)->text();
        check(variants && variants->isVisibleTo(&hub) && headers == QStringList{"Variant", "Download", "Memory", "Quality", "Fit"} && variants->rowCount() > 0,
              "Overview lists the weight variants with memory, quality and fit: " + headers.join(", "));
        if (variants && variants->rowCount() > 0) {   // MD5
            auto *name = variants->item(0, 0);
            check(name && QFontInfo(name->font()).family() == QFontInfo(QFont(Theme::monoFont())).family() && variants->item(0, 3)->text() == "Good" &&
                  variants->item(0, 0)->background().color() == QColor(Theme::surfaceFillHover()),
                  "variant names are mono, Quality reads Good for Q4_K_M, and the chosen variant's row is highlighted (MD5)");
        }
        check(ModelFacts::quantQuality("Q4_K_M") == "Good" && ModelFacts::quantQuality("Q5_K_M") == "Better" && ModelFacts::quantQuality("Q8_0") == "Near original" &&
              ModelFacts::quantQuality("F16") == "Original" && ModelFacts::quantQuality("UD-Q4_K_XL") == "Good" && ModelFacts::quantQuality("IQ2_XS") == "Low" &&
              ModelFacts::quantQuality("model.safetensors").isEmpty(), "quality words follow the quant: Q4 Good, Q5 Better, Q8 Near original, F16 Original");
        {   // MD6: flat rows with a divider under each and the value at the right.
            bool flat = true; int count = 0;
            for (auto *row : hub.findChildren<QWidget *>("hubGlanceRow")) {
                if (!row->isVisibleTo(&hub)) continue;
                ++count;
                auto *value = row->findChild<QLabel *>("hubValue");
                flat &= row->property("rowDivider").toBool() && value && (value->alignment() & Qt::AlignRight) && value->geometry().right() >= row->width() - 2;
            }
            check(count >= 8 && flat, QString("At a glance is %1 flat rows, values at the right, divided (MD6)").arg(count));
        }
        QStringList goodFor, glance;
        for (auto *chip : hub.findChildren<QLabel *>("hubGoodFor")) if (chip->isVisibleTo(&hub)) goodFor << chip->text();
        for (auto *label : hub.findChildren<QLabel *>("hubGlanceKey")) if (label->isVisibleTo(&hub)) glance << label->text();
        check(!goodFor.isEmpty(), "Overview says what the model is good for");
        check(glance.contains("Parameters") && glance.contains("Context") && glance.contains("License") && glance.contains("Access"),
              "Overview has an At a glance column: " + glance.join(", "));
    }
    auto *estimate = hub.findChild<QLabel *>("hubMemoryEstimate");
    const auto before = estimate->text();
    hub.findChild<QComboBox *>("hubEstimateContext")->setCurrentIndex(3);
    check(estimate->text() != before, "memory estimate changes with context");
    auto *tabs = hub.findChild<QTabWidget *>("hubDetailTabs");
    capture("modelhub-details");
    auto *action = hub.findChild<QPushButton *>("hubDownloadModel");
    check(action && hub.rect().contains(QRect(action->mapTo(&hub, QPoint()), action->size())), "primary model action is above the fold");
    hub.findChild<QPushButton *>("hubClearComparison")->click();
    pump();
    auto *detailCompare = hub.findChild<QPushButton *>("hubDetailCompare");
    check(detailCompare && !detailCompare->isChecked() && detailCompare->text() == "Compare", "clearing comparison synchronizes the model page");
    check(hub.findChild<QComboBox *>("hubEstimateContext")->currentData().toInt() == 16384, "clearing comparison preserves estimate choices");
    tabs = hub.findChild<QTabWidget *>("hubDetailTabs");
    for (int index = 1; index < tabs->count() - 1; ++index) {
        tabs = hub.findChild<QTabWidget *>("hubDetailTabs");
        tabs->setCurrentIndex(index);
        capture(index == 1 ? "modelhub-files" : index == 2 ? "modelhub-specifications" : "modelhub-evaluations");
    }
    tabs->setCurrentIndex(0);
    QTimer::singleShot(80, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        check(dialog && dialog->objectName() == "appMessageDialog", "download confirmation uses the rounded Hub dialog");
        if (!dialog) return;
        if (!directory.isEmpty()) dialog->grab().save(QDir(directory).filePath(QString("modelhub-download-") + (Theme::isDark() ? "dark" : "light") + ".png"));
        for (auto *button : dialog->findChildren<QPushButton *>())
            if (button->text() == "Download repository") button->click();
    });
    hub.findChild<QPushButton *>("hubDownloadModel")->click();
    auto *cancel = hub.findChild<QPushButton *>("hubCancelDownload");
    {   // The model's own page shows its download once: one progress display, one cancel action.
        auto *progress = hub.findChild<QWidget *>("hubDetailDownload");
        check(waitFor([&] { return progress && progress->isVisibleTo(&hub); }), "the downloading model's page shows its progress");
        check(waitFor([&] {
                  if (progress) for (auto *text : progress->findChildren<QLabel *>()) if (text->text().contains("30%")) return true;
                  return false; }), "the model page reports the download percentage");
        check(!hub.findChild<QPushButton *>("hubDownloadModel")->isVisibleTo(&hub), "a downloading model cannot be downloaded twice");
        check(!hub.findChild<QWidget *>("hubDownloadStrip")->isVisibleTo(&hub), "the page does not repeat its progress in the bottom strip");
        QStringList percents, cancels;
        for (auto *text : hub.findChildren<QLabel *>()) if (text->isVisibleTo(&hub) && text->text().contains("30%")) percents << text->text();
        for (auto *button : hub.findChildren<QPushButton *>())
            if (button->isVisibleTo(&hub) && (button->text().startsWith("Cancel") || button->text().startsWith("Downloading"))) cancels << button->text();
        check(percents.size() == 1, qPrintable("the percentage appears once: " + percents.join(" | ")));
        check(cancels == QStringList{"Cancel download"}, qPrintable("one cancel action, named the same everywhere: " + cancels.join(" | ")));
        capture("modelhub-downloading");
    }
    DownloadsPanel downloads(hub.downloads());
    downloads.resize(1000, 760);
    downloads.show();
    pump(150);
    {
        bool listed = false;
        for (auto *row : downloads.findChildren<QFrame *>("downloadRow")) listed = listed || (row->isVisibleTo(&downloads) && row->property("repo").toString() == "test/model-1");
        check(listed, "Downloads lists the active download");
        check(waitFor([&] { for (auto *row : downloads.findChildren<QFrame *>("downloadRow")) if (row->isVisibleTo(&downloads) && row->property("repo").toString() == "test/interrupted") return true; return false; }),
              "Downloads lists unfinished downloads from the model cache");
        if (!directory.isEmpty()) downloads.grab().save(QDir(directory).filePath(QString("downloads-active-") + (Theme::isDark() ? "dark" : "light") + ".png"));
    }
    hub.findChild<QPushButton *>("hubBack")->click();
    check(waitFor([&] { return cancel->isVisibleTo(&hub); }), "elsewhere in the hub the strip keeps cancel reachable");
    cancel->click();
    check(waitFor([&] { return !cancel->isVisibleTo(&hub); }), "cancel completes through backend polling");
    check(fixture.requests.contains("/models/pull/hub-job/cancel"), "native cancel reaches backend");
    {
        bool redNotice = false;
        for (auto *message : hub.findChildren<QLabel *>("statusLabel"))
            redNotice = redNotice || (message->text().contains("cancelled") && message->property("state").toString() == "error");
        check(redNotice, "a cancelled download is reported in the error tone");
        pump(150);
        bool errorPill = false;
        for (auto *pill : downloads.findChildren<QLabel *>("downloadErrorPill")) errorPill = errorPill || (pill->isVisibleTo(&downloads) && pill->text() == "Cancelled");
        check(errorPill, "Downloads history marks the cancelled download in the error tone");
        if (!directory.isEmpty()) downloads.grab().save(QDir(directory).filePath(QString("downloads-history-") + (Theme::isDark() ? "dark" : "light") + ".png"));
        hub.downloads()->clearHistory();
    }
    {
        // A failure the backend explains comes with the action that fixes it, and Retry
        // asks for the same GGUF variant again rather than the whole repository.
        auto *manager = hub.downloads();
        fixture.pullState = "error";
        manager->enqueue("test/gated", "model.Q4_K_M.gguf");
        check(waitFor([&] { const auto *i = manager->find("test/gated"); return i && i->state == DownloadManager::State::Failed; }),
              "a download the account cannot access fails");
        const auto *item = manager->find("test/gated");
        const auto fix = item ? DownloadManager::failureAction(*item) : DownloadManager::FailureAction{};
        check(item && item->error.startsWith("Your Hugging Face account") && fix.label == "Request access" &&
                  fix.url == "https://huggingface.co/test/gated" && !fix.signIn,
              "the failure keeps the backend's message and offers Request access with the model page");
        pump(150);
        bool offered = false;
        for (auto *button : downloads.findChildren<QPushButton *>())
            offered = offered || (button->property("failureAction").toBool() && button->isVisibleTo(&downloads) &&
                                  button->text() == "Request access" && button->property("outlined").toBool());
        check(offered, "Downloads offers Request access on the failed row, outlined like every row action (DL3)");
        if (item) {
            DownloadManager::Item forged = *item;
            forged.errorUrl = "https://example.com/huggingface.co/";
            check(DownloadManager::failureAction(forged).label.isEmpty(), "only Hugging Face pages are opened from a failure");
            forged.errorKind = "token_rejected";
            check(DownloadManager::failureAction(forged).signIn, "a rejected token offers Sign in");
        }
        fixture.pullState = "running";
        manager->retry("test/gated");
        const auto *again = manager->find("test/gated");
        check(again && again->pending() && again->file == "model.Q4_K_M.gguf", "Retry downloads the same GGUF variant again");
        manager->cancel("test/gated");
        check(waitFor([&] { return !manager->isPending("test/gated"); }), "the retried download can be cancelled");
        manager->clearHistory();
    }
    fixture.pullState = "running";
    hub.findChild<QPushButton *>("hubBack")->click();
    pump();
    fixture.holdNextDetail = true;
    details("test/model-0");
    check(waitFor([&] { return !fixture.heldDetail.isNull(); }), "metadata reply can remain in flight");
    hub.findChild<QPushButton *>("hubBack")->click();
    pump();
    details(fixture.thirdRepo);
    pump();
    if (fixture.heldDetail) HubFixture::send(fixture.heldDetail, "{\"repo_id\":\"test/model-0\",\"license\":\"STALE REPLY\"}");
    pump();
    bool stale = false;
    for (auto *text : hub.findChildren<QLabel *>()) if (text->isVisibleTo(&hub) && text->text().contains("STALE REPLY")) stale = true;
    check(!stale, "late metadata does not replace a different model");
    hub.resize(850, 680);
    pump();
    check(hub.minimumSizeHint().width() <= 850, "detail layout fits the desktop minimum content width");
    capture("modelhub-details-compact");
    hub.findChild<QPushButton *>("hubBack")->click();
    capture("modelhub-discover-compact");
    check(hub.minimumSizeHint().width() <= 850, "the model list fits the compact desktop width");
    for (auto *scroll : hub.findChildren<QScrollArea *>("cardScroll")) {
        if (scroll->isVisibleTo(&hub)) check(scroll->horizontalScrollBar()->maximum() == 0, "compact discovery never clips controls horizontally");
    }
    pump();
    {   // Back from a model's page returns to the same place in the list.
        hub.resize(850, 300);
        pump(120);
        QScrollArea *list = nullptr;
        for (auto *scroll : hub.findChildren<QScrollArea *>("cardScroll"))
            if (scroll->isVisibleTo(&hub)) list = scroll;
        check(list && list->verticalScrollBar()->maximum() > 0, "short window makes the model list scroll");
        if (list && list->verticalScrollBar()->maximum() > 0) {
            QWidget *target = nullptr;
            for (auto *row : hub.findChildren<QWidget *>("hubModelRow"))
                if (row->isVisibleTo(&hub) && (!target || row->y() > target->y())) target = row;   // the last row
            list->ensureWidgetVisible(target, 0, 0);
            list->verticalScrollBar()->setValue(list->verticalScrollBar()->maximum());   // rows are short enough to all fit; scroll to the end
            pump();
            const int position = list->verticalScrollBar()->value();
            check(position > 0, "list is scrolled down before opening a model");
            clickOn(target, QPoint(20, target->height() / 2));
            check(waitFor([&] { return hub.findChild<QPushButton *>("hubBack") != nullptr; }), "model page opens from a scrolled list");
            pump(150);
            hub.findChild<QPushButton *>("hubBack")->click();
            pump(120);
            check(list->verticalScrollBar()->value() == position,
                  qUtf8Printable(QString("back restores the list position (%1, expected %2)").arg(list->verticalScrollBar()->value()).arg(position)));
            // Reading further down a model's page must not move the list either.
            list->verticalScrollBar()->setValue(0);
            pump();
            details("test/model-0");
            check(waitFor([&] { return hub.findChild<QPushButton *>("hubBack") != nullptr; }), "model page opens from the top of the list");
            pump(150);
            for (auto *scroll : hub.findChildren<QScrollArea *>("cardScroll"))
                if (scroll->isVisibleTo(&hub)) scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
            pump();
            hub.findChild<QPushButton *>("hubBack")->click();
            pump(120);
            check(list->verticalScrollBar()->value() == 0,
                  qUtf8Printable(QString("scrolling a model page leaves the list at the top (%1)").arg(list->verticalScrollBar()->value())));
        }
    }
    {   // The whole row opens the model.
        const auto pageOpen = [&hub] { auto *back = hub.findChild<QPushButton *>("hubBack"); return back && back->isVisible(); };
        QWidget *row = rowFor("test/model-0");
        auto *meta = row ? row->findChild<QLabel *>("hubRowMeta") : nullptr;
        check(row && row->testAttribute(Qt::WA_Hover) && row->cursor().shape() == Qt::PointingHandCursor,
              "a Discover row shows a hover state and a pointing cursor as a whole");
        if (meta) clickOn(meta);
        check(meta && waitFor(pageOpen), "clicking anywhere on a row opens its model page");
        if (auto *back = hub.findChild<QPushButton *>("hubBack")) back->click();
        pump(80);
    }
    {   // Keyboard: Enter on a row opens its page; Back returns with that row selected and focused.
        hub.activateWindow();
        waitFor([&hub] { return hub.isActiveWindow(); });
        QWidget *row = rowFor("test/model-1");
        if (row) row->setFocus(Qt::TabFocusReason);
        pump(40);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        if (row) QApplication::sendEvent(row, &enter);
        const auto pageOpen = [&hub] { auto *back = hub.findChild<QPushButton *>("hubBack"); return back && back->isVisible(); };
        check(row && waitFor(pageOpen), "Enter on a row opens its model page");
        if (auto *back = hub.findChild<QPushButton *>("hubBack")) back->click();
        pump(120);
        row = rowFor("test/model-1");
        check(row && row->property("selected").toBool() && row->hasFocus(),
              QString("Back returns to the list with that row selected and focused (selected %1, focus on %2)")
                  .arg(row && row->property("selected").toBool()).arg(QApplication::focusWidget() ? QApplication::focusWidget()->objectName() : QString("nothing")));
    }
    {   // A similar model's card opens that model's page.
        hub.revealRepository("test/model-1");
        QTabWidget *pageTabs = nullptr;
        waitFor([&] {
            pageTabs = nullptr;
            for (auto *tabs : hub.findChildren<QTabWidget *>("hubDetailTabs")) if (tabs->isVisibleTo(&hub)) pageTabs = tabs;
            if (pageTabs) pageTabs->setCurrentIndex(pageTabs->count() - 1);   // a page rebuilt by its metadata keeps the tab
            for (auto *frame : hub.findChildren<QWidget *>("hubSimilarCard")) if (frame->isVisibleTo(&hub)) return true;
            return false;
        });
        QWidget *card = nullptr;
        check(waitFor([&] {
            for (auto *frame : hub.findChildren<QWidget *>("hubSimilarCard"))
                if (frame->isVisibleTo(&hub) && frame->property("repo").toString() == "test/model-0") card = frame;
            return card != nullptr;
        }), "the similar list is shown again for a reopened page");
        if (card) {
            const QPoint local(card->width() - 6, card->height() - 6), global = card->mapToGlobal(local);
            QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(card, &press);
            QApplication::sendEvent(card, &release);
            QLabel *title = nullptr;
            waitFor([&] {
                title = nullptr;
                for (auto *label : hub.findChildren<QLabel *>("hubDetailTitle")) if (label->isVisible()) title = label;
                return title && title->text() == "model-0";
            });
            check(title && title->text() == "model-0", qUtf8Printable("clicking a similar model opens its page: " + (title ? title->text() : QString())));
        }
        if (auto *back = hub.findChild<QPushButton *>("hubBack")) back->click();
        pump(80);
    }
    {   // A page opened from the Library says so on its Back button and returns there.
        int returned = 0;
        QObject::connect(&hub, &ModelHubPanel::returnRequested, &hub, [&] { ++returned; });
        hub.revealRepositoryFrom("test/model-1", "Library");
        QPushButton *back = nullptr;
        const auto visibleBack = [&] {
            back = nullptr;
            for (auto *button : hub.findChildren<QPushButton *>("hubBack")) if (button->isVisible()) back = button;
            return back;
        };
        waitFor([&] { return visibleBack() && back->text() == "Library"; });
        check(back && back->text() == "Library", "a model page opened from the Library goes back with ‹ Library");
        if (back) back->click();
        pump(80);
        check(returned == 1, "Back to Library asks to return to the Library");
        hub.revealRepository("test/model-1");
        waitFor([&] { return visibleBack() && back->text() == "Results"; });
        check(back && back->text() == "Results", "a page opened in the Hub itself goes back with ‹ Results");
        if (back) back->click();
        pump(80);
        check(returned == 1, "Back to models stays in the Hub");
    }
    client.abortAll();
    pump();
    fprintf(stderr, "[modelhub] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}
