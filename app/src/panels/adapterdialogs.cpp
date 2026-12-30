#include "panels/adapterdialogs.h"

#include "backend_client.h"
#include "panels/hubui.h"
#include "panels/modelcard.h"
#include "widgets/button.h"
#include "widgets/librarydialog.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QPointer>
#include <QUrl>

namespace {

const QString kOriginal = "original";   // instead of a Library id: the model a standard adapter was trained on

QListWidget *choiceList(Ui::LibraryDialog &dialog, const QString &name) {
    auto *list = new QListWidget(&dialog);
    list->setObjectName("choiceList");
    list->setAccessibleName(name);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setTextElideMode(Qt::ElideMiddle);
    list->setMinimumHeight(180);
    QObject::connect(list, &QListWidget::itemActivated, &dialog, &QDialog::accept);
    return list;
}

void addHeading(QListWidget *list, const QString &text) {
    auto *item = new QListWidgetItem(text, list);
    item->setFlags(Qt::NoItemFlags);
}

void addChoice(QListWidget *list, const QString &text, const QString &value) {
    auto *item = new QListWidgetItem(text, list);
    item->setData(Qt::UserRole, value);
    item->setToolTip(text);
}

QString chosen(const QListWidget *list) {
    const auto *item = list->currentItem();
    return item ? item->data(Qt::UserRole).toString() : QString();
}

// The Library id of the chosen model; empty when cancelled.
QString askForModel(QWidget *parent, const QJsonObject &reply) {
    const QString base = reply.value("base").toString();
    Ui::LibraryDialog dialog(parent, "Use this adapter with", "Use adapter");
    dialog.setObjectName("adapterModelDialog");
    auto *list = choiceList(dialog, "Models this adapter can be used with");
    const auto models = reply.value("models").toArray();
    int row = -1;
    bool first = true, last = false;
    if (reply.value("original").toString() == "ready") {   // a standard adapter whose own model can run
        addHeading(list, "Made for " + base.section('/', -1));
        addChoice(list, base.section('/', -1) + "  ·  Original model", kOriginal);
        list->item(list->count() - 1)->setData(Qt::UserRole + 1, true);
        row = list->count() - 1;
        first = false;
        last = true;
    }
    for (const auto &value : models) {
        const auto model = value.toObject();
        const bool same = model.value("same_base").toBool();
        if (first || same != last) addHeading(list, same ? "Made for " + base.section('/', -1) : QString("Same type of model"));
        first = false;
        last = same;
        const QString id = model.value("id").toString();
        const QString size = ModelCard::formatSizeMb(model.value("size_mb").toDouble());
        addChoice(list, model.value("name").toString() + (size == "-" ? QString() : "  ·  " + size), id);
        list->item(list->count() - 1)->setData(Qt::UserRole + 1, same);
        if (row < 0 || id == reply.value("selected").toString()) row = list->count() - 1;
    }
    dialog.form()->addWidget(list);
    auto *note = HubUi::label("It was made for " + base + ", so replies may be poor with this model.", "hubMeta", &dialog);
    note->setObjectName("adapterModelNote");
    auto policy = note->sizePolicy();
    policy.setRetainSizeWhenHidden(true);   // choosing another model must not resize the dialog
    note->setSizePolicy(policy);
    dialog.form()->addWidget(note);
    QObject::connect(list, &QListWidget::currentItemChanged, note, [note](const QListWidgetItem *item) {
        note->setVisible(item && !item->data(Qt::UserRole + 1).toBool());
    });
    list->setCurrentRow(row);
    dialog.addActions();
    list->setFocus();
    return dialog.exec() == QDialog::Accepted ? chosen(list) : QString();
}

bool askToFindModel(QWidget *parent, const QJsonObject &reply) {
    const QString base = reply.value("base").toString();
    Ui::LibraryDialog dialog(parent, "Use this adapter with", base.isEmpty() ? QString("Find a model") : "Find " + base.section('/', -1));
    dialog.setObjectName("adapterModelDialog");
    const bool standard = !reply.value("original").toString().isEmpty();
    QString text = reply.value("reason").toString();
    if (!reply.value("convertible").toBool(true)) {
        if (!base.isEmpty()) text += "\n\nIt needs the original weights of " + base + ", which are not on this computer.";
    } else {
        text = reply.value("others").toInt() > 0 ? "None of your GGUF models fit this adapter. " + text
             : standard ? QString("The model this adapter needs is not on this computer.")
                        : QString("This adapter needs a GGUF model, and you do not have one yet.");
        if (!base.isEmpty()) text += "\n\nIt was made for " + base + (standard ? ". Download that model, or a GGUF version of it, to use the adapter."
                                                                             : ". Download a GGUF version of that model to use it.");
    }
    dialog.form()->addWidget(HubUi::label(text, "hubMeta", &dialog));
    dialog.addActions();
    return dialog.exec() == QDialog::Accepted;
}

}  // namespace

