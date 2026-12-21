#pragma once
#include "widgets/button.h"

class QLabel;

// The title bar's search: looks like a field, acts as a button that opens the search palette
// (Ctrl K). It holds no text itself, so no caret is ever left in the title bar.
class SearchField : public Button {
    Q_OBJECT
public:
    explicit SearchField(QWidget *parent = nullptr);
    QString placeholderText() const;
    // While the search palette is open (SP3): an accent outline, and the palette's own input in place of the
    // placeholder, icon and key hint.
    void setOpen(bool open);
    bool isOpen() const { return m_open; }

signals:
    void activated();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void refreshIcon();
    QLabel *m_placeholder;
    QLabel *m_hint;
    QLabel *m_icon;
    bool m_open = false;
};
