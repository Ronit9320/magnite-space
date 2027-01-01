#include <QApplication>
#include "mainwindow.h"
#include "widgets/focusring.h"
#include "theme.h"
#include "widgets/edgescrollbar.h"
#include "testing/reasoning_tests.h"
#include "testing/restart_tests.h"
#include "widgets/windowchrome.h"
#include "testing/uicheck.h"
#include "widgets/smoothwheel.h"
#include "testing/windowchrome_tests.h"

#include <QDir>
#include <QFont>
#include <QSettings>
#include <QProxyStyle>
#include <QStyleFactory>
#include <QTimer>
#include <QFileInfo>
#include <QFile>
#include <QFrame>
#include "widgets/confirmation.h"
#include "widgets/popupstyle.h"
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace {
// Fusion, minus the frames the stylesheet cannot reach: a combo box popup takes its outline
// from this hint rather than from any QSS rule.
class AppStyle : public QProxyStyle {
public:
    AppStyle() : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}
    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                  QStyleHintReturn *data) const override {
        if (hint == SH_ComboBox_PopupFrameStyle) return QFrame::NoFrame;
        return QProxyStyle::styleHint(hint, option, widget, data);
    }
    int pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const override {
        if (metric == PM_SubMenuOverlap) return PopupStyle::kSubmenuShift + 1;   // Qt counts from the row's last pixel
        return QProxyStyle::pixelMetric(metric, option, widget);
    }
};
}  // namespace

int main(int argc, char *argv[]) {
#ifdef Q_OS_WIN
    // Qt's DirectWrite engine drops full GDI-Classic grid-fitting for ClearType
    // "natural" hinting whenever the display scale is fractional (the common
    // 125%/150% laptop settings), which leaves colour fringes and uneven stems
    // on small UI text. The FreeType engine gives even grayscale antialiasing
    // at the same layout size. Keep DirectWrite at 100% and integer scales,
    // where its hinting is sharper; an explicit QT_QPA_PLATFORM still wins.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        QSettings metrics(QStringLiteral("HKEY_CURRENT_USER\\Control Panel\\Desktop\\WindowMetrics"),
                          QSettings::NativeFormat);
        const int appliedDpi = metrics.value(QStringLiteral("AppliedDPI"), 96).toInt();
        if (appliedDpi % 96 != 0)
            qputenv("QT_QPA_PLATFORM", "windows:fontengine=freetype");
    }
#endif
    QApplication app(argc, argv);
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, !WindowChrome::usesNativeFileDialogs(QGuiApplication::platformName()));
    // One widget style on every platform; the stylesheet and tokens sit on top of it.
    QApplication::setStyle(new AppStyle);
    WindowChrome::install(app);
    QCoreApplication::setOrganizationName("Magnite");
    QCoreApplication::setOrganizationDomain("magnite.local");
    // Keep the QSettings identity used by existing installs.
    QCoreApplication::setApplicationName("Magnite LLM");
    QApplication::setApplicationDisplayName("Magnite Space");
    QCoreApplication::setApplicationVersion(QStringLiteral(MAGNITE_BUILD_LABEL));

#ifdef Q_OS_LINUX
    // Coordinate all packaged instances and the independent update helper.
    // A stable lock beside the image survives atomic replacement of its inode.
    int installationLock = -1;
    if (!qEnvironmentVariableIsEmpty("APPIMAGE")) {
        const auto lockPath = QFile::encodeName(QFileInfo(qEnvironmentVariable("APPIMAGE")).absoluteFilePath() + ".update-lock");
        installationLock = open(lockPath.constData(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (installationLock >= 0 && flock(installationLock, LOCK_EX | LOCK_NB) != 0) {
            close(installationLock);
            Theme::setupApplicationTheme();
            Ui::showNotice(nullptr, QApplication::applicationDisplayName(), "This AppImage is already running or being updated.");
            return 1;
        }
        // A read-only location can still run; its in-app installer is disabled.
    }
#endif

    const bool selftest = argc > 1 && QString(argv[1]) == "--selftest";
    const bool uiCheck = argc > 1 && QString(argv[1]) == "--ui-check";
    const bool windowCheck = argc > 1 && QString(argv[1]) == "--window-check";
    const bool film = argc > 3 && QString(argv[1]) == "--film";
    if (selftest || uiCheck || windowCheck || film) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                          QDir::tempPath() + "/magnite-selftest-" + QString::number(QCoreApplication::applicationPid()));
        QSettings::setDefaultFormat(QSettings::IniFormat);
    }

    // Phase 5.5.0 infrastructure check: validates the theme tokens, the
    // embedded qrc assets (theme/fonts/icons) and the registered font
    // families, then exits. No window is shown.
    if (argc > 1 && QString(argv[1]) == "--theme-check")
        return Theme::selfCheck();
    if (argc > 1 && QString(argv[1]) == "--restart-policy-check")
        return runRestartPolicyCheck();
    if (argc > 1 && QString(argv[1]) == "--reasoning-check")
        return runReasoningCheck();

    // Phase 5.5.1: bundled fonts + global stylesheet active, default typeface
    // set to DM Sans (falls back to the system font if DM Sans can't load).
    Theme::setupApplicationTheme();
    EdgeScrollBar::adoptAllScrollAreas();
    PopupStyle::install();
    KeyboardFocusRing::install();
    SmoothWheel::install();
    QFont appFont = app.font();
    appFont.setFamily(Theme::bodyFont());
    app.setFont(appFont);

    if (windowCheck) return runWindowChromeChecks(argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString()) ? 1 : 0;
    if (uiCheck) return runUiCheck(argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString());

    MainWindow window;
    // Verification runs keep the fixed 1280x820 window so captures stay deterministic.
    const bool verification = selftest || film || (argc > 1 && QString(argv[1]) == "--screenshot");
    if (!verification && QSettings().value("appearance/startMaximized", true).toBool())
        window.showMaximized();
    else
        window.show();

    // Dev tool: capture every panel to <dir>/panel-<n>.png, then exit.
    if (argc > 2 && QString(argv[1]) == "--screenshot") {
        if (qEnvironmentVariableIsSet("MAGNITE_SCREENSHOT_COMPACT")) window.resize(1024,680);
        // MAGNITE_SCREENSHOT_DELAY_MS waits for the backend so panels capture live data.
        const int delay = qBound(400, qEnvironmentVariable("MAGNITE_SCREENSHOT_DELAY_MS", "400").toInt(), 120000);
        QTimer::singleShot(delay, &window, [&window, dir = QString(argv[2])]() {
            window.captureScreenshots(dir);
        });
    }

    // Product footage: play a script against the window and record it (see mainwindow_film.cpp).
    if (film) {
        const QString script = QString::fromLocal8Bit(argv[2]), out = QString::fromLocal8Bit(argv[3]);
        QTimer::singleShot(1500, &window, [&window, script, out] { window.runFilm(script, out); });
    }

    if (selftest) {
        window.setSelfTestMode(true);
        QTimer::singleShot(2000, &window, &MainWindow::runSelfTest);
    }

    const int result = app.exec();
    // MainWindow and BackendManager must be destroyed before releasing the lock.
    // The process exit closes the descriptor after these automatic objects.
    return result;
}
