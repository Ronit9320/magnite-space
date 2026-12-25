#pragma once

#include "theme.h"
#include "widgets/button.h"
#include "widgets/settingswindow.h"
#include "widgets/uikit.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

namespace Ui {
class LibraryDialog : public SettingsDetailDialog {
public:
    LibraryDialog(QWidget *parent, const QString &title, const QString &action)
        : SettingsDetailDialog(parent), m_bands(UiKit::dialogBands(this)), m_layout(m_bands.body),
          m_accept(new Button(action, this)) {
        // G5: a small title in the header band, the form in the body, the actions in the footer band.
        setWindowTitle(title);
        setMinimumWidth(465);
        m_layout->setSpacing(12);
        auto *label = new QLabel(title, m_bands.headerWidget);
        label->setObjectName("hubDialogTitle");
        m_bands.header->addWidget(label, 1);
        m_bands.header->addWidget(dialogCloseButton(this, m_bands.headerWidget));
        m_accept->setProperty("primary", true);
        m_accept->setAutoDefault(false);
        connect(m_accept, &QPushButton::clicked, this, &QDialog::accept);
    }
    QVBoxLayout *form() const { return m_layout; }
    Button *acceptButton() const { return m_accept; }
    void addActions(bool withCancel = true, bool focusCancel = false) {
        auto *row = m_bands.footer;
        row->addStretch();
        if (withCancel) {
            auto *cancel = new Button(tr("Cancel"), this);
            cancel->setAutoDefault(false);
            connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
            row->addWidget(cancel);
            if (focusCancel) {
                cancel->setDefault(true);
                cancel->setFocus();
            }
        } else {
            m_accept->setDefault(true);
            m_accept->setFocus();
        }
        row->addWidget(m_accept);
    }
    // One more choice, between Cancel and the main action. Call after addActions().
    Button *addChoice(const QString &text) {
        auto *button = new Button(text, this);
        button->setAutoDefault(false);
        m_bands.footer->insertWidget(m_bands.footer->count() - 1, button);
        return button;
    }
private:
    UiKit::DialogBands m_bands;
    QVBoxLayout *m_layout;
    Button *m_accept;
};

inline QString chooseLibraryImport(QWidget *parent, const QString &title,
                                   const QString &description, const QString &filter,
                                   const QString &suffix) {
    LibraryDialog dialog(parent, title, "Import");
    auto *caption = new QLabel(description, &dialog);
    caption->setObjectName("hubBody");
    caption->setWordWrap(true);
    dialog.form()->addWidget(caption);
    auto *row = new QHBoxLayout;
    auto *path = new QLineEdit(&dialog);
    path->setPlaceholderText("Choose a " + suffix + " file");
    path->setAccessibleName("File path");
    row->addWidget(path, 1);
    auto *browse = new Button("Browse…", &dialog);
    browse->setAutoDefault(false);
    row->addWidget(browse);
    dialog.form()->addLayout(row);
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&] {
        const auto selected = QFileDialog::getOpenFileName(&dialog, title, path->text(), filter);
        if (!selected.isEmpty()) path->setText(selected);
    });
    dialog.acceptButton()->setEnabled(false);
    QObject::connect(path, &QLineEdit::textChanged, &dialog, [&](const QString &value) {
        const QFileInfo file(value.trimmed());
        dialog.acceptButton()->setEnabled(file.isFile() && file.suffix().compare(suffix, Qt::CaseInsensitive) == 0);
    });
    dialog.addActions();
    return dialog.exec() == QDialog::Accepted ? QFileInfo(path->text().trimmed()).absoluteFilePath() : QString();
}
}
