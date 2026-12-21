#pragma once

#include <QFrame>

#include <QJsonObject>
#include <QString>

class QCheckBox;
class QHBoxLayout;
class QLabel;

// A full-width surface card for one ingested RAG document (design doc §8).
// Shows a type icon (file-text tinted by kind: pdf/txt/md/html), the document
// name, its source path and chunk count. Clicking selects the card so the
// panel's "Remove Selected" can delete it.
class RagDocCard : public QFrame {
    Q_OBJECT

public:
    explicit RagDocCard(const QJsonObject &data, QWidget *parent = nullptr);

    QString id() const { return m_id; }
    bool isCardSelected() const { return m_selected; }

    void setSelected(bool selected);
    QCheckBox *sourceToggle() const { return m_source; }
    void setCompact(bool compact);

signals:
    void cardClicked(RagDocCard *card, bool ctrl);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    QCheckBox *m_source = nullptr;
    QLabel *m_name = nullptr, *m_meta = nullptr, *m_tag = nullptr, *m_passages = nullptr;
    QHBoxLayout *m_row = nullptr;
    bool m_compact = false;
    QString m_id;
    QString m_path;
    bool m_selected = false;
};