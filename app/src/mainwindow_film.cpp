// MainWindow's --film mode: plays a plain-text script against the real window and records it frame by
// frame, for product footage. The window is grabbed (never the screen), so it can sit behind other windows and the
// real mouse is never touched; a drawn cursor shows where each click lands.
//
//   magnite-app --film <script.txt> <output dir>
//
// Script lines (blank lines and lines starting with # are ignored):
//   size <w> <h>                 resize the window
//   panel <name>                 models | training | chat | docs | hub | blueprints
//   wait ready [ms]              until the backend answers
//   wait button <text> [ms]      until a visible, enabled button shows this text or spoken name
//   wait text <fragment> [ms]    until a visible label contains this text
//   wait gone <fragment> [ms]    until no visible label contains this text
//   wait <ms>                    just wait
//   record <clip> [fps]          start writing frames to <output dir>/<clip>/ (default 30 fps)
//   fps <n>                      change the capture rate of the current clip (a slow rate is a time-lapse)
//   stop                         stop writing frames
//   hover <text>                 move the cursor onto a button
//   click <text>                 move the cursor onto a button and click it
//   clickat <x> <y>              move the cursor to window coordinates and click there
//   type <field> | <text>        click a text field (spoken name, placeholder or object name) and type
//   choose <field> | <item>      pick an item in a combo box
//   key <Return|Escape|Tab>      press a key in the focused widget
//   copy <from> | <to>           copy a file (${HOME} is the data folder); off camera
//   api <METHOD> <path> [json]   call the backend; off camera
//   log <text>                   print a note
//   dump                         list the visible buttons, fields and combo boxes
//   end                          quit the app
//
// Frames are JPEG files numbered from 00001; frames.csv beside them holds each frame's time in ms.
#include "mainwindow.h"
#include "backend_client.h"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPointer>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextEdit>
#include <QThreadPool>
#include <QTimer>
#include <QVariantAnimation>
#include <QEasingCurve>
#include <memory>

