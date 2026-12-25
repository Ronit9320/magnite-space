#pragma once

#include <QObject>

// Shows label and tooltip text as written. Qt otherwise guesses: text that looks like HTML is laid out
// as HTML and its images are opened, and names, licences and sample rows come from other people. On
// Windows an image path such as //host/share would contact that computer.
// A label that needs HTML asks for it with setTextFormat(Qt::RichText) and escapes what it is given.
// Installed once on the application.
class PlainTextLabels : public QObject {
public:
    using QObject::QObject;
    static void install();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
};
