#pragma once

#include "widgets/button.h"

#include <QList>
#include <QPair>
#include <QPointer>
#include <QString>

class QFrame;
class QLineEdit;
class QListWidget;

// The model choice under a composer: a quiet "Qwen3-0.6B ⌄" button whose list opens upward, with a
// filter field, a ✓ on the loaded model and Unload at the bottom. Choosing a row asks to load it
// (chosen); a filter that matches nothing offers to load the typed text as a model ID.
// There is no text field on the button itself, so no cursor is ever left blinking in it.
class ModelPicker : public Button {
    Q_OBJECT
public:
    // Opens under this widget when the picker itself is hidden (the title bar's model chip).
    void setAnchor(QWidget *anchor) { m_anchor = anchor; }
    explicit ModelPicker(QWidget *parent = nullptr);

    // Rows as (readable name, model ID).
    void setModels(const QList<QPair<QString, QString>> &models);
    int count() const { return m_models.size(); }
    QString itemText(int row) const { return row >= 0 && row < m_models.size() ? m_models[row].first : QString(); }
    QString itemId(int row) const { return row >= 0 && row < m_models.size() ? m_models[row].second : QString(); }
    int findId(const QString &id) const;

    // The remembered choice (a listed ID or a typed-in one); highlighted when the list opens.
    void setSelectedId(const QString &id) { m_selected = id; }
    QString selectedId() const { return m_selected; }
    // The row that gets the ✓, or empty when nothing is loaded.
    void setLoadedId(const QString &id) { m_loaded = id; }
    QString loadedId() const { return m_loaded; }

    // What the closed button says ("Qwen3-0.6B", "Loading Qwen3-0.6B…", "Choose a model").
    // An accent button marks loading a model as the next step.
    void setDisplay(const QString &text, bool accent);
    QString currentText() const { return m_display; }

    void showPopup();
    void hidePopup();
    bool isPopupVisible() const;
    QWidget *popup() const { return m_popup; }

signals:
    void chosen(const QString &id);
    void unloadRequested();

protected:
    void changeEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildPopup();
    void fillList();
    void choose();
    void place();

    QList<QPair<QString, QString>> m_models;
    QString m_selected, m_loaded, m_display;
    bool m_accent = false;
    QPointer<QWidget> m_popup;
    QLineEdit *m_filter = nullptr;
    QListWidget *m_list = nullptr;
    QFrame *m_unloadRule = nullptr;
    Button *m_unload = nullptr;
    QPointer<QWidget> m_anchor;
};