namespace {

struct Film {
    QStringList lines;
    int pc = 0;
    QString outDir;
    QString clip;
    QFile *times = nullptr;
    int frame = 0;
    int fps = 30;
    double scale = 1.0;          // frame pixels per logical pixel
    QElapsedTimer clipClock;
    QTimer capture;
    QPointF cursor{-1, -1};      // global coordinates
    qint64 pressedAt = -100000;  // clipClock ms of the last click, for the press ring
    QElapsedTimer clock;
    bool failed = false;
};

QString plain(QString text) { return text.remove('&').trimmed(); }

QList<QWidget *> visibleTopLevels(QWidget *main) {
    // Modal dialogs and popups first: they sit above the window and take the input.
    QList<QWidget *> order;
    if (auto *popup = QApplication::activePopupWidget()) order << popup;
    if (auto *modal = QApplication::activeModalWidget()) order << modal;
    for (auto *widget : QApplication::topLevelWidgets())
        if (widget != main && widget->isVisible() && !order.contains(widget)
            && (widget->windowFlags() & (Qt::Dialog | Qt::Popup | Qt::Tool | Qt::ToolTip)))
            order << widget;
    order << main;
    return order;
}

QAbstractButton *findButton(QWidget *main, const QString &text) {
    for (auto *root : visibleTopLevels(main))
        for (auto *button : root->findChildren<QAbstractButton *>())
            if (button->isVisible() && (plain(button->text()) == text || button->accessibleName() == text
                                        || button->toolTip() == text))
                return button;
    return nullptr;
}

QWidget *findField(QWidget *main, const QString &name) {
    for (auto *root : visibleTopLevels(main)) {
        for (auto *line : root->findChildren<QLineEdit *>())
            if (line->isVisible() && (line->accessibleName() == name || line->placeholderText() == name
                                      || line->objectName() == name))
                return line;
        for (auto *edit : root->findChildren<QPlainTextEdit *>())
            if (edit->isVisible() && (edit->accessibleName() == name || edit->placeholderText() == name
                                      || edit->objectName() == name))
                return edit;
        for (auto *edit : root->findChildren<QTextEdit *>())
            if (edit->isVisible() && (edit->accessibleName() == name || edit->placeholderText() == name
                                      || edit->objectName() == name))
                return edit;
    }
    return nullptr;
}

QComboBox *findCombo(QWidget *main, const QString &name) {
    for (auto *root : visibleTopLevels(main))
        for (auto *combo : root->findChildren<QComboBox *>())
            if (combo->isVisible() && (combo->accessibleName() == name || combo->objectName() == name))
                return combo;
    return nullptr;
}

bool labelShows(QWidget *main, const QString &fragment) {
    for (auto *root : visibleTopLevels(main))
        for (auto *label : root->findChildren<QLabel *>())
            if (label->isVisible() && label->text().contains(fragment)) return true;
    return false;
}

QPointF centreOf(QWidget *widget) { return QPointF(widget->mapToGlobal(widget->rect().center())); }

// Scrolls the nearest scroll area that hides `widget` until it is in view (a short eased scroll, as a
// person would), then runs `then`. Runs `then` at once when nothing needs to move.
void reveal(QWidget *widget, QObject *context, std::function<void()> then) {
    QScrollArea *area = nullptr;
    for (QWidget *up = widget->parentWidget(); up && !area; up = up->parentWidget())
        area = qobject_cast<QScrollArea *>(up);
    if (!area || !area->widget()) { then(); return; }
    auto *bar = area->verticalScrollBar();
    const int top = widget->mapTo(area->widget(), QPoint(0, 0)).y();
    const int view = area->viewport()->height();
    const int margin = 40;
    int target = bar->value();
    if (top + widget->height() + margin > bar->value() + view) target = top + widget->height() + margin - view;
    if (top - margin < target) target = top - margin;
    target = qBound(bar->minimum(), target, bar->maximum());
    if (target == bar->value()) { then(); return; }
    auto *scroll = new QVariantAnimation(context);
    scroll->setDuration(qBound(300, std::abs(target - bar->value()), 900));
    scroll->setEasingCurve(QEasingCurve::InOutCubic);
    scroll->setStartValue(bar->value());
    scroll->setEndValue(target);
    QPointer<QScrollBar> guard(bar);
    QObject::connect(scroll, &QVariantAnimation::valueChanged, context, [guard](const QVariant &value) {
        if (guard) guard->setValue(value.toInt());
    });
    QObject::connect(scroll, &QVariantAnimation::finished, context, [scroll, then, context] {
        scroll->deleteLater();
        QTimer::singleShot(200, context, then);
    });
    scroll->start();
}

void drawCursor(QPainter &p, QPointF at, qint64 sincePress) {
    // A plain arrow, white with a dark edge, plus a ring that opens out for a moment after each click.
    if (sincePress >= 0 && sincePress < 450) {
        const double t = sincePress / 450.0;
        p.setPen(QPen(QColor(255, 255, 255, int(180 * (1 - t))), 2.0));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(at, 6 + 22 * t, 6 + 22 * t);
    }
    QPainterPath arrow;
    arrow.moveTo(0, 0);
    arrow.lineTo(0, 17);
    arrow.lineTo(4.2, 13.2);
    arrow.lineTo(7.4, 20.2);
    arrow.lineTo(10.2, 19.0);
    arrow.lineTo(7.1, 12.2);
    arrow.lineTo(12.4, 12.2);
    arrow.closeSubpath();
    p.save();
    p.translate(at);
    p.scale(1.15, 1.15);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(20, 20, 24), 1.3));
    p.setBrush(QColor(250, 250, 250));
    p.drawPath(arrow);
    p.restore();
}

}  // namespace

