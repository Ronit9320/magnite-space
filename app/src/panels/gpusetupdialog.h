#pragma once

#include "widgets/librarydialog.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QSettings>

// Asked once: people who used the app before runtime setup existed never saw that GPU training can be added.
class GpuSetupDialog : public Ui::LibraryDialog {
public:
    // The GPU PyTorch bundle when it can be installed right now, otherwise an empty object.
    static QJsonObject offer(const QJsonObject &report) {
        for (const auto &value : report["bundles"].toArray()) {
            const auto row = value.toObject();
            if (row["id"] == "torch-cuda" && row["state"] == "missing" && row["installable"].toBool()) return row;
        }
        return {};
    }
    // GPU PyTorch could be in use but is not: never installed, or left from before an app update.
    static bool trainingOnProcessor(const QJsonObject &report) {
        for (const auto &value : report["bundles"].toArray()) {
            const auto row = value.toObject();
            if (row["id"] == "torch-cuda" && row["state"] == "outdated" && row["repairable"].toBool()) return true;
        }
        return !offer(report).isEmpty();
    }
    static bool shouldAsk(const QSettings &preferences, const QJsonObject &report) {
        if (preferences.contains("gpu/setupOffered") || preferences.contains("onboarding/completedVersion")) return false;
        for (const auto &value : report["recommendations"].toArray()) {
            const auto choice = value.toObject();
            if (choice["id"] == "torch-cuda" && choice["recommended"].toBool()) return !offer(report).isEmpty();
        }
        return false;
    }

    GpuSetupDialog(QWidget *parent, const QJsonObject &report)
        : LibraryDialog(parent, "Use your NVIDIA card for training?", "Install") {
        setObjectName("gpuSetupDialog");
        const auto row = offer(report);
        const auto size = [&](const char *key) { return QString::number(row[key].toDouble() / 1e9, 'g', 3) + " GB"; };
        const auto card = report["engines"].toObject()["torch"].toObject()["cudaTarget"].toObject()["name"].toString("NVIDIA card");
        // Joined, not .arg() twice: a card name may itself contain "%2".
        auto *body = new QLabel("Magnite Space found your " + card + ". With GPU support installed, training and adapters run on it "
                                "instead of the processor. The download is about " + size("downloadBytes") + " and needs " +
                                size("spaceBytes") + " of free space. You can keep using the app while it downloads.", this);
        body->setObjectName("appMessageBody");
        body->setTextFormat(Qt::PlainText);
        body->setWordWrap(true);
        body->setMaximumWidth(540);
        form()->addWidget(body);
        addActions(false);
        auto *later = addChoice("Not now");   // Enter must not start a download by accident
        connect(later, &QPushButton::clicked, this, &QDialog::reject);
        acceptButton()->setDefault(false);
        later->setDefault(true);
        later->setFocus();
    }
};