void AdapterDialogs::chooseModel(QWidget *parent, BackendClient *client, const QString &adapterId,
                                 std::function<void(const QString &)> use, std::function<void(const QString &)> find,
                                 const Loaded &loaded) {
    client->get("/adapters/" + QString::fromUtf8(QUrl::toPercentEncoding(adapterId)) + "/models",
                [parent = QPointer<QWidget>(parent), use, find, loaded](int code, const QJsonDocument &document) {
        if (!parent) return;
        if (code != 200) { use({}); return; }   // loading it reports what is wrong
        auto reply = document.object();
        if (!loaded.id.isEmpty()) {
            if (!loaded.gguf && reply.value("original").toString() == "ready" &&
                loaded.repo.compare(reply.value("base").toString(), Qt::CaseInsensitive) == 0) { use(kOriginal); return; }
            for (const auto &value : reply.value("models").toArray()) {
                const auto model = value.toObject();
                if (!loaded.gguf || model.value("id").toString() != loaded.id) continue;
                if (model.value("same_base").toBool()) { use(loaded.id); return; }
                reply["selected"] = loaded.id;   // it fits, but the dialog warns that replies may be poor
            }
        }
        if (reply.value("models").toArray().isEmpty()) {
            const QString original = reply.value("original").toString();
            if (original == "ready" || original == "no_pytorch") { use(kOriginal); return; }   // the service says how to get PyTorch
            if (askToFindModel(parent, reply) && parent) find(reply.value("base").toString());
            return;
        }
        const QString model = askForModel(parent, reply);
        if (parent && !model.isEmpty()) use(model);
    });
}

QString AdapterDialogs::chooseFile(QWidget *parent, const QString &repo, const QJsonArray &files) {
    Ui::LibraryDialog dialog(parent, "Choose an adapter file", "Download");
    dialog.setObjectName("adapterFileDialog");
    dialog.form()->addWidget(HubUi::label("Each file in " + repo + " is an adapter of its own.", "hubMeta", &dialog));
    auto *list = choiceList(dialog, "Adapter files");
    int row = -1;
    for (const auto &value : files) {
        const auto file = value.toObject();
        QStringList parts{file.value("path").toString()};
        if (file.value("size_bytes").toDouble() > 0) parts << ModelCard::formatBytes(qint64(file.value("size_bytes").toDouble()));
        const bool here = file.value("downloaded").toBool();
        if (here) parts << "Downloaded";
        addChoice(list, parts.join("  ·  "), file.value("path").toString());
        list->item(list->count() - 1)->setData(Qt::UserRole + 1, here);
        if (row < 0 && !here) row = list->count() - 1;
    }
    dialog.form()->addWidget(list);
    QObject::connect(list, &QListWidget::currentItemChanged, &dialog, [&dialog](const QListWidgetItem *item) {
        dialog.acceptButton()->setText(item && item->data(Qt::UserRole + 1).toBool() ? "Open in Library" : "Download");
    });
    dialog.addActions();
    list->setCurrentRow(qMax(0, row));
    list->setFocus();
    return dialog.exec() == QDialog::Accepted ? chosen(list) : QString();
}