void MainWindow::runFilm(const QString &scriptPath, const QString &outDir) {
    auto film = std::make_shared<Film>();
    QFile script(scriptPath);
    if (!script.open(QIODevice::ReadOnly | QIODevice::Text)) {
        fprintf(stderr, "[film] cannot read %s\n", qUtf8Printable(scriptPath));
        QCoreApplication::exit(2);
        return;
    }
    film->lines = QString::fromUtf8(script.readAll()).split('\n');
    film->outDir = outDir;
    film->clock.start();
    film->cursor = QPointF(mapToGlobal(QPoint(width() / 2, height() / 2)));

    // One frame: the window, any dialogs or popups over it, and the cursor.
    film->capture.setTimerType(Qt::PreciseTimer);
    connect(&film->capture, &QTimer::timeout, this, [this, film] {
        if (film->clip.isEmpty()) return;
        // Painted afresh at film->scale (not grabbed from the screen), so text and lines stay sharp at 2x.
        QPixmap frame(size() * film->scale);
        frame.setDevicePixelRatio(film->scale);
        frame.fill(Qt::black);
        {
            QPainter p(&frame);
            const QPoint origin = mapToGlobal(QPoint(0, 0));
            const auto layers = visibleTopLevels(this);
            for (auto it = layers.crbegin(); it != layers.crend(); ++it)
                (*it)->render(&p, (*it)->mapToGlobal(QPoint(0, 0)) - origin, QRegion(),
                              QWidget::DrawWindowBackground | QWidget::DrawChildren);
            p.setRenderHint(QPainter::Antialiasing);
            drawCursor(p, film->cursor - QPointF(origin), film->clipClock.elapsed() - film->pressedAt);
        }
        const QImage image = frame.toImage();
        const QString path = QDir(film->outDir).filePath(QString("%1/%2.jpg").arg(film->clip).arg(++film->frame, 5, 10, QChar('0')));
        film->times->write(QString("%1,%2\n").arg(film->frame).arg(film->clipClock.elapsed()).toUtf8());
        QThreadPool::globalInstance()->start([image, path] { image.save(path, "JPG", 94); });
    });

    auto step = std::make_shared<std::function<void()>>();
    auto next = [this, film, step](int delay = 0) {
        QTimer::singleShot(delay, this, [step] { (*step)(); });
    };
    auto fail = [film, next](const QString &why) {
        fprintf(stderr, "[film] FAIL line %d: %s (%s)\n", film->pc, qUtf8Printable(film->lines.value(film->pc - 1).trimmed()),
                qUtf8Printable(why));
        film->failed = true;
        next();
    };
    // Polls `done` every 100 ms; `then(true)` once it holds, `then(false)` after `budget` ms.
    auto poll = std::make_shared<std::function<void(std::function<bool()>, int, std::function<void(bool)>)>>();
    *poll = [this, poll](std::function<bool()> done, int budget, std::function<void(bool)> then) {
        if (done()) { then(true); return; }
        if (budget <= 0) { then(false); return; }
        QTimer::singleShot(100, this, [poll, done, budget, then] { (*poll)(done, budget - 100, then); });
    };
    // Glides the cursor to a global point, then runs `then`.
    auto glide = [this, film](QPointF to, std::function<void()> then) {
        const QPointF from = film->cursor;
        const double distance = QLineF(from, to).length();
        auto *move = new QVariantAnimation(this);
        move->setDuration(int(qBound(260.0, 220 + distance * 0.9, 900.0)));
        move->setEasingCurve(QEasingCurve::InOutCubic);
        move->setStartValue(0.0);
        move->setEndValue(1.0);
        connect(move, &QVariantAnimation::valueChanged, this, [film, from, to](const QVariant &value) {
            const double t = value.toDouble();
            film->cursor = from + (to - from) * t;
        });
        connect(move, &QVariantAnimation::finished, this, [move, then] {
            move->deleteLater();
            QTimer::singleShot(140, move->parent(), then);
        });
        move->start();
    };

    *step = [this, film, next, fail, poll, glide, step] {
        if (film->pc >= film->lines.size()) {
            fprintf(stderr, "[film] script finished%s\n", film->failed ? " with failures" : "");
            film->capture.stop();
            QThreadPool::globalInstance()->waitForDone();
            QCoreApplication::exit(film->failed ? 1 : 0);
            return;
        }
        const QString line = film->lines.at(film->pc++).trimmed();
        if (line.isEmpty() || line.startsWith('#')) { next(); return; }
        fprintf(stderr, "[film] %6.1fs  %s\n", film->clock.elapsed() / 1000.0, qUtf8Printable(line));
        const QString command = line.section(' ', 0, 0);
        const QString rest = line.section(' ', 1).trimmed();
        const auto pair = [&rest] { return std::make_pair(rest.section('|', 0, 0).trimmed(), rest.section('|', 1).trimmed()); };

        if (command == "size") {
            resize(rest.section(' ', 0, 0).toInt(), rest.section(' ', 1, 1).toInt());
            next(200);
        } else if (command == "panel") {
            static const QHash<QString, int> panels{{"home", PanelHome}, {"models", PanelModels}, {"training", PanelTraining},
                {"chat", PanelChat}, {"docs", PanelDocs}, {"hub", PanelModels}, {"blueprints", PanelBlueprints}};
            if (!panels.contains(rest)) { fail("unknown panel"); return; }
            if (rest == "hub") openModels(ModelsTab::Discover);
            else if (rest == "models") openModels(ModelsTab::Library);
            else switchPanel(panels.value(rest));
            next(300);
        } else if (command == "wait") {
            const QString what = rest.section(' ', 0, 0);
            bool numeric = false;
            const int ms = what.toInt(&numeric);
            if (numeric) { next(ms); return; }
            QString arg = rest.section(' ', 1);
            int budget = 60000;
            if (const auto last = arg.section(' ', -1); last.toInt() > 0 && arg.contains(' ')) {
                budget = last.toInt();
                arg = arg.section(' ', 0, -2);
            } else if (what == "ready" && arg.toInt() > 0) budget = arg.toInt();
            std::function<bool()> done;
            if (what == "ready") done = [this] { return m_backendClient->isReady(); };
            else if (what == "button") done = [this, arg] { auto *b = findButton(this, arg); return b && b->isEnabled(); };
            else if (what == "text") done = [this, arg] { return labelShows(this, arg); };
            else if (what == "gone") done = [this, arg] { return !labelShows(this, arg); };
            else { fail("unknown wait"); return; }
            (*poll)(done, budget, [next, fail](bool ok) { if (ok) next(); else fail("timed out"); });
        } else if (command == "record") {
            film->clip = rest.section(' ', 0, 0);
            film->fps = qBound(1, rest.section(' ', 1, 1).toInt() ? rest.section(' ', 1, 1).toInt() : 30, 60);
            film->frame = 0;
            QDir(film->outDir).mkpath(film->clip);
            delete film->times;
            film->times = new QFile(QDir(film->outDir).filePath(film->clip + "/frames.csv"));
            film->times->open(QIODevice::WriteOnly | QIODevice::Truncate);
            film->clipClock.start();
            film->pressedAt = -100000;
            film->capture.start(1000 / film->fps);
            next();
        } else if (command == "fps") {
            film->fps = qBound(1, rest.toInt(), 60);
            if (film->capture.isActive()) film->capture.start(1000 / film->fps);
            next();
        } else if (command == "scale") {
            film->scale = qBound(0.5, rest.toDouble(), 3.0);
            next();
        } else if (command == "stop") {
            film->capture.stop();
            QThreadPool::globalInstance()->waitForDone();
            if (film->times) film->times->close();
            fprintf(stderr, "[film] %s: %d frames over %.1f s\n", qUtf8Printable(film->clip), film->frame,
                    film->clipClock.elapsed() / 1000.0);
            film->clip.clear();
            next();
        } else if (command == "hover" || command == "click") {
            auto *button = findButton(this, rest);
            if (!button) {
                // Not a button: any widget with that accessible name, pressed at its centre.
                QWidget *found = nullptr;
                for (auto *root : visibleTopLevels(this)) {
                    for (auto *widget : root->findChildren<QWidget *>())
                        if (widget->isVisible() && widget->accessibleName() == rest) { found = widget; break; }
                    if (found) break;
                }
                if (!found) { fail("no such button"); return; }
                QPointer<QWidget> target(found);
                glide(centreOf(found), [film, next, fail, target, command] {
                    if (!target) { fail("widget went away"); return; }
                    if (command == "click") {
                        film->pressedAt = film->clipClock.elapsed();
                        const QPointF at = QPointF(target->rect().center());
                        const QPointF global = QPointF(target->mapToGlobal(target->rect().center()));
                        QMouseEvent press(QEvent::MouseButtonPress, at, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                        QMouseEvent release(QEvent::MouseButtonRelease, at, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                        QCoreApplication::sendEvent(target.data(), &press);
                        if (target) QCoreApplication::sendEvent(target.data(), &release);
                    }
                    next(command == "click" ? 250 : 0);
                });
                return;
            }
            QPointer<QAbstractButton> target(button);
            reveal(button, this, [glide, film, next, fail, target, command] {
                if (!target) { fail("button went away"); return; }
                glide(centreOf(target), [film, next, fail, target, command] {
                    if (!target) { fail("button went away"); return; }
                    if (command == "click") {
                        film->pressedAt = film->clipClock.elapsed();
                        // Queued, so a button that opens a modal dialog (exec) does not stall the script: the
                        // next step's timer runs inside the dialog's own event loop.
                        QTimer::singleShot(0, target, [target] { if (target) target->click(); });
                    }
                    next(command == "click" ? 250 : 0);
                });
            });
        } else if (command == "clickat") {
            const QPoint local(rest.section(' ', 0, 0).toInt(), rest.section(' ', 1, 1).toInt());
            glide(QPointF(mapToGlobal(local)), [this, film, next, local] {
                film->pressedAt = film->clipClock.elapsed();
                QWidget *target = childAt(local);
                if (!target) target = this;
                const QPointF at = target->mapFrom(this, local);
                const QPointF global = mapToGlobal(local);
                QMouseEvent press(QEvent::MouseButtonPress, at, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease, at, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(target, &press);
                QCoreApplication::sendEvent(target, &release);
                next(250);
            });
        } else if (command == "type") {
            const QString name = pair().first, text = pair().second;
            auto *field = findField(this, name);
            if (!field) { fail("no such field"); return; }
            QPointer<QWidget> target(field);
            glide(centreOf(field), [this, film, next, fail, target, text] {
                if (!target) { fail("field went away"); return; }
                film->pressedAt = film->clipClock.elapsed();
                target->setFocus(Qt::MouseFocusReason);
                auto index = std::make_shared<int>(0);
                auto typeOne = std::make_shared<std::function<void()>>();
                *typeOne = [this, target, text, index, typeOne, next] {
                    if (!target || *index >= text.size()) { next(200); return; }
                    const QString ch = text.mid((*index)++, 1);
                    QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, ch);
                    QKeyEvent release(QEvent::KeyRelease, 0, Qt::NoModifier, ch);
                    QCoreApplication::sendEvent(target.data(), &press);
                    QCoreApplication::sendEvent(target.data(), &release);
                    QTimer::singleShot(55, this, [typeOne] { (*typeOne)(); });
                };
                QTimer::singleShot(150, this, [typeOne] { (*typeOne)(); });
            });
        } else if (command == "set") {
            // Fills a field at once, for setup that the footage does not show.
            const QString name = pair().first, text = pair().second;
            auto *field = findField(this, name);
            if (!field) { fail("no such field"); return; }
            if (auto *line = qobject_cast<QLineEdit *>(field)) line->setText(text);
            else if (auto *plainEdit = qobject_cast<QPlainTextEdit *>(field)) plainEdit->setPlainText(text);
            else if (auto *rich = qobject_cast<QTextEdit *>(field)) rich->setPlainText(text);
            next(200);
        } else if (command == "choose") {
            const QString name = pair().first, item = pair().second;
            auto *combo = findCombo(this, name);
            if (!combo && name == "*") {
                // Unnamed: the first visible combo box (top layer first) that offers the item.
                for (auto *root : visibleTopLevels(this)) {
                    for (auto *candidate : root->findChildren<QComboBox *>())
                        if (candidate->isVisible() && candidate->findText(item, Qt::MatchContains) >= 0) { combo = candidate; break; }
                    if (combo) break;
                }
            }
            if (!combo) { fail("no such combo box"); return; }
            const int index = combo->findText(item, Qt::MatchContains);
            if (index < 0) { fail("no such item"); return; }
            QPointer<QComboBox> target(combo);
            glide(centreOf(combo), [film, next, target, index] {
                film->pressedAt = film->clipClock.elapsed();
                if (target) target->setCurrentIndex(index);
                next(300);
            });
        } else if (command == "key") {
            static const QHash<QString, int> keys{{"Return", Qt::Key_Return}, {"Escape", Qt::Key_Escape}, {"Tab", Qt::Key_Tab}};
            QWidget *target = QApplication::focusWidget() ? QApplication::focusWidget() : this;
            const int code = keys.value(rest, 0);
            QKeyEvent press(QEvent::KeyPress, code, Qt::NoModifier, code == Qt::Key_Return ? "\r" : QString());
            QKeyEvent release(QEvent::KeyRelease, code, Qt::NoModifier);
            QCoreApplication::sendEvent(target, &press);
            QCoreApplication::sendEvent(target, &release);
            next(200);
        } else if (command == "copy") {
            QString from = pair().first, to = pair().second;
            const QString home = qEnvironmentVariable("MAGNITE_HOME");
            from.replace("${HOME}", home);
            to.replace("${HOME}", home);
            QFile::remove(to);
            if (!QFile::copy(from, to)) { fail("copy failed"); return; }
            next();
        } else if (command == "delete") {
            QString path = rest;
            path.replace("${HOME}", qEnvironmentVariable("MAGNITE_HOME"));
            QFile::remove(path);
            next();
        } else if (command == "api") {
            const QString method = rest.section(' ', 0, 0);
            const QString path = rest.section(' ', 1, 1);
            const QJsonObject body = QJsonDocument::fromJson(rest.section(' ', 2).toUtf8()).object();
            auto done = [next, fail](int status, const QJsonDocument &doc) {
                fprintf(stderr, "[film]   -> %d %s\n", status, QJsonDocument(doc).toJson(QJsonDocument::Compact).left(300).constData());
                if (status < 200 || status >= 300) fail("backend refused");
                else next();
            };
            if (method == "GET") m_backendClient->get(path, done);
            else if (method == "POST") m_backendClient->post(path, body, done);
            else if (method == "PUT") m_backendClient->put(path, body, done);
            else if (method == "DELETE") m_backendClient->remove(path, done);
            else fail("unknown method");
        } else if (command == "log") {
            next();
        } else if (command == "dump") {
            // Lists what a script can name: buttons, fields and combo boxes, top layer first.
            for (auto *root : visibleTopLevels(this)) {
                fprintf(stderr, "[film] -- %s\n", root->metaObject()->className());
                for (auto *button : root->findChildren<QAbstractButton *>())
                    if (button->isVisible())
                        fprintf(stderr, "[film]   button '%s' name='%s' tip='%s'%s\n", qUtf8Printable(plain(button->text())),
                                qUtf8Printable(button->accessibleName()), qUtf8Printable(button->toolTip()),
                                button->isEnabled() ? "" : " (off)");
                for (auto *line : root->findChildren<QLineEdit *>())
                    if (line->isVisible())
                        fprintf(stderr, "[film]   field name='%s' placeholder='%s' object='%s'\n", qUtf8Printable(line->accessibleName()),
                                qUtf8Printable(line->placeholderText()), qUtf8Printable(line->objectName()));
                for (auto *edit : root->findChildren<QPlainTextEdit *>())
                    if (edit->isVisible())
                        fprintf(stderr, "[film]   text name='%s' object='%s'\n", qUtf8Printable(edit->accessibleName()),
                                qUtf8Printable(edit->objectName()));
                for (auto *combo : root->findChildren<QComboBox *>())
                    if (combo->isVisible())
                        fprintf(stderr, "[film]   combo name='%s' current='%s'\n", qUtf8Printable(combo->accessibleName()),
                                qUtf8Printable(combo->currentText()));
                if (root != this || rest == "labels")
                    for (auto *label : root->findChildren<QLabel *>())
                        if (label->isVisible() && !label->text().isEmpty())
                            fprintf(stderr, "[film]   label '%s'\n", qUtf8Printable(label->text().left(120).replace('\n', ' ')));
                for (auto *widget : root->findChildren<QWidget *>())
                    if (widget->isVisible() && !widget->accessibleName().isEmpty() && !qobject_cast<QAbstractButton *>(widget)
                        && !qobject_cast<QLineEdit *>(widget) && !qobject_cast<QComboBox *>(widget))
                        fprintf(stderr, "[film]   widget %s name='%s'\n", widget->metaObject()->className(),
                                qUtf8Printable(widget->accessibleName()));
            }
            next();
        } else if (command == "end") {
            film->pc = film->lines.size();
            next();
        } else {
            fail("unknown command");
        }
    };
    next(0);
}
