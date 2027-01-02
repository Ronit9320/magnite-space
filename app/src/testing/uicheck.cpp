#include "testing/uicheck.h"
#include "build_features.h"
#include "testing/blueprint_tests.h"
#include "testing/toolmode_tests.h"
#include "testing/attachment_tests.h"
#include "testing/chatui_tests.h"
#include "widgets/motion.h"
#include "widgets/replyview.h"
#include "testing/blueprint_editor_tests.h"
#include "testing/modelhub_tests.h"
#include "testing/behaviour_tests.h"
#include "widgets/smoothwheel.h"
#include "systemappearance.h"
#include "testing/docs_tests.h"
#include "testing/settings_tests.h"
#include "testing/windowchrome_tests.h"
#include "backend_client.h"
#include "theme.h"
#include "trainingduration.h"
#include "panels/modelspanel.h"
#include "panels/librarypanel.h"
#include "panels/downloadspanel.h"
#include "download_manager.h"
#include "panels/modelcard.h"
#include "panels/trainingpanel.h"
#include "panels/newrundialog.h"
#include "panels/ragpanel.h"
#include "panels/ragdoccard.h"
#include "panels/chatpanel.h"
#include "panels/chatbubble.h"
#include "panels/chattree.h"
#include "panels/chatstore.h"
#include "panels/greeting.h"
#include "searchindex.h"
#include "searchitems.h"
#include "widgets/searchpalette.h"
#include "widgets/searchfield.h"
#include "widgets/uikit.h"
#include "widgets/confirmation.h"
#include "mainwindow.h"
#include "panels/blueprintpreview.h"
#include "widgets/button.h"
#include "widgets/namedialog.h"
#include "widgets/chathistorylist.h"
#include <algorithm>
#include "widgets/sidebarstate.h"
#include "widgets/sidebar.h"
#include "widgets/edgescrollbar.h"
#include "panels/chathistorycontroller.h"
#include "panels/messagerow.h"
#include "panels/settingspanel.h"
#include "widgets/studiocanvas.h"
#include "widgets/trainingchart.h"
#include <QTableWidget>
#include <QListWidget>
#include "widgets/brandmark.h"
#include "widgets/clickfeedback.h"
#include "widgets/contextmeter.h"
#include "widgets/versionswitcher.h"
#include <QApplication>
#include <QClipboard>
#include <QWheelEvent>
#include <QWidgetAction>
#include <QAbstractItemView>
#include <QStyleOptionViewItem>
#include <QCheckBox>
#include <QAccessible>
#include "widgets/toggleswitch.h"
#include "widgets/button.h"
#include "widgets/settingswindow.h"
#include "widgets/modelpicker.h"
#include "testing/textfit.h"
#include "testing/dialogchrome.h"
#include "testing/frameaudit.h"
#include "widgets/tabwidget.h"
#include "widgets/combobox.h"
#include "widgets/progressbar.h"
#include "widgets/spinbox.h"
#include <QComboBox>
#include <QDir>
#include <QDialog>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QRegularExpression>
#include <QFontInfo>
#include <QPushButton>
#include <QMouseEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSettings>
#include <QSpinBox>
#include <QSvgGenerator>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QHelpEvent>
#include <QToolTip>
#include <QVBoxLayout>
#include <QVariant>
#include <QUrlQuery>
#include <QSet>
#include <cstdio>
#include <cmath>
#include <QDialog>
#include <QStackedWidget>
#include <QTextCursor>
#include <QScreen>
#include <QDateTime>
#include <functional>
#include <memory>
#include "textformat.h"
#include "widgets/emptystate.h"
#include "widgets/focusring.h"
#include "widgets/busydots.h"
#include <QTreeWidget>
#include "appstate.h"
#include "panels/homepanel.h"
#include "panelhistory.h"
#include "widgets/modelchip.h"
#include "widgets/appstatusbar.h"
#include "widgets/profilemenu.h"
#include "panels/modelsworkspace.h"
#include <QTabBar>
#include "widgets/searchfield.h"
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
// G3: records every visible label, button or field placeholder whose text uses three dots instead of "…".
class ThreeDotWatcher : public QObject {
public:
    void inspect(QObject *object) {
        auto *widget = qobject_cast<QWidget *>(object);
        if (!widget || !widget->isVisible()) return;
        QString text;
        if (auto *label = qobject_cast<QLabel *>(widget)) text = label->text();
        else if (auto *button = qobject_cast<QAbstractButton *>(widget)) text = button->text();
        else if (auto *field = qobject_cast<QLineEdit *>(widget)) text = field->placeholderText();
        if (text.contains(QLatin1String("..."))) findings.insert(text.left(60));
    }
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() == QEvent::Paint || event->type() == QEvent::Show) inspect(object);
        return false;
    }
    QSet<QString> findings;
};
// Records every progress bar that is shown or painted while it has no range (indeterminate).
class IndeterminateBarWatcher : public QObject {
public:
    void inspect(QObject *object) {
        auto *bar = qobject_cast<QProgressBar *>(object);
        if (bar && bar->isVisible() && bar->minimum() == 0 && bar->maximum() == 0) {
            QString where = bar->objectName();
            for (QWidget *up = bar->parentWidget(); up && where.count('/') < 3; up = up->parentWidget())
                if (!up->objectName().isEmpty()) where = up->objectName() + "/" + where;
            findings.insert(where.isEmpty() ? QString(bar->metaObject()->className()) : where);
        }
    }
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() == QEvent::Paint || event->type() == QEvent::Show) inspect(object);
        return false;
    }
    QSet<QString> findings;
};
void pump(int ms = 80) {
    QEventLoop loop;
    QTimer::singleShot(ms,&loop,&QEventLoop::quit);
    loop.exec();
}
bool waitUntil(const std::function<bool()> &done,int timeoutMs = 4000) {
    for (int waited = 0; !done() && waited < timeoutMs; waited += 20) pump(20);
    return done();
}
// Poll training status and wait for its answer. The panel ignores a poll while another is
// pending, so a fixed pause can silently drop the poll on a slow machine.
void pollTraining(TrainingPanel &panel) {
    waitUntil([&] { return !panel.pollPending(); });
    QMetaObject::invokeMethod(&panel, "onPollStatus");
    waitUntil([&] { return !panel.pollPending(); });
    pump();
}
void key(QWidget *widget,int code,Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QKeyEvent press(QEvent::KeyPress,code,modifiers), release(QEvent::KeyRelease,code,modifiers);
    QApplication::sendEvent(widget,&press); QApplication::sendEvent(widget,&release);
}
QPushButton *button(QWidget *widget,const QString &text) {
    for (auto *b : widget->findChildren<QPushButton *>()) if (b->text() == text) return b;
    return nullptr;
}
struct Fixture : QTcpServer {
    bool failTraining = false, failQuery = false, holdChat = false;
    bool inferenceLoaded = true;
    int unloadStatus = 200;
    // Hub search: hubTotal > 0 serves paged results ("studio/hub-model-NNN");
    // otherwise the original single-result reply is used.
    int hubTotal = 0, searchStatus = 200;
    bool repeatLastOfPrevPage = false, emptySearch = false;
    QSet<QString> downloadedRepos;
    QStringList searchRequests;
    // Download job served at /models/pull/job1. pullMode "fail" is the original
    // behaviour (the start request is rejected); "run" accepts it; "conflict" is a 409.
    QString pullMode = "fail", pullStatus = "running", pullError;
    qint64 pullDone = 0, pullTotal = 0;
    double pullProgress = 0;
    int cancelCalls = 0, cancelStatus = 202, pollCount = 0;
    // Local library: models can be deleted (DELETE /models/<id>); deleteStatus 204 succeeds.
    QStringList removedModels, deleteRequests;
    // Download sizes for search results (/models/sizes): repo -> bytes; absent means "unknown".
    QHash<QString,double> hubSizes;
    QStringList sizesRequests;
    int sizesStatus = 200;
    int deleteStatus = 204;
    // Models a check adds for a while (cleared again by that check).
    QJsonArray extraModels;
    QByteArray localModelsJson() const {
        QJsonArray all{
            QJsonObject{{"id","studio/sample-model"},{"name","Sample local model"},{"source","huggingface"},{"ref","studio/sample-model"},{"architecture","llama"},{"size_mb",512},{"license","apache-2.0"}},
            QJsonObject{{"id","studio/long-model-name-for-layout-review-in-a-small-window"},{"name","Layout review"},{"source","local"},{"ref","studio/long-model-name-for-layout-review-in-a-small-window"},{"architecture","gpt2"},{"size_mb",120}}};
        for (const auto &m : extraModels) all.append(m);
        QJsonArray shown;
        for (const auto &m : all) if (!removedModels.contains(m.toObject().value("id").toString())) shown.append(m);
        return QJsonDocument(shown).toJson(QJsonDocument::Compact);
    }
    QByteArray pullJson() const {
        return QJsonDocument(QJsonObject{{"id","job1"},{"ref","studio/hub-model-002"},{"source","huggingface"},
            {"status",pullStatus},{"progress",pullProgress},{"bytes_done",double(pullDone)},{"bytes_total",double(pullTotal)},
            {"message","Downloading from HuggingFace Hub"},{"error",pullError.isEmpty()?QJsonValue():QJsonValue(pullError)}}).toJson(QJsonDocument::Compact);
    }
    // Context usage (/inference/context-usage): the reply echoes the request's max_tokens as the reserve.
    int usageUsed = 1000, usageLimit = 4096, usageStatus = 200;
    bool holdUsageOnce = false;
    QStringList usageRequests;
    QPointer<QTcpSocket> heldUsageSocket;
    QByteArray heldUsageBody;
    void releaseHeldUsage() {
        if (!heldUsageSocket) return;
        heldUsageSocket->write("HTTP/1.1 200 Fixture\r\nContent-Type: application/json\r\nContent-Length: "+QByteArray::number(heldUsageBody.size())+"\r\nConnection: close\r\n\r\n"+heldUsageBody);
        heldUsageSocket->disconnectFromHost();
        heldUsageSocket.clear();
    }
    // Compaction (/inference/compact) and the chat requests the panel makes.
    int compactStatus = 200, compactCovered = 4;
    QString compactMethod = "summary";
    bool holdCompact = false;
    QStringList compactRequests, chatRequests;
    // What /inference/chat streams back; tests change it to tell a fresh reply from an old one.
    // chatEmpty: the reply streams no text (just "done", or nothing at all while held); chatStatus: an HTTP error instead of a stream.
    bool chatEmpty = false;
    int chatStatus = 200;
    QString chatFinish;   // finish_reason sent with "done", when not empty
    QString chatReply = QStringLiteral("A local model can use your documents to give more useful answers.\n\nTry a specific question about your project.");
    QPointer<QTcpSocket> heldCompactSocket;
    // An unrelated request that stays in flight (/held-other), to prove cancelling a compaction leaves it alone.
    bool holdOther = false;
    QPointer<QTcpSocket> heldOtherSocket;
    static void finishHeld(QPointer<QTcpSocket> &socket, const QByteArray &body) {
        if (!socket) return;
        socket->write("HTTP/1.1 200 Fixture\r\nContent-Type: application/json\r\nContent-Length: "+QByteArray::number(body.size())+"\r\nConnection: close\r\n\r\n"+body);
        socket->disconnectFromHost();
        socket.clear();
    }
    void releaseHeldOther() { finishHeld(heldOtherSocket, "{}"); }
    void releaseHeldCompact() { finishHeld(heldCompactSocket, R"({"summary":"late summary","covered":4,"method":"summary"})"); }
    QString trainingState = "running";
    int trainingStatusCode = 200;
    bool omitTrainingHistory = false;
    bool serveActiveTraining = false;
    bool designPreview = false;
    QString pastRunName;   // set by a check to give the finished design-preview run a long name
    QString runningPackage;
    bool hubSignedIn = false;
    bool emptyTrainingJobs = false;
    bool includeSubmittedTraining = false;
    bool deferTrainingCancellation = false;
    int trainingCancels = 0;
    QJsonObject trainingEstimateRequest;
    QJsonObject trainingRequest;
    QJsonObject trainingJob() const {
        if (designPreview) {
            QJsonArray history;
            for (int i=0;i<56;++i) {
                const double t=i/55.0;
                history.append(QJsonObject{{"step",int(10+t*548)},{"loss",0.482+2.318*(std::exp(-t*5)-std::exp(-5))/(1-std::exp(-5))+std::sin(t*38)*0.035*(1-t)},
                    {"learning_rate",0.0002*(t<0.08?t/0.08:0.5*(1+std::cos((t-0.08)/0.92*3.14159265)))},
                    {"grad_norm",0.342+0.65*(std::exp(-t*4)-std::exp(-4))},
                    {"epoch",t*1.86},{"elapsed_seconds",t*835+21}});
                if (i%8==0 || i==55) history.append(QJsonObject{{"step",int(10+t*548)},{"eval_loss",0.536+1.964*(std::exp(-t*4.5)-std::exp(-4.5))/(1-std::exp(-4.5))},{"epoch",t*1.86},{"elapsed_seconds",t*835+21}});
            }
            return QJsonObject{{"id","fixture-job"},{"name","support-assistant-v3"},{"status",trainingState},{"base_model","Qwen2.5-3B"},
                {"dataset_id","fixture-data"},{"config",QJsonObject{{"rank",16},{"alpha",32},{"epochs",3},{"batch_size",4},{"max_length",1024},{"learning_rate",0.0002},{"quantization","4bit"},{"validation_split",0.1}}},
                {"current_step",558},{"total_steps",900},{"progress",62},{"loss",0.482},{"history",history},
                {"created_at","Today, 10:42"},{"started_at",QDateTime::currentDateTimeUtc().addSecs(-856).toString(Qt::ISODate)},
                {"message","Step 558 completed · recorded signals saved locally"}};
        }
        QJsonArray history;
        for (int step : {1, 4, 12, 24, 42}) {
            history.append(QJsonObject{{"step",step},{"loss",2.1-step*0.02},
                {"learning_rate",0.0002*(1.0-step/100.0)}, {"grad_norm",0.9-step*0.01},
                {"epoch",step/40.0},{"elapsed_seconds",step*1.5}});
        }
        history.append(QJsonObject{{"step",42},{"eval_loss",1.36},{"epoch",1.05},{"elapsed_seconds",64.0}});
        return QJsonObject{{"id","fixture-job"},{"name","support-tone-v2"},{"status",trainingState},
            {"base_model","studio/sample-model"},{"dataset_id","fixture-data"},
            {"config",QJsonObject{{"rank",8},{"alpha",16},{"dropout",0.05},{"epochs",3},{"batch_size",1},
                {"learning_rate",0.0002},{"max_length",512},{"quantization","none"},{"validation_split",0.1},{"seed",42}}},
            {"current_step",42},{"total_steps",100},{"progress",42},{"loss",1.28},
            {"history",omitTrainingHistory ? QJsonArray() : history},
            {"message","Training fixture · learning from example conversations"}};
    }
    QPointer<QTcpSocket> chatSocket;
    int starts = 0, clears = 0;
    bool missingRuntime = false;
    // Knowledge (RAG): GET /rag/status follows ragModel the way the backend does (effective
    // chunking clamped to the model); POSTs to /rag/config are recorded and can fail.
    QString ragModel = "all-MiniLM-L6-v2";
    int ragChunks = 36, ragDocuments = 2, ragConfigStatus = 200;
    QStringList ragConfigRequests, ragReindexRequests;
    int ragReindexStatus = 200, ragIngests = 0, ragActivityRequests = 0, ragStatusRequests = 0;
    QString ragReindexDetail;
    bool ragSearchBlock = true, ragKeywordAvailable = true;   // GET /rag/status "search" (absent from older backends)
    bool holdRagWork = false;                      // keep ingest/reindex requests open until the client aborts
    QList<QPointer<QTcpSocket>> heldRagWork;
    QJsonObject ragActivity{{"active",false},{"kind",QJsonValue()},{"name",""},{"phase",""},{"done",0},{"total",0},{"waiting",0}};
    QByteArray ragStatusJson() const {
        const bool bge = ragModel == "BAAI/bge-m3";
        QJsonObject status{{"engine_ready",!missingRuntime},{"model",ragModel},{"documents",ragDocuments},{"chunks",ragChunks},
            {"config",QJsonObject{{"chunk_size",bge?320:512},{"chunk_overlap",bge?40:64},{"top_k",4},{"min_score",0.0},{"model",ragModel},{"truncate_dim",0}}},
            {"embedder",QJsonObject{{"model",ragModel},{"label",bge?"Quality":"Light"},{"max_seq_tokens",bge?1024:256},{"dim",bge?1024:384},
                {"loaded",!bge},{"device",bge?QJsonValue():QJsonValue("cpu")},{"dtype",bge?QJsonValue():QJsonValue("float32")},{"measured_chunks_per_s",QJsonValue()}}},
            {"chunking",QJsonObject{{"chunk_size",bge?320:149},{"chunk_overlap",bge?40:37},{"clamped",!bge},{"max_chunk_size",bge?601:149}}}};
        if (ragSearchBlock) status["search"]=QJsonObject{{"mode",ragKeywordAvailable?"hybrid":"vector"},{"requested_mode","hybrid"},{"keyword_available",ragKeywordAvailable},{"rrf_k",60}};
        return QJsonDocument(status).toJson(QJsonDocument::Compact);
    }
    static QByteArray ragEmbeddersJson() {
        return R"([{"model_id":"sentence-transformers/all-MiniLM-L6-v2","label":"Light","max_seq_tokens":256,"dim":384,"approx_ram_mb":450,"recommended":true,"expected_device":"cpu","reference_hardware":"Apple M1, 8 GB","reference_chunks_per_s":{"cpu":40.0}},)"
               R"({"model_id":"BAAI/bge-m3","label":"Quality","max_seq_tokens":8192,"dim":1024,"approx_ram_mb":3000,"recommended":false,"expected_device":"cpu","reference_hardware":"Apple M1, 8 GB","reference_chunks_per_s":{"cpu":0.2,"gpu":2.0}},)"
               R"({"model_id":"Qwen/Qwen3-Embedding-0.6B","label":"Alternative","max_seq_tokens":32768,"dim":1024,"approx_ram_mb":3000,"recommended":false,"expected_device":"cpu","reference_hardware":"Apple M1, 8 GB","reference_chunks_per_s":{"cpu":0.2,"gpu":2.0}}])";
    }
    Fixture() {
        connect(this,&QTcpServer::newConnection,this,[this]() {
            while (auto *socket = nextPendingConnection()) {
                auto bytes = std::make_shared<QByteArray>();
                connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
                connect(socket,&QTcpSocket::readyRead,this,[this,socket,bytes]() {
                    bytes->append(socket->readAll());
                    const int headerEnd = bytes->indexOf("\r\n\r\n");
                    if (headerEnd < 0 || socket->property("answered").toBool()) return;
                    int length = 0;
                    for (auto line : bytes->left(headerEnd).split('\n'))
                        if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                    if (bytes->size() < headerEnd+4+length) return;
                    socket->setProperty("answered",true);
                    const QString method = QString::fromUtf8(bytes->split(' ').value(0));
                    const QString target = QString::fromUtf8(bytes->split(' ').value(1));
                    const QString path = target.section('?',0,0);
                    QByteArray body = "{}", type = "application/json";
                    int status = 200;
                    QByteArray extraHeaders;
                    if (missingRuntime && path == "/training/capabilities") {
                        body = R"({"training_ready":false,"quantization":false})";
                    } else if (missingRuntime && path == "/inference/chat") {
                        status = 400;
                        extraHeaders = "X-Magnite-Runtime: rag\r\n";
                    } else if (missingRuntime && path == "/inference/load") {
                        status = 409;
                        extraHeaders = "X-Magnite-Runtime: torch-ml\r\n";
                    } else if (path == "/models/sizes") {
                        sizesRequests << target;
                        status = sizesStatus;
                        if (sizesStatus == 200) {
                            QJsonObject sizes;
                            for (const auto &repo : QUrlQuery(target.section('?',1)).allQueryItemValues("repo",QUrl::FullyDecoded))
                                sizes.insert(repo, hubSizes.contains(repo) ? QJsonValue(hubSizes.value(repo)) : QJsonValue());
                            body = QJsonDocument(sizes).toJson(QJsonDocument::Compact);
                        } else body = R"({"detail":"fixture sizes failure"})";
                    }
                    else if (method == "DELETE" && path.startsWith("/models/")) {
                        deleteRequests << path;
                        status = deleteStatus;
                        if (deleteStatus == 204) removedModels << path.mid(8);
                        else if (deleteStatus == 409) body = R"({"detail":"Unload this model before deleting it"})";
                        else if (deleteStatus == 404) body = R"({"detail":"Model not found"})";
                    }
                    else if (path == "/models") body = localModelsJson();
                    else if (path == "/models/search") {
                        searchRequests << target;
                        const QUrlQuery query(target.section('?',1));
                        const int offset = query.queryItemValue("offset").toInt(), limit = query.queryItemValue("limit").toInt();
                        if (searchStatus != 200) { status=searchStatus; body=R"({"detail":"Could not reach the Hugging Face Hub: fixture offline"})"; }
                        else if (emptySearch) body = "[]";
                        else if (hubTotal > 0) {
                            QJsonArray page;
                            const int first = repeatLastOfPrevPage && offset > 0 ? offset-1 : offset;
                            for (int i = first; i < qMin(hubTotal, first+limit); ++i) {
                                const QString repo = QString("studio/hub-model-%1").arg(i,3,10,QChar('0'));
                                page.append(QJsonObject{{"repo_id",repo},{"downloads",1000-i},{"likes",i},{"license","mit"},{"downloaded",downloadedRepos.contains(repo)}});
                            }
                            body = QJsonDocument(page).toJson(QJsonDocument::Compact);
                        }
                        else body = R"([{"repo_id":"studio/example-model","downloads":1200,"likes":32,"license":"apache-2.0"}])";
                    }
                    else if (path == "/models/pull") {
                        if (pullMode == "run") { status=202; body=pullJson(); }
                        else if (pullMode == "conflict") { status=409; body=R"({"detail":"Another download is in progress (org/other). Wait for it or cancel it first."})"; }
                        else { status=400; body=R"({"detail":"Fixture download failure"})"; }
                    }
                    else if (path == "/models/pull/job1") { ++pollCount; body=pullJson(); }
                    else if (path == "/models/pull/job1/cancel") { ++cancelCalls; status=cancelStatus; body=cancelStatus==202?pullJson():QByteArray(R"({"detail":"fixture cancel failure"})"); }
                    else if (path == "/datasets") body = designPreview ? R"([{"id":"fixture-data","name":"support-conversations.jsonl","format":"jsonl","rows":2400}])" : R"([{"id":"fixture-data","name":"Example conversations.jsonl","format":"jsonl","rows":4812}])";
                    else if (path == "/training/telemetry") body=R"({"device":"NVIDIA RTX 3060","kind":"VRAM","accelerator":"CUDA","used_bytes":7838315315,"total_bytes":12884901888,"utilization_percent":94,"temperature_c":68,"power_w":142,"detail":"Synthetic UI fixture only; device-wide readings in production."})";
                    else if (path == "/training/estimate") { trainingEstimateRequest=QJsonDocument::fromJson(bytes->mid(headerEnd+4,length)).object(); body=R"({"memory":{"kind":"VRAM","available_bytes":25769803776},"memory_low_bytes":17179869184,"memory_high_bytes":22548578304,"adapter_bytes":167772160,"steps":1800,"duration_low_seconds":7200,"duration_high_seconds":8400,"assumptions":"Fixture advisory budget"})"; if (designPreview) body=R"({"memory":{"kind":"VRAM","available_bytes":12884901888},"memory_low_bytes":7838315315,"memory_high_bytes":7838315315,"steps":900,"assumptions":"Synthetic screenshot fixture only"})"; }
                    else if (path == "/training/jobs") {
                        auto past=trainingJob(); past["id"]="past-job"; past["name"]="support-tone-v1"; past["status"]="done"; past["created_at"]="2026-11-13T19:02:42Z";
                        auto older=past; older["id"]="older-job"; older["name"]="support-tone-baseline";
                        auto config=older["config"].toObject(); config["rank"]=16; older["config"]=config;
                        older["history"]=QJsonArray{QJsonObject{{"step",4},{"loss",2.4},{"learning_rate",0.0001},{"grad_norm",1.1}}};
                        QJsonArray jobs{past,older};
                        if (designPreview) {
                            past["name"]="support-assistant-v2"; past["loss"]=0.612; older["name"]="support-assistant-v1"; older["loss"]=0.784;
                            if (!pastRunName.isEmpty()) past["name"]=pastRunName;
                            auto writing=past; writing["id"]="writing-job"; writing["name"]="writing-style-v1"; writing["base_model"]="SmolLM2-1.7B"; writing["loss"]=0.559;
                            jobs=QJsonArray{trainingJob(),past,older,writing};
                        } else if (serveActiveTraining || includeSubmittedTraining) jobs.append(trainingJob());
                        if (emptyTrainingJobs) jobs={};
                        body=QJsonDocument(jobs).toJson();
                    }
                    else if (path == "/training/start") { trainingRequest=QJsonDocument::fromJson(bytes->mid(headerEnd+4,length)).object(); ++starts; if (!failTraining) includeSubmittedTraining=true; status=failTraining?400:202; body=failTraining?R"({"detail":"Fixture training failure"})":R"({"id":"fixture-job"})"; }
                    else if (path.startsWith("/training/cancel/")) { ++trainingCancels; if (!deferTrainingCancellation) trainingState="cancelled"; }
                    else if (path.startsWith("/training/status/")) { status=trainingStatusCode; body=QJsonDocument(trainingJob()).toJson(); }
                    else if (path == "/held-other") {
                        if (holdOther) { heldOtherSocket = socket; return; }
                    }
                    else if (path == "/inference/compact") {
                        const QByteArray requestBody = bytes->mid(headerEnd+4);
                        compactRequests << QString::fromUtf8(requestBody);
                        if (holdCompact) { heldCompactSocket = socket; return; }
                        status = compactStatus;
                        if (compactStatus != 200) body = R"({"detail":"fixture compact failure"})";
                        else {
                            const QString previous = QJsonDocument::fromJson(requestBody).object().value("previous_summary").toString();
                            body = QJsonDocument(QJsonObject{{"summary",compactMethod=="summary"?QString("The user asked about X."):previous},
                                {"covered",compactCovered},{"method",compactMethod}}).toJson(QJsonDocument::Compact);
                        }
                    }
                    else if (path == "/inference/context-usage") {
                        const QByteArray requestBody = bytes->mid(headerEnd+4);
                        usageRequests << QString::fromUtf8(requestBody);
                        status = usageStatus;
                        if (usageStatus != 200) body = R"({"detail":"No inference engine loaded. Load a model first."})";
                        else {
                            const int reserved = QJsonDocument::fromJson(requestBody).object().value("max_tokens").toInt(256);
                            body = QJsonDocument(QJsonObject{{"used",usageUsed},{"reserved",reserved},{"limit",usageLimit},
                                {"fill",double(usageUsed+reserved)/usageLimit},{"exact",true}}).toJson(QJsonDocument::Compact);
                            if (holdUsageOnce) {
                                holdUsageOnce = false; heldUsageSocket = socket; heldUsageBody = body;
                                return;
                            }
                        }
                    }
                    else if (path == "/inference/status" || path == "/inference/load") {
                        if (path == "/inference/load") inferenceLoaded = true;
                        body = inferenceLoaded
                            ? R"({"engine":{"name":"torch","description":"Local · torch"},"loaded_model":"studio/sample-model","active_adapter_id":"fixture-adapter","active_adapter":"Support assistant"})"
                            : R"({"engine":null,"loaded_model":null})";
                    }
                    else if (path == "/inference/unload") {
                        status = unloadStatus;
                        if (status == 200) inferenceLoaded = false;
                        body = status == 200 ? R"({"status":"unloaded"})" : R"({"detail":"Model is busy"})";
                    }
                    else if (path == "/inference/chat") {
                        chatRequests << QString::fromUtf8(bytes->mid(headerEnd+4));
                        if (chatStatus != 200) { status=chatStatus; body=R"({"detail":"fixture chat failure"})"; }
                        else {
                            type="text/event-stream";
                            body=chatEmpty?QByteArray():"data: "+QJsonDocument(QJsonObject{{"delta",chatReply}}).toJson(QJsonDocument::Compact)+"\n\n";
                            if (holdChat) {
                                chatSocket=socket;
                                socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"+body);
                                return;
                            }
                            body+=chatFinish.isEmpty()?QByteArray("data: {\"done\":true}\n\n"):"data: {\"done\":true,\"finish_reason\":\""+chatFinish.toUtf8()+"\"}\n\n";
                        }
                    }
                    else if (path == "/system/info") body=R"({"version":"v0.1-preview","system":"Fixture OS","architecture":"test","python":"3.12","engines":{"llama.cpp":"test","vLLM":null,"torch":null,"PEFT":null},"device":{"device":"Fixture CPU","kind":"RAM","total_bytes":17179869184,"accelerator":"SYSTEM"}})";
                    else if (path == "/system/gpu") body=R"({"card":{"name":"AMD Radeon RX 7800 XT","vendor":"amd","total_bytes":17179869184},"llama":"vulkan","use_gpu":true,"restart_needed":false,"training":null})";
                    else if (path == "/system/packages/install" && method == "GET") body=QJsonDocument(QJsonObject{{"id",!runningPackage.isEmpty()?QJsonValue(runningPackage):QJsonValue()},{"state",!runningPackage.isEmpty()?"running":"idle"},{"log_tail",""}}).toJson();
                    else if (path == "/system/packages/torch/install" && method == "POST") { runningPackage="torch"; status=202; body=R"({"id":"torch","state":"running","log_tail":""})"; }
                    else if (path == "/system/packages/install/cancel" && method == "POST") { runningPackage.clear(); body=R"({"cancelled":true})"; }
                    else if (path == "/system/bundles/torch-cuda/install" && method == "POST") { runningPackage="torch-cuda"; status=202; body=R"({"id":"torch-cuda","state":"running","log_tail":""})"; }
                    else if (path == "/system/bundles/rag/install" && method == "POST") { runningPackage="rag"; status=202; body=R"({"id":"rag","state":"running","log_tail":""})"; }
                    else if (path == "/system/capabilities") body=R"({"cpu":{"name":"Test CPU"},"memory":{"totalBytes":17179869184},"disk":{"appHomeFreeBytes":64424509440},"gpus":[{"name":"Test GPU","vramBytes":8589934592}],"engines":{"llamacpp":{"backend":"vulkan","use_gpu":true,"available":true,"card":{"name":"Test GPU"}},"torch":{"build":"cpu"}},"recommendations":[{"id":"rag","recommended":true}],"bundles":[{"id":"rag","label":"Knowledge","bundle":true,"state":"missing","size_hint":"3 GB","installable":true},{"id":"torch-cuda","label":"NVIDIA PyTorch acceleration","bundle":true,"state":"missing","size_hint":"3 GB","installable":true}],"packages":[{"id":"llama.cpp","label":"llama.cpp","role":"Chat engine for GGUF models","installed_version":"0.3.35","state":"installed","reason":null,"size_hint":"May compile on install","installable":false},{"id":"vLLM","label":"vLLM","role":"High-throughput GPU model server","installed_version":null,"state":"unsupported","reason":"Not available on macOS","size_hint":"Several GB","installable":false},{"id":"torch","label":"PyTorch","role":"Training, adapters and Transformers inference","installed_version":null,"state":"missing","reason":null,"size_hint":"Large download, from 200 MB to several GB","installable":true},{"id":"PEFT","label":"PEFT","role":"LoRA adapters for Transformers models","installed_version":null,"state":"blocked","reason":"Needs PyTorch first","size_hint":"Small, but pulls in PyTorch dependencies","installable":false}]})";
                    else if (path == "/system/huggingface" || path == "/system/huggingface/token") {
                        if (method == "PUT") hubSignedIn = true;
                        else if (method == "DELETE") hubSignedIn = false;
                        body = hubSignedIn ? R"({"status":"signed_in","source":"app","name":"fixture-user","role":"read","detail":null})"
                                           : R"({"status":"signed_out","source":null,"name":null,"role":null,"detail":null})";
                    }
                    else if (path == "/system/storage") body=R"({"data_directory":"/fixture/magnite","model_cache":"/fixture/model-cache","workspace":{"bytes":820000000,"complete":true},"models":{"bytes":17800000000,"complete":false},"free_bytes":80000000000,"disk_total_bytes":245000000000,"cache_on_data_volume":true,"combined_locations":false})";
                    else if (path == "/system/logs") body=R"({"text":"Runtime ready\nNo model loaded","truncated":false})";
                    else if (path == "/adapters") body=R"([{"id":"fixture-adapter","training_job_id":"fixture-job","name":"Support assistant","base_model":"studio/sample-model","rank":8,"method":"lora","size_mb":8.5,"trained_at":"2026-09-30T10:00:00Z"},{"id":"fixture-adapter-2","name":"A long adapter name that should remain readable in a compact window","base_model":"studio/another-model","rank":16,"method":"lora","size_mb":12.3}])";
                    else if (path == "/rag/documents" && method == "POST") {
                        ++ragIngests;
                        if (holdRagWork) { heldRagWork << socket; return; }
                        status=201; body=R"({"id":"doc-3","name":"added","kind":"txt","chunks":3})";
                    }
                    else if (path == "/storage/scan" && method == "GET") body=R"({"running":false,"places":[{"key":"ollama","label":"Ollama","path":"/home/u/.ollama/models"}],"linked":[{"id":"lnk-model","kind":"model","name":"mistral-7b-instruct","place":"ollama","path":"/home/u/.ollama/models/mistral"}],"leftovers":[{"id":"left-1","kind":"unfinished","label":"phi-3-mini","repo":"microsoft/phi-3-mini","path":"/home/u/.cache/huggingface/hub/models--microsoft--phi-3-mini","bytes":1900000000},{"id":"left-win","kind":"unfinished","label":"qwen-win","repo":"","path":"C:\\Users\\u\\.cache\\huggingface\\hub\\models--qwen--qwen-win","bytes":1000}],"needs_setup":[]})";
                    else if (path == "/datasets/fixture-data/preview") body=R"({"rows":[{"messages":[{"role":"user","content":"How do I reset my password?"}]}]})";
                    else if (method == "DELETE" && (path.startsWith("/datasets/") || path.startsWith("/adapters/"))) status=204;
                    else if (path == "/inference/adapter" && method == "POST") body=R"({"active_adapter_id":"fixture-adapter-2","active_adapter":"A long adapter name"})";
                    else if (path == "/rag/activity") { ++ragActivityRequests; body=QJsonDocument(ragActivity).toJson(QJsonDocument::Compact); }
                    else if (path == "/rag/documents") body=R"([{"id":"doc-1","name":"Project guide.md","path":"/documents/research/project-guide.md","kind":"md","chunks":24},{"id":"doc-2","name":"<b>literal filename</b>.txt","path":"/documents/a-very-long-folder-name/another-long-folder-for-layout-review/meeting-notes.txt","kind":"txt","chunks":12}])";
                    else if (path == "/rag/status") { ++ragStatusRequests; body=ragStatusJson(); }
                    else if (path == "/rag/embedders") body=ragEmbeddersJson();
                    else if (path == "/rag/config" && method == "POST") {
                        const QJsonObject request=QJsonDocument::fromJson(bytes->mid(headerEnd+4,length)).object();
                        ragConfigRequests << QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact));
                        status=ragConfigStatus;
                        if (status!=200) body=R"({"detail":"Chunk overlap must be smaller than chunk size"})";
                        else if (request.contains("model")) ragModel=request["model"].toString();
                    }
                    else if (path == "/rag/config") body=R"({"chunk_size":512,"chunk_overlap":64,"top_k":4})";
                    else if (path == "/rag/reindex") {
                        const QJsonObject request=QJsonDocument::fromJson(bytes->mid(headerEnd+4,length)).object();
                        ragReindexRequests << request["model"].toString();
                        if (holdRagWork) { heldRagWork << socket; return; }
                        status=ragReindexStatus;
                        if (status==200) ragModel=request["model"].toString();
                        else body=QJsonDocument(QJsonObject{{"detail",ragReindexDetail}}).toJson(QJsonDocument::Compact);
                    }
                    else if (path == "/rag/query") { status=failQuery?500:200; body=failQuery?R"({"detail":"Fixture query failure"})":R"({"results":[{"score":0.92,"document_name":"Project guide.md","index":0,"text":"Magnite keeps the training and inference workflows in your local workspace."}]})"; }
                    else if (path == "/rag/clear") { ++clears; status=204; }
                    else if (path == "/export-ok") { body="test-archive-payload"; type="application/zip"; }
                    else if (path == "/export-fail") { status=500; body="fixture error"; }
                    socket->write("HTTP/1.1 "+QByteArray::number(status)+" Fixture\r\n"+extraHeaders+"Content-Type: "+type+"\r\nContent-Length: "+QByteArray::number(body.size())+"\r\nConnection: close\r\n\r\n"+body);
                    socket->disconnectFromHost();
                });
            }
        });
    }
};
}

namespace {
int runSmoothWheelChecks() {
    int failures = 0;
    auto check = [&failures](bool ok, const QString &message) {
        if (!ok) ++failures;
        fprintf(stderr, "[smoothwheel] %s: %s\n", ok ? "ok" : "FAIL", qUtf8Printable(message));
    };
    SmoothWheel::install();
    QSettings().setValue("appearance/studio3ReducedMotion", false);
    QWidget window;
    window.resize(400, 300);
    auto *layout = new QVBoxLayout(&window);
    auto *outer = new QScrollArea(&window);
    outer->setWidgetResizable(true);
    layout->addWidget(outer);
    auto *page = new QWidget;
    auto *pageLayout = new QVBoxLayout(page);
    auto *inner = new QScrollArea(page);
    inner->setFixedHeight(120);
    inner->setWidgetResizable(true);
    auto *innerBody = new QWidget;
    innerBody->setMinimumHeight(600);
    inner->setWidget(innerBody);
    pageLayout->addWidget(inner);
    auto *filler = new QWidget(page);
    filler->setMinimumHeight(1200);
    pageLayout->addWidget(filler);
    outer->setWidget(page);
    window.show();
    pump(120);
    auto send = [](QWidget *target, int angle) {
        QWheelEvent wheel(QPointF(20, 20), target->mapToGlobal(QPoint(20, 20)), QPoint(), QPoint(0, angle),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(target, &wheel);
    };
    QScrollBar *innerBar = inner->verticalScrollBar(), *outerBar = outer->verticalScrollBar();
    const int notch = QApplication::wheelScrollLines() * innerBar->singleStep();
    send(inner->viewport(), -120);
    check(innerBar->value() < notch, "one notch glides instead of jumping");
    pump(500);
    check(innerBar->value() == notch, QString("a notch travels Qt's usual distance (%1 of %2)").arg(innerBar->value()).arg(notch));
    check(outerBar->value() == 0, "an inner area that can scroll keeps the wheel");
    send(inner->viewport(), -120); send(inner->viewport(), -120); send(inner->viewport(), -120);
    pump(600);
    check(innerBar->value() == qMin(4 * notch, innerBar->maximum()), "rapid notches add up");
    innerBar->setValue(innerBar->maximum());
    {   // Qt propagates real (spontaneous) wheel events upward only when they stay unaccepted.
        QWheelEvent atLimit(QPointF(20, 20), inner->viewport()->mapToGlobal(QPoint(20, 20)), QPoint(), QPoint(0, -120),
                            Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(inner->viewport(), &atLimit);
        check(!atLimit.isAccepted(), "at its limit an inner area leaves the wheel for the page");
    }
    send(outer->viewport(), -120);
    pump(600);
    check(outerBar->value() > 0, "the page glides with the wheel");
    const int before = outerBar->value();
    QWheelEvent pad(QPointF(20, 20), outer->viewport()->mapToGlobal(QPoint(20, 20)), QPoint(0, -30), QPoint(0, -30),
                    Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
    QApplication::sendEvent(outer->viewport(), &pad);
    check(outerBar->value() != before, "touchpad pixel scrolling is applied directly");
    QSettings().setValue("appearance/studio3ReducedMotion", true);
    outerBar->setValue(0);
    send(outer->viewport(), -120);
    check(outerBar->value() == QApplication::wheelScrollLines() * outerBar->singleStep(), "Reduce motion scrolls instantly");
    QSettings().setValue("appearance/studio3ReducedMotion", false);
    fprintf(stderr, "[smoothwheel] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}
}

namespace {
int runThemeFadeChecks() {
    int failures = 0;
    auto check = [&failures](bool ok, const QString &message) {
        if (!ok) ++failures;
        fprintf(stderr, "[themefade] %s: %s\n", ok ? "ok" : "FAIL", qUtf8Printable(message));
    };
    QSettings().setValue("appearance/studio3ReducedMotion", false);
    Theme::setDark(true);
    QWidget window;
    window.resize(420, 300);
    auto *layout = new QVBoxLayout(&window);
    layout->addWidget(new QLabel("Theme sample", &window));
    window.show();
    pump(120);
    auto fade = [&window] { return window.findChild<QWidget *>("themeCrossfade", Qt::FindDirectChildrenOnly); };
    Theme::setDark(false, true);
    check(!Theme::isDark(), "the new theme is applied at once underneath");
    check(fade() && fade()->isVisible() && fade()->geometry() == window.rect(), "a still of the old theme covers the window");
    pump(Theme::motionThemeMs() / 2);
    check(fade() != nullptr, "the old theme is still fading halfway through");
    pump(Theme::motionThemeMs() + 200);
    check(fade() == nullptr, "the still is removed when the fade ends");
    Theme::setDark(true, true);
    pump(60);
    Theme::setDark(false, true);
    check(window.findChildren<QWidget *>("themeCrossfade", Qt::FindDirectChildrenOnly).size() == 1,
          "switching again mid-fade keeps a single still");
    pump(Theme::motionThemeMs() + 200);
    Theme::setDark(true);
    check(fade() == nullptr, "switches without animation stay instant");
    QSettings().setValue("appearance/studio3ReducedMotion", true);
    Theme::setDark(false, true);
    check(fade() == nullptr && !Theme::isDark(), "Reduce motion switches instantly");
    QSettings().setValue("appearance/studio3ReducedMotion", false);
    Theme::setDark(false, true);
    check(fade() == nullptr, "re-applying the same theme does not animate");
    check(SystemAppearance::fromColorScheme(1) == std::optional<bool>(true) &&
              SystemAppearance::fromColorScheme(2) == std::optional<bool>(false) &&
              !SystemAppearance::fromColorScheme(0).has_value() && !SystemAppearance::fromColorScheme(7).has_value(),
          "portal color-scheme: 1 is dark, 2 is light, anything else defers to Qt");
    const auto portal = SystemAppearance::instance()->prefersDark();
    fprintf(stderr, "[themefade] info: this desktop's portal preference: %s\n",
            portal ? (*portal ? "dark" : "light") : "none");
    fprintf(stderr, "[themefade] %s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}
}

// Home on its own, with a fixture AppState: what it shows for each model state and for the work that applies.
// True when nothing draws a line around `w`: just inside its top and left edges the colour is the one a little further in.
// Grabbed from the parent, so antialiased edges are blended over what is behind them.
bool withoutOutline(QWidget *w) {
    if (!w || !w->parentWidget()) return false;
    const QImage image=w->parentWidget()->grab(w->geometry()).toImage(); const qreal dpr=image.devicePixelRatio();
    const auto similar=[](const QColor &a,const QColor &b) { return qAbs(a.red()-b.red())+qAbs(a.green()-b.green())+qAbs(a.blue()-b.blue())<=24; };
    const auto at=[&](qreal x,qreal y) { return image.pixelColor(qBound(0,int(x*dpr),image.width()-1),qBound(0,int(y*dpr),image.height()-1)); };
    const QColor outsideTop=at(w->width()/2.0,0), inside=at(w->width()/2.0,4), insideLeft=at(4,w->height()/2.0);
    // Each of the first two rows/columns must be the fill or a blend towards what is outside, never a third colour.
    const auto edgeOk=[&](const QColor &edge,const QColor &fill) {
        const QColor behind=w->parentWidget()->grab().toImage().pixelColor(int(qMax(0,w->x()-3)*dpr),int(qMax(0,w->y()-3)*dpr));
        const auto within=[](int v,int a,int b) { return v>=qMin(a,b)-10 && v<=qMax(a,b)+10; };
        return similar(edge,fill) || (within(edge.red(),fill.red(),behind.red()) && within(edge.green(),fill.green(),behind.green()) && within(edge.blue(),fill.blue(),behind.blue()));
    };
    return edgeOk(outsideTop,inside) && edgeOk(at(w->width()/2.0,1.2),inside) && edgeOk(at(0,w->height()/2.0),insideLeft) && edgeOk(at(1.2,w->height()/2.0),insideLeft);
}

int runHomeChecks(const QString &captures) {
    int failures=0;
    auto check = [&failures](bool pass,const QString &message) {
        if (!pass) ++failures;
        fprintf(stderr,"[ui-check] %s %s\n",pass?"ok:":"FAIL:",qUtf8Printable(message));
    };
    {
        // Home: greeting, prompt by model state, Continue cards only where they apply, this machine, activity.
        AppState state; state.setBackend(AppState::Backend::Ready);
        QTemporaryDir homeData; ChatStore homeChats(homeData.path()+"/chats");
        HomePanel home(nullptr,&state); home.setChatStore(&homeChats);
        home.setHourProviderForTest([] { return 14; });
        home.resize(1180,820); home.show(); pump(40);
        auto *continueSection=home.findChild<QWidget *>("homeContinue");
        auto *activitySection=home.findChild<QWidget *>("homeActivity");
        check(home.objectName()=="homePanel" && home.continueCards().isEmpty() && continueSection && !continueSection->isVisibleTo(&home) &&
              activitySection && !activitySection->isVisibleTo(&home),
              "with no chats, runs or downloads Home shows no Continue cards and no activity: "+home.continueCards().join(","));
        if (!captures.isEmpty()) { QDir().mkpath(captures); home.grab().save(QDir(captures).filePath("home-empty.png")); }
        const QString name=Greeting::userName();
        check(home.greetingText()==Greeting::variants(14,name).first() && home.findChild<QLabel *>("homeGreeting") &&
              home.findChild<QLabel *>("homeGreeting")->text()==home.greetingText(),
              "Home greets by the time of day and the profile name: "+home.greetingText());
        check(home.summaryText()=="No model is loaded.","an idle Home says no model is loaded: "+home.summaryText());

        auto *prompt=home.findChild<QLineEdit *>("homePrompt");
        auto *load=home.findChild<QPushButton *>("homeLoadModel");
        QStringList loads; QObject::connect(&home,&HomePanel::loadModelRequested,[&loads](const QString &id) { loads << id; });
        if (load) load->click();
        check(prompt && prompt->placeholderText()=="Choose a model to start" && !prompt->isEnabled() && load && load->isVisibleTo(&home) &&
              load->text()=="Choose a model" && loads==QStringList{""} && home.findChild<QPushButton *>("homeSend") &&
              home.findChild<QPushButton *>("homeSend")->isVisibleTo(&home) && !home.findChild<QPushButton *>("homeSend")->isEnabled(),
              "with no model loaded the prompt asks to choose one and offers the picker");
        home.setLastModel("qwen3-0.6b-gguf","Qwen3-0.6B"); pump(20);
        loads.clear(); if (load) load->click();
        check(load && load->text()=="Load Qwen3-0.6B" && loads==QStringList{"qwen3-0.6b-gguf"},"with a remembered model Home offers to load it");

        state.modelLoading("Qwen3-0.6B"); pump(20);
        auto *loading=home.findChild<BusyMessage *>("homeLoading");
        check(loading && loading->isVisibleTo(&home) && loading->text()=="Loading Qwen3-0.6B…" && prompt && !prompt->isVisibleTo(&home) &&
              load && !load->isVisibleTo(&home),
              "while a model loads the prompt shows the busy dots and names the model");

        state.modelLoaded({"Qwen3-0.6B","llama.cpp","",943718400}); pump(20);
        QStringList sent; QObject::connect(&home,&HomePanel::promptSubmitted,[&sent](const QString &text,bool tool) { sent << (tool ? "tool:"+text : text); });
        if (prompt) { prompt->setFocus(); prompt->setText("hello"); key(prompt,Qt::Key_Return); }
        check(prompt && prompt->isVisibleTo(&home) && prompt->isEnabled() && prompt->placeholderText()=="Ask Qwen3-0.6B anything. Enter starts a new chat." &&
              sent==QStringList{"hello"} && prompt->text().isEmpty(),
              "with a model loaded Enter in the prompt starts a chat with that text: "+sent.join("|"));
        if (prompt) key(prompt,Qt::Key_Return);
        check(sent.size()==1,"an empty prompt starts nothing");
        {
            QPushButton *chatMode=nullptr,*toolMode=nullptr;
            for (auto *b : home.findChildren<QPushButton *>("homeMode")) (b->text()=="Tool mode" ? toolMode : chatMode)=b;
            const bool chatFirst=chatMode && chatMode->isChecked() && toolMode && !toolMode->isChecked();
            if (toolMode) toolMode->click();
            if (prompt) { prompt->setText("list my files"); key(prompt,Qt::Key_Return); }
            if (chatMode) chatMode->click();
            check(chatFirst && sent.size()==2 && sent.last()=="tool:list my files",
                  "the prompt starts a chat, or a Tool mode task when Tool mode is chosen: "+sent.join("|"));
        }
        check(home.summaryText()=="Qwen3-0.6B is loaded.","Home's summary names the loaded model: "+home.summaryText());
        {
            // H11: with a model loaded the send button is the accent colour, even before anything is typed.
            auto *send=home.findChild<QPushButton *>("homeSend");
            if (prompt) prompt->clear();
            pump(20);
            const QImage img=send ? send->grab().toImage() : QImage();
            const QColor fill=img.isNull() ? QColor() : img.pixelColor(int(3*img.devicePixelRatio()),img.height()/2), accent(Theme::accentPrimary());
            check(send && send->isEnabled() && qAbs(fill.red()-accent.red())+qAbs(fill.green()-accent.green())+qAbs(fill.blue()-accent.blue())<=24,
                  "H11: the send button is orange while a model is loaded: "+fill.name());
            // H12: a + before the Chat / Tool switch adds files.
            auto *attach=home.findChild<QPushButton *>("homeAttach");
            QPushButton *chatModeButton=nullptr; for (auto *b : home.findChildren<QPushButton *>("homeMode")) if (b->text()=="Chat") chatModeButton=b;
            int attaches=0; auto c=QObject::connect(&home,&HomePanel::attachRequested,[&attaches] { ++attaches; });
            if (attach) attach->click();
            QObject::disconnect(c);
            check(attach && chatModeButton && attach->isVisibleTo(&home) && attach->mapTo(&home,QPoint(0,0)).x()<chatModeButton->mapTo(&home,QPoint(0,0)).x() &&
                  attaches==1 && !attach->icon().isNull(),"H12: a + before the Chat / Tool switch asks to add files");
            // H13: the actions are filled, with no outline, and have accent icons.
            bool plain=true; int actionsSeen=0;
            for (auto *b : home.findChildren<QPushButton *>("homeAction")) {
                ++actionsSeen;
                const QImage icon=b->icon().pixmap(16,16).toImage(); QColor ink;
                for (int y=0;y<icon.height() && !ink.isValid();++y) for (int x=0;x<icon.width();++x) if (icon.pixelColor(x,y).alpha()>200) { ink=icon.pixelColor(x,y); break; }
                plain&=withoutOutline(b) && !b->isFlat() && ink.isValid() &&
                          qAbs(ink.red()-accent.red())+qAbs(ink.green()-accent.green())+qAbs(ink.blue()-accent.blue())<=24;
            }
            check(actionsSeen==3 && plain,"H13: the three actions are filled buttons with orange icons and no outline");
        }

        state.modelFailed("Qwen2.5-7B","not enough GPU memory"); pump(20);
        loads.clear(); if (load) load->click();
        check(prompt && !prompt->isEnabled() && prompt->placeholderText().contains("Qwen2.5-7B") && load && load->text()=="Choose another model" &&
              loads==QStringList{""} && home.findChild<QLabel *>("homePromptError") && home.findChild<QLabel *>("homePromptError")->text().contains("not enough GPU memory"),
              "a failed load explains itself on Home and offers another model");
        state.modelLoaded({"Qwen3-0.6B","llama.cpp","",943718400});

        // Continue: each card only when its work exists, in a fixed order.
        state.upsertActivity({"training:r1","training","support-tone-v2","step 42/100",42}); pump(20);
        check(home.continueCards()==QStringList{"training"} && continueSection && continueSection->isVisibleTo(&home),
              "an active training run is the only Continue card: "+home.continueCards().join(","));
        ChatTree tree; auto at=tree.addChild(ChatTree::kRoot,"user","Summarise the release notes");
        tree.addChild(at,"assistant","Here is a shorter version that keeps the three breaking changes at the top.");
        const QString chatId=homeChats.create(); homeChats.save(chatId,tree); pump(20);
        state.upsertActivity({"dl:x","download","Llama-3.2-3B-Instruct","Running",61}); pump(20);
        home.setBlueprintRuns(QJsonArray{QJsonObject{{"id","run-29"},{"name","Invoice sorter"},{"status","completed"},{"created",QDateTime::currentMSecsSinceEpoch()}}}); pump(20);
        check(home.continueCards()==QStringList{"training","chat","download","blueprint"},
              "Continue lists training, the last chat, the download and the last blueprint run: "+home.continueCards().join(","));
        pump(40);
        QStringList squeezed;
        for (auto *card : home.findChildren<QPushButton *>("homeCard")) {
            auto *title=card->findChild<QLabel *>("homeCardTitle");
            if (!card->isVisibleTo(&home) || !title || !title->isVisibleTo(card) || card->height()<card->layout()->minimumSize().height())
                squeezed << card->property("card").toString()+QString(" %1px").arg(card->height());
        }
        check(squeezed.isEmpty(),"every Continue card shows its whole content, a card added later too: "+squeezed.join(", "));
        check(home.summaryText()=="Qwen3-0.6B is loaded. 1 run is training and 1 model is downloading.",
              "Home's summary counts the work under way: "+home.summaryText());
        QString openedRun,openedChat,openedBlueprint; int downloadsOpened=0;
        QObject::connect(&home,&HomePanel::openRunRequested,[&openedRun](const QString &id) { openedRun=id; });
        QObject::connect(&home,&HomePanel::openChatRequested,[&openedChat](const QString &id) { openedChat=id; });
        QObject::connect(&home,&HomePanel::openBlueprintRunRequested,[&openedBlueprint](const QString &id) { openedBlueprint=id; });
        QObject::connect(&home,&HomePanel::openDownloadsRequested,[&downloadsOpened] { ++downloadsOpened; });
        home.setBlueprintRuns(QJsonArray{QJsonObject{{"id","run-29"},{"name","Read invoices"},{"project","Invoice sorter"},{"status","waiting"},{"created",QDateTime::currentMSecsSinceEpoch()}}}); pump(20);
        for (auto *card : home.findChildren<QPushButton *>("homeCard")) {
            if (card->property("card")!="blueprint") continue;
            const auto footer=card->findChild<QLabel *>("homeCardFooter")->accessibleName();
            check(footer=="Invoice sorter · "+BlueprintPreview::statusLabel("waiting"),"the blueprint run card names its project and state: "+footer);
        }
        for (auto *card : home.findChildren<QPushButton *>("homeCard")) card->click();
        check(openedRun=="r1" && openedChat==chatId && openedBlueprint=="run-29" && downloadsOpened==1,
              "each Continue card opens its own place");
        {
            home.setTrainingJob(QJsonObject{{"id","r1"},{"loss",1.26},{"current_step",42},{"total_steps",100},{"config",QJsonObject{{"rank",8}}},
                {"started_at",QDateTime::currentDateTimeUtc().addSecs(-63).toString(Qt::ISODate)},
                {"history",QJsonArray{QJsonObject{{"step",10},{"loss",2.1},{"eval_loss",2.2}},QJsonObject{{"step",42},{"loss",1.26},{"eval_loss",1.35}}}}});
            home.setDownloadDetail(QJsonObject{{"id","dl:x"},{"bytes_done",1.2e9},{"bytes_total",2.0e9},{"bytes_per_second",4e6},{"file","Llama-3.2-3B-Instruct-Q4_K_M.gguf"},{"eta_seconds",180}});
            pump(20);
            QString trainingFooter,downloadFooter,downloadMeta,chatFooter,trainingMeta,trainingHtml,downloadHtml; bool chart=false,dot=false;
            for (auto *card : home.findChildren<QPushButton *>("homeCard")) {
                const auto footer=card->findChild<QLabel *>("homeCardFooter");
                const QString which=card->property("card").toString();
                if (which=="training") {
                    trainingFooter=footer->accessibleName(); trainingHtml=footer->text(); trainingMeta=card->findChild<QLabel *>("homeCardMeta")->text();
                    chart=card->findChild<QWidget *>("homeLossChart") && card->findChild<QWidget *>("homeLossChart")->isVisibleTo(card);
                    const QImage icon=card->findChild<QLabel *>("homeCardIcon")->pixmap().toImage();
                    const QColor mid=icon.pixelColor(icon.width()/2,icon.height()/2), green(Theme::statusSuccess());
                    dot=qAbs(mid.red()-green.red())+qAbs(mid.green()-green.green())+qAbs(mid.blue()-green.blue())<=30 && icon.pixelColor(1,1).alpha()==0;
                }
                if (which=="download") { downloadFooter=footer->accessibleName(); downloadHtml=footer->text(); downloadMeta=card->findChild<QLabel *>("homeCardMeta")->text(); }
                if (which=="chat") chatFooter=footer->accessibleName();
            }
            const QString mono=Theme::monoFont();
            check(chart && trainingFooter=="Loss 1.26 · Step 42/100 · LoRA r8" && trainingHtml.contains(mono) && trainingHtml.contains(">1.26<") &&
                  trainingHtml.contains(">42/100<"),"H5: the training card draws its loss and reads loss, step and rank, numbers in mono: "+trainingFooter);
            int evalPoints=0;
            for (auto *card : home.findChildren<QPushButton *>("homeCard"))
                if (card->property("card")=="training") evalPoints=card->findChild<QWidget *>("homeLossChart")->property("evalPoints").toInt();
            check(evalPoints==2,"H5: the sparkline also draws the validation loss");
            check(QRegularExpression("^1m 2[6-9]s left$").match(trainingMeta).hasMatch() && dot,"H5: the training card's meta is the time left and a green dot marks it live: "+trainingMeta);
            check(downloadFooter=="1.2 / 2.0 GB · Q4_K_M · ~3 min" && downloadHtml.contains(">1.2 / 2.0 GB<") && downloadHtml.contains(mono) &&
                  downloadMeta=="4.0 MB/s","H7: the download card reads mono bytes, the quant and time left, with its speed: "+downloadFooter+" | "+downloadMeta);
            check(chatFooter=="2 messages","H6: the conversation card counts its messages: "+chatFooter);
            home.setTrainingJob(QJsonObject{{"id","r1"},{"loss",1.26},{"current_step",0},{"total_steps",100}}); pump(20);
            for (auto *card : home.findChildren<QPushButton *>("homeCard"))
                if (card->property("card")=="training") trainingMeta=card->findChild<QLabel *>("homeCardMeta")->text();
            check(trainingMeta=="42%","H5: with no time estimate yet the training card shows its percent: "+trainingMeta);
        }
        bool cardsReadable=true;
        for (auto *card : home.findChildren<QPushButton *>("homeCard"))
            cardsReadable=cardsReadable && card->focusPolicy()!=Qt::NoFocus && !card->accessibleName().isEmpty();
        check(cardsReadable,"Continue cards are keyboard buttons with accessible names");
        const QString longRun="a-very-long-training-run-name-for-the-support-tone-adapter-v2-final-final";
        state.upsertActivity({"training:r1","training",longRun,"step 42/100",42}); pump(40);
        QLabel *runTitle=nullptr;
        for (auto *card : home.findChildren<QPushButton *>("homeCard"))
            if (card->property("card")=="training") runTitle=card->findChild<QLabel *>("homeCardTitle");
        check(runTitle && runTitle->text().contains(QChar(0x2026)) && runTitle->toolTip()==longRun && TextFit::clippedText(&home).isEmpty(),
              "a long run name elides on its card and keeps the full name in the tooltip: "+TextFit::clippedText(&home).join("; "));
        state.removeActivity("training:r1"); state.removeActivity("dl:x"); home.setBlueprintRuns({}); pump(20);
        check(home.continueCards()==QStringList{"chat"},"finished work leaves Continue: "+home.continueCards().join(","));
        state.upsertActivity({"dl:x","download","Llama-3.2-3B-Instruct","Running",61}); pump(40);
        {
            QList<int> widths; for (auto *card : home.findChildren<QPushButton *>("homeCard")) widths << card->width();
            const int row=continueSection ? continueSection->width() : 0;
            check(widths.size()==2 && qAbs(widths[0]-widths[1])<=1 && widths[0]>row*0.28 && widths[0]<row*0.36,
                  QString("H3: Continue is a fixed three-column grid; two cards keep a column each: %1 of %2px").arg(widths.value(0)).arg(row));
            state.removeActivity("dl:x"); pump(40);
            widths.clear(); for (auto *card : home.findChildren<QPushButton *>("homeCard")) widths << card->width();
            check(widths.size()==1 && widths[0]<row*0.36,QString("H3: a single Continue card keeps one column's width: %1 of %2px").arg(widths.value(0)).arg(row));
        }
        state.removeActivity("dl:x"); pump(20);

        // Actions.
        int runs=0,finds=0,blueprints=0;
        QObject::connect(&home,&HomePanel::newRunRequested,[&runs] { ++runs; });
        QObject::connect(&home,&HomePanel::findModelRequested,[&finds] { ++finds; });
        QObject::connect(&home,&HomePanel::newBlueprintProjectRequested,[&blueprints] { ++blueprints; });
        QStringList actionLabels;
        if (auto *actions=home.findChild<QWidget *>("homeActions"))
            for (auto *button : actions->findChildren<QPushButton *>()) { actionLabels << button->text(); button->click(); }
        check(actionLabels==QStringList{"New training run","Find a model","New blueprint project"} && runs==1 && finds==1 && blueprints==1,
              "Home offers New training run, Find a model and New blueprint project: "+actionLabels.join(", "));

        // This machine and recent activity.
        auto *machine=home.findChild<QWidget *>("homeMachine");
        const bool machineHiddenFirst=machine && !machine->isVisibleTo(&home);
        home.applyStats(QJsonObject{{"models",QJsonObject{{"total",6}}},{"adapters",QJsonObject{{"total",3}}},{"knowledge",QJsonObject{{"documents",2}}}});
        home.applyStorage(QJsonObject{{"models",QJsonObject{{"bytes",18.4e9}}},{"free_bytes",412e9},{"disk_total_bytes",1000e9},{"data_directory","/home/ada/.magnite"}});
        home.setTelemetry(QJsonObject{{"used_bytes",7.3e9},{"total_bytes",12e9},{"kind","VRAM"}}); pump(20);
        QStringList machineText; if (machine) for (auto *label : machine->findChildren<QLabel *>()) if (label->isVisibleTo(machine)) machineText << label->text();
        const QString joined=machineText.join("|");
        check(machineHiddenFirst && machine && machine->isVisibleTo(&home) && joined.contains("6|Models") && joined.contains("3|Adapters") &&
              joined.contains("2|Knowledge") && joined.contains("7.3 GB of 12.0 GB") && joined.contains("18.4 GB · 412.0 GB free") &&
              joined.contains(".magnite"),
              "This machine shows counts, VRAM, model storage and the data folder: "+joined);
        QList<ActivityEntry> entries;
        for (int i=0;i<8;++i) entries.append({QString("model-%1").arg(i),"Download","Completed",{},QDateTime::currentDateTime().addSecs(-60*(i+2))});
        home.setRecentActivity(entries);
        home.applyTrainingJobs(QJsonArray{QJsonObject{{"id","r9"},{"name","support-tone-v1"},{"status","done"},{"base_model","Qwen/Qwen3-0.6B"},
                                                      {"created_at",QDateTime::currentDateTimeUtc().addSecs(-30).toString(Qt::ISODate)}}});
        home.setBlueprintRuns(QJsonArray{QJsonObject{{"id","run-30"},{"name","Rename scans"},{"status","failed"},{"created",QDateTime::currentMSecsSinceEpoch()-45000}}});
        pump(20);
        const auto rowKinds=[&home] { QStringList kinds; for (auto *row : home.findChildren<QPushButton *>("homeActivityRow")) if (row->isVisible()) kinds << row->property("kind").toString(); return kinds; };
        QStringList allKinds=rowKinds();
        check(activitySection && activitySection->isVisibleTo(&home) && allKinds.mid(0,4)==QStringList{"chat","run","blueprint","model"},
              "Recent activity mixes chats, training runs, blueprint runs and model events, newest first: "+allKinds.join(","));
        {
            // H8: the dot says what kind of thing a row is: a live run green, a finished run blue, a download orange,
            // a chat grey, a blueprint purple; a failure stays red.
            home.applyTrainingJobs(QJsonArray{QJsonObject{{"id","r9"},{"name","support-tone-v1"},{"status","done"},{"base_model","Qwen/Qwen3-0.6B"},
                                                          {"created_at",QDateTime::currentDateTimeUtc().addSecs(-30).toString(Qt::ISODate)}},
                                              QJsonObject{{"id","r10"},{"name","support-tone-v2"},{"status","running"},{"base_model","Qwen/Qwen3-0.6B"},
                                                          {"created_at",QDateTime::currentDateTimeUtc().addSecs(-20).toString(Qt::ISODate)}}});
            home.setBlueprintRuns(QJsonArray{QJsonObject{{"id","run-31"},{"name","Answer one email"},{"status","completed"},{"created",QDateTime::currentMSecsSinceEpoch()-40000}},
                                             QJsonObject{{"id","run-32"},{"name","Answer one email"},{"status","completed"},{"created",QDateTime::currentMSecsSinceEpoch()-41000}},
                                             QJsonObject{{"id","run-30"},{"name","Rename scans"},{"status","failed"},{"created",QDateTime::currentMSecsSinceEpoch()-45000}}});
            pump(20);
            QMap<QString,QColor> dots; int answers=0;
            for (auto *row : home.findChildren<QPushButton *>("homeActivityRow")) {
                if (!row->isVisible()) continue;
                const QString name=row->findChild<QLabel *>("homeActivityName")->toolTip().isEmpty() ? row->accessibleName().section(',',0,0) : row->findChild<QLabel *>("homeActivityName")->toolTip();
                if (name=="Answer one email") ++answers;
                const QImage img=row->findChild<QLabel *>("homeActivityDot")->grab().toImage();
                if (!dots.contains(name)) dots.insert(name,img.pixelColor(img.width()/2,img.height()/2));
            }
            const auto is=[&](const QString &name,const QString &want) { const QColor a=dots.value(name), b(want);
                return a.isValid() && qAbs(a.red()-b.red())+qAbs(a.green()-b.green())+qAbs(a.blue()-b.blue())<=12; };
            check(is("support-tone-v2",Theme::statusSuccess()) && is("support-tone-v1",Theme::activityFinishedRun()) && is("model-0",Theme::accentPrimary()) &&
                  is("Summarise the release notes",Theme::textMuted()) && is("Answer one email",Theme::activityBlueprint()) && is("Rename scans",Theme::statusError()),
                  "H8: activity dots: live run green, finished run blue, download orange, chat grey, blueprint purple, failure red");
            check(answers==1,QString("H9: identical activity rows collapse into one (%1 shown)").arg(answers));
            home.applyTrainingJobs(QJsonArray{QJsonObject{{"id","r9"},{"name","support-tone-v1"},{"status","done"},{"base_model","Qwen/Qwen3-0.6B"},
                                                          {"created_at",QDateTime::currentDateTimeUtc().addSecs(-30).toString(Qt::ISODate)}}});
            home.setBlueprintRuns(QJsonArray{QJsonObject{{"id","run-30"},{"name","Rename scans"},{"status","failed"},{"created",QDateTime::currentMSecsSinceEpoch()-45000}}});
            // H10: a compact badge for the accelerator instead of the long device name.
            home.setTelemetry(QJsonObject{{"used_bytes",7.3e9},{"total_bytes",12e9},{"kind","VRAM"},{"device","NVIDIA GeForce RTX 3060 Laptop GPU"},{"accelerator","CUDA"}});
            pump(20);
            QLabel *badge=nullptr; if (machine) badge=machine->findChild<QLabel *>("statusBadge");
            check(badge && badge->text()=="CUDA" && badge->property("tone").toString()=="muted" &&
                  badge->toolTip().contains("RTX 3060"),"H10: This machine shows a CUDA badge, the device name in its tooltip");
            home.setTelemetry(QJsonObject{{"used_bytes",7.3e9},{"total_bytes",12e9},{"kind","RAM"},{"device","Apple M2"},{"accelerator","SYSTEM"}}); pump(20);
            check(badge && badge->text()=="Apple M2","H10: without CUDA the badge names the chip");
            home.setTelemetry(QJsonObject{{"used_bytes",7.3e9},{"total_bytes",12e9},{"kind","VRAM"}}); pump(20);
        }
        auto *heading=activitySection ? activitySection->findChild<QLabel *>("homeCardHeading") : nullptr;
        check(heading && heading->mapTo(activitySection,QPoint(0,0)).x()>=12 && !activitySection->findChild<QLabel *>("homeActivityHeader"),
              "Recent activity has a padded title and no column headings");
        QStringList filterKinds;
        for (auto *filter : home.findChildren<QPushButton *>("homeActivityFilter")) {
            filter->click(); pump(10);
            QStringList kinds=rowKinds(); kinds.removeDuplicates(); filterKinds << filter->text()+"="+kinds.join("+");
        }
        for (auto *filter : home.findChildren<QPushButton *>("homeActivityFilter")) if (filter->text()=="All") filter->click();
        check(filterKinds==QStringList{"All=chat+run+blueprint+model","Chats=chat","Runs=run+blueprint","Models=model"},
              "the activity filters show chats, runs or models: "+filterKinds.join(" "));
        QString openedFromRow;
        QObject::connect(&home,&HomePanel::openRunRequested,[&openedFromRow](const QString &id) { openedFromRow=id; });
        for (auto *row : home.findChildren<QPushButton *>("homeActivityRow")) if (row->property("kind")=="run") { row->click(); break; }
        check(openedFromRow=="r9","an activity row opens what it names");
        QList<ActivityEntry> many;
        for (int i=0;i<30;++i) many.append({QString("model-%1").arg(i),"Download","Completed",{},QDateTime::currentDateTime().addSecs(-60*(i+2))});
        home.setRecentActivity(many);
        home.resize(1180,820); pump(40); const int shortRows=rowKinds().size();
        home.resize(1180,1400); pump(40); const int tallRows=rowKinds().size();
        check(shortRows>=6 && tallRows>shortRows,QString("a taller window shows more activity rows: %1 then %2").arg(shortRows).arg(tallRows));
        {
            // Each row is a full-height row with its columns in order.
            QStringList broken;
            for (auto *row : home.findChildren<QPushButton *>("homeActivityRow")) {
                if (!row->isVisible()) continue;
                const auto metas=row->findChildren<QLabel *>("homeActivityMeta");
                auto *name=row->findChild<QLabel *>("homeActivityName"); auto *when=row->findChild<QLabel *>("homeActivityWhen");
                const bool ordered=name && when && metas.size()==2 && name->geometry().right()<metas[0]->x() &&
                                   metas[0]->geometry().right()<metas[1]->x() && metas[1]->geometry().right()<when->x() && when->geometry().right()<=row->width();
                if (row->height()!=40 || !ordered) {
                    QStringList at; for (QWidget *w : {static_cast<QWidget *>(name),static_cast<QWidget *>(metas.value(0)),static_cast<QWidget *>(metas.value(1)),static_cast<QWidget *>(when)})
                        if (w) at << QString("%1+%2").arg(w->x()).arg(w->width());
                    broken << QString("%1 (%2px; %3 in %4)").arg(name ? name->text() : "?").arg(row->height()).arg(at.join(" ")).arg(row->width());
                }
            }
            check(broken.isEmpty(),"activity rows are 40px with Name, Kind, Model and When in order: "+broken.mid(0,3).join(", "));
        }
        home.resize(1920,1000); pump(40);
        auto *column=home.findChild<QWidget *>("homeColumn");
        check(column && column->width()>=1550,QString("on a wide window Home's content grows with it: %1px of %2px").arg(column ? column->width() : 0).arg(home.width()));
        home.resize(1180,820); home.setRecentActivity(entries); pump(40);
        {
            // A download's progress tick updates Home in place: no rebuilt rows, no chat file read per tick.
            // Let the resize and its row fit land first: on a slow machine they can arrive after a short pump,
            // and a late fit rebuilds the rows for the new height, which is not what this check is about.
            const auto firstActivityRow=[&home]() -> QWidget * {
                const auto rows=home.findChildren<QWidget *>("homeActivityRow"); return rows.isEmpty() ? nullptr : rows.first(); };
            waitUntil([&home] { return home.width()==1180 && home.height()==820; });
            for (int settled=0,waited=0;settled<3 && waited<2000;waited+=40) {
                QWidget *before=firstActivityRow(); pump(40);
                settled=firstActivityRow()==before ? settled+1 : 0;
            }
            QPointer<QWidget> firstRow=firstActivityRow();
            QString preview;
            for (auto *card : home.findChildren<QPushButton *>("homeCard"))
                if (card->property("card")=="chat") preview=card->findChild<QLabel *>("homeCardBody")->text();
            QFile::remove(homeData.path()+"/chats/"+chatId+".json");   // the store does not notice; only a re-read would
            for (int tick=0;tick<3;++tick) { state.upsertActivity({"dl:y","download","Llama-3.2-3B-Instruct","Running",10+tick}); pump(5); }
            QString after;
            for (auto *card : home.findChildren<QPushButton *>("homeCard"))
                if (card->property("card")=="chat") after=card->findChild<QLabel *>("homeCardBody")->text();
            check(firstRow && firstActivityRow()==firstRow.data(),"a download tick updates Home in place without rebuilding activity rows");
            check(!preview.isEmpty() && after==preview,"a download tick does not re-read the chat: '"+preview.left(40)+"' then '"+after.left(40)+"'");
            state.removeActivity("dl:y"); pump(20);
        }
        if (!captures.isEmpty()) {
            // Everything at once, as in the mockup's "Shell + Home" artboard.
            state.upsertActivity({"training:r1","training","support-tone-v2","step 42/100",42});
            state.upsertActivity({"dl:x","download","Llama-3.2-3B-Instruct","Running",61});
            home.setBlueprintRuns(QJsonArray{QJsonObject{{"id","run-29"},{"name","Invoice sorter"},{"status","completed"},{"created",QDateTime::currentMSecsSinceEpoch()-3600000}}});
            home.setTrainingJob(QJsonObject{{"id","r1"},{"loss",1.26},{"current_step",42},{"total_steps",100},{"config",QJsonObject{{"rank",8}}},
                {"history",QJsonArray{QJsonObject{{"step",10},{"loss",2.1},{"eval_loss",2.15}},QJsonObject{{"step",20},{"loss",1.7},{"eval_loss",1.8}},QJsonObject{{"step",30},{"loss",1.4},{"eval_loss",1.5}},QJsonObject{{"step",42},{"loss",1.26},{"eval_loss",1.33}}}}});
            home.setDownloadDetail(QJsonObject{{"id","dl:x"},{"bytes_done",1.2e9},{"bytes_total",2.0e9},{"bytes_per_second",4e6},{"file","Llama-3.2-3B-Instruct-Q4_K_M.gguf"},{"eta_seconds",180}});
            home.setTelemetry(QJsonObject{{"used_bytes",7.3e9},{"total_bytes",12e9},{"kind","VRAM"},{"device","NVIDIA GeForce RTX 3060"}});
            pump(60);
            home.grab().save(QDir(captures).filePath("home-populated.png"));
            // H1: scrolled to the end, Recent activity and This machine end with room above the panel's bottom
            // (the status bar sits right under it), at 1280x820 and the 1024x680 minimum window.
            for (const QSize size : {QSize(1062,740), QSize(806,600)}) {
                home.resize(size); pump(80);
                auto *scroll=home.findChild<QScrollArea *>("cardScroll");
                if (scroll) { scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum()); pump(40); }
                int lowest=0;
                for (const char *name : {"homeActivity","homeMachine"})
                    if (auto *card=home.findChild<QWidget *>(name); card && card->isVisible())
                        lowest=qMax(lowest,card->mapTo(&home,QPoint(0,card->height())).y());
                check(scroll && scroll->horizontalScrollBar()->maximum()==0,
                      QString("at %1x%2 Home fits its width: no sideways scrolling (content %3px, viewport %4px)")
                          .arg(size.width()).arg(size.height()).arg(scroll?scroll->widget()->minimumSizeHint().width():0).arg(scroll?scroll->viewport()->width():0)
                      +[&] { QStringList parts; if (auto *column=home.findChild<QWidget *>("homeColumn"))
                                 for (auto *child : column->findChildren<QWidget *>(QString(),Qt::FindDirectChildrenOnly))
                                     if (child->isVisible() && child->minimumSizeHint().width()>200) parts << QString("%1 %2").arg(child->objectName()).arg(child->minimumSizeHint().width());
                             return " — "+parts.join(", "); }());
                check(scroll && lowest>0 && lowest+16<=home.height(),
                      QString("at %1x%2, scrolled to the end, Home's last card ends %3px above the panel's bottom (needs 16)")
                          .arg(size.width()).arg(size.height()).arg(home.height()-lowest));
                if (size.width()==806) home.grab().save(QDir(captures).filePath("home-populated-small.png"));
            }
            home.resize(1180,820); pump(40);
            home.resize(1700,970); pump(60);   // the panel of a maximized 1920x1080 window
            home.grab().save(QDir(captures).filePath("home-populated-wide.png"));
            home.resize(1180,820); pump(40);
            state.removeActivity("training:r1"); state.removeActivity("dl:x"); home.setBlueprintRuns({}); pump(20);
        }
        home.resize(900,700); pump(40);
        check(TextFit::clippedText(&home).isEmpty(),"Home text fits at 900px: "+TextFit::clippedText(&home).join("; "));
        state.setBackend(AppState::Backend::Reconnecting); pump(20);
        check(prompt && !prompt->isEnabled() && home.summaryText().startsWith("No model is loaded"),
              "a lost backend leaves Home's prompt disabled, never stuck on the old model");
    }
    return failures;
}

// Search: the ranked, grouped index behind the title-bar search (no widgets).
int runSearchIndexChecks() {
    int failures=0;
    auto check = [&failures](bool pass,const QString &message) {
        if (!pass) ++failures;
        fprintf(stderr,"[ui-check] %s %s\n",pass?"ok:":"FAIL:",qUtf8Printable(message));
    };
    SearchIndex index;
    index.setItems("adapter",{{"adapter","a1","support-tone-v1","Active · Qwen3-0.6B",{}}});
    index.setItems("chat",{{"chat","c1","Angry customer replies","Qwen3-0.6B","Please keep the tone calm and short."},
                           {"chat","c2","Compare v1 and v2 tone","Qwen3-0.6B",{}},
                           {"chat","c3","Shopping list",{},"eggs, milk"}});
    index.setItems("run",{{"run","r1","support-tone-v2","Training 42%",{}}});
    index.setItems("dataset",{{"dataset","d1","tone-examples.jsonl","860 rows",{}}});
    index.setItems("command",{{"command","activate","Activate adapter…",{},{}},{"command","new-chat","New chat",{},{}}});
    const auto hits=index.query("tone");
    QStringList kinds,titles; for (const auto &h : hits) { if (kinds.isEmpty() || kinds.last()!=h.item.kind) kinds<<h.item.kind; titles<<h.item.title; }
    check(SearchIndex::kindOrder()==QStringList{"command","chat","model","adapter","dataset","run","blueprint","knowledge","setting","help"},
          "search kinds come in a fixed order: "+SearchIndex::kindOrder().join(","));
    check(kinds==QStringList{"chat","adapter","dataset","run"},"search results come grouped in kind order: "+kinds.join(","));
    const SearchHit *bodyHit=nullptr, *lastChat=nullptr;
    for (const auto &h : hits) if (h.item.kind=="chat") { lastChat=&h; if (h.item.id=="c1") bodyHit=&h; }
    check(bodyHit && bodyHit==lastChat && bodyHit->inBody && bodyHit->matchStart==-1,
          "a chat that only mentions the text in its messages comes last among chats, marked as a body match: "+titles.join(" | "));
    check(!titles.contains("Shopping list"),"items without the text are left out");
    const SearchHit *adapter=nullptr; for (const auto &h : hits) if (h.item.id=="a1") adapter=&h;
    check(adapter && adapter->matchStart==8 && adapter->matchLength==4 && !adapter->inBody,
          QString("a hit points at the matched text in its title: %1+%2").arg(adapter?adapter->matchStart:-9).arg(adapter?adapter->matchLength:-9));
    const auto adapters=index.query("tone","adapter");
    check(adapters.size()==1 && adapters.first().item.kind=="adapter","a kind filter keeps only that kind");
    const auto commands=index.query(">act");
    check(commands.size()==1 && commands.first().item.id=="activate","a leading > searches commands only");
    check(index.query("").isEmpty() && index.query("   ").isEmpty() && index.query(">").size()==2,
          "an empty search shows nothing; a lone > lists the commands");
    QList<SearchItem> many; for (int i=0;i<9;++i) many.append({"model",QString::number(i),QString("tone-%1").arg(i),{},{}});
    index.setItems("model",many);
    int models=0; for (const auto &h : index.query("tone")) models+=h.item.kind=="model";
    check(models==5 && index.query("tone","model",20).size()==9,"each kind shows its best five unless asked for more");
    index.setItems("dataset",{{"dataset","d2","Speech set","about tone",{}},{"dataset","d3","Atone",{},{}},{"dataset","d4","Mixed tone",{},{}},{"dataset","d1","Tone-examples",{},{}}});
    QStringList order; for (const auto &h : index.query("TONE","dataset")) order<<QString("%1:%2").arg(h.item.title).arg(h.score);
    check(order==QStringList{"Tone-examples:100","Mixed tone:80","Atone:60","Speech set:30"},
          "search ranks title start, word start, inside the title, then the details: "+order.join(", "));
    return failures;
}

// Search: the palette over a fixture index (standalone; the window wiring is in --selftest).
// F9: each app state's model chip, Home composer and status bar, captured side by side with mockup 15.
int runAppStateCaptures(const QString &captures) {
    if (captures.isEmpty()) return 0;
    const QString dir=captures+"/states"; QDir().mkpath(dir);
    AppState state; state.setBackend(AppState::Backend::Ready);
    QTemporaryDir data; ChatStore chats(data.path()+"/chats");
    HomePanel home(nullptr,&state); home.setChatStore(&chats); home.resize(1180,820); home.show();
    ModelChip chip(&state); chip.show();
    AppStatusBar bar(&state); bar.resize(1180,28); bar.show(); pump(60);
    auto shoot=[&](const QString &name) {
        pump(120);
        chip.adjustSize(); chip.grab().save(dir+"/"+name+"-chip.png");
        if (auto *box=home.findChild<QWidget *>("homePromptBox")) box->grab().save(dir+"/"+name+"-composer.png");
        bar.grab().save(dir+"/"+name+"-bar.png");
    };
    shoot("1-none");
    state.modelLoading("Qwen3-0.6B"); shoot("2-loading");
    state.modelLoaded({"Qwen3-0.6B","llama.cpp","support-tone-v1",943718400}); shoot("3-loaded");
    state.modelGenerating(true); shoot("4-generating"); state.modelGenerating(false);
    state.modelFailed("Qwen2.5-7B","not enough GPU memory (needs 6.1 GB, 4.7 GB free)"); shoot("5-failed");
    state.modelUnloaded();
    state.setBackend(AppState::Backend::Reconnecting); shoot("6-reconnecting");
    state.setBackend(AppState::Backend::Stopped); shoot("7-stopped");
    return 0;
}

int runSearchPaletteChecks(const QString &captures) {
    int failures=0;
    auto check = [&failures](bool pass,const QString &message) {
        if (!pass) ++failures;
        fprintf(stderr,"[ui-check] %s %s\n",pass?"ok:":"FAIL:",qUtf8Printable(message));
    };
    {
        // Chats are found by what was said in them, and a changed chat is read again.
        QTemporaryDir data; ChatStore store(data.path()+"/chats");
        ChatTree tree; auto at=tree.addChild(ChatTree::kRoot,"user","Angry customer replies");
        tree.addChild(at,"assistant","Please keep the tone calm and short.");
        const QString id=store.create(); store.save(id,tree);
        auto items=store.searchItems();
        check(items.size()==1 && items.first().kind=="chat" && items.first().id==id && items.first().title=="Angry customer replies" &&
              items.first().body.contains("keep the tone calm") && !items.first().meta.isEmpty(),
              "saved chats are searchable by title and by their messages");
        tree.addChild(tree.lastOnPath(),"user","Now in French, please"); store.save(id,tree);
        items=store.searchItems();
        check(items.size()==1 && items.first().body.contains("in French"),"a chat that changed is read again for search");
        store.remove(id);
        check(store.searchItems().isEmpty(),"a deleted chat leaves search");
    }
    QWidget window; window.resize(1180,760);
    auto *bar=new QHBoxLayout(&window); bar->setContentsMargins(0,0,0,0);
    auto *before=new QLineEdit(&window); before->setObjectName("beforeSearch");
    auto *field=new SearchField(&window);
    // As in the title bar: the field (at most 480 px) with room to its right (the model chip and window buttons).
    auto *after=new QWidget(&window); after->setFixedWidth(400);
    bar->addWidget(before); bar->addWidget(field); bar->addWidget(after); bar->setAlignment(Qt::AlignTop);
    SearchIndex index;
    const QJsonArray adapterRecords{QJsonObject{{"id","a1"},{"name","support-tone-v1"},{"base_model","Qwen/Qwen3-0.6B"},{"size_mb",42}}};
    index.setItems("command",SearchItems::commands()+SearchItems::adapterCommands(adapterRecords));
    index.setItems("chat",{{"chat","c1","Angry customer replies","Qwen3-0.6B","Please keep the tone calm and short."},
                           {"chat","c2","Compare v1 and v2 tone","Qwen3-0.6B",{}},
                           {"chat","long",QString("A very long conversation title about tone that keeps going and going on, past the end of any row in the search"),"Qwen3-0.6B",{}}});
    index.setItems("adapter",SearchItems::adapters(adapterRecords));
    index.setItems("run",SearchItems::runs(QJsonArray{QJsonObject{{"id","r1"},{"name","support-tone-v2"},{"status","running"},{"current_step",42},{"total_steps",100},{"base_model","Qwen/Qwen3-0.6B"}}}));
    index.setItems("dataset",SearchItems::datasets(QJsonArray{QJsonObject{{"id","d1"},{"name","tone-examples.jsonl"},{"rows",860}}}));
    index.setItems("setting",{{"setting","3","Tone of the status sounds","Notifications",{}}});
    index.setItems("help",{{"help","train-adapter","Train an adapter on your tone of voice","Training",{}}});
    {
        const auto items=SearchItems::blueprints(
            QJsonArray{QJsonObject{{"id","wf-a"},{"name","Read invoices"},{"revision",1},{"project_id","p1"}},QJsonObject{{"id","wf-b"},{"name","Loose workflow"},{"revision",1}}},
            QJsonArray{QJsonObject{{"id","home"},{"name","My workflows"},{"builtin","workflows"},{"workflow_count",1}},
                       QJsonObject{{"id","p1"},{"name","Invoice sorter"},{"description","Sorts scanned invoices"},{"workflow_count",3}}});
        QStringList lines; for (const auto &item : items) lines << item.kind+"|"+item.id+"|"+item.title+"|"+item.meta;
        check(lines==QStringList{"blueprint|project:home|My workflows|Project · 1 workflow","blueprint|project:p1|Invoice sorter|Project · 3 workflows",
                                 "blueprint|wf-a|Read invoices|Workflow in Invoice sorter","blueprint|wf-b|Loose workflow|Workflow in My workflows"},
              "search finds projects and says which project each workflow is in: "+lines.join("; "));
        SearchIndex projects; projects.setItems("blueprint",items);
        const auto described=projects.query("scanned"), named=projects.query("invoice sorter");
        check(described.size()==1 && described.first().item.id=="project:p1" && named.size()==2 && named.first().item.id=="project:p1",
              "a project is found by its description, and comes before its workflows");
    }
    SearchPalette palette(&index,field);
    QList<SearchItem> chosen;
    QObject::connect(&palette,&SearchPalette::chosen,&window,[&chosen](const SearchItem &item){ chosen<<item; });
    int opened=0; QObject::connect(&palette,&SearchPalette::aboutToOpen,&window,[&opened]{ ++opened; });
    QObject::connect(field,&SearchField::activated,&palette,&SearchPalette::open);
    window.show(); pump(40);
    before->setFocus(); pump(10);
    emit field->activated(); pump(30);
    auto *input=palette.findChild<QLineEdit *>("searchPaletteInput");
    const QPoint fieldAt=field->mapTo(&window,QPoint(0,0));
    auto *card=palette.findChild<QFrame *>("searchPaletteCard");
    const QPoint cardAt=card ? card->mapTo(&window,QPoint(0,0)) : QPoint(-1,-1);
    check(palette.isVisible() && opened==1 && input && input->hasFocus() && card && card->width()>=640 && palette.geometry().right()<window.width() &&
          QRect(input->mapTo(&window,QPoint(0,0)),input->size()).intersects(QRect(fieldAt,field->size())),
          "Ctrl K opens the search with the caret in the title-bar field and a results card at least 640 px wide");
    // SP3: the field has the accent focus outline while open, as every field being typed in; the card hangs just below the field, centred on it.
    check(field->isOpen() && field->property("activeOutline").toBool() && card && qAbs(2*cardAt.x()+card->width()-2*fieldAt.x()-field->width())<=2 &&
          cardAt.y()-(fieldAt.y()+field->height())>=0 && cardAt.y()-(fieldAt.y()+field->height())<=4,
          QString("SP3: the field is outlined in orange and the card drops below it, centred on it (card %1,%2; field %3,%4 + %5)")
              .arg(cardAt.x()).arg(cardAt.y()).arg(fieldAt.x()).arg(fieldAt.y()).arg(field->height()));
    check(palette.shownHits().isEmpty() && palette.findChild<QLabel *>("searchPaletteEmpty")->isVisible(),
          "an empty search shows a hint and no rows");
    input->insert("tone"); pump(30);
    QStringList groups; for (auto *g : palette.findChildren<QLabel *>("searchPaletteGroup")) if (g->isVisibleTo(&palette)) groups<<g->accessibleName();
    check(groups==QStringList{"Commands","Chats","Adapters","Datasets","Training runs","Settings","Help"},"typing shows results grouped by kind, commands first (SP1): "+groups.join(", "));
    {
        // SP1: an adapter's command is found by a plain search, without ">".
        QStringList commandTitles; for (const auto &h : palette.shownHits()) if (h.item.kind=="command") commandTitles << h.item.title;
        check(commandTitles.contains("Activate adapter support-tone-v1"),"SP1: Activate adapter support-tone-v1 is in the ordinary results: "+commandTitles.join(", "));
        // SP2: per-kind group headings drawn as eyebrows.
        bool eyebrows=true; for (auto *g : palette.findChildren<QLabel *>("searchPaletteGroup")) eyebrows=eyebrows && g->property("eyebrow").toBool() && g->text()==g->accessibleName().toUpper();
        check(eyebrows,"SP2: the group headings are small-caps eyebrows");
        // SP4: a body match's quote follows the title on the same line, the kind stays at the right.
        QWidget *titleLabel=nullptr, *quote=nullptr, *kindLabel=nullptr;
        for (auto *row : palette.findChildren<QPushButton *>("searchPaletteRow")) if (row->accessibleName()=="Chat: Angry customer replies") {
            titleLabel=row->findChild<QLabel *>("searchPaletteTitle"); quote=row->findChild<QLabel *>("searchPaletteMeta"); kindLabel=row->findChild<QLabel *>("searchPaletteKindLabel");
        }
        check(titleLabel && quote && kindLabel && quote->x()<=titleLabel->x()+titleLabel->width()+12 && qAbs(quote->y()-titleLabel->y())<=2 &&
              quote->x()+quote->width()<kindLabel->x(),"SP4: the quoted snippet comes right after the title, the kind at the far right");
    }
    {
        QStringList broken;
        for (auto *c : palette.findChildren<QPushButton *>("searchPaletteKind")) if (c->height()<22 || c->width()<c->sizeHint().width()) broken<<QString("%1 %2x%3").arg(c->text()).arg(c->width()).arg(c->height());
        int shownRows=0; auto *scroll=palette.findChild<QScrollArea *>("searchPaletteScroll");
        for (auto *row : palette.findChildren<QPushButton *>("searchPaletteRow"))
            if (row->isVisibleTo(&palette) && scroll && row->height()==36 && scroll->viewport()->rect().contains(QRect(row->mapTo(scroll->viewport(),QPoint(0,0)),row->size()))) ++shownRows;
        check(broken.isEmpty() && shownRows==palette.shownHits().size(),
              QString("the kind chips keep their size and every result row shows without scrolling: %1 of %2 rows; %3")
                  .arg(shownRows).arg(palette.shownHits().size()).arg(broken.join(", ")));
    }
    QStringList chips; for (auto *c : palette.findChildren<QPushButton *>("searchPaletteKind")) chips<<c->text();
    check(chips==QStringList{"All","Chats","Models","Adapters","Datasets","Runs","Blueprints","Knowledge","Settings","Help"},
          "the kind filter lists every kind: "+chips.join(", "));
    QString bodyMeta; for (auto *row : palette.findChildren<QPushButton *>("searchPaletteRow"))
        if (row->accessibleName()=="Chat: Angry customer replies") for (auto *m : row->findChildren<QLabel *>("searchPaletteMeta")) bodyMeta=m->text();
    check(bodyMeta.contains("keep the tone calm"),"a chat found by its messages quotes them: "+bodyMeta);
    QString emphasised; for (auto *t : palette.findChildren<QLabel *>("searchPaletteTitle")) if (t->toolTip()=="support-tone-v1") emphasised=t->text();
    check(emphasised.contains(">tone</span>"),"the match is emphasised in the row title: "+emphasised);
    int adapterRow=-1; for (int i=0;i<palette.shownHits().size();++i) if (palette.shownHits()[i].item.id=="a1") adapterRow=i;
    for (int i=0;i<adapterRow;++i) key(input,Qt::Key_Down);
    key(input,Qt::Key_Return); pump(20);
    check(chosen.size()==1 && chosen.first().kind=="adapter" && chosen.first().id=="a1" && !palette.isVisible() && before->hasFocus(),
          "Down and Enter open the adapter row and give focus back");
    emit field->activated(); pump(20);
    check(input->text()=="tone" && input->hasFocus(),"reopening keeps the last search, selected");
    key(input,Qt::Key_Tab); pump(20);
    QStringList kinds; for (const auto &h : palette.shownHits()) kinds<<h.item.kind; kinds.removeDuplicates();
    check(palette.kindFilter()=="chat" && kinds==QStringList{"chat"} && input->hasFocus(),"Tab filters to the next kind: "+kinds.join(","));
    key(input,Qt::Key_Backtab); key(input,Qt::Key_Backtab); pump(20);
    check(palette.kindFilter()=="help","Shift Tab steps back through the kinds, wrapping: "+palette.kindFilter());
    key(input,Qt::Key_Tab); pump(10);
    input->setText(">"); pump(20);
    check(palette.shownHits().size()==SearchItems::commands().size()+1,"a lone > lists every command, the adapter's included");
    input->setText("going and going"); pump(20);
    QString longShown; for (auto *t : palette.findChildren<QLabel *>("searchPaletteTitle")) if (t->toolTip().startsWith("A very long")) longShown=t->text();
    check(longShown.contains(QChar(0x2026)) && TextFit::clippedText(&palette).isEmpty(),
          "a long chat title elides with … and keeps its full name in the tooltip: "+longShown);
    if (!captures.isEmpty()) { input->setText("tone"); pump(30); window.grab().save(captures+"/search-palette.png"); }
    key(input,Qt::Key_Escape); pump(20);
    check(!palette.isVisible() && before->hasFocus() && chosen.size()==1 && !field->isOpen() && !field->property("activeOutline").toBool(),
          "Esc closes the search, the field's focus outline goes away and focus goes back");
    return failures;
}

// Chat: one header row, no second chat list, no logo on the empty chat (Phase 4).
int runChatHeaderChecks(const QString &captures) {
    int failures=0;
    auto check = [&failures](bool pass,const QString &message) {
        if (!pass) ++failures;
        fprintf(stderr,"[ui-check] %s %s\n",pass?"ok:":"FAIL:",qUtf8Printable(message));
    };
    QTemporaryDir data; ChatStore store(data.path()+"/chats");
    ChatPanel chat; chat.setChatStore(&store); chat.setKnowledgePanel(new RagPanel);
    QStringList renamed, deleted; int adapters=0;
    QObject::connect(&chat,&ChatPanel::renameRequested,&chat,[&renamed](const QString &id){ renamed<<id; });
    QObject::connect(&chat,&ChatPanel::deleteRequested,&chat,[&deleted](const QString &id){ deleted<<id; });
    QObject::connect(&chat,&ChatPanel::adaptersRequested,&chat,[&adapters]{ ++adapters; });
    chat.resize(1100,760); chat.show(); pump(80);

    int starters=0; for (auto *b : chat.findChildren<QPushButton *>("promptSuggestion")) starters+=b->isVisible();
    auto *greeting=chat.findChild<QLabel *>("emptyConversation");
    auto *logo=chat.findChild<QWidget *>("conversationLogo"); auto *eyebrow=chat.findChild<QWidget *>("chatEyebrow");
    check(greeting && greeting->isVisible() && starters>=2 && starters<=3 && !(logo && logo->isVisible()) && !(eyebrow && eyebrow->isVisible()),
          QString("an empty chat shows the greeting and %1 starter prompts, without the logo or eyebrow").arg(starters));
    {
        // C8: the three starters stay on one row and shrink, with the Knowledge pane closed and open.
        const auto oneRow=[&] { QSet<int> ys; int n=0; for (auto *b : chat.findChildren<QPushButton *>("promptSuggestion")) if (b->isVisible()) { ys.insert(b->mapTo(&chat,QPoint(0,0)).y()); ++n; } return n==3 && ys.size()==1; };
        const bool closed=oneRow();
        auto *knowledgeToggle=chat.findChild<QPushButton *>("conversationKnowledgeToggle");
        if (knowledgeToggle) knowledgeToggle->setChecked(true);
        chat.resize(900,760); pump(60);
        const bool open=oneRow();
        if (knowledgeToggle) knowledgeToggle->setChecked(false);
        chat.resize(1100,760); pump(60);
        check(closed && open,QString("C8: the starters keep one row with the Knowledge pane closed (%1) and open (%2)").arg(closed).arg(open));
    }
    check(!chat.findChild<QListWidget *>("historyList") && !chat.findChild<QWidget *>("historyNew"),
          "Chat has no chat list of its own (the sidebar's Recents is the list)");
    check(!chat.findChild<QLabel *>("conversationUtilization"),"Chat leaves GPU use to the sidebar and status bar");

    auto *header=chat.findChild<QWidget *>("chatHeader");
    auto *title=chat.findChild<QPushButton *>("chatTitleMenu");
    auto *adapter=chat.findChild<QPushButton *>("chatAdapterChip");
    auto *ring=chat.findChild<QWidget *>("contextRing");
    auto *settings=chat.findChild<QPushButton *>("chatSettingsButton");
    auto *knowledge=chat.findChild<QPushButton *>("conversationKnowledgeToggle");
    bool ordered=false;
    if (header && title && adapter && ring && settings && knowledge) {
        // The ring shows once the chat's context use is known; it sits in the header, in its place, when it does.
        QList<QWidget *> row{title,adapter,ring,settings,knowledge};
        if (!ring->isVisible() && header->isAncestorOf(ring)) row.removeOne(ring);
        ordered=true; int x=-1;
        for (auto *w : row) {
            const QRect box(w->mapTo(header,QPoint(0,0)),w->size());
            if (!header->isAncestorOf(w) || !w->isVisible() || box.left()<=x || qAbs(box.center().y()-header->height()/2)>3) ordered=false;
            x=box.right();
        }
    }
    check(ordered,"the chat header holds the title, adapter, context (once known), settings and knowledge, in that order on one row");
    {
        // C1: plug icon and chevron on the adapter chip, sliders for settings, a divider under the header,
        // and the title's chevron even on a new chat.
        auto *chevron=adapter ? adapter->findChild<QLabel *>("chatAdapterChevron") : nullptr;
        QFrame *rule=nullptr; for (auto *f : chat.findChildren<QFrame *>("hairline")) if (f->property("chatHeaderRule").toBool()) rule=f;
        check(adapter && !adapter->icon().isNull() && adapter->property("chipIcon").toString()=="plug" && chevron && chevron->isVisibleTo(adapter) &&
              chevron->geometry().left()>adapter->width()/2,"C1: the adapter chip has a plug icon and a chevron");
        check(settings && settings->property("themeIcon").toString()=="sliders-horizontal","C1: model settings use the sliders icon");
        check(rule && rule->height()==1 && header &&
              rule->mapTo(&chat,QPoint(0,0)).y()>=header->mapTo(&chat,QPoint(0,0)).y()+header->height()-1,"C1: a divider runs under the chat header");
        check(title && title->property("alwaysChevron").toBool(),"C1: the title shows its chevron on a new chat too");
        auto *composerKnowledge=chat.findChild<QPushButton *>("composerKnowledgeToggle");
        if (composerKnowledge) composerKnowledge->click();
        pump(20);
        const QImage icon=knowledge ? knowledge->icon().pixmap(18,18).toImage() : QImage(); QColor ink;
        for (int y=0;y<icon.height() && !ink.isValid();++y) for (int x=0;x<icon.width();++x) if (icon.pixelColor(x,y).alpha()>200) { ink=icon.pixelColor(x,y); break; }
        const QColor accent(Theme::accentPrimary());
        check(ink.isValid() && qAbs(ink.red()-accent.red())+qAbs(ink.green()-accent.green())+qAbs(ink.blue()-accent.blue())<=24,
              "C1: the header's Knowledge icon turns orange while Knowledge is on");
        if (composerKnowledge) composerKnowledge->click();
        pump(20);
    }
    check(title && title->text()=="New chat" && !title->isEnabled(),"a new, unsaved chat is titled New chat with nothing to rename");
    {
        // K1, K2, K6: the Knowledge pane runs the full height at the right with a divider on its left, its header in
        // line with the chat header; a "Use in this chat" card; a footer link at the bottom.
        auto *toggle=chat.findChild<QPushButton *>("conversationKnowledgeToggle");
        if (toggle) toggle->setChecked(true);
        pump(60);
        auto *pane=chat.findChild<QFrame *>("conversationKnowledge");
        auto *paneTitle=pane ? pane->findChild<QLabel *>("hubSectionTitle") : nullptr;
        auto *useCard=pane ? pane->findChild<QFrame *>("knowledgeUseCard") : nullptr;
        QLabel *useTitle=nullptr, *useHint=nullptr;
        if (useCard) for (auto *l : useCard->findChildren<QLabel *>()) { if (l->text()=="Use in this chat") useTitle=l; if (l->text()=="Replies quote matching passages") useHint=l; }
        auto *manage=pane ? pane->findChild<QPushButton *>("knowledgeManageLink") : nullptr;
        const QRect box=pane ? QRect(pane->mapTo(&chat,QPoint(0,0)),pane->size()) : QRect();
        const int headerTop=header ? header->mapTo(&chat,QPoint(0,0)).y() : -1;
        const int titleTop=paneTitle ? paneTitle->mapTo(&chat,QPoint(0,0)).y()+paneTitle->height()/2 : -100;
        const int chatTitleMid=title ? title->mapTo(&chat,QPoint(0,0)).y()+title->height()/2 : 100;
        check(pane && box.top()==0 && box.bottom()==chat.height()-1 && box.right()==chat.width()-1 && pane->property("leftDivider").toBool() &&
              qAbs(titleTop-chatTitleMid)<=4 && headerTop>=0,
              QString("K1: the Knowledge pane runs full height at the right with its title in line with the chat's (%1,%2 %3x%4)").arg(box.x()).arg(box.y()).arg(box.width()).arg(box.height()));
        check(useCard && useTitle && useHint && withoutOutline(useCard),"K2: the Use in this chat card says replies quote matching passages");
        check(manage && manage->text().startsWith("Manage sources and retrieval in Models") && manage->mapTo(pane,QPoint(0,manage->height())).y()>=pane->height()-24,
              "K6: the footer link to Models › Knowledge sits at the bottom of the pane");
        if (!captures.isEmpty()) { QDir().mkpath(captures); chat.grab().save(QDir(captures).filePath("chat-knowledge-pane.png")); }
        if (toggle) toggle->setChecked(false);
        pump(40);
    }
    {
        // C2, C4: the composer's bottom row: paperclip, Knowledge chip, Chat | Tool mode, the hint and a round send;
        // nothing under the composer but problems.
        auto *composer=chat.findChild<QWidget *>("chatComposer");
        auto *attach=composer ? composer->findChild<QPushButton *>("composerAttach") : nullptr;
        auto *knowledgeChip=composer ? composer->findChild<QPushButton *>("composerKnowledgeToggle") : nullptr;
        QPushButton *chatMode=nullptr, *toolMode=nullptr;
        if (composer) for (auto *b : composer->findChildren<QPushButton *>("conversationMode")) (b->text()=="Chat" ? chatMode : toolMode)=b;
        auto *hint=composer ? composer->findChild<QLabel *>("composerHint") : nullptr;
        auto *send=composer ? composer->findChild<QPushButton *>("primaryBtn") : nullptr;
        bool rowOk=attach && knowledgeChip && chatMode && toolMode && hint && send;
        if (rowOk) {
            QList<QWidget *> row{attach,knowledgeChip,chatMode,toolMode,hint,send}; int x=-1;
            for (auto *w : row) { const int left=w->mapTo(composer,QPoint(0,0)).x(); rowOk&=w->isVisible() && left>x; x=left+w->width()-1; }
        }
        check(rowOk && attach->property("themeIcon").toString()=="paperclip" && knowledgeChip->text().isEmpty() && !knowledgeChip->icon().isNull() &&
              knowledgeChip->size()==attach->size() && knowledgeChip->accessibleName()=="Knowledge off" &&
              hint->text()=="Shift+Enter for a new line" && send->text().isEmpty() && send->width()==send->height() && send->accessibleName()=="Send",
              QString("C2: paperclip, Knowledge icon, Chat | Tool mode, the hint and a round send share the composer's row (%1 %2 %3 %4 %5 %6, row %7, send %8x%9; "+(knowledgeChip?knowledgeChip->accessibleName()+QString(" %1x%2").arg(knowledgeChip->width()).arg(knowledgeChip->height()):QString())+")")
                  .arg(attach!=nullptr).arg(knowledgeChip!=nullptr).arg(chatMode!=nullptr).arg(toolMode!=nullptr).arg(hint!=nullptr).arg(send!=nullptr)
                  .arg(rowOk).arg(send?send->width():0).arg(send?send->height():0));
        bool hintLines=false;
        for (auto *label : chat.findChildren<QLabel *>())
            if (label->isVisible() && (label->text().startsWith("Enter to send") || label->text()=="Ready." || label->text().startsWith("No inference engine")))
                hintLines=true;
        check(!hintLines,"C4: no hint or Ready lines under the composer");
        if (knowledgeChip) knowledgeChip->click();
        pump(20);
        check(knowledgeChip && knowledgeChip->text().isEmpty() && knowledgeChip->accessibleName().startsWith("Knowledge on") &&
              knowledgeChip->toolTip().startsWith("Knowledge on") && knowledgeChip->property("accentOn").toBool(),
              "C2: switched on, the Knowledge icon is tinted and its tooltip says Knowledge on");
        if (knowledgeChip) knowledgeChip->click();
        pump(20);
    }
    check(adapter && adapter->text()=="No adapter","the adapter chip says when no adapter is in use");
    if (adapter) adapter->click();
    pump(40);
    {
        auto *menu=chat.findChild<QMenu *>("chatAdapterMenu"); QStringList entries; QAction *manage=nullptr;
        if (menu) for (auto *action : menu->actions()) { if (!action->isSeparator()) entries << action->text(); if (action->text()=="Manage adapters…") manage=action; }
        check(adapters==0 && menu && menu->isVisible() && entries==QStringList{"No adapter","No adapters yet","Manage adapters…"},
              "the adapter chip opens its menu in Chat, not the Library: "+entries.join(" | "));
        if (manage) manage->trigger();
        if (menu) menu->close();
        pump(20);
        check(adapters==1,"Manage adapters… goes to the Library");
    }

    ChatTree tree; tree.addChild(ChatTree::kRoot,"user","Summarise the release notes");
    const QString id=store.create(); store.save(id,tree); pump(20);
    chat.openChat(id); pump(40);
    QStringList actions; QMenu *menu=title ? title->menu() : nullptr;
    if (menu) for (auto *a : menu->actions()) if (!a->isSeparator()) actions<<a->text();
    check(title && title->isEnabled() && title->text()=="Summarise the release notes" && actions==QStringList{"Rename…","Pin","Archive","Delete…"},
          "a saved chat's title opens Rename, Pin, Archive and Delete: "+actions.join(", "));
    auto action=[&](const QString &text)->QAction * { if (menu) for (auto *a : menu->actions()) if (a->text()==text) return a; return nullptr; };
    if (auto *a=action("Rename…")) a->trigger();
    if (auto *a=action("Pin")) a->trigger();
    pump(20);
    bool pinned=false; for (const auto &row : store.list()) if (row.id==id) pinned=row.pinned;
    check(renamed==QStringList{id} && pinned && action("Unpin"),"Rename asks for a name and Pin pins the chat (then offers Unpin)");
    if (auto *a=action("Delete…")) a->trigger();
    check(deleted==QStringList{id},"Delete asks before deleting the chat");
    const QString longTitle="An extremely long conversation title that goes on and on well past seventy characters";
    store.rename(id,longTitle); chat.openChat(id); pump(40);
    chat.resize(760,760); pump(40);
    check(title && title->toolTip()==longTitle && title->text()!=longTitle && title->text().endsWith(QChar(0x2026)) &&
          TextFit::clippedText(header).isEmpty(),
          "a long chat title elides in the header and keeps the full title in its tooltip: "+(title?title->text():QString()));
    if (!captures.isEmpty()) { chat.resize(1100,760); pump(40); chat.grab().save(captures+"/chat-header.png"); }
    return failures;
}

// The shared kit (G1 small-caps headings, G2 dividers, G6 tinted badges, keycaps), in both appearances.
int runUiKitChecks(const QString &captures) {
    int failures=0;
    auto check = [&failures](bool pass,const QString &message) {
        if (!pass) ++failures;
        fprintf(stderr,"[ui-check] %s %s\n",pass?"ok:":"FAIL:",qUtf8Printable(message));
    };
    const bool wasDark=Theme::isDark();
    for (const bool dark : {false,true}) {
        Theme::setDark(dark); pump(40);
        const QString mode=dark?"dark":"light";
        QWidget host; host.resize(420,160);
        auto *column=new QVBoxLayout(&host);
        QLabel *heading=UiKit::eyebrow("Continue",&host); column->addWidget(heading);
        QFrame *rule=UiKit::hairline(Qt::Horizontal,&host); column->addWidget(rule);
        auto *row=new QWidget(&host); row->setFixedHeight(30); UiKit::setRowDivider(row); column->addWidget(row);
        auto *badges=new QHBoxLayout; column->addLayout(badges);
        QLabel *fits=UiKit::badge("Fits","ok",&host); badges->addWidget(fits);
        QLabel *tag=UiKit::tag("In library","ok",&host); badges->addWidget(tag);
        QLabel *key=UiKit::keycap("Ctrl K",&host); badges->addWidget(key); badges->addStretch(1);
        host.show(); pump(60);
        const auto closeTo=[](const QColor &a,const QColor &b,int slack=10) {
            return qAbs(a.red()-b.red())<=slack && qAbs(a.green()-b.green())<=slack && qAbs(a.blue()-b.blue())<=slack;
        };
        check(heading->text()=="CONTINUE" && heading->accessibleName()=="Continue" && heading->property("eyebrow").toBool() &&
              heading->font().pixelSize()==Theme::eyebrowFontPx() && closeTo(heading->palette().color(QPalette::WindowText),QColor(Theme::textMuted()),2),
              QString("[%1] an eyebrow heading is upper-case, %2px and muted, and still reads \"Continue\": %3 %4px %5")
                  .arg(mode).arg(Theme::eyebrowFontPx()).arg(heading->text()).arg(heading->font().pixelSize()).arg(heading->palette().color(QPalette::WindowText).name()));
        const QImage ruleImage=rule->grab().toImage();
        check(rule->height()==1 && closeTo(ruleImage.pixelColor(ruleImage.width()/2,0),QColor(Theme::divider())),
              QString("[%1] a hairline is one pixel of the divider colour").arg(mode));
        const QImage rowImage=row->grab().toImage();
        check(closeTo(rowImage.pixelColor(rowImage.width()/2,rowImage.height()-1),QColor(Theme::divider())) &&
              !closeTo(rowImage.pixelColor(rowImage.width()/2,rowImage.height()/2),QColor(Theme::divider())),
              QString("[%1] a row divider is a line along the row's bottom edge only").arg(mode));
        const QImage fitImage=fits->grab().toImage();
        const qreal dpr=fitImage.devicePixelRatio();
        const QColor edge=fitImage.pixelColor(fitImage.width()/2,int(dpr/2)), middle=fitImage.pixelColor(int(3*dpr),fitImage.height()/2);   // inside the padding, clear of the text
        const QColor tint(Theme::badgeFill("ok"));
        check(closeTo(edge,tint,8) && closeTo(middle,tint,8) && closeTo(fits->palette().color(QPalette::WindowText),QColor(Theme::statusSuccess()),2),
              QString("[%1] an ok badge is green text on a soft green tint with no outline (edge %2, middle %3)").arg(mode,edge.name(),middle.name()));
        const QImage tagImage=tag->grab().toImage();
        check(closeTo(tagImage.pixelColor(int(4*dpr),tagImage.height()/2),QColor(Theme::statusSurface(Theme::statusSuccess())),8),
              QString("[%1] a tag (In library) is a tinted pill").arg(mode));
        const QImage keyImage=key->grab().toImage();
        check(key->font().family()==QFont(Theme::monoFont()).family() && closeTo(keyImage.pixelColor(3*int(dpr),keyImage.height()/2),QColor(Theme::keycapFill()),8),
              QString("[%1] a keycap is mono text on the keycap fill").arg(mode));
        UiKit::setBadge(fits,"Too big","error");
        check(fits->text()=="Too big" && closeTo(fits->palette().color(QPalette::WindowText),QColor(Theme::statusError()),2),
              QString("[%1] setBadge changes the text and the tone").arg(mode));
        pump(40);
        check(fits->width()>=fits->sizeHint().width() && TextFit::clippedText(&host).isEmpty(),
              QString("[%1] a badge grows to fit its new text: %2").arg(mode,TextFit::clippedText(&host).join("; ")));
        if (!captures.isEmpty()) { QDir().mkpath(captures); host.grab().save(QDir(captures).filePath("uikit-"+mode+".png")); }
        {
            // G5 on the shared base dialog (imports, renames, confirmations).
            Ui::MessageDialog message(nullptr,"Delete run?","support-tone-v1 and its measurements are removed from this computer.","Delete",true);
            message.show(); pump(60);
            const QString chrome=DialogChrome::problem(&message,message.findChild<QLabel *>("hubDialogTitle"),message.acceptButton());
            check(chrome.isEmpty(),QString("[%1] a confirmation has a small title and dividers under the header and above the footer: %2").arg(mode,chrome));
            if (!captures.isEmpty()) message.grab().save(QDir(captures).filePath("dialog-message-"+mode+".png"));
        }
    }
    Theme::setDark(wasDark); pump(40);
    return failures;
}

int runUiCheck(const QString &captures) {
    if (qEnvironmentVariableIsSet("MAGNITE_CHAT_CHECK")) return runChatHeaderChecks(captures) ? 1 : 0;
    if (qEnvironmentVariableIsSet("MAGNITE_APPSTATE_CAPTURES")) return runAppStateCaptures(captures);
    if (qEnvironmentVariableIsSet("MAGNITE_SEARCH_CHECK")) return (runSearchIndexChecks() + runSearchPaletteChecks(captures)) ? 1 : 0;
    if (qEnvironmentVariableIsSet("MAGNITE_HOMEPANEL_CHECK")) return runHomeChecks(captures) ? 1 : 0;
    if (qEnvironmentVariableIsSet("MAGNITE_THEMEFADE_CHECK")) return runThemeFadeChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("MAGNITE_SETTINGS_THEME_CHECK")) return (runSettingsThemeChecks(captures) + runSettingsFrameChecks(captures)) ? 1 : 0;
    if (qEnvironmentVariableIsSet("MAGNITE_SMOOTHWHEEL_CHECK")) return runSmoothWheelChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("MAGNITE_UIKIT_CHECK")) return runUiKitChecks(captures) ? 1 : 0;
    if (qEnvironmentVariableIsSet("MAGNITE_BLUEPRINTS_LIVE_CHECK")) {
        if (!Features::blueprintsAndTools) {
            // The backend has no Blueprint routes in this build; there is nothing live to check.
            std::printf("[blueprints-live] SKIP: Blueprints and Tool mode are switched off in this build\n");
            return 0;
        }
        return runLiveBlueprintChecks(captures) ? 1 : 0;
    }
    if (qEnvironmentVariableIsSet("MAGNITE_CHATUI_CHECK")) return runChatUiChecks(captures) ? 1 : 0;
    if (qEnvironmentVariableIsSet("MAGNITE_ATTACH_CHECK")) return runAttachmentChecks() ? 1 : 0;
    if (qEnvironmentVariableIsSet("MAGNITE_TOOLMODE_CHECK")) {
        const auto group = qEnvironmentVariable("MAGNITE_TOOLMODE_CHECK");
        return runToolModeChecks(group == "1" ? QString() : group) ? 1 : 0;
    }
    if (qEnvironmentVariableIsSet("MAGNITE_BLUEPRINTS_DESIGN_CHECK")) return (runBlueprintChecks(captures) + runBlueprintEditorChecks(captures)) ? 1 : 0;
    if (qEnvironmentVariableIsSet("MAGNITE_BEHAVIOUR_CHECK")) return runBehaviourChecks(qEnvironmentVariable("MAGNITE_BEHAVIOUR_CHECK")) ? 1 : 0;
    if (qEnvironmentVariableIsSet("MAGNITE_MODELHUB_DESIGN_CHECK")) {
        int hubFailures = 0;
        const bool original = Theme::isDark();
        for (const bool dark : {false, true}) {
            Theme::setDark(dark);
            hubFailures += runModelHubChecks(captures);
        }
        Theme::setDark(original);
        return hubFailures ? 1 : 0;
    }
    int failures=0;
    auto check = [&failures](bool pass,const QString &message) {
        if (!pass) ++failures;
        fprintf(stderr,"[ui-check] %s %s\n",pass?"ok:":"FAIL:",qUtf8Printable(message));
    };
    // Every window the checks below open is audited for frames the theme does not draw.
    FrameAudit::Watcher frameWatcher;
    qApp->installEventFilter(&frameWatcher);
    // Loading without a known end uses BusyDots; every progress bar shown must have a real range.
    IndeterminateBarWatcher barWatcher;
    qApp->installEventFilter(&barWatcher);
    // G3: elided text ends in "…", never "...".
    ThreeDotWatcher dotWatcher;
    qApp->installEventFilter(&dotWatcher);
    for (const QString &family : {Theme::bodyFont(), Theme::headingFont()}) {
        QFont font(family); font.setPixelSize(13);
        const QString cut=QFontMetrics(font).elidedText("NVIDIA GeForce RTX 3050 6GB Laptop GPU",Qt::ElideRight,120);
        check(cut.endsWith(QChar(0x2026)) && !cut.contains(QLatin1String("...")),family+" elides with … (not three dots): "+cut);
    }
    {
        // TR5: the loss axis fits the measured range (a 2.1 -> 1.3 curve is not drawn flat against a 0-based axis).
        TrainingChart chart("loss"); chart.resize(600,300);
        QJsonArray history; const double losses[]{2.1,1.8,1.6,1.4,1.3};
        for (int i=0;i<5;++i) history.append(QJsonObject{{"step",i+1},{"loss",losses[i]}});
        chart.setHistory(history,5); chart.show(); chart.grab();
        const auto axis=chart.valueAxis();
        check(axis.first>0 && axis.second>=2.1 && axis.first<=1.3 && axis.second-axis.first<=2*(2.1-1.3),
              QString("the loss axis fits the data: %1 to %2 for losses 1.3 to 2.1").arg(axis.first).arg(axis.second));
        {
            // A long run that has just started: its first steps fill most of the plot instead of a sliver, and smoothing shows at once.
            QJsonArray early; QList<double> noisy;
            for (int i=1;i<=370;++i) { noisy << 3.0+4.0*std::exp(-i/8.0)+((i*7919)%13-6)*0.12; early.append(QJsonObject{{"step",i},{"loss",noisy.last()}}); }
            TrainingChart started("loss"); started.resize(900,320); started.setSmoothing(true); started.setHistory(early,5000); started.show(); pump(700);
            check(started.lastAxisStep()>370 && started.lastAxisStep()<=370*1.3,QString("the axis of a run at step 370 of 5000 ends just ahead of it: %1").arg(started.lastAxisStep()));
            const auto line=TrainingChart::smoothed(noisy);
            const auto roughness=[](const QList<double> &v) { double sum=0; for (int i=200;i<v.size();++i) sum+=qAbs(v[i]-v[i-1]); return sum; };
            check(line.size()==noisy.size() && roughness(line)<roughness(noisy)*0.2,QString("the curve is smooth from the start: %1 of the measured noise").arg(roughness(line)/roughness(noisy)));
            check(qAbs(line.last()-3.0)<0.3 && line[60]<3.6,"smoothing follows the loss down rather than hanging on to the first value");
            if (!captures.isEmpty()) { QDir().mkpath(captures); started.grab().save(QDir(captures).filePath("training-early-run.png")); }
            started.setHistory(early,400); check(started.lastAxisStep()==400,"the axis never passes the planned last step");
            check(TrainingChart::smoothed({2.0,1.0}).last()<1.5 && TrainingChart::smoothed({}).isEmpty(),"a few values are barely smoothed");
        }
        TrainingChart flat("loss"); flat.resize(600,300);
        QJsonArray level; for (int i=0;i<5;++i) level.append(QJsonObject{{"step",i+1},{"loss",1.0}});
        flat.setHistory(level,5); flat.show(); flat.grab();
        check(flat.valueAxis().second>flat.valueAxis().first && flat.valueAxis().first<=1.0 && flat.valueAxis().second>=1.0,
              QString("a flat loss still gets a span: %1 to %2").arg(flat.valueAxis().first).arg(flat.valueAxis().second));
    }
    {
        // Title bar back/forward: full-size chevrons, and a disabled state drawn in the muted ink (not Qt's faint wash).
        QWidget bar;
        Button *back=MainWindow::makeNavButton(&bar,"navBack","chevron-left","Back");
        const auto ink=[](const QIcon &icon,QIcon::Mode mode) {
            const QImage image=icon.pixmap(QSize(18,18),1.0,mode).toImage().convertToFormat(QImage::Format_ARGB32);
            QColor best(Qt::transparent);
            for (int y=0; y<image.height(); ++y) for (int x=0; x<image.width(); ++x) {
                const QColor c=image.pixelColor(x,y); if (c.alpha()>best.alpha()) best=c;
            }
            return best;
        };
        const auto closeTo=[](const QColor &a,const QColor &b) {
            return qAbs(a.red()-b.red())<=12 && qAbs(a.green()-b.green())<=12 && qAbs(a.blue()-b.blue())<=12;
        };
        const QColor enabled=ink(back->icon(),QIcon::Normal), disabled=ink(back->icon(),QIcon::Disabled);
        check(back->iconSize().width()>=18 && back->width()>=32,
              QString("back and forward use full-size chevrons (icon %1px)").arg(back->iconSize().width()));
        check(enabled.alpha()>=200 && closeTo(enabled,QColor(Theme::textPrimary())),
              "an enabled back button draws its chevron in the primary ink: "+enabled.name());
        check(disabled.alpha()>=200 && closeTo(disabled,QColor(Theme::textMuted())) && !closeTo(disabled,enabled),
              "a disabled back button draws a solid muted chevron, clearly unlike the enabled one: "+disabled.name(QColor::HexArgb));
        // What is painted, not just the icon: an icon-only button must not squeeze its glyph into the text padding.
        const auto glyph=[](QWidget *w) {
            const QImage image=w->grab().toImage().convertToFormat(QImage::Format_ARGB32);
            const QColor base=image.pixelColor(1,1);
            QRect box;
            for (int y=0; y<image.height(); ++y) for (int x=0; x<image.width(); ++x) {
                const QColor c=image.pixelColor(x,y);
                if (qAbs(c.red()-base.red())+qAbs(c.green()-base.green())+qAbs(c.blue()-base.blue())>90) box|=QRect(x,y,1,1);
            }
            return QSizeF(box.width()/image.devicePixelRatioF(),box.height()/image.devicePixelRatioF());
        };
        back->setEnabled(true); bar.resize(200,40); back->move(4,4); bar.show(); pump(40);
        const QSizeF chevron=glyph(back);
        check(chevron.height()>=8 && chevron.width()>=4,
              QString("the back chevron is painted full size (%1x%2 px)").arg(chevron.width()).arg(chevron.height()));
        auto *more=new Button(&bar); more->setFlat(true); more->setIcon(Theme::coloredIcon("ellipsis",QColor(Theme::textPrimary()),16));
        more->setIconSize(QSize(16,16)); more->setFixedSize(28,24); more->move(60,8); more->show(); pump(40);
        const QSizeF dots=glyph(more);
        check(dots.width()>=10,QString("a small icon-only button paints its whole icon (ellipsis %1px wide)").arg(dots.width()));
    }
    {
        QWidget host; auto *row=new QHBoxLayout(&host);
        auto *dots=new BusyDots(20,&host); row->addWidget(dots);
        host.show(); pump(40);
        const QImage frameA=dots->grab().toImage(); pump(120);
        const QImage frameB=dots->grab().toImage();
        check(dots->isRunning() && frameA!=frameB,"busy dots turn while running");
        QSettings settings; const QVariant reduced=settings.value("appearance/studio3ReducedMotion");
        settings.setValue("appearance/studio3ReducedMotion",true);
        BusyDots still(20,&host); row->addWidget(&still); still.show(); pump(40);
        const QImage stillA=still.grab().toImage(); pump(120);
        const QImage stillB=still.grab().toImage();
        check(stillA==stillB,"busy dots stay still with reduced motion");
        if (reduced.isValid()) settings.setValue("appearance/studio3ReducedMotion",reduced);
        else settings.remove("appearance/studio3ReducedMotion");
        dots->setRunning(false);
        check(!dots->isRunning() && dots->isHidden(),"stopped busy dots hide themselves");
        auto *message=new BusyMessage(&host); row->addWidget(message); pump(20);
        const bool hiddenBefore=!message->isVisible();
        message->start("Loading Qwen3-0.6B…"); pump(20);
        auto *text=message->findChild<QLabel *>("busyMessageText");
        const bool shown=message->isVisible() && text && text->text()=="Loading Qwen3-0.6B…";
        message->stop(); pump(20);
        check(hiddenBefore && shown && !message->isVisible(),"busy message shows its text only while running");
    }
    {
        // AppState: one place for backend, model and background-work state.
        AppState state; int changes=0;
        QObject::connect(&state,&AppState::changed,[&changes] { ++changes; });
        state.setBackend(AppState::Backend::Ready);
        state.modelLoading("Qwen3-0.6B");
        const bool wasLoading=state.model()==AppState::Model::Loading && state.loadedModel().name=="Qwen3-0.6B";
        state.modelLoaded({"Qwen3-0.6B","llama.cpp","",943718400});
        check(wasLoading && state.model()==AppState::Model::Loaded && state.loadedModel().name=="Qwen3-0.6B" &&
              state.loadedModel().engine=="llama.cpp" && state.loadedModel().memoryBytes==943718400,
              "model state moves from loading to loaded");
        state.modelGenerating(true); const bool generating=state.model()==AppState::Model::Generating;
        state.modelGenerating(false);
        check(generating && state.model()==AppState::Model::Loaded,"generating returns to loaded when it ends");
        state.modelLoading("Qwen3-0.6B"); state.setBackend(AppState::Backend::Reconnecting);
        check(state.model()==AppState::Model::None && state.loadedModel().name.isEmpty(),"a lost backend never leaves the model stuck loading");
        state.setBackend(AppState::Backend::Ready);
        state.modelFailed("Qwen2.5-7B","not enough GPU memory");
        check(state.model()==AppState::Model::Failed && state.modelError().contains("not enough GPU memory"),
              "a failed load keeps its reason");
        state.modelUnloaded();
        check(state.model()==AppState::Model::None && state.modelError().isEmpty(),"unloading clears the model and any error");
        changes=0;
        state.upsertActivity({"dl:x","download","Llama-3.2-3B","",61}); const int afterFirst=changes;
        state.upsertActivity({"dl:x","download","Llama-3.2-3B","",62}); const int afterSecond=changes;
        const bool one=state.activities().size()==1 && state.activities().first().percent==62;
        state.upsertActivity({"dl:x","download","Llama-3.2-3B","",62}); const int afterSame=changes;
        state.removeActivity("dl:x");
        check(one && afterFirst==1 && afterSecond==2 && afterSame==2 && changes==3 && state.activities().isEmpty(),
              "activities upsert by id, and each real change is announced once");
    }
    {
        // Title bar: model chip text per state, long names, menu; search field; panel history.
        AppState state; QWidget bar; auto *row=new QHBoxLayout(&bar);
        auto *chip=new ModelChip(&state,&bar); row->addWidget(chip); bar.resize(900,52); bar.show(); pump(20);
        QStringList seen;
        seen << chip->displayText();
        state.modelLoading("Qwen3-0.6B"); pump(20);
        seen << chip->displayText();
        auto *dots=chip->findChild<BusyDots *>();
        const bool dotsWhileLoading=dots && dots->isVisibleTo(chip) && dots->isRunning();
        state.modelLoaded({"Qwen3-0.6B","llama.cpp","",-1}); seen << chip->displayText();
        state.modelLoaded({"Qwen3-0.6B","llama.cpp","support-tone-v2",-1}); seen << chip->displayText();
        state.modelGenerating(true); seen << chip->displayText();
        const bool activity=chip->property("generating").toBool();
        state.modelGenerating(false);
        state.modelFailed("Qwen2.5-7B","not enough GPU memory"); seen << chip->displayText();
        const QStringList expected{"No model loaded","Loading Qwen3-0.6B…","Qwen3-0.6B · llama.cpp",
                                   "Qwen3-0.6B · llama.cpp · support-tone-v2","Qwen3-0.6B · llama.cpp · support-tone-v2","Load failed"};
        check(seen==expected && dotsWhileLoading && activity && !(dots && dots->isVisibleTo(chip)),
              "model chip names each model state: "+seen.join(" | "));
        check(chip->toolTip().contains("not enough GPU memory"),"a failed load explains itself on the chip");
        const QString longId="organisation-with-a-long-name/Some-Model-Instruct-v3.1-70B-GGUF-Q4_K_M-long";
        state.modelLoaded({longId,"llama.cpp","",-1}); pump(20);
        auto *chipName=chip->findChild<QLabel *>("modelChipName");
        check(chip->width()<=chip->maximumWidth() && TextFit::clippedText(&bar).isEmpty() && chip->toolTip().contains(longId) &&
              chipName && chipName->text().contains(QChar(0x2026)),
              "model chip elides long names and keeps them in the tooltip");
        {
            // T5: loaded reads "● Qwen3-0.6B  llama.cpp ⌄": the engine is a separate muted label, a chevron on the right.
            state.modelLoaded({"Qwen3-0.6B","llama.cpp","",-1}); pump(20);
            auto *engine=chip->findChild<QLabel *>("modelChipEngine");
            auto *chevron=chip->findChild<QLabel *>("modelChipChevron");
            const bool parts=chipName && engine && chevron && chipName->text()=="Qwen3-0.6B" && engine->text()=="llama.cpp" &&
                             engine->isVisibleTo(chip) && chevron->isVisibleTo(chip) &&
                             chipName->geometry().right()<engine->geometry().left() && engine->geometry().right()<chevron->geometry().left();
            check(parts && engine->palette().color(QPalette::WindowText)==QColor(Theme::textMuted()) &&
                  chipName->palette().color(QPalette::WindowText)==QColor(Theme::textPrimary()),
                  "T5: the loaded chip shows the name, the engine muted beside it and a chevron on the right");
            const QString seventy=QString("org/")+QString(66,QChar('m'));
            state.modelLoaded({seventy,"llama.cpp","",-1}); pump(20);
            check(TextFit::clippedText(&bar).isEmpty() && chip->width()<=chip->maximumWidth() && engine->isVisibleTo(chip),
                  "T5: a 70-character model name still fits the chip with its engine");
            state.modelLoaded({"Qwen3-0.6B","llama.cpp","",-1}); pump(20);
        }
        QStringList actions; for (auto *action : chip->menuForState()->actions()) if (!action->isSeparator()) actions << action->text();
        check(actions==QStringList{"Switch model…","Adapter…","Engine","Unload"},"loaded model chip menu: "+actions.join(", "));
        int picks=0; QObject::connect(chip,&ModelChip::pickRequested,[&picks] { ++picks; });
        state.modelUnloaded(); chip->click(); pump(20);
        check(picks==1,"with no model loaded the chip opens the model picker");

        auto *search=new SearchField(&bar); row->addWidget(search); pump(20);
        int activated=0; QObject::connect(search,&SearchField::activated,[&activated] { ++activated; });
        search->click(); key(search,Qt::Key_Return);
        check(search->objectName()=="globalSearch" && search->placeholderText()=="Search chats, models, runs, blueprints…" &&
              search->accessibleName().contains("Ctrl+K") && activated==2,
              "search field names what it finds, its shortcut, and activates by click or keyboard");
        {
            auto *cap=search->findChild<QLabel *>("keycap");
            check(cap && cap->text()=="Ctrl K" && cap->isVisibleTo(search) && QFontInfo(cap->font()).family()==Theme::monoFont(),
                  "T4: the search field draws Ctrl K as a mono keycap");
            const bool wasDarkBar=Theme::isDark();
            for (bool dark : {true,false}) {
                Theme::setDark(dark); bar.setStyleSheet(Theme::qss()); pump(20);
                check(withoutOutline(search) && withoutOutline(chip), QString("T4/T5: the search field and the model chip are filled, with no outline (%1)").arg(dark?"dark":"light"));
                if (!captures.isEmpty()) { QDir().mkpath(captures); bar.grab().save(QDir(captures).filePath(dark?"titlebar-chip-dark.png":"titlebar-chip-light.png")); }
            }
            Theme::setDark(wasDarkBar); bar.setStyleSheet(QString()); pump(20);
        }

        PanelHistory history;
        const bool emptyAtStart=!history.canGoBack() && !history.canGoForward();
        history.visit(1); history.visit(1); history.visit(3);
        const int back=history.goBack(); const bool forwardNow=history.canGoForward();
        const int forward=history.goForward();
        history.goBack(); history.visit(2);
        check(emptyAtStart && back==1 && forwardNow && forward==3 && !history.canGoForward() && history.current()==2 &&
              history.goBack()==1 && !history.canGoBack(),
              "back and forward walk the panel history, collapsing repeats");
        PanelHistory capped; for (int i=0;i<80;++i) capped.visit(i%2 ? 1 : 2);
        int steps=0; while (capped.canGoBack()) { capped.goBack(); ++steps; }
        check(steps==49,"panel history keeps the last 50 places");
    }
    {
        // Status bar: the service, background work only while it runs, version. The model is in the title bar and the
        // hardware readings are in the sidebar.
        AppState state; AppStatusBar bar(&state); bar.resize(1280,28); bar.show(); pump(20);
        const QString starting=bar.itemText("backend");
        state.setBackend(AppState::Backend::Ready);
        check(starting=="Starting the local service…" && bar.itemText("backend")=="Backend ready" && bar.height()==28 && bar.objectName()=="appStatusBar",
              "status bar names the local service state");
        check(bar.visibleItems()==QStringList{"backend","version"},
              "an idle status bar lists the service and the version: "+bar.visibleItems().join(","));
        state.modelLoaded({"Qwen3-0.6B","llama.cpp","",943718400}); pump(20);
        check(bar.visibleItems()==QStringList{"backend","version"},"a loaded model is not repeated in the status bar: "+bar.visibleItems().join(","));
        state.upsertActivity({"dl:x","download","Llama-3.2-3B","Running",61}); pump(20);
        const bool shownWhileRunning=bar.visibleItems().contains("download") && bar.itemText("download")=="Downloading Llama-3.2-3B · 61%";
        QString kind,id; QObject::connect(&bar,&AppStatusBar::itemActivated,[&](const QString &k,const QString &i) { kind=k; id=i; });
        for (auto *item : bar.findChildren<QPushButton *>("statusItem")) if (item->property("statusKind")=="download") item->click();
        pump(40);
        {   // Task 5.3: a download in the status bar opens a small popover; Open Downloads goes to Models › Downloads.
            auto *popover=bar.findChild<QWidget *>("downloadsPopover");
            QStringList texts; if (popover) for (auto *label : popover->findChildren<QLabel *>()) if (label->isVisibleTo(popover)) texts << label->text();
            auto *bars=popover ? popover->findChild<QProgressBar *>() : nullptr;
            check(popover && popover->isVisible() && kind.isEmpty() && texts.contains("Llama-3.2-3B") && texts.contains("61%") && bars && bars->value()==61,
                  "clicking a download in the status bar opens the downloads popover with its progress: "+texts.join(" | "));
            QPushButton *open=nullptr; if (popover) for (auto *button : popover->findChildren<QPushButton *>()) if (button->text()=="Open Downloads") open=button;
            {   // DL8: a small-caps heading with a divider, an Open Downloads button.
                QLabel *heading=nullptr; if (popover) for (auto *label : popover->findChildren<QLabel *>()) if (label->property("popoverHeading").toBool()) heading=label;
                check(heading && heading->property("eyebrow").toBool() && popover->findChild<QFrame *>("hairline") && open && withoutOutline(open),
                      "the downloads popover has a small-caps heading with a divider and Open Downloads (DL8)");
                if (!captures.isEmpty() && popover) { QDir().mkpath(captures); popover->grab().save(QDir(captures).filePath("downloads-popover.png")); }
            }
            if (open) open->click();
            pump(20);
            check(open && !popover->isVisible() && kind=="download" && id=="dl:x","Open Downloads in the popover asks to open Downloads and closes it");
        }
        state.removeActivity("dl:x"); pump(20);
        check(shownWhileRunning && !bar.visibleItems().contains("download"),"status bar shows background work only while it runs");
        state.upsertActivity({"training:r1","training","support-tone-v2","step 42/100",42}); pump(20);
        check(bar.itemText("training")=="support-tone-v2 · step 42/100","a training run reads its step in the status bar");
        state.removeActivity("training:r1");
        {
            // B2, B4: dots before the backend and the activities (green ready and training, orange download).
            state.setBackend(AppState::Backend::Ready);
            state.upsertActivity({"training:r1","training","support-tone-v2","step 42/100",42});
            state.upsertActivity({"dl:y","download","Llama-3.2-3B","Running",61}); pump(20);
            const auto dotColour=[&](const QString &kind) {
                for (auto *item : bar.findChildren<QPushButton *>("statusItem")) if (item->property("statusKind")==kind && !item->isHidden()) {
                    const QImage img=item->icon().pixmap(QSize(8,8)).toImage();
                    return img.pixelColor(img.width()/2,img.height()/2);
                }
                return QColor();
            };
            const auto closeTo=[](const QColor &a,const QString &b) { const QColor c(b); return a.isValid() && qAbs(a.red()-c.red())+qAbs(a.green()-c.green())+qAbs(a.blue()-c.blue())<=24; };
            check(closeTo(dotColour("backend"),Theme::statusSuccess()) && closeTo(dotColour("training"),Theme::statusSuccess()) &&
                  closeTo(dotColour("download"),Theme::accentPrimary()),"B2/B4: green dots on Backend ready and training, an orange one on a download");
            if (!captures.isEmpty()) { QDir().mkpath(captures); bar.grab().save(QDir(captures).filePath("statusbar.png")); }
            state.removeActivity("training:r1"); state.removeActivity("dl:y"); pump(20);
        }
        {
            // One memory reading: a small amount in use reads the same on Home, in Training and in the sidebar's tooltip.
            const QJsonObject smallUse{{"utilization_percent",3},{"used_bytes",11.5e6},{"total_bytes",6.4e9},{"kind","VRAM"}};
            HomePanel home(nullptr,&state); TrainingPanel training;
            home.setTelemetry(smallUse); training.applyTelemetry(smallUse);
            QString homeText;
            for (auto *value : home.findChildren<QLabel *>("homeMeterValue")) if (value->text().contains(" of ")) homeText=value->text();
            check(memoryUse(11.5e6,6.4e9)=="11.5 MB of 6.4 GB","memoryUse names both sides with their own unit: "+memoryUse(11.5e6,6.4e9));
            const QString full=AppStatusBar::hardwareText(smallUse);
            check(full=="GPU 3% · VRAM 11.5 MB of 6.4 GB" && homeText=="11.5 MB of 6.4 GB" && training.computeText("memory")=="11.5 MB of 6.4 GB",
                  "VRAM reads the same in the sidebar, Home and Training: "+full+" | "+homeText+" | "+training.computeText("memory"));
        }
        int restarts=0; QObject::connect(&bar,&AppStatusBar::restartRequested,[&restarts] { ++restarts; });
        state.setBackend(AppState::Backend::Stopped); pump(20);
        auto *restart=bar.findChild<QPushButton *>("statusRestart");
        if (restart) restart->click();
        check(restart && restart->isVisibleTo(&bar) && bar.itemText("backend")=="Local service stopped" && restarts==1,
              "a stopped service offers Restart in the status bar");
        check(TextFit::clippedText(&bar).isEmpty(),"status bar text fits: "+TextFit::clippedText(&bar).join("; "));
    }
    {
        // Models › Downloads (Task 5.3): In progress, Queued, Unfinished and History, from the shared queue.
        QSettings().setValue("downloads/history", QJsonDocument(QJsonArray{
            QJsonObject{{"repo","org/failed-model"},{"state","failed"},{"message","failed: disk full"},{"finished","2026-12-18T10:00:00"}},
            QJsonObject{{"repo","org/done-model"},{"state","done"},{"bytes_total",6.4e8},{"progress",100},{"finished","2026-12-18T09:12:00"}}}).toJson(QJsonDocument::Compact));
        DownloadManager manager;   // no local service: what is enqueued waits in the queue
        manager.enqueue("org/first"); manager.enqueue("org/second"); manager.enqueue("org/third");
        DownloadsPanel downloads(&manager); downloads.resize(1000,760); downloads.show(); pump(80);
        auto groups=[&downloads] {
            QStringList names;
            for (auto *frame : downloads.findChildren<QFrame *>("hubSurface"))
                if (frame->isVisibleTo(&downloads) && frame->property("downloadGroup").isValid())
                    if (auto *title=frame->findChild<QLabel *>("hubSectionTitle")) names << title->accessibleName();
            return names;
        };
        auto rowsIn=[&downloads](const QString &group) {
            QStringList repos;
            for (auto *frame : downloads.findChildren<QFrame *>("hubSurface"))
                if (frame->property("downloadGroup").toString()==group)
                    for (auto *row : frame->findChildren<QFrame *>("downloadRow"))
                        if (row->isVisibleTo(&downloads)) repos << row->property("repo").toString();
            return repos;
        };
        check(groups()==QStringList{"Queued","History"},"Downloads shows only the groups that hold something: Queued and History here (DL4): "+groups().join(", "));
        {   // E12 (DL1–DL3, DL6): a centred column of cards; rows with a box tile, short title, publisher, time, actions.
            auto *column=downloads.findChild<QWidget *>("downloadsColumn");
            const int left=column?column->mapTo(&downloads,QPoint()).x():-1, right=column?downloads.width()-column->mapTo(&downloads,QPoint(column->width(),0)).x():-1;
            check(column && column->width()<=760 && qAbs(left-right)<=24,"Downloads is a centred column at most 760px wide (DL1)");
            bool cards=true;
            for (auto *frame : downloads.findChildren<QFrame *>("hubSurface")) if (frame->isVisibleTo(&downloads)) {
                bool rule=false; for (auto *line : frame->findChildren<QFrame *>("hairline")) rule|=line->isVisibleTo(&downloads) && line->width()>=frame->width()-2;
                cards&=frame->property("downloadCard").toBool() && withoutOutline(frame) && rule && frame->findChild<QLabel *>("hubSectionTitle")->property("eyebrow").toBool();
            }
            check(cards,"each group is a card with a small-caps heading and a divider under it (DL1)");
            bool subtitle=false; for (auto *label : downloads.findChildren<QLabel *>("panelSubtitle")) subtitle|=label->isVisibleTo(&downloads);
            auto *heading=downloads.findChild<QLabel *>("hubDialogTitle"); auto *close=downloads.findChild<QPushButton *>("settingsClose");
            QPushButton *clearHistory=nullptr; for (auto *button : downloads.findChildren<QPushButton *>()) if (button->text()=="Clear history") clearHistory=button;
            const auto middle=[&downloads](QWidget *w) { return w?w->mapTo(&downloads,w->rect().center()).y():-99; };
            check(heading && heading->text()=="Downloads" && close && close->isVisible() && clearHistory && clearHistory->isVisible() &&
                  qAbs(middle(heading)-middle(close))<=2 && qAbs(middle(clearHistory)-middle(close))<=2 && !subtitle,
                  "the window's header is one row: Downloads, Clear history and close, with no subtitle (DL2, DL5)");
            QFrame *queuedRow=nullptr, *failedRow=nullptr, *doneRow=nullptr;
            for (auto *row : downloads.findChildren<QFrame *>("downloadRow")) if (row->isVisibleTo(&downloads)) {
                const QString repo=row->property("repo").toString();
                if (repo=="org/first") queuedRow=row; else if (repo=="org/failed-model") failedRow=row; else if (repo=="org/done-model") doneRow=row;
            }
            auto *title=queuedRow?queuedRow->findChild<QLabel *>("hubValue"):nullptr;
            auto *sub=queuedRow?queuedRow->findChild<QLabel *>("hubSmallMeta"):nullptr;
            check(queuedRow && queuedRow->findChild<QLabel *>("downloadTile") && title && title->text()=="first" && sub && sub->text().startsWith("org · "),
                  "a row has a box tile, the short name and the publisher in its sub-line (DL3, DL6): "+(title?title->text():QString())+" / "+(sub?sub->text():QString()));
            bool plain=true; for (auto *button : downloads.findChildren<QPushButton *>()) if (button->isVisibleTo(&downloads) && button->parentWidget() && button->parentWidget()->objectName()=="downloadRow" && button->objectName()!="downloadRemove") plain&=withoutOutline(button);
            check(plain,"row actions have no outline (DL3)");
            auto *failed=failedRow?failedRow->findChild<QLabel *>("downloadErrorPill"):nullptr;
            auto *failedSub=failedRow?failedRow->findChild<QLabel *>("hubSmallMeta"):nullptr;
            check(failed && failed->text()=="Failed" && failed->isVisibleTo(&downloads) && failedSub && failedSub->text().contains("disk full"),
                  "a failed row says Failed in the error tone with the reason (DL6): "+(failedSub?failedSub->text():QString()));
            auto *time=doneRow?doneRow->findChild<QLabel *>("downloadTime"):nullptr;
            bool open=false; if (doneRow) for (auto *button : doneRow->findChildren<QPushButton *>()) open|=button->text()=="Open";
            check(time && time->isVisibleTo(&downloads) && time->text().contains("18 Dec") && open,"a finished row shows when at the right and Open: "+(time?time->text():QString()));
        }
        {   // DL4: nothing anywhere is one page-level empty state, no empty cards.
            DownloadManager none; none.clearHistory();
            DownloadsPanel empty(&none); empty.resize(1000,760); empty.show(); pump(60);
            int cards=0; for (auto *frame : empty.findChildren<QFrame *>("hubSurface")) cards+=frame->isVisibleTo(&empty);
            auto *state=empty.findChild<QWidget *>("downloadsEmpty");
            check(cards==0 && state && state->isVisibleTo(&empty),"with no downloads Downloads shows one empty state and no empty groups (DL4)");
            if (!captures.isEmpty()) { QDir().mkpath(captures); empty.grab().save(QDir(captures).filePath("downloads-empty.png")); }
        }
        check(rowsIn("queued")==QStringList{"org/first","org/second","org/third"},"Queued lists the waiting downloads in order: "+rowsIn("queued").join(", "));
        QPushButton *next=nullptr; for (auto *button : downloads.findChildren<QPushButton *>()) if (button->accessibleName()=="Download org/third next" && button->isVisible()) next=button;
        if (next) next->click();
        pump(40);
        check(next && rowsIn("queued")==QStringList{"org/third","org/first","org/second"},"Download next moves a queued download to the front: "+rowsIn("queued").join(", "));
        check(rowsIn("history")==QStringList{"org/failed-model","org/done-model"},"History lists finished and failed downloads: "+rowsIn("history").join(", "));
        QPushButton *retry=nullptr; for (auto *button : downloads.findChildren<QPushButton *>()) if (button->accessibleName()=="Retry download org/failed-model" && button->isVisible()) retry=button;
        bool doneRetry=false; for (auto *button : downloads.findChildren<QPushButton *>()) doneRetry |= button->accessibleName()=="Retry download org/done-model";
        check(retry && !doneRetry,"History offers Retry on a failed download only");
        if (retry) retry->click();
        pump(40);
        check(manager.isPending("org/failed-model") && rowsIn("queued").contains("org/failed-model"),"Retry puts the failed download back in the queue");
        check(TextFit::clippedText(&downloads).isEmpty(),"Downloads text fits: "+TextFit::clippedText(&downloads).join("; "));
        if (!captures.isEmpty()) { QDir().mkpath(captures); downloads.grab().save(QDir(captures).filePath("downloads-groups.png")); }
        {
            // G4: one date format. Downloads' history said "12/18/26 10:00 AM"; dates go through displayDate().
            static const QRegularExpression numericDate("\\b\\d{1,2}/\\d{1,2}/\\d{2,4}\\b|\\b[AP]M\\b");
            QStringList numeric;
            for (auto *label : downloads.findChildren<QLabel *>()) if (label->isVisibleTo(&downloads) && numericDate.match(label->text()).hasMatch()) numeric << label->text();
            check(numeric.isEmpty(),"Downloads shows dates the one app way (\"18 Dec 2026, 10:00\"), not numeric or AM/PM: "+numeric.join(" | "));
        }
        for (const auto &repo : {"org/first","org/second","org/third","org/failed-model"}) manager.cancel(repo);
        manager.clearHistory();
        QSettings().remove("downloads/history");
    }
    failures+=runHomeChecks(captures);
    failures+=runSearchIndexChecks();
    failures+=runSearchPaletteChecks(captures);
    failures+=runChatHeaderChecks(captures);
    {
        // Models: one workspace, two tabs over the Library and Model hub pages, and a Downloads button.
        auto *library=new QLabel("library"), *discover=new QLabel("discover");
        ModelsWorkspace models(library,discover); models.resize(900,600); models.show(); pump(20);
        auto *tabs=models.findChild<QTabBar *>("modelsTabs");
        QStringList labels; for (int i=0;tabs && i<tabs->count();++i) labels<<tabs->tabText(i);
        check(tabs && labels==QStringList{"Library","Discover"} && models.currentTab()==ModelsTab::Library && library->isVisible(),
              "Models has Library and Discover tabs and opens on Library: "+labels.join(", "));
        models.setCurrentTab(ModelsTab::Discover); pump(20);
        const bool discoverShown=models.currentTab()==ModelsTab::Discover && discover->isVisible() && tabs->currentIndex()==1;
        tabs->setCurrentIndex(0); pump(20);
        check(discoverShown && models.currentTab()==ModelsTab::Library && library->isVisible(),"Models tabs switch by code and by the tab bar");
        auto *downloads=models.findChild<Button *>("modelsDownloads");
        if (!downloads) { check(false,"the Models header has a Downloads button"); return failures; }
        int asked=0; QObject::connect(&models,&ModelsWorkspace::downloadsRequested,&models,[&asked] { ++asked; });
        downloads->click();
        check(asked==1 && downloads->isVisible() && downloads->text()=="Downloads" && withoutOutline(downloads),"the Models header has a quiet Downloads button");
        const auto orange=[downloads] {
            const QImage image=downloads->grab().toImage(); const QColor accent(Theme::accentPrimary());
            for (int y=0;y<image.height();++y) for (int x=0;x<image.width();++x) {
                const QColor c=image.pixelColor(x,y);
                if (qAbs(c.red()-accent.red())<12 && qAbs(c.green()-accent.green())<12 && qAbs(c.blue()-accent.blue())<12) return true;
            }
            return false;
        };
        const bool quiet=!orange();
        models.setDownloadCount(2); pump(20);
        const bool counted=downloads->text().endsWith("2") && downloads->textFits() && orange();
        models.setDownloadCount(0); pump(20);
        check(quiet && counted && downloads->text()=="Downloads" && !orange(),"it shows a count and an orange icon while downloads run, and neither at 0 (M2)");
        // M1: one header row: "Models", the switch, the open tab's action on the right, a divider under it.
        auto *title=models.findChild<QLabel *>("modelsTitle");
        auto *header=models.findChild<QWidget *>("modelsHeader");
        auto *import=new QPushButton("Import…");
        models.setHeaderAction(ModelsTab::Library,import);
        models.setCurrentTab(ModelsTab::Library); pump(20);
        const auto centreY=[&](QWidget *w) { return w->mapTo(&models,w->rect().center()).y(); };
        const bool oneRow=title && header && title->text()=="Models" && qAbs(centreY(title)-centreY(tabs))<=2 && qAbs(centreY(import)-centreY(tabs))<=2 && qAbs(centreY(downloads)-centreY(tabs))<=2 &&
                          import->mapTo(&models,QPoint(import->width(),0)).x()<downloads->mapTo(&models,QPoint(0,0)).x() &&
                          title->geometry().right()<tabs->geometry().left() && import->mapTo(&models,QPoint(0,0)).x()>tabs->mapTo(&models,QPoint(tabs->width(),0)).x()+100;
        const bool libraryAction=import->isVisible();
        models.setCurrentTab(ModelsTab::Discover); pump(20);
        const bool discoverNone=!import->isVisible() && downloads->isVisible();
        bool rule=false;
        for (auto *line : models.findChildren<QFrame *>("hairline"))
            rule|=line->isVisible() && line->width()>=models.width()-1 && qAbs(line->mapTo(&models,QPoint(0,0)).y()-(header?header->geometry().bottom()+1:-9))<=1;
        check(oneRow && libraryAction && discoverNone && rule,
              QString("[row %1 library %2 discover %3 rule %4] ").arg(oneRow).arg(libraryAction).arg(discoverNone).arg(rule) +
              "Models has one header row: title, switch, the tab's own action (Library Import…, none on Discover) and Downloads at the right, and a divider under it (M1)");
        check(withoutOutline(tabs),"the Library | Discover switch has no outline");
        if (!captures.isEmpty()) { QDir().mkpath(captures); models.grab().save(QDir(captures).filePath("models-header.png")); }
    }
    check(TrainingTime::duration(0)=="0s" && TrainingTime::duration(59)=="59s" &&
          TrainingTime::duration(60)=="1m 0s" && TrainingTime::duration(3599)=="59m 59s",
          "training durations format seconds and minutes at unit boundaries");
    check(TrainingTime::duration(3600)=="1h 0m" && TrainingTime::duration(8400)=="2h 20m" &&
          TrainingTime::duration(86399)=="23h 59m" && TrainingTime::duration(86400)=="1d 0h" &&
          TrainingTime::duration(90061)=="1d 1h",
          "training durations convert long runs to hours and days");
    check(TrainingTime::duration(-1)=="—" && TrainingTime::duration(qInf())=="—" &&
          TrainingTime::duration(qQNaN())=="—",
          "unavailable training durations do not display invalid values");
    check(countOf(1,"adapter")=="1 adapter" && countOf(2,"adapter")=="2 adapters" &&
          countOf(1,"activity entry","activity entries")=="1 activity entry" && countOf(0,"chunk")=="0 chunks",
          "counts read \"1 adapter\" and \"2 adapters\", never \"adapter(s)\"");
    {
        const QString shown=displayDate("2026-11-19T12:24:57Z");
        check(!shown.contains('T') && shown.endsWith("2026") && displayDate("not a date")=="not a date",
              "backend timestamps show as readable dates and other text passes through");
    }
    {
        EmptyState empty("box","Nothing here","Add something to begin.");
        empty.setContent("Still nothing",QString());
        check(empty.title()=="Still nothing" && empty.accessibleName()=="Still nothing" &&
              !empty.findChild<QLabel *>("emptyStateBody")->isVisibleTo(&empty),
              "empty state updates its title and hides an empty body line");
    }
    {
        QWidget host; auto *row=new QHBoxLayout(&host);
        auto *first=new QPushButton("First",&host); auto *second=new QPushButton("Second",&host);
        row->addWidget(first); row->addWidget(second);
        host.show(); pump(40);
        // Offscreen windows never become active, so deliver the focus changes directly.
        auto focus=[](QWidget *w,QEvent::Type type,Qt::FocusReason reason) { QFocusEvent e(type,reason); QApplication::sendEvent(w,&e); };
        focus(second,QEvent::FocusIn,Qt::TabFocusReason); pump(20);
        auto *ring=host.findChild<QWidget *>("keyboardFocusRing");
        const bool shown=KeyboardFocusRing::target()==second && ring && ring->isVisible() &&
                         ring->geometry().contains(second->geometry());
        focus(second,QEvent::FocusOut,Qt::MouseFocusReason); focus(first,QEvent::FocusIn,Qt::MouseFocusReason); pump(20);
        check(shown && !KeyboardFocusRing::target() && !ring->isVisible(),
              "keyboard focus draws a ring around the button; mouse focus never does");
    }
    {
        // Icons never get an orange outline. Keyboard focus on an icon-only button draws a neutral ring.
        QWidget host; auto *row=new QHBoxLayout(&host);
        auto *icon=new QPushButton(&host); icon->setIcon(Theme::coloredIcon("search",QColor(Theme::textSecondary()),18));
        auto *text=new QPushButton("Text",&host);
        row->addWidget(icon); row->addWidget(text);
        host.show(); pump(40);
        QFocusEvent in(QEvent::FocusIn,Qt::TabFocusReason); QApplication::sendEvent(icon,&in); pump(20);
        bool accent=false, neutral=false;
        if (auto *ring=host.findChild<QWidget *>("keyboardFocusRing"); ring && ring->isVisible()) {
            const QImage image=ring->grab().toImage();
            const QColor orange(Theme::accentLabel()), grey(Theme::controlBorder());
            for (int y=0;y<image.height();++y) for (int x=0;x<image.width();++x) {
                const QColor c=image.pixelColor(x,y);
                // Not "near": windows.h defines that as an empty macro.
                const auto closeTo=[&c](const QColor &t) { return qAbs(c.red()-t.red())<24 && qAbs(c.green()-t.green())<24 && qAbs(c.blue()-t.blue())<24; };
                accent|=closeTo(orange); neutral|=closeTo(grey);
            }
        }
        QFocusEvent out(QEvent::FocusOut,Qt::MouseFocusReason); QApplication::sendEvent(icon,&out); pump(20);
        check(neutral && !accent && KeyboardFocusRing::ringColor(text)==QColor(Theme::accentLabel()),
              "keyboard focus on an icon-only button draws a neutral ring; text buttons keep the accent ring");
        // A click focuses a sidebar control; no rule may outline it in the accent.
        const QString orange=Theme::accentLabel().toLower();
        bool outlined=false;
        for (const auto &rule : Theme::qss().toLower().split('}')) {
            const QString selector=rule.section('{',0,0), body=rule.section('{',1);
            const bool icons=selector.contains("navbtn")||selector.contains("sidebartoggle")||selector.contains("sidebarnewchat")||selector.contains("themetoggle")||selector.contains("conversationicon");
            outlined|=icons && selector.contains(":focus") && body.contains("border") && body.contains(orange);
        }
        check(!outlined,"no sidebar or toolbar icon is outlined in orange when focused");
    }
    if (qEnvironmentVariableIsSet("MAGNITE_DOCS_DESIGN_CHECK")) return runDocsChecks(captures)?1:0;
    Fixture fixture;
    if (!fixture.listen(QHostAddress::LocalHost,0)) { check(false,"loopback fixture server: "+fixture.errorString()); return 1; }
    BackendClient client;
    client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
    {
        // Models › Library (Task 5.1): sections on the left, one list, a detail pane. Runs in every
        // --ui-check, alone with MAGNITE_LIBRARY_DESIGN_CHECK=1.
        const bool libraryOnly = qEnvironmentVariableIsSet("MAGNITE_LIBRARY_DESIGN_CHECK");
        auto *models = new ModelsPanel;
        models->useLibraryWorkspace();
        // Stored before the redesign: projects, folders and a pin. Only the pin is still shown.
        const QByteArray storedOrganization(R"({"projects":["Local assistant"],"folders":["Chat models"],"items":{"model:studio/sample-model":{"projects":["Local assistant"],"folder":"Chat models"},"adapter:fixture-adapter":{"pinned":true}},"collections":{"project:Local assistant":{"description":"kept"}}})");
        QSettings().setValue("library/organization", storedOrganization);
        QTemporaryDir chatData;
        ChatStore store(chatData.path() + "/chats");
        ChatTree conversation;
        conversation.addChild(ChatTree::kRoot, "user", "Project planning");
        const auto chatId = store.create();
        check(store.save(chatId, conversation), "Library fixture saves a real chat");
        LibraryPanel library(models);
        library.setBackendClient(&client);
        library.resize(1100, 720);
        library.show();
        models->setBackendClient(&client);
        pump(500);
        auto *sections = library.findChild<QListWidget *>("librarySections");
        auto *list = library.findChild<QTreeWidget *>("libraryList");
        auto *detail = library.findChild<QWidget *>("libraryDetail");
        const auto sectionNames = [&] {
            QStringList names;
            for (int i = 0; sections && i < sections->count(); ++i) names << sections->item(i)->data(Qt::UserRole + 1).toString();
            return names;
        };
        check(sections && list && detail && sectionNames() == QStringList{"Models", "Adapters", "Datasets", "Knowledge", "From other tools"},
              "Library lists Models, Adapters, Datasets, Knowledge and From other tools on the left");
        check(!library.findChild<QTabWidget *>("libraryTabs") && !library.findChild<QPushButton *>("libraryDownloads"),
              "Library has no Projects, Folders or History tabs and no Downloads button of its own");
        {
            bool tabsGone = true;
            for (auto *button : library.findChildren<QPushButton *>()) tabsGone &= !QStringList{"New project…", "New folder…", "Organize"}.contains(button->text());
            check(tabsGone, "Library no longer offers projects, folders or Organize");
        }
        const auto countOfSection = [&](int row) { return sections && sections->item(row) ? sections->item(row)->data(Qt::UserRole + 2).toInt() : -1; };
        check(countOfSection(0) == 2 && countOfSection(1) == 2 && countOfSection(2) == 1 && countOfSection(3) == 2 && countOfSection(4) == 3,
              "each section shows how many items the fixture has (2 models, 2 adapters, 1 dataset, 2 sources, 3 found elsewhere)");
        const auto detailButton = [&](const QString &name) { return detail ? detail->findChild<QPushButton *>(name) : nullptr; };
        const auto rowNames = [&] {
            QStringList names;
            for (int i = 0; list && i < list->topLevelItemCount(); ++i) names << list->topLevelItem(i)->text(0);
            return names;
        };
        const auto selectRow = [&](const QString &id) {
            for (int i = 0; list && i < list->topLevelItemCount(); ++i)
                if (list->topLevelItem(i)->data(0, Qt::UserRole).toString() == id) { list->setCurrentItem(list->topLevelItem(i)); pump(); return true; }
            return false;
        };
        {
            // L1: an embedding model with a long snapshot path and a long training note. The detail pane must fit
            // inside the Library at the widths the Library gets in the app (1280 and the 1024 minimum window).
            fixture.extraModels = QJsonArray{QJsonObject{{"id","BAAI/bge-m3"},{"name","bge-m3"},{"source","huggingface"},{"ref","BAAI/bge-m3"},
                {"architecture","XLMRobertaModel"},{"size_mb",2100},{"trainable",false},
                {"path",QDir::homePath()+"/.cache/huggingface/hub/models--BAAI--bge-m3/snapshots/5617a9f61b028005a4858fdac845db406d8b39ab"},
                {"trainable_reason","Embedding models turn text into vectors for Knowledge search; they can't be fine-tuned into a chat adapter."}}};
            library.refreshSection("models"); pump(400);
            library.showSection("models", "BAAI/bge-m3"); pump(200);
            auto *detailScroll = library.findChild<QScrollArea *>("libraryDetailScroll");
            for (int width : {998, 742}) {
                library.resize(width, 700); pump(120);
                const QRect pane = detailScroll ? QRect(detailScroll->mapTo(&library, QPoint(0, 0)), detailScroll->size()) : QRect();
                const QStringList clipped = detailScroll ? TextFit::clippedText(detailScroll) : QStringList{"no detail pane"};
                check(library.width() == width && detailScroll && detailScroll->isVisible() && pane.right() < library.width() && pane.bottom() < library.height(),
                      QString("Library detail pane fits inside a %1px Library (Library %2px, pane right edge %3)").arg(width).arg(library.width()).arg(pane.right()));
                check(clipped.isEmpty(), TextFit::describe(QString::number(width), "Library detail pane with a long path and note", clipped));
            }
            fixture.extraModels = QJsonArray{};
            library.resize(1100, 720);
            library.refreshSection("models"); pump(400);
        }
        {
            // E2–E4 (L2–L11): three panes split by full-height lines, the storage card at the bottom of the
            // sections, a one-line list header, the table's columns and status, and the detail pane's layout.
            fixture.extraModels = QJsonArray{
                QJsonObject{{"id","Qwen/Qwen3-0.6B-GGUF"},{"name","Qwen3-0.6B"},{"source","huggingface"},{"ref","Qwen/Qwen3-0.6B-GGUF"},
                            {"size_mb",640},{"license","apache-2.0"},{"path","/models/Qwen3-0.6B-Q8_0.gguf"}},
                QJsonObject{{"id","HuggingFaceTB/SmolLM2-135M-Instruct"},{"name","SmolLM2-135M-Instruct"},{"source","huggingface"},
                            {"ref","HuggingFaceTB/SmolLM2-135M-Instruct"},{"size_mb",270},{"path","/models/smollm2"}}};
            library.resize(1100, 720);
            library.refreshSection("models"); pump(400);
            library.showSection("models", "Qwen/Qwen3-0.6B-GGUF"); pump(200);
            QList<QFrame *> vertical;
            for (auto *line : library.findChildren<QFrame *>("hairline"))
                if (line->isVisible() && line->height() > line->width() && line->height() >= library.height() - 2) vertical << line;
            auto *side = library.findChild<QWidget *>("librarySide");
            auto *detailScroll = library.findChild<QScrollArea *>("libraryDetailScroll");
            const int sideRight = side ? side->mapTo(&library, QPoint(side->width(), 0)).x() : -1;
            const int detailLeft = detailScroll ? detailScroll->mapTo(&library, QPoint(0, 0)).x() : -1;
            bool betweenSections = false, beforeDetail = false;
            for (auto *line : vertical) {
                const int x = line->mapTo(&library, QPoint(0, 0)).x();
                betweenSections |= qAbs(x - sideRight) <= 1;
                beforeDetail |= qAbs(x + line->width() - detailLeft) <= 1;
            }
            check(betweenSections && beforeDetail, QString("full-height divider lines split sections | items | detail (%1 vertical lines) (L2)").arg(vertical.size()));
            auto *listHeader = library.findChild<QWidget *>("libraryListHeader");
            bool underHeader = false;
            for (auto *line : library.findChildren<QFrame *>("hairline"))
                underHeader |= line->isVisible() && line->width() > line->height() && listHeader &&
                               qAbs(line->mapTo(&library, QPoint(0, 0)).y() - listHeader->mapTo(&library, QPoint(0, listHeader->height())).y()) <= 1;
            check(underHeader, "a divider line runs under the list header (L2)");
            {
                // No card fill behind the panes: the detail pane shows the page colour.
                const QImage image = library.grab().toImage();
                const qreal dpr = image.devicePixelRatio();
                const QColor page = image.pixelColor(int((library.width() / 2) * dpr), int((library.height() - 20) * dpr));
                const QColor pane = detailScroll ? image.pixelColor(int((detailLeft + 8) * dpr), int((library.height() - 20) * dpr)) : QColor();
                check(pane == page, "the detail pane sits on the page colour, not a floating card (L2): " + pane.name() + " vs " + page.name());
            }
            auto *title = library.findChild<QLabel *>("libraryListTitle");
            auto *count = library.findChild<QLabel *>("libraryListCount");
            auto *filter = library.findChild<QLineEdit *>("librarySearch");
            const auto midY = [&](QWidget *w) { return w ? w->mapTo(&library, w->rect().center()).y() : -99; };
            check(title && count && filter && title->text() == "Models" && count->text() == "4 on this computer" && count->isVisible() &&
                  qAbs(midY(title) - midY(count)) <= 2 && qAbs(midY(filter) - midY(title)) <= 2 && filter->width() <= 200 &&
                  count->mapTo(&library, QPoint(0, 0)).x() - title->mapTo(&library, QPoint(title->width(), 0)).x() <= 14 &&
                  filter->placeholderText() == "Filter",
                  "the list header reads \"Models  4 on this computer\" on one line with a compact Filter at the right (L5): " + (count ? count->text() : QString()));
            check(library.headerAction() == library.findChild<QPushButton *>("libraryAction") && withoutOutline(library.headerAction()) &&
                  !library.headerAction()->property("primary").toBool(),
                  "the section's action is a quiet button the Models header can take, not an orange button in the list (L5, M1)");
            library.setStorage(QJsonObject{{"workspace", QJsonObject{{"bytes", 1.6e9}}}, {"models", QJsonObject{{"bytes", 20.0e9}}},
                                           {"free_bytes", 412.0e9}, {"data_directory", QDir::homePath() + "/.magnite"}});
            pump(40);
            auto *storage = library.findChild<QFrame *>("libraryStorage");
            auto *use = library.findChild<QLabel *>("libraryStorageUse");
            auto *folder = library.findChild<QLabel *>("libraryStorageFolder");
            auto *bar = library.findChild<QProgressBar *>("libraryStorageBar");
            const QString expectedUse = "21.6 GB used · 412 GB free";
            check(storage && storage->isVisible() && side && storage->mapTo(side, QPoint(0, storage->height())).y() >= side->height() - 16 &&
                  use && use->text() == expectedUse && use->height() < 2 * use->fontMetrics().height() && bar && bar->isVisible() && bar->value() > 0 && folder && folder->text() == QDir::toNativeSeparators("~/.magnite") &&   // "~\\.magnite" on Windows
                 
                  QFontInfo(folder->font()).family() == QFontInfo(QFont(Theme::monoFont())).family(),
                  "storage is a card pinned at the bottom of the sections with a bar, \"" + expectedUse + "\" and a mono ~/.magnite (L4): " +
                  (use ? use->text() : QString()) + " | " + (folder ? folder->text() : QString()));
            int storageAsked = 0;
            QObject::connect(&library, &LibraryPanel::storageSettingsRequested, &library, [&storageAsked] { ++storageAsked; });
            for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                const QPointF at(4, 4);
                QMouseEvent click(type, at, use->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(use, &click);
            }
            check(storageAsked == 1 && storage->cursor().shape() == Qt::PointingHandCursor, "a click anywhere on the storage card asks for the storage settings");
            QStringList headers;
            for (int column = 0; list && column < 5; ++column) headers << list->headerItem()->text(column);
            check(headers == QStringList{"Model", "Format", "Size", "Last used", "Status"},
                  "the Models columns are MODEL / FORMAT / SIZE / LAST USED / STATUS (L6): " + headers.join(", "));
            const auto itemFor = [&](const QString &id) -> QTreeWidgetItem * {
                for (int i = 0; list && i < list->topLevelItemCount(); ++i)
                    if (list->topLevelItem(i)->data(0, Qt::UserRole).toString() == id) return list->topLevelItem(i);
                return nullptr;
            };
            auto *qwen = itemFor("Qwen/Qwen3-0.6B-GGUF");
            auto *smol = itemFor("HuggingFaceTB/SmolLM2-135M-Instruct");
            check(qwen && qwen->text(1) == "GGUF Q8_0" && qwen->data(0, Qt::UserRole + 1).toString() == "Qwen/Qwen3-0.6B-GGUF" &&
                  smol && smol->data(0, Qt::UserRole + 1).toString() == "HuggingFaceTB",
                  "Format shows the quant and the second line is the repo id, or only the publisher when the name is the repo's (L6, L7)");
            library.setLoadedModel("Qwen/Qwen3-0.6B-GGUF"); pump(40);
            qwen = itemFor("Qwen/Qwen3-0.6B-GGUF");
            const bool now = qwen && qwen->text(3) == "Now" && qwen->text(4) == "Loaded";
            library.setLoadedModel({}); pump(40);
            qwen = itemFor("Qwen/Qwen3-0.6B-GGUF");
            check(now && qwen && qwen->text(3) == "Just now" && itemFor("HuggingFaceTB/SmolLM2-135M-Instruct")->text(3) == "—",
                  "Last used reads Now while loaded, then when it was last loaded; never-loaded models show — (L6)");
            library.setLoadedModel("Qwen/Qwen3-0.6B-GGUF"); pump(40);
            {
                // L8, L9: a 3px accent edge on the selected row; the status at the right edge in its tone, with no dot.
                library.showSection("models", "Qwen/Qwen3-0.6B-GGUF"); pump(80);
                qwen = itemFor("Qwen/Qwen3-0.6B-GGUF");
                const QImage image = list ? list->viewport()->grab().toImage() : QImage();
                const qreal dpr = image.devicePixelRatio();
                const QRect row = qwen ? list->visualItemRect(qwen) : QRect();
                const QColor edge = image.pixelColor(int(1 * dpr), int(row.center().y() * dpr));
                const QRect status = qwen ? list->visualRect(list->indexFromItem(qwen, 4)) : QRect();
                const QColor green(Theme::statusSuccess());
                int left = 1 << 30, right = -1;
                for (int y = int(status.top() * dpr); y < int(status.bottom() * dpr); ++y)
                    for (int x = int(status.left() * dpr); x < int(status.right() * dpr); ++x) {
                        const QColor c = image.pixelColor(x, y);
                        if (qAbs(c.red() - green.red()) < 40 && qAbs(c.green() - green.green()) < 40 && qAbs(c.blue() - green.blue()) < 40) { left = qMin(left, x); right = qMax(right, x); }
                    }
                check(qAbs(edge.red() - QColor(Theme::accentPrimary()).red()) < 12 && qAbs(edge.green() - QColor(Theme::accentPrimary()).green()) < 12,
                      "the selected row has an accent edge at its left (L8): " + edge.name());
                check(right > 0 && right >= int((status.right() - 24) * dpr) && left > int((status.left() + 16) * dpr),
                      QString("the Loaded status sits at the right edge in green, with no dot before it (L9): %1..%2 in %3..%4")
                          .arg(left).arg(right).arg(int(status.left() * dpr)).arg(int(status.right() * dpr)));
                if (!captures.isEmpty()) { QDir().mkpath(captures); library.grab().save(QDir(captures).filePath("library-design.png")); }
            }
            {
                // L10, L11: the actions in one row (main, New chat, ⋯); View in Discover and Show in folder only in the menu;
                // key/value rows right-aligned with dividers.
                auto *main = detailButton("libraryPrimary");
                auto *second = detailButton("librarySecondary");
                auto *more = detailButton("libraryMore");
                check(main && second && more && main->text() == "Unload" && second->text() == "New chat" && more->isVisible() &&
                      qAbs(midY(main) - midY(second)) <= 1 && qAbs(midY(main) - midY(more)) <= 1 && main->width() > second->width(),
                      "the detail pane's actions are one row: a wide Unload, New chat and ⋯ (L10)");
                bool stray = false;
                for (auto *button : detail->findChildren<QPushButton *>())
                    stray |= button->isVisible() && QStringList{"View in Discover", "Show in folder"}.contains(button->text());
                QStringList entries;
                for (auto *action : more->menu()->actions()) if (action->isVisible() && !action->isSeparator()) entries << action->text();
                check(!stray && entries.contains("View in Discover"), "View in Discover and Show in folder sit in the ⋯ menu, not loose in the pane (L11): " + entries.join(", "));
                QString chatWith;
                auto chatConnection = QObject::connect(&library, &LibraryPanel::chatRequested, &library, [&](const QString &id) { chatWith = id; });
                second->click();
                QObject::disconnect(chatConnection);
                check(chatWith == "Qwen/Qwen3-0.6B-GGUF", "New chat in the detail pane asks for a chat with that model");
                QStringList keys; bool rightAligned = true, divided = true;
                for (auto *fact : detail->findChildren<QWidget *>("libraryFact")) {
                    if (!fact->isVisible()) continue;
                    keys << fact->findChild<QLabel *>("libraryFactKey")->text();
                    auto *value = fact->findChild<QLabel *>("libraryFactValue");
                    rightAligned &= (value->alignment() & Qt::AlignRight) && value->geometry().right() >= fact->width() - 2;
                    divided &= fact->property("rowDivider").toBool();
                }
                check(keys == QStringList{"Engine", "File", "Adapters that fit", "Source"} && rightAligned && divided,
                      "the detail pane lists Engine, File, Adapters that fit and Source, values at the right, a divider under each (L10): " + keys.join(", "));
            }
            library.setLoadedModel({});
            fixture.extraModels = QJsonArray{};
            library.refreshSection("models"); pump(400);
        }
        // Models
        library.showSection("models");
        pump();
        check(library.currentSection() == "models" && rowNames().contains("Sample local model"), "Models section lists the local models");
        check(selectRow("studio/sample-model"), "a model row can be selected");
        auto *primary = detailButton("libraryPrimary");
        check(primary && primary->isVisible() && primary->text() == "Load",
              "a model that is not loaded shows Load in the detail pane");
        QString loaded;
        auto loadConnection = QObject::connect(models, &ModelsPanel::loadRequested, &library, [&](const QString &id) { loaded = id; });
        if (primary) primary->click();
        check(loaded == "studio/sample-model", "Load in the detail pane asks to load that model");
        QObject::disconnect(loadConnection);
        library.setLoadedModel("studio/sample-model");
        pump();
        primary = detailButton("libraryPrimary");
        check(primary && primary->text() == "Unload" && list && list->currentItem() && list->currentItem()->text(4) == "Loaded",
              "the loaded model shows Unload and the Loaded status");
        int unloads = 0;
        QObject::connect(&library, &LibraryPanel::unloadRequested, &library, [&] { ++unloads; });
        if (primary) primary->click();
        check(unloads == 1, "Unload in the detail pane asks to unload the model");
        library.setLoadedModel({});
        {
            const auto drawn = [](QPushButton *button) {
                if (!button) return false;
                const QImage image = button->icon().pixmap(16, 16).toImage();
                for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x) if (image.pixelColor(x, y).alpha() > 0) return true;
                return false;
            };
                Q_UNUSED(drawn);
            auto *more = detailButton("libraryMore");
            auto *menu = more ? more->menu() : nullptr;
            const auto iconDrawn = [](QAction *action) {
                if (!action) return false;
                const QImage image = action->icon().pixmap(16, 16).toImage();
                for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x) if (image.pixelColor(x, y).alpha() > 0) return true;
                return false;
            };
            check(menu && iconDrawn(menu->findChild<QAction *>("libraryDelete")) && iconDrawn(menu->findChild<QAction *>("libraryPin")),
                  "the detail pane's ⋯ menu draws Delete and Pin with their icons");
        }
        const auto menuAction = [&](const QString &name) -> QAction * {
            auto *more = detailButton("libraryMore");
            return more && more->menu() ? more->menu()->findChild<QAction *>(name) : nullptr;
        };
        QStringList opened;
        QObject::connect(&library, &LibraryPanel::openModelRequested, &library, [&](const QString &repo) { opened << repo; });
        if (auto *discover = menuAction("libraryDiscoverLink"); discover && discover->isVisible()) discover->trigger();
        check(opened == QStringList{"studio/sample-model"}, "a Hugging Face model's detail opens its Discover page");
        {
            auto *pin = menuAction("libraryPin");
            const bool before = pin && pin->property("pinned").toBool();
            if (pin) pin->trigger();
            pump();
            pin = menuAction("libraryPin");
            check(pin && pin->property("pinned").toBool() != before && rowNames().value(0) == "Sample local model",
                  "Pin in the detail pane pins the model and keeps it at the top");
            const auto saved = QJsonDocument::fromJson(QSettings().value("library/organization").toByteArray()).object();
            check(saved["projects"].toArray() == QJsonArray{"Local assistant"} && saved["folders"].toArray() == QJsonArray{"Chat models"} &&
                  saved["collections"].toObject().contains("project:Local assistant") &&
                  saved["items"].toObject()["model:studio/sample-model"].toObject()["folder"].toString() == "Chat models",
                  "pinning keeps the stored projects, folders and assignments untouched");
            if (pin) pin->trigger();
            pump();
        }
        // Adapters
        library.showSection("adapters", "fixture-adapter-2");
        pump();
        check(library.currentSection() == "adapters" && sections && sections->currentRow() == 1 &&
              list && list->currentItem() && list->currentItem()->data(0, Qt::UserRole).toString() == "fixture-adapter-2",
              "showSection opens Adapters with the asked-for adapter selected");
        primary = detailButton("libraryPrimary");
        check(primary && primary->isVisible() && primary->text() == "Activate", "selecting an adapter row shows Activate in the detail pane");
        check(selectRow("fixture-adapter") && detailButton("libraryPrimary") && detailButton("libraryPrimary")->text() == "Deactivate" &&
              list->currentItem()->text(4) == "Active", "the active adapter shows Active and Deactivate");
        QString requestedRun;
        QObject::connect(&library, &LibraryPanel::runDetailsRequested, &library, [&](const QString &id) { requestedRun = id; });
        if (auto *secondary = detailButton("librarySecondary"); secondary && secondary->text() == "View run") secondary->click();
        check(requestedRun == "fixture-job", "an adapter's View run opens its training run");
        check(rowNames().value(0) == "Support assistant", "a pinned adapter stays at the top of its section");
        {
            LibraryPanel linked(new ModelsPanel);
            linked.showSection("adapters");
            linked.setSectionData("adapters", QJsonArray{
                QJsonObject{{"id", "lnk-1"}, {"base_model", "org/llama"}, {"path", "/home/u/Projects/Robin_LoRA/a"},
                            {"meta", QJsonObject{{"linked", true}, {"base_available", false}}}},
                QJsonObject{{"id", "own"}, {"base_model", "org/llama"}, {"path", "/x"}}});
            linked.showSection("adapters", "lnk-1");
            QString wanted;
            QObject::connect(&linked, &LibraryPanel::openModelRequested, &linked, [&](const QString &repo) { wanted = repo; });
            auto *linkedDetail = linked.findChild<QWidget *>("libraryDetail");
            auto *find = linkedDetail ? linkedDetail->findChild<QAction *>("libraryFindBase") : nullptr;
            if (find && find->isVisible()) find->trigger();
            linked.showSection("adapters", "own");
            check(wanted == "org/llama" && find && !find->isVisible(),
                  "a linked adapter without its base model offers Find base model for that repo; an own adapter does not");
        }
        {
            // E5 (L12, Review Focus 4): an empty section keeps the three panes and shows its empty line in the middle one.
            LibraryPanel bare(new ModelsPanel);
            bare.resize(1100, 720); bare.show(); pump(40);
            bool inLayout = true; QStringList empties;
            for (const QString section : {"models", "adapters", "datasets", "knowledge", "other"}) {
                bare.showSection(section); pump(20);
                auto *empty = bare.findChild<QLabel *>("libraryEmpty");
                auto *centre = bare.findChild<QWidget *>("libraryCentre");
                auto *side = bare.findChild<QWidget *>("librarySide");
                auto *count = bare.findChild<QLabel *>("libraryListCount");
                inLayout &= count && count->isVisible() && count->text().startsWith("0 ");   // the header keeps "0 on this computer"
                inLayout &= empty && empty->isVisible() && centre && empty->parentWidget() == centre && side && side->isVisible() &&
                            !bare.findChild<QScrollArea *>("libraryDetailScroll")->isVisible();
                if (empty) empties << empty->text();
            }
            check(inLayout, "each empty Library section shows its empty line in the middle pane, beside the sections: " + empties.join(" | "));
            if (!captures.isEmpty()) { bare.showSection("adapters"); pump(20); bare.grab().save(QDir(captures).filePath("library-empty.png")); }
        }
        // Datasets
        library.showSection("datasets");
        pump();
        check(rowNames() == QStringList{"Example conversations.jsonl"} && selectRow("fixture-data"), "Datasets section lists imported datasets");
        QString runDataset;
        QObject::connect(&library, &LibraryPanel::newRunRequested, &library, [&](const QString &id) { runDataset = id; });
        primary = detailButton("libraryPrimary");
        if (primary && primary->text() == "New run with this") primary->click();
        check(runDataset == "fixture-data", "New run with this asks for a training run on that dataset");
        // Knowledge
        library.showSection("knowledge");
        pump();
        check(rowNames().contains("Project guide.md") && selectRow("doc-1") && detailButton("libraryPrimary") &&
              detailButton("libraryPrimary")->text() == "Re-index", "Knowledge section lists sources with Re-index");
        {
            auto *busy = library.findChild<BusyMessage *>("libraryBusy");
            fixture.holdRagWork = true; fixture.ragIngests = 0;
            library.addKnowledgeFiles({"/documents/handbook.pdf"});
            pump();
            check(busy && busy->isVisible() && busy->text() == "Indexing handbook.pdf…" && fixture.ragIngests == 1,
                  "Knowledge indexing shows “Indexing <file>…” while the file is indexed");
            fixture.holdRagWork = false;
            for (auto &socket : fixture.heldRagWork) if (socket) {
                socket->write("HTTP/1.1 201 Created\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: 46\r\n\r\n{\"id\":\"doc-3\",\"name\":\"handbook.pdf\",\"chunks\":3}");
                socket->disconnectFromHost();
            }
            fixture.heldRagWork.clear();
            pump(300);
            check(busy && !busy->isVisible(), "the indexing message goes away once the file is indexed");
        }
        // From other tools
        library.showSection("other");
        pump();
        check(rowNames().contains("mistral-7b-instruct") && rowNames().contains("microsoft/phi-3-mini"),
              "From other tools lists what the scan linked and the leftovers it found");
        check(selectRow("leftover:left-1") && detailButton("libraryPrimary") && detailButton("libraryPrimary")->text() == "Delete…",
              "a leftover offers Delete… as its action");
        {   // A Windows path (backslashes) wraps in the detail pane instead of widening it: CI on Windows cut it at Large.
            const int stored = QSettings().value("appearance/interfaceSize", 1).toInt();
            QSettings().setValue("appearance/interfaceSize", 2); Theme::applyPreferences(); pump(80);
            const bool selected = selectRow("leftover:left-win");
            pump(80);
            const auto found = TextFit::clippedText(&library);
            check(selected && found.isEmpty(), TextFit::describe("Large", "library Windows path", found));
            QSettings().setValue("appearance/interfaceSize", stored); Theme::applyPreferences(); pump(80);
        }
        check(selectRow("linked:lnk-model") && detailButton("libraryPrimary") && detailButton("libraryPrimary")->text() == "Open in Library",
              "a linked model offers Open in Library");
        // Section actions and empty selection
        const QStringList actions{"Import…", "Import…", "Import…", "Add files…", "Scan again"};
        bool actionsRight = true;
        for (int i = 0; i < actions.size(); ++i) {
            library.showSection(QStringList{"models", "adapters", "datasets", "knowledge", "other"}[i]);
            auto *action = library.findChild<QPushButton *>("libraryAction");
            actionsRight &= action && action->isVisible() && action->text() == actions[i];
        }
        check(actionsRight, "each section's main button names its action, the tooltip says what it imports (Import…, Add files…, Scan again)");
        {
            // Text fit at a small window width, every interface size, every section.
            const int storedSize = QSettings().value("appearance/interfaceSize", 1).toInt();
            library.resize(800, 700); pump(120);
            for (int size : {1, 0, 2}) {
                QSettings().setValue("appearance/interfaceSize", size); Theme::applyPreferences(); pump(120);
                for (const QString section : {"models", "adapters", "datasets", "knowledge", "other"}) {
                    library.showSection(section);
                    if (list && list->topLevelItemCount()) list->setCurrentItem(list->topLevelItem(list->topLevelItemCount() - 1));
                    pump(100);
                    const auto found = TextFit::clippedText(&library);
                    check(found.isEmpty(), TextFit::describe(TextFit::sizeName(size), "library " + section, found));
                    if (section == "other") {
                        bool shown = sections != nullptr;
                        for (int i = 0; sections && i < sections->count(); ++i)
                            shown &= sections->viewport()->rect().contains(sections->visualItemRect(sections->item(i)));
                        check(shown, QString("[%1] every section").arg(TextFit::sizeName(size)) + QString(" stays in view with the last one open"));
                    }
                }
            }
            QSettings().setValue("appearance/interfaceSize", storedSize); Theme::applyPreferences();
            library.resize(1100, 720); pump(120);
        }
        {
            // A 70-character model name elides in the list with the whole name in its tooltip.
            library.showSection("models");
            QTreeWidgetItem *longRow = nullptr;
            for (int i = 0; list && i < list->topLevelItemCount(); ++i)
                if (list->topLevelItem(i)->data(0, Qt::UserRole).toString().startsWith("studio/long-model")) longRow = list->topLevelItem(i);
            check(longRow && longRow->toolTip(0).contains("studio/long-model-name-for-layout-review-in-a-small-window"),
                  "a long model name keeps its whole name in the row's tooltip");
        }
        {
            library.showSection("other"); pump();
            bool allShown = sections != nullptr;
            for (int i = 0; sections && i < sections->count(); ++i)
                allShown &= sections->viewport()->rect().contains(sections->visualItemRect(sections->item(i)));
            check(allShown, "every section stays in view with the last one open, at every interface size");
            library.showSection("models");
        }
        check(library.minimumSizeHint().width() <= 800, QString("Library fits beside the open sidebar in the narrowest window, 800px (needs %1px)").arg(library.minimumSizeHint().width()));
        library.recordActivity("example/model", "Download", "Failed", "Connection interrupted");
        check(library.recentActivity(5).value(0).name == "example/model", "Library still keeps the activity record Home reads");
        if (!captures.isEmpty()) {
            QDir().mkpath(captures);
            for (const QString section : {"models", "adapters", "datasets", "knowledge", "other"}) {
                library.showSection(section);
                if (list && list->topLevelItemCount()) list->setCurrentItem(list->topLevelItem(0));
                pump(80);
                library.grab().save(QDir(captures).filePath("library-" + section + ".png"));
            }
        }
        library.hide();
        // Recents and the chat menus (kept from the old Library block; the project lookup is now a stub).
        const auto clickVisible = [&](QWidget *root, const QString &label) {
            for (auto *button : root->findChildren<QPushButton *>()) {
                if (button->isVisible() && button->text() == label) {
                    button->click();
                    return true;
                }
            }
            return false;
        };
        const auto armDialog = [&](const QString &title, const QString &action, const QString &name = {}) {
            QTimer::singleShot(40, &library, [&, title, action, name] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                check(dialog && dialog->windowTitle() == title, "Library opens " + title);
                if (!dialog) return;
                check(dialog->grab().toImage().pixelColor(0, 0).alpha() == 0, title + " has a transparent rounded corner");
                if (!name.isEmpty()) {
                    if (auto *field = dialog->findChild<QLineEdit *>()) field->setText(name);
                }
                if (!clickVisible(dialog, action)) dialog->reject();
            });
        };
        {
            library.show();
            for (const QString section : {"models", "adapters"}) {
                library.showSection(section);
                pump();
                const QString title = section == "models" ? "Import model" : "Import adapter";
                armDialog(title, "Cancel");
                check(clickVisible(&library, "Import…"), title + " opens its own rounded form");
                pump();
            }
            library.hide();
        }
        ChatHistoryList groupedHistory;
        groupedHistory.useConversationWorkspace();
        groupedHistory.setProjectLookup([chatId](const QString &id) { return id == chatId ? QStringList{"Local assistant"} : QStringList(); });
        groupedHistory.setChats(store.list(), chatId);
        auto *groupedRows = groupedHistory.findChild<QListWidget *>("historyList");
        check(groupedRows && groupedRows->count() == 3 && groupedRows->item(0)->text() == "Projects" &&
              groupedRows->item(1)->text() == "Local assistant" &&
              groupedRows->item(2)->data(Qt::UserRole).toString() == chatId,
              "Conversation history groups the saved chat under its Library project");
        groupedHistory.show();
        auto *searchToggle = groupedHistory.findChild<QPushButton *>("conversationSearchToggle");
        auto *searchField = groupedHistory.findChild<QLineEdit *>();
        check(searchToggle && !searchToggle->icon().isNull() && searchField && searchField->isHidden(),
              "Conversation search starts as an icon beside the heading");
        if (searchToggle && searchField && groupedRows) {
            searchToggle->click();
            searchField->setText("unmatched");
            check(searchField->isVisibleTo(&groupedHistory) && groupedRows->count() == 0,
                  "Conversation search opens and filters the history");
            searchToggle->click();
            check(searchField->isHidden() && searchField->text().isEmpty() && groupedRows->count() == 3,
                  "Closing conversation search restores all rows");
        }
        {   // Pinned / Projects / Recents sections
            QSettings().remove("sidebar/collapsedSections");
            const QDateTime now=QDateTime::currentDateTimeUtc();
            const QList<ChatSummary> chats{{"a","Alpha",false,now,now,true},{"b","Beta",false,now,now,false},{"c","Gamma",false,now,now,true},{"d","Delta",false,now,now,false}};
            ChatHistoryList sectioned; sectioned.useConversationWorkspace();
            sectioned.setProjectLookup([](const QString &id){ return id=="a"||id=="b" ? QStringList{"Atlas"} : QStringList(); });
            sectioned.setChats(chats,"");
            auto *rows=sectioned.findChild<QListWidget *>("historyList");
            const auto texts=[rows]{ QStringList t; for(int i=0;rows && i<rows->count();++i) t<<rows->item(i)->text(); return t; };
            check(texts()==QStringList({"Pinned","Alpha","Gamma","Projects","Atlas","Alpha","Beta","Recent","Delta"}),
                  "Conversations: a pinned project chat also stays under its project; a pinned chat outside projects is listed once; Recent holds the rest");
            if(rows){
                const auto kind=[rows](int r){ return rows->item(r)->data(ChatHistoryList::kKindRole).toInt(); };
                check(kind(0)==ChatHistoryList::SectionRow && kind(1)==ChatHistoryList::ChatRow && kind(4)==ChatHistoryList::ProjectRow &&
                      rows->item(4)->data(ChatHistoryList::kCountRole).toInt()==2 &&
                      rows->item(5)->data(ChatHistoryList::kNestedRole).toBool() && !rows->item(1)->data(ChatHistoryList::kNestedRole).toBool() &&
                      rows->item(8)->data(ChatHistoryList::kUpdatedRole).toDateTime()==now,
                      "Conversations: rows carry their kind, a project's chat count, nesting and each chat's last change");
                check(rows->visualItemRect(rows->item(0)).height()==ChatHistoryList::kWorkspaceSectionHeight &&
                      rows->visualItemRect(rows->item(1)).height()==ChatHistoryList::kWorkspaceRowHeight,
                      "Conversations: section labels are taller than rows, for air above them");
            }
            {
                const QDateTime t0=QDateTime::currentDateTimeUtc();
                check(ChatHistoryList::relativeAge(t0.addSecs(-20),t0)=="now" && ChatHistoryList::relativeAge(t0.addSecs(-5*60),t0)=="5m" &&
                      ChatHistoryList::relativeAge(t0.addSecs(-3*3600),t0)=="3h" && ChatHistoryList::relativeAge(t0.addDays(-2),t0)=="2d" &&
                      ChatHistoryList::relativeAge(t0.addDays(-15),t0)=="2w" && ChatHistoryList::relativeAge(t0.addDays(-95),t0)=="3mo" &&
                      ChatHistoryList::relativeAge(t0.addDays(-400),t0)=="1y" && ChatHistoryList::relativeAge(QDateTime(),t0).isEmpty() &&
                      ChatHistoryList::relativeAge(t0.addSecs(120),t0)=="now",
                      "S7: ages stay short: now, 5m, 3h, 2d, 2w, 3mo, 1y; a missing or future time is blank or now");
            }
            if(rows){   // the ⋯ at a chat row's right edge opens its menu and does not open the chat
                QStringList opened; QObject::connect(&sectioned,&ChatHistoryList::openRequested,&sectioned,[&](const QString &id){ opened<<id; });
                sectioned.resize(260,500); sectioned.show(); pump();
                const QRect r=rows->visualItemRect(rows->item(8));
                const QPoint at(r.right()-14,r.center().y());
                QMouseEvent press(QEvent::MouseButtonPress,QPointF(at),rows->viewport()->mapToGlobal(QPointF(at)),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                QApplication::sendEvent(rows->viewport(),&press); pump();
                QMenu *menu=nullptr; for(auto *w:QApplication::topLevelWidgets()) if(auto *m=qobject_cast<QMenu *>(w); m && m->isVisible() && m->objectName()=="conversationOptions") menu=m;
                check(menu && opened.isEmpty(),"Conversations: the row's ⋯ opens the options menu without opening the chat");
                if(menu) menu->close();
                sectioned.hide(); pump();
            }
            if(rows){
                emit rows->itemClicked(rows->item(0));
                check(texts()==QStringList({"Pinned","Projects","Atlas","Alpha","Beta","Recent","Delta"}),"Conversations: clicking a section heading folds it");
                ChatHistoryList again; again.useConversationWorkspace(); again.setChats(chats,"");
                auto *againRows=again.findChild<QListWidget *>("historyList");
                check(againRows && againRows->count()==4 && againRows->item(0)->text()=="Pinned" && againRows->item(1)->text()=="Recent","Conversations: a folded section stays folded after a restart");
                emit rows->itemClicked(rows->item(0));
                check(rows->count()==9,"Conversations: clicking the heading again unfolds it");
            }
            QStringList pinCalls;
            QObject::connect(&sectioned,&ChatHistoryList::pinRequested,&sectioned,[&](const QString &id,bool pin){ pinCalls<<id+(pin?":pin":":unpin"); });
            QMenu *unpinMenu=sectioned.contextMenuFor("a"), *pinMenu=sectioned.contextMenuFor("b");
            check(unpinMenu->actions().first()->text()=="Unpin" && pinMenu->actions().first()->text()=="Pin","Conversations: the row menu offers Pin or Unpin to match the chat");
            unpinMenu->actions().first()->trigger(); pinMenu->actions().first()->trigger();
            check(pinCalls==QStringList({"a:unpin","b:pin"}),"Conversations: Pin and Unpin ask for the right change");
            delete unpinMenu; delete pinMenu;
            QSettings().remove("sidebar/collapsedSections");
        }
        ChatPanel renamePanel;
        renamePanel.setChatStore(&store);
        ChatHistoryController renameController(&store, &renamePanel, &groupedHistory, &library);
        std::unique_ptr<QMenu> conversationOptions(groupedHistory.contextMenuFor(chatId));
        conversationOptions->ensurePolished();
        check(conversationOptions->testAttribute(Qt::WA_TranslucentBackground) &&
              !conversationOptions->actions().first()->icon().isNull(), "Conversation options use the rounded menu with action icons");
        armDialog("Rename conversation", "Save", "Updated project chat");
        conversationOptions->actions().at(1)->trigger();
        check(store.list().first().title == "Updated project chat", "The rounded rename dialog saves the new title");
        {   // pinning end to end: menu -> controller -> panel -> store -> list
            std::unique_ptr<QMenu> pinMenu(groupedHistory.contextMenuFor(chatId));
            check(pinMenu->actions().first()->text() == "Pin", "A saved chat's menu offers Pin");
            pinMenu->actions().first()->trigger();
            const auto pinnedNow = [&] { for (const auto &row : store.list()) if (row.id == chatId) return row.pinned; return false; };
            QStringList rowTexts; for (int i = 0; groupedRows && i < groupedRows->count(); ++i) rowTexts << groupedRows->item(i)->text();
            check(pinnedNow() && rowTexts.value(0) == "Pinned" && rowTexts.contains("Projects") && rowTexts.count("Updated project chat") == 2,
                  "Pinning from the menu saves the pin and shows the chat under Pinned and under its project");
            std::unique_ptr<QMenu> unpinMenu(groupedHistory.contextMenuFor(chatId));
            check(unpinMenu->actions().first()->text() == "Unpin", "A pinned chat's menu offers Unpin");
            unpinMenu->actions().first()->trigger();
            check(!pinnedNow() && groupedRows && groupedRows->item(0)->text() == "Projects", "Unpinning removes the Pinned section again");
        }
        QSettings().remove("library/organization");
        if (libraryOnly) return failures ? 1 : 0;
    }
    {
        fixture.missingRuntime = true;
        TrainingPanel training;
        RagPanel knowledge;
        training.setBackendClient(&client);
        knowledge.setBackendClient(&client);
        QString offer;
        QObject::connect(&client, &BackendClient::runtimeHelpAvailable, &training,
                         [&](const QString& feature) { offer = feature; });
        client.post("/inference/load", {{"model", "fixture"}}, {});
        pump(500);
        check(offer == "torch-ml", "missing Transformers offers the core runtime");
        client.streamPost("/inference/chat", {}, {}, {});
        pump(250);
        check(offer == "rag", "chat offers Knowledge setup on a missing embedding engine");
        auto available = [](QWidget& panel, const QString& title) {
            for (auto* button : panel.findChildren<QPushButton*>())
                if (button->text() == title && !button->isHidden()) return true;
            return false;
        };
        check(available(training, "Set up training") && available(knowledge, "Set up Knowledge"),
              "missing dependencies expose setup in Training and Knowledge");
        auto* sheet = training.newRunDialog();
        sheet->openSheet();
        pump();
        int setupRequests = 0;
        QObject::connect(&training, &TrainingPanel::runtimeSetupRequested, sheet, [&] { ++setupRequests; });
        const auto draft = sheet->recipe();
        for (auto* button : sheet->findChildren<QPushButton*>())
            if (button->property("dialogStart").toBool() && button->text() == "Set up training") button->click();
        check(setupRequests == 1 && sheet->isConfiguring() && draft == sheet->recipe(),
              "New run offers setup without submitting or losing the draft");
        fixture.missingRuntime = false;
        training.setBackendClient(&client);
        knowledge.refresh();
        pump(500);
        check(available(*sheet, "Start training"), "open draft updates after runtime becomes available");
        {
            auto* row = sheet->findChild<QWidget*>("trainingGpuSetup");
            check(row && row->isHidden(), "New run says nothing about GPU setup when there is nothing to install");
            training.setGpuSetupAvailable(true);
            pump();
            int gpuRequests = 0;
            QObject::connect(&training, &TrainingPanel::gpuSetupRequested, sheet, [&] { ++gpuRequests; });
            for (auto* button : sheet->findChildren<QPushButton*>())
                if (button->text() == "Set up GPU training") button->click();
            check(row && !row->isHidden() && gpuRequests == 1 && sheet->isConfiguring() && TextFit::clippedText(sheet).isEmpty(),
                  "New run says training would use the processor and offers GPU setup, keeping the draft");
            if (!captures.isEmpty()) sheet->grab().save(captures + "/new-run-gpu-setup.png");
            training.setGpuSetupAvailable(false);
            check(row && row->isHidden(), "the line goes away once GPU training is installed");
        }
        sheet->closeSheet();
        check(!available(training, "Set up training") && !available(knowledge, "Set up Knowledge"),
              "available dependencies and older backends need no setup prompt");
    }
    if (qEnvironmentVariableIsSet("MAGNITE_SETTINGS_DESIGN_CHECK")) {
        failures += runSettingsChecks(&client, captures);
        return failures ? 1 : 0;
    }
    failures+=runUiKitChecks(captures);
    failures+=runDocsChecks();
    failures+=runWindowChromeChecks();
    failures+=runBehaviourChecks();
    failures+=runSettingsChecks(&client,QString());
    failures+=runSettingsThemeChecks(QString())+runSettingsFrameChecks(QString());
    {
        // Training workspace (Task 6.1): runs list | run view | inspector, after the mockup's Training artboard.
        // Runs in every --ui-check; MAGNITE_TRAINING_DESIGN_CHECK runs it alone.
        const bool trainingOnly=qEnvironmentVariableIsSet("MAGNITE_TRAINING_DESIGN_CHECK");
        fixture.designPreview=true; fixture.serveActiveTraining=true;
        {
        TrainingPanel training; training.resize(1245,900); training.setBackendClient(&client); training.show(); pump(900);
        training.applySettingsJson(R"json({"baseModel":"Qwen2.5-3B","dataset":"support-conversations.jsonl","rank":16,"batchSize":4,"validationSplit":10,"qlora":true,"quantization":"4-bit (NF4)"})json"); pump(350);
        auto shot=[&](QWidget *widget,const QString &name) {
            if (captures.isEmpty()) return;
            QDir().mkpath(captures); check(widget->grab().save(captures+"/"+name),"capture "+name);
        };
        auto runIds=[](QListWidget *list) {
            QStringList ids; for (int i=0;i<list->count();++i) if (!list->item(i)->data(Qt::UserRole).toString().isEmpty()) ids << list->item(i)->data(Qt::UserRole).toString();
            return ids;
        };
        auto selectRunRow=[](QListWidget *list,const QString &id) {
            for (int i=0;i<list->count();++i) if (list->item(i)->data(Qt::UserRole).toString()==id) { list->setCurrentRow(i); break; }
            pump(150);
        };
        auto *runs=training.findChild<QListWidget *>("trainingRuns");
        auto *view=training.findChild<QWidget *>("trainingRunView");
        auto *inspector=training.findChild<QWidget *>("trainingInspector");
        auto *runScroll=training.findChild<QScrollArea *>("trainingRunScroll");
        auto *metrics=training.findChild<SegmentedTabBar *>("trainingMetricTabs");
        auto *loss=training.findChild<TrainingChart *>("trainingLossChart");
        auto *stop=training.findChild<QPushButton *>("trainingStopRun");
        auto *reuse=training.findChild<QPushButton *>("trainingReuseRun");
        auto *badge=training.findChild<QLabel *>("trainingBadge");
        auto *title=training.findChild<QLabel *>("trainingRunTitle");
        auto *menu=training.findChild<QMenu *>("trainingRunMenu");
        const bool found=runs && view && inspector && runScroll && metrics && loss && stop && reuse && badge && title && menu;
        check(found,"Training has a runs list, a run view in its own scroll area and an inspector");
        if (found) {
            check(!training.findChild<QWidget *>("trainingWorkspaceTabs") && !training.findChild<QWidget *>("trainingBreadcrumb") &&
                  !training.findChild<QWidget *>("trainingTitleMarker") && !training.findChild<QWidget *>("trainingExperimentTable") &&
                  !training.findChild<QWidget *>("trainingRecipe") && !training.findChild<QWidget *>("trainingObservatorySignals"),
                  "Studio / Observatory, the breadcrumb, CREATE / ITERATE, the experiment table and the recipe card are gone");
            check(runs->mapTo(&training,QPoint()).x()<view->mapTo(&training,QPoint()).x() && view->mapTo(&training,QPoint()).x()<inspector->mapTo(&training,QPoint()).x(),
                  "runs list, run view and inspector sit left to right");
            const auto ids=runIds(runs);
            check(!ids.isEmpty() && ids.first()=="fixture-job","the live run is the first row: "+ids.join(","));
            QStringList headings;
            for (int i=0;i<runs->count();++i) if (runs->item(i)->data(Qt::UserRole).toString().isEmpty()) headings << runs->item(i)->text();
            check(headings==QStringList{"Running","Finished"},"the list groups runs under Running and Finished: "+headings.join(","));
            check(waitUntil([&] { return stop->isVisibleTo(&training) && stop->isEnabled(); }) && !reuse->isVisibleTo(&training),"the live run is on screen with Stop and without Use as next run");
            check(title->text()=="support-assistant-v3","the run view shows the live run's name: "+title->text());
            selectRunRow(runs,"past-job");
            check(badge->text()=="Completed" && badge->property("tone")=="muted" && reuse->isVisibleTo(&training) && reuse->text()=="Use as next run" && !stop->isVisibleTo(&training) &&
                  !training.findChild<QPushButton *>("trainingTryAdapter")->isVisibleTo(&training),
                  "selecting a finished run shows Completed (muted), Use as next run and ⋯, and hides Stop");
            pollTraining(training);
            check(badge->text().contains("Completed"),"live polling does not replace a selected finished run");
            selectRunRow(runs,"fixture-job");
            {
                // The app's Training panel at a 1280x820 window: 1280 minus the sidebar, 820 minus title and status bars.
                training.resize(1062,740); pump(400);
                // TR10: the chart and the event log fit the middle column; it does not scroll at this size.
                auto *logCard=training.findChild<QWidget *>("trainingLogCard");
                const int logBottom=logCard ? logCard->mapTo(runScroll->viewport(),QPoint(0,logCard->height())).y() : 99999;
                check(runScroll->verticalScrollBar()->maximum()==0 && logBottom<=runScroll->viewport()->height(),
                      QString("the run view fits a 740px-high panel without scrolling (scroll range %1, log ends at %2 of %3)")
                          .arg(runScroll->verticalScrollBar()->maximum()).arg(logBottom).arg(runScroll->viewport()->height())
                      +[&] { QStringList parts; for (auto *child : view->findChildren<QWidget *>(QString(),Qt::FindDirectChildrenOnly))
                                 if (child->isVisible()) parts << QString("%1 %2h/min%3").arg(child->objectName()).arg(child->height()).arg(child->minimumSizeHint().height());
                             return " — "+parts.join(", "); }());
                // TR4: every chart tab shows its whole name.
                QStringList cut;
                for (int i=0;i<metrics->count();++i)
                    if (metrics->tabRect(i).width()<metrics->fontMetrics().horizontalAdvance(metrics->tabText(i))+16) cut << metrics->tabText(i);
                check(cut.isEmpty(),"chart tabs show their whole names: "+cut.join(", "));
                // TR1: a long run name stays on one line, elided with a tooltip; the line under it gets the full width.
                fixture.pastRunName="selftest-adapter-with-a-very-long-name-for-elision";
                {
                    TrainingPanel longRuns; longRuns.resize(1062,740); longRuns.setBackendClient(&client); longRuns.show(); pump(900);
                    auto *longList=longRuns.findChild<QListWidget *>("trainingRuns");
                    if (longList) selectRunRow(longList,"past-job");
                    pump(200);
                    auto *longTitle=longRuns.findChild<QLabel *>("trainingRunTitle");
                    auto *meta=longRuns.findChild<QLabel *>("trainingRunMeta");
                    const int line=longTitle ? longTitle->fontMetrics().lineSpacing() : 0;
                    // The title keeps its whole text (shown as the tooltip when cut) and paints it elided.
                    const bool elided=longTitle && longTitle->fontMetrics().horizontalAdvance(longTitle->text())>longTitle->contentsRect().width();
                    check(longTitle && longTitle->height()<=line*3/2 && elided && longTitle->text()==fixture.pastRunName && !longTitle->wordWrap(),
                          QString("a long run name stays on one line and is elided (%1px for a %2px line): %3")
                              .arg(longTitle?longTitle->height():0).arg(line).arg(longTitle?longTitle->text():QString()));
                    check(longTitle && meta && meta->width()>=longTitle->width(),
                          QString("the run's line under the title gets at least the title's width (%1 vs %2)").arg(meta?meta->width():0).arg(longTitle?longTitle->width():0));
                }
                fixture.pastRunName.clear();
                training.resize(1245,900); pump(400);
            }
            {
                const auto statLabels=training.findChildren<QLabel *>("trainingStatLabel");
                bool level=statLabels.size()==4;
                for (auto *statLabel : statLabels) level=level && statLabel->mapTo(&training,QPoint()).y()==statLabels.first()->mapTo(&training,QPoint()).y() && statLabel->height()==statLabels.first()->height();
                check(level,"the four metric cards line up");
            }
            {
                // F1 (TR2, TR3, TR16): the live run has Stop and ⋯ only; its status is a tinted green pill; the page title
                // is the Models title size with a rule under the header.
                auto *tryChat=training.findChild<QPushButton *>("trainingTryAdapter");
                auto *more=training.findChild<QPushButton *>("trainingRunActions");
                check(stop->isVisibleTo(&training) && stop->text()=="Stop" && stop->property("themeIcon")=="square" && more && more->isVisibleTo(&training) &&
                      !reuse->isVisibleTo(&training) && tryChat && !tryChat->isVisibleTo(&training),"a live run's header has Stop (square) and ⋯ only");
                check(badge->text()=="Training" && badge->property("tone")=="ok","the live run's status reads Training in the ok tone: "+badge->text());
                {
                    const QImage pill=badge->grab().toImage();
                    const QColor edge=pill.pixelColor(pill.width()/2,pill.height()-1), inside=pill.pixelColor(2*int(badge->devicePixelRatioF())+2,pill.height()/2);
                    check(badge->styleSheet().isEmpty() && edge==inside && inside==QColor(Theme::badgeFill("ok")),"the status is a tinted pill with no outline");
                }
                auto *heading=training.findChild<QLabel *>("trainingPageHeading");
                QLabel models("Models"); models.setObjectName("modelsTitle"); models.ensurePolished();
                check(heading && heading->font().pixelSize()==models.font().pixelSize() && heading->font().pixelSize()==18,
                      QString("the Training title is the Models title size (%1px)").arg(heading?heading->font().pixelSize():0));
                auto *header=training.findChild<QWidget *>("trainingHeader");
                if (header) {
                    const QImage band=header->grab().toImage(); const int dpr=qRound(header->devicePixelRatioF());
                    check(band.pixelColor(10,band.height()-1)!=band.pixelColor(10,band.height()/2) && band.pixelColor(10,band.height()-1)!=band.pixelColor(10,band.height()-1-2*dpr),
                          "a divider runs under the Training header");
                }
                // F2 (TR6, TR7): no fill under the line, validation dashed blue, a dotted projection, no Expand link.
                const QImage chart=loss->grab().toImage(); const int dpr=qRound(loss->devicePixelRatioF());
                const QColor orange(Theme::accentPrimary()), blue(Theme::comparisonSeries()), muted(Theme::textMuted());
                auto closeTo=[](const QColor &a,const QColor &b,int tolerance) {
                    return qAbs(a.red()-b.red())<=tolerance && qAbs(a.green()-b.green())<=tolerance && qAbs(a.blue()-b.blue())<=tolerance;
                };
                const QColor background=chart.pixelColor(2,2);
                int blues=0, belowSamples=0, belowBackground=0, projection=0;
                for (int x=0;x<chart.width();++x) for (int y=0;y<chart.height();++y) if (closeTo(chart.pixelColor(x,y),blue,24)) ++blues;
                // Under the orange line, a little way down, the chart's own background shows (grid rules aside).
                for (int x=chart.width()/4;x<chart.width()/2;x+=3*dpr) {
                    int lineY=-1; for (int y=chart.height()/8;y<chart.height()*3/4;++y) if (closeTo(chart.pixelColor(x,y),orange,20)) { lineY=y; break; }
                    if (lineY<0) continue;
                    for (int y=lineY+8*dpr;y<qMin(chart.height()*3/4,lineY+40*dpr);y+=2) { ++belowSamples; if (closeTo(chart.pixelColor(x,y),background,3)) ++belowBackground; }
                }
                // The projection runs right of the latest point (step 558 of 900) in the muted colour, above the step labels.
                for (int x=chart.width()*3/4;x<chart.width()-30*dpr;++x) for (int y=10*dpr;y<chart.height()-30*dpr;++y) if (closeTo(chart.pixelColor(x,y),muted,40)) ++projection;
                check(belowSamples>20 && belowBackground*10>=belowSamples*9,QString("no area fill under the training line (%1 of %2 samples are the background)").arg(belowBackground).arg(belowSamples));
                check(blues>20,QString("validation is drawn in the comparison blue (%1 px)").arg(blues));
                check(projection>4,QString("a dotted projection runs to the planned last step (%1 px)").arg(projection));
                auto *chartMenu=training.findChild<QMenu *>("trainingChartMenu");
                check(!training.findChild<QPushButton *>("trainingChartExpand") && chartMenu && chartMenu->findChild<QAction *>("trainingExpandAction"),
                      "Expand is in the chart's ⋯ menu, not a floating link");
                // F3 (TR8, TR9): smaller values, one-line captions, rules between the cards, the step row.
                auto *lossValue=training.findChild<QLabel *>("trainingStatAccent");
                check(lossValue && lossValue->font().pixelSize()<=20,QString("metric values are about 2/3 of the old 28px (%1px)").arg(lossValue?lossValue->font().pixelSize():0));
                const auto notes=training.findChildren<QLabel *>("trainingStatNote");
                QStringList noteTexts; bool oneLine=notes.size()==4;
                for (auto *note : notes) { noteTexts << note->text(); oneLine=oneLine && !note->wordWrap() && note->height()<=note->fontMetrics().lineSpacing()*3/2; }
                check(oneLine && noteTexts.value(0).startsWith("down ") && noteTexts.value(0).endsWith("% from start") && noteTexts.value(1)=="held-out 10%" &&
                      noteTexts.value(2)=="steps / s" && noteTexts.value(3).endsWith(" elapsed"),"metric captions are one line each: "+noteTexts.join(" | "));
                const auto cards=training.findChildren<QFrame *>("trainingStat");
                bool rules=cards.size()==3;
                for (auto *card : cards) { const QImage image=card->grab().toImage(); rules=rules && image.pixelColor(0,image.height()/2)!=image.pixelColor(6*dpr,image.height()/2); }
                check(rules,"hairlines separate the four metric cards");
                auto *stepLabel=training.findChildren<QLabel *>("trainingMono").value(0);
                auto *epochLabel=qobject_cast<QLabel *>([&]() -> QWidget * { for (auto *w : training.findChildren<QLabel *>()) if (w->property("trainingRole")=="epoch") return w; return nullptr; }());
                check(stepLabel && stepLabel->text()=="Step 558 / 900" && QFontInfo(stepLabel->font()).fixedPitch() && epochLabel &&
                      epochLabel->text().startsWith("Epoch ") && !epochLabel->text().contains('%'),
                      "the step row reads mono Step 558 / 900, a bar, then the epoch without a percentage: "+(stepLabel?stepLabel->text():QString())+" | "+(epochLabel?epochLabel->text():QString()));
                // F4 (TR11): the event log header and card.
                auto *logTitle=training.findChild<QLabel *>("trainingLogTitle");
                auto *following=training.findChild<QPushButton *>("trainingLogFollow");
                auto *logFilter=training.findChild<QLineEdit *>("trainingLogSearch");
                auto *logMenu=training.findChild<QMenu *>("trainingLogMenu");
                auto *eventLog=training.findChild<QPlainTextEdit *>("trainingEventLog");
                QStringList logMenuTexts; if (logMenu) for (auto *action : logMenu->actions()) logMenuTexts << action->text();
                check(logTitle && logTitle->text().startsWith("Event log · ") && logTitle->text().endsWith(" events") && following && following->text()=="Following latest" &&
                      following->mapTo(&training,QPoint()).x()>logTitle->mapTo(&training,QPoint()).x()+logTitle->width() && logFilter && !logFilter->isVisible() &&
                      !training.findChild<QPushButton *>("trainingLogCopy") && logMenuTexts.contains("Filter events…") && logMenuTexts.contains("Copy events"),
                      "the log header reads Event log · N events with Following latest at the right; Filter and Copy are in its ⋯ menu: "+(logTitle?logTitle->text():QString()));
                if (eventLog) {
                    auto *card=training.findChild<QWidget *>("trainingLogCard"); const QImage image=card->grab().toImage();
                    const QPoint inside=eventLog->mapTo(card,QPoint(eventLog->width()-4,eventLog->height()-4))*dpr;
                    check(image.pixelColor(inside)==image.pixelColor(4*dpr+2,image.height()/2) && QFontInfo(eventLog->font()).fixedPitch(),
                          "the log has no inner box and its lines are mono");
                }
                // F6 (TR13, TR14): Configuration rows with dividers and the mockup's words; one temperature · power row.
                QStringList keys; for (auto *key : inspector->findChildren<QLabel *>("trainingInspectorKey")) keys << key->text();
                bool divided=true; for (auto *row : inspector->findChildren<QFrame *>("trainingInspectorRow")) divided=divided && row->property("rowDivider").toBool();
                check(divided && keys.contains("Rank / alpha") && keys.contains("Sequence length") && keys.contains("Validation") && !keys.contains("Max sequence length") &&
                      !keys.contains("Validation holdout"),"Configuration rows have dividers and the mockup's labels: "+keys.join(", "));
                QLabel *rank=nullptr; for (auto *value : inspector->findChildren<QLabel *>("trainingInspectorValue")) if (value->text()=="16 / 32") rank=value;
                check(rank && QFontInfo(rank->font()).fixedPitch(),"Rank / alpha reads mono 16 / 32");
                check(waitUntil([&] { return training.computeText("thermal")=="68°C · 142 W"; }) && training.computeText("thermalTitle")=="Temperature · power",
                      "one Temperature · power row: "+training.computeText("thermalTitle")+" "+training.computeText("thermal"));
                auto *device=training.findChild<QLabel *>("trainingDeviceName");
                check(device && !device->wordWrap() && !device->text().startsWith("NVIDIA ") && device->height()<=device->fontMetrics().lineSpacing()*3/2,
                      "the device name is short and on one line: "+(device?device->text():QString()));
                QWidget *litSegment=nullptr; for (auto *segment : inspector->findChildren<QFrame *>("utilizationSegment")) if (segment->property("lit").toBool()) { litSegment=segment; break; }
                if (litSegment) {
                    const QImage block=litSegment->grab().toImage();
                    check(closeTo(block.pixelColor(block.width()/2,block.height()/2),orange,4) && litSegment->height()>=10 && litSegment->width()>=4,
                          QString("GPU meter blocks are solid accent blocks (%1x%2)").arg(litSegment->width()).arg(litSegment->height()));
                } else check(false,"the GPU meter has lit blocks");
            }
            {
                QStringList inspectorTexts; for (auto *label : inspector->findChildren<QLabel *>()) inspectorTexts << label->text();
                check(inspectorTexts.contains("Configuration") && inspectorTexts.contains("This computer"),"the inspector holds Configuration and This computer");
                check(inspectorTexts.contains("16 / 32") && inspectorTexts.contains("Sequence length") && inspectorTexts.contains("1024"),"the inspector reads the run's saved configuration: "+inspectorTexts.join("|"));
                check(waitUntil([&] { QStringList t; for (auto *l : inspector->findChildren<QLabel *>()) t << l->text(); return t.contains("94%"); }),"the inspector shows this computer's GPU reading");
            }
            emit menu->aboutToShow();
            QStringList menuEntries; for (auto *action : menu->actions()) if (!action->isSeparator()) menuEntries << action->text();
            check(menuEntries.contains("Export…") && menuEntries.contains("Raw job data"),"the run's ⋯ menu offers Export… and Raw job data: "+menuEntries.join(", "));
            for (const bool dark : {false,true}) {
                Theme::setDark(dark); pump(300);
                const QPointF hoverPoint(loss->width()-26,50);
                QMouseEvent move(QEvent::MouseMove,hoverPoint,loss->mapToGlobal(hoverPoint.toPoint()),Qt::NoButton,Qt::NoButton,Qt::NoModifier);
                QApplication::sendEvent(loss,&move);
                auto *readout=loss->findChild<QLabel *>("trainingChartHover");
                check(readout && readout->isVisible() && readout->text().contains("Train") && readout->text().contains("Val.") && readout->text().contains("0.482"),"chart hover immediately displays measured train and validation values");
                check(readout && loss->rect().contains(readout->geometry()),"chart hover stays inside chart at its right edge");
                QEvent leave(QEvent::Leave); QApplication::sendEvent(loss,&leave);
                check(readout && !readout->isVisible(),"chart hover clears when pointer leaves");
                shot(&training,QString("training-live-%1.png").arg(dark?"dark":"light"));
                check(runScroll->horizontalScrollBar()->maximum()==0,"the run view has no horizontal overflow");
            }
            auto *log=training.findChild<QPlainTextEdit *>("trainingEventLog");
            auto *logSearch=training.findChild<QLineEdit *>("trainingLogSearch");
            auto *follow=training.findChild<QPushButton *>("trainingLogFollow");
            check(log && logSearch && follow && log->isVisible() && !training.findChild<QPushButton *>("trainingLogToggle"),"the event log is shown without a toggle");
            check(log && log->lineWrapMode()==QPlainTextEdit::WidgetWidth && log->horizontalScrollBar()->maximum()==0,"long event lines wrap instead of being cut off");
            if (log && logSearch && follow) {
                // TR11: each line is a time, then a keyword (step, eval, started…) and the measurements.
                QStringList odd;
                static const QRegularExpression shape("^(\\d\\d:\\d\\d:\\d\\d|--:--:--) (started|step|eval|completed|stopped|failed|info|warning|error|done) ");
                for (const auto &line : log->toPlainText().split('\n')) if (!shape.match(line).hasMatch()) odd << line;
                check(odd.isEmpty() && log->toPlainText().contains(" loss ") && log->toPlainText().contains("eval val_loss"),
                      "event log lines read time, keyword and measurements: "+odd.mid(0,3).join(" | "));
                check(!log->verticalScrollBar()->property("scrollActive").toBool(),"inner scrollbar is quiet before a scroll gesture");
                const auto originalLog=log->toPlainText();
                pollTraining(training);
                check(log->toPlainText()==originalLog,"unchanged polling does not duplicate events");
                logSearch->setText("eval");
                check(!log->toPlainText().isEmpty() && log->toPlainText().split('\n').size()<originalLog.split('\n').size(),"log filter narrows recorded events");
                training.findChild<QAction *>("trainingLogCopyAction")->trigger();
                check(QApplication::clipboard()->text()==log->toPlainText(),"copy uses visible filtered events");
                logSearch->clear();
                log->verticalScrollBar()->setValue(0);
                check(!follow->isChecked(),"reading older events pauses following"); follow->click();
                check(log->verticalScrollBar()->value()==log->verticalScrollBar()->maximum(),"follow latest returns to newest event");
                training.resize(1024-240,628); pump(500);
                check(inspector->isVisibleTo(&training) && runScroll->isAncestorOf(inspector),"a narrow window moves the inspector under the event log");
                check(runScroll->horizontalScrollBar()->maximum()==0,"Training fits a 784px panel without horizontal scrolling");
                shot(&training,"training-narrow.png");
                runScroll->ensureWidgetVisible(log); pump(100);
                log->verticalScrollBar()->setValue(log->verticalScrollBar()->maximum());
                const int outerBefore=runScroll->verticalScrollBar()->value();
                QWheelEvent wheel(QPointF(20,20),log->viewport()->mapToGlobal(QPoint(20,20)),QPoint(),QPoint(0,-120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
                QApplication::sendEvent(log->viewport(),&wheel);
                check(runScroll->verticalScrollBar()->value()==outerBefore,"wheel at nested log boundary leaves the run view still");
                check(log->verticalScrollBar()->property("scrollActive").toBool(),"inner scrollbar appears during scrolling");
                auto *edge=EdgeScrollBar::of(runScroll);
                check(edge && edge->bar()->width()==EdgeScrollBar::kWidth && !runScroll->verticalScrollBar()->isVisible(),"the run view's scrollbar is the 12px floating bar");
                pump(1000);
                check(!log->verticalScrollBar()->property("scrollActive").toBool(),"inner scrollbar disappears after scrolling stops");
                training.resize(1245,900); pump(400);
                check(!runScroll->isAncestorOf(inspector) && inspector->isVisibleTo(&training),"a wide window puts the inspector back beside the run view");
            }
            QElapsedTimer themeTime; themeTime.start();
            for (const bool dark : {false,true,false,true}) Theme::setDark(dark);
            fprintf(stderr,"[ui-check] four theme switches: %lld ms\n",themeTime.elapsed()); pump(100);
            check(Theme::isDark() && training.updatesEnabled() && (!log || log->updatesEnabled()),"rapid appearance switches settle with updates enabled");
            metrics->setCurrentIndex(3); pump(650);
            check(training.findChild<QStackedWidget *>("trainingChartStack")->currentIndex()==3,"throughput tab selects measured step rates");
            metrics->setCurrentIndex(0);
            auto *toggle=training.findChild<QCheckBox *>("trainingSmoothing"); toggle->setChecked(false);
            check(loss->sampleCount()>50,"smoothing preserves raw sample count"); toggle->setChecked(true);
            // Raw job data: a checkable ⋯ menu entry replaces the chart card and keeps its selection across polls.
            QAction *rawAction=nullptr;
            emit menu->aboutToShow(); for (auto *action : menu->actions()) if (action->text()=="Raw job data") rawAction=action;
            check(rawAction && rawAction->isCheckable(),"Raw job data is a checkable menu entry");
            if (rawAction) {
                rawAction->trigger(); pump(100);
                auto *raw=training.findChild<QPlainTextEdit *>("trainingRawData");
                check(raw->isVisible() && !loss->isVisible(),"raw job data replaces the chart");
                auto cursor=raw->textCursor(); cursor.setPosition(10); cursor.setPosition(30,QTextCursor::KeepAnchor); raw->setTextCursor(cursor); raw->verticalScrollBar()->setValue(30);
                const auto selection=raw->textCursor().selectedText(); const int rawScroll=raw->verticalScrollBar()->value();
                pump(1100); pollTraining(training);
                check(raw->textCursor().selectedText()==selection && raw->verticalScrollBar()->value()==rawScroll,"raw job updates preserve text selection and scroll position");
                emit menu->aboutToShow(); for (auto *action : menu->actions()) if (action->text()=="Raw job data") action->trigger();
                pump(100); check(loss->isVisible(),"turning raw job data off brings the chart back");
            }
            const auto savedRecipe=training.settingsJson();
            selectRunRow(runs,"past-job");
            reuse->click(); pump(450);
            auto *dialog=training.findChild<QDialog *>("trainingNewRun");
            check(dialog && dialog->isVisible() && dialog->findChildren<QComboBox *>().size()==5,"Use as next run opens the new-run dialog with all native dropdowns");
            if (dialog) {
                // Task 6.2: the New run sheet as in the mockup.
                QStringList sheetTexts;
                for (auto *label : dialog->findChildren<QLabel *>()) sheetTexts << label->text();
                for (auto *button : dialog->findChildren<QPushButton *>()) sheetTexts << button->text();
                QStringList missing;
                for (const char *wanted : {"New training run","Base model","Dataset","Method","Adapter name","Rank","Alpha","Learning rate","Epochs",
                                           "Batch size","Sequence length","Validation","Dropout","Seed","Memory needed","Estimated time",
                                           "Import…","Load preset…","Save preset…","Cancel","Start training"})
                    if (!sheetTexts.contains(wanted)) missing << wanted;
                check(missing.isEmpty(),"the New run sheet has the mockup's fields, estimate and actions; missing: "+missing.join(", "));
                auto *estimateBar=dialog->findChild<QProgressBar *>("trainingEstimateMemory");
                check(estimateBar && dialog->findChild<QFrame *>("trainingDialogEstimate"),"the estimate has a memory bar");
                // F7 (NR3–NR6) apply to the wide layout; a screen under 640px (the 2x offscreen one) stacks the fields.
                if (dialog->screen()->availableGeometry().width()<640) check(true,"New run layout checks need a wide screen (they run at 1x)");
                else {
                    // F7 (NR3–NR7): the mockup's layout.
                    auto at=[dialog](QWidget *w) { return w ? w->mapTo(dialog,QPoint()) : QPoint(-1,-1); };
                    auto *model=dialog->findChild<QWidget *>("trainingDraft_baseModel"), *data=dialog->findChild<QWidget *>("trainingDraft_dataset");
                    auto *import=dialog->findChild<QWidget *>("trainingDraftImportMenu"), *name=dialog->findChild<QWidget *>("trainingDraft_adapterName");
                    auto *methodTabs=dialog->findChild<SegmentedTabBar *>("trainingDraftMethodTabs");
                    check(model && data && import && at(data).x()>at(model).x()+model->width() && qAbs(at(data).y()-at(model).y())<4 &&
                          at(import).x()>at(data).x()+data->width()-1 && qAbs(at(import).y()+import->height()/2-at(data).y()-data->height()/2)<4,
                          "Base model | Dataset side by side, with Import… inline at the dataset's right (NR3)");
                    check(methodTabs && methodTabs->isVisible() && methodTabs->count()==2 && methodTabs->tabText(0)=="LoRA" && methodTabs->tabText(1).startsWith("QLoRA (") &&
                          name && qAbs(at(name).y()+name->height()/2-at(methodTabs).y()-methodTabs->height()/2)<6 && at(name).x()>at(methodTabs).x()+methodTabs->width() &&
                          !dialog->findChild<QComboBox *>("trainingDraft_method")->isVisible(),
                          "Method is a LoRA | QLoRA segmented control with the adapter name beside it (NR4)");
                    QStringList grid; QList<int> rows;
                    for (const char *key : {"rank","alpha","learningRate","epochs","batchSize","maxLength","validationSplit","dropout"})
                        if (auto *editor=dialog->findChild<QWidget *>(QString("trainingDraft_")+key)) { rows << at(editor).y(); grid << QString::number(at(editor).x()); }
                    check(rows.size()==8 && rows[0]==rows[3] && rows[4]==rows[7] && rows[4]>rows[0] && grid[0]==grid[4] && grid[3]==grid[7],
                          "the settings are a four-column grid of two rows (NR5)");
                    auto *estimateCard=dialog->findChild<QFrame *>("trainingDialogEstimate");
                    auto *timeValue=dialog->findChild<QLabel *>("trainingEstimateTime");
                    auto *rule=estimateCard?estimateCard->findChild<QFrame *>("hairline"):nullptr;
                    check(estimateCard && rule && timeValue && at(timeValue).x()>at(rule).x() && at(estimateBar).x()<at(rule).x() &&
                          timeValue->font().pixelSize()>dialog->findChild<QLabel *>("trainingEstimateValue")->font().pixelSize(),
                          "the estimate card has memory and its bar at the left, a divider, then the time large at the right (NR6)");
                    auto *load=dialog->findChild<QWidget *>("trainingLoadPreset"), *save=dialog->findChild<QWidget *>("trainingDraftSave");
                    auto *cancel=dialog->findChild<QWidget *>("trainingDraftCancel"); auto *start=dialog->findChild<QPushButton *>("primaryBtn");
                    QStringList allTexts; for (auto *label : dialog->findChildren<QLabel *>()) allTexts << label->text();
                    for (auto *label : training.findChildren<QLabel *>()) allTexts << label->text();
                    check(load && save && cancel && start && at(load).x()<at(save).x() && at(save).x()<at(cancel).x() && at(cancel).x()<at(start).x() &&
                          start->property("primary").toBool() && allTexts.filter("Review this draft").isEmpty(),
                          "the footer has the presets at the left and Cancel + Start training at the right; no Review this draft line (NR7)");
                }
                check(training.settingsJson()==savedRecipe,"duplicating a run leaves the saved next recipe unchanged");
                auto *dialogScroll=dialog->findChild<QScrollArea *>("trainingDialogScroll");
                auto *advanced=dialog->findChild<QPushButton *>("trainingDraftAdvanced"); advanced->setChecked(true); pump(100);
                check(dialogScroll->horizontalScrollBar()->maximum()==0,"advanced dialog fields fit without horizontal scrolling");
                check(dialog->height()<=dialog->screen()->availableGeometry().height() && dialog->width()<=dialog->screen()->availableGeometry().width(),"run editor fits the available screen, including high DPI");
                check(dialog->findChild<QPushButton *>("trainingDraftSave")->isVisible(),"save action stays visible when advanced content scrolls");
                advanced->setChecked(false); pump(200);
                shot(dialog,"new-run.png");
                {
                    const QString chrome=DialogChrome::problem(dialog,dialog->findChild<QLabel *>("trainingDialogTitle"),dialog->findChild<QPushButton *>("primaryBtn"));
                    check(chrome.isEmpty(),"New training run has a small title and dividers under the header and above the footer: "+chrome);
                }
                {
                    const int storedSize=QSettings().value("appearance/interfaceSize",1).toInt(); const bool wasDark=Theme::isDark();
                    for (int size : {0,2,1}) {
                        QSettings().setValue("appearance/interfaceSize",size); Theme::applyPreferences(); Theme::setDark(wasDark); pump(300);
                        const auto clipped=TextFit::clippedText(dialog);
                        check(clipped.isEmpty(),TextFit::describe(TextFit::sizeName(size),"new run dialog",clipped));
                    }
                    QSettings().setValue("appearance/interfaceSize",storedSize); Theme::applyPreferences(); Theme::setDark(wasDark); pump(200);
                }
                auto *draftRank=dialog->findChild<QSpinBox *>("trainingDraft_rank"); draftRank->setValue(32);
                auto *precision=dialog->findChild<QComboBox *>("trainingDraft_quantization"); precision->setCurrentIndex(2); pump(450);
                check(fixture.trainingEstimateRequest["rank"].toInt()==32 && fixture.trainingEstimateRequest["quantization"]=="8bit","dialog estimates follow the current draft, including precision");
                check(training.settingsJson()==savedRecipe,"live draft estimates do not mutate the saved recipe");
                {
                    // Presets: the same JSON as before, written from the draft and read back into it.
                    auto *sheet=training.newRunDialog();
                    QTemporaryDir presets; const auto presetPath=presets.filePath("next.json");
                    auto *seed=dialog->findChild<QSpinBox *>("trainingDraft_seed");
                    draftRank->setValue(24); if (seed) seed->setValue(7);
                    check(sheet && seed && sheet->savePreset(presetPath),"Save preset writes the draft");
                    QFile written(presetPath); check(written.open(QIODevice::ReadOnly),"the saved preset can be read back");
                    const auto savedPreset=QJsonDocument::fromJson(written.readAll()).object(); written.close();
                    const auto recipeKeys=QJsonDocument::fromJson(training.settingsJson().toUtf8()).object().keys();
                    check(savedPreset["rank"].toInt()==24 && savedPreset["seed"].toInt()==7 && savedPreset.keys()==recipeKeys,
                          "a saved preset keeps the panel's preset format: "+savedPreset.keys().join(","));
                    draftRank->setValue(4); if (seed) seed->setValue(1);
                    check(sheet && sheet->loadPreset(presetPath) && draftRank->value()==24 && seed && seed->value()==7,"a saved preset loads back into the sheet");
                    QFile legacy(presets.filePath("legacy.json")); if (legacy.open(QIODevice::WriteOnly)) legacy.write(R"({"rank":12,"qlora":true})"); legacy.close();
                    check(sheet && sheet->loadPreset(legacy.fileName()) && draftRank->value()==12 && precision->currentText().startsWith("4-bit") &&
                          dialog->findChild<QComboBox *>("trainingDraft_method")->currentIndex()==1,"an older preset with only qlora loads as 4-bit QLoRA");
                    check(training.settingsJson()==savedRecipe,"presets in the sheet leave the next recipe unchanged until Start");
                }
                auto *dataset=dialog->findChild<QComboBox *>("trainingDraft_dataset"); dataset->setCurrentIndex(-1); pump(50);
                QPushButton *sheetStart=nullptr; for (auto *button : dialog->findChildren<QPushButton *>()) if (button->property("dialogStart").toBool()) sheetStart=button;
                check(sheetStart && !sheetStart->isEnabled() && sheetStart->toolTip().contains("Choose a base model and a dataset"),"Start waits until a model and a dataset are chosen");
                auto *dialogStatus=dialog->findChild<QLabel *>("trainingDialogStatus");
                QTemporaryDir badPresets; QFile bad(badPresets.filePath("bad.json")); if (bad.open(QIODevice::WriteOnly)) bad.write("[1,2]"); bad.close();
                check(!training.newRunDialog()->loadPreset(bad.fileName()) && dialogStatus->property("state")=="error" && dialogStatus->text().contains("JSON object"),
                      "a preset that is not a JSON object is refused and said so in the sheet");
                const auto validationMessage=dialogStatus->text(); pollTraining(training);
                check(dialogStatus->text()==validationMessage,"live job polling does not replace the sheet's own feedback");
                dialog->reject(); pump(100); check(training.settingsJson()==savedRecipe,"cancelled modal draft leaves the next recipe unchanged");
            }
            {
                // Task 6.2: Ctrl-click a second run, then Compare runs compares exactly those two.
                auto *compare=training.findChild<QPushButton *>("trainingCompareAction");
                selectRunRow(runs,"past-job");
                for (int i=0;i<runs->count();++i) if (runs->item(i)->data(Qt::UserRole)=="writing-job") runs->item(i)->setSelected(true);
                pump(60);
                // The live run's polls rebuild the list; the two picked runs stay picked, and Recents is not re-sent.
                int recentsSent=0;
                auto recentsWatch=QObject::connect(&training,&TrainingPanel::runsChanged,[&recentsSent] { ++recentsSent; });
                pollTraining(training); pollTraining(training);
                QObject::disconnect(recentsWatch);
                QStringList picked; for (auto *item : runs->selectedItems()) picked << item->data(Qt::UserRole).toString();
                picked.sort();
                check(picked==QStringList{"past-job","writing-job"},"live polling keeps both picked runs selected: "+picked.join(","));
                check(recentsSent==0,"an unchanged live run is not re-sent to Recents on every poll: "+QString::number(recentsSent));
                check(compare && compare->isEnabled() && compare->toolTip().contains("two selected"),"Compare runs enables with two runs selected");
                if (compare) compare->click();
                pump(150);
                auto *runA=training.findChild<QComboBox *>("compareRunA"); auto *runB=training.findChild<QComboBox *>("compareRunB");
                check(training.findChild<QStackedWidget *>("trainingCenter")->currentIndex()==1 && runA->currentData()=="past-job" && runB->currentData()=="writing-job",
                      "the comparison shows the two selected runs: "+runA->currentText()+" / "+runB->currentText());
                training.findChild<QPushButton *>("trainingCompareClose")->click(); pump(60);
                QSettings().remove("training/baselines/past-job");
            }
            auto *search=training.findChild<QLineEdit *>("trainingRunSearch");
            search->setText("no-such-run"); pump(80);
            bool allHidden=true; for (int i=0;i<runs->count();++i) allHidden&=runs->item(i)->isHidden();
            auto *noMatch=training.findChild<QLabel *>("trainingRunsNoMatch");
            check(allHidden && noMatch && noMatch->isVisible() && noMatch->text().contains("no-such-run"),"a search with no match hides every row and says so");
            search->clear(); pump(80);
            selectRunRow(runs,"fixture-job"); runs->setFocus(); key(runs,Qt::Key_Down); pump(150);
            check(title->text()=="support-assistant-v2","the Down key moves from the live run to the next run, past the Finished heading: "+title->text());
            selectRunRow(runs,"fixture-job");
            fixture.deferTrainingCancellation=true; QMetaObject::invokeMethod(&training,"onStop"); pump(100);
            pollTraining(training); QMetaObject::invokeMethod(&training,"onStop"); pump(80);
            check(fixture.trainingCancels==1 && !stop->isEnabled(),"pending cancellation stays disabled across status polls and duplicate stops");
            fixture.trainingState="cancelled"; pollTraining(training);
            check(badge->text()=="Stopped","terminal cancellation replaces the stopping state");
            check(!stop->isVisibleTo(&training) && reuse->isVisibleTo(&training),"a stopped run shows Use as next run and no Stop");
            fixture.serveActiveTraining=false;
            auto *newRun=training.findChild<QPushButton *>("trainingNewRunButton");
            check(newRun && newRun->isVisibleTo(&training),"the header offers New run");
            if (newRun && dialog) {
                newRun->click(); pump(350); fixture.failTraining=true;
                for (auto *button : dialog->findChildren<QPushButton *>()) if (button->property("dialogStart").toBool()) button->click();
                pump(150);
                check(dialog->isVisible() && dialog->findChild<QLabel *>("trainingDialogStatus")->text().contains("Could not start"),"failed submission keeps the dialog open with a recoverable error");
                check(title->text()=="support-assistant-v3","failed submission restores the run that was on screen: "+title->text());
                dialog->reject();
                fixture.failTraining=false;
            }
            auto *feedback=training.findChild<QFrame *>("trainingFeedback");
            auto *body=training.findChild<QWidget *>("trainingBody");
            check(feedback && body && feedback->isVisible() && feedback->mapTo(&training,QPoint()).y()<body->mapTo(&training,QPoint()).y(),"feedback shows above the runs and the run view");
            auto *dismissStatus=training.findChild<QPushButton *>("trainingDismissStatus");
            check(dismissStatus && dismissStatus->width()>=30 && dismissStatus->height()>=30,"notification close has a full-size click target");
            if (dismissStatus) dismissStatus->click();
            check(feedback && !feedback->isVisible(),"notifications can be dismissed without changing run state");
            // Review focus 4: no runs at all is one centred empty state and nothing else.
            fixture.emptyTrainingJobs=true; training.refreshOptions(); pump(450);
            auto *empty=training.findChild<QWidget *>("trainingEmptyState");
            QStringList emptyTexts; if (empty) for (auto *label : empty->findChildren<QLabel *>()) emptyTexts << label->text();
            check(empty && empty->isVisibleTo(&training) && emptyTexts.contains("Train your first adapter"),"no runs shows one Train your first adapter state");
            check(!runs->isVisibleTo(&training) && !view->isVisibleTo(&training) && !inspector->isVisibleTo(&training) &&
                  !training.findChild<QPushButton *>("trainingCompareAction")->isVisibleTo(&training) && !newRun->isVisibleTo(&training),
                  "the empty state replaces the runs list, run view, inspector and header actions");
            check(loss->sampleCount()==0,"an empty history clears stale run details");
            shot(&training,"training-empty.png");
            auto *emptyNew=training.findChild<QPushButton *>("trainingEmptyNewRun");
            if (emptyNew && dialog) { emptyNew->click(); pump(300); }
            check(emptyNew && dialog && dialog->isVisible(),"the empty state's New run opens the new-run dialog");
            if (dialog) dialog->reject();
        }
        }
        fixture.designPreview=false; fixture.serveActiveTraining=false; fixture.emptyTrainingJobs=false; fixture.includeSubmittedTraining=false;
        fixture.trainingState="running"; fixture.failTraining=false; fixture.deferTrainingCancellation=false; fixture.trainingCancels=0; fixture.starts=0;
        if (trainingOnly) { fprintf(stderr,"[ui-check] %s (%d failures)\n",failures?"FAIL":"PASS",failures); return failures?1:0; }
    }
    {
        ToggleSwitch toggle("Enable feature"); toggle.resize(toggle.sizeHint()); toggle.show(); toggle.activateWindow(); pump();
        QSettings().setValue("appearance/studio3ReducedMotion",false);
        toggle.setFocus(Qt::TabFocusReason); key(&toggle,Qt::Key_Space); pump(35);
        check(toggle.isChecked() && toggle.isAnimating(),"switch: Space changes state and animates the thumb");
        auto *accessible=QAccessible::queryAccessibleInterface(&toggle);
        check(accessible && accessible->state().checkable && accessible->state().checked && accessible->text(QAccessible::Name)=="Enable feature","switch: screen readers retain label and checked state");
        const auto moving=toggle.grab().toImage(); pump(220);
        check(!toggle.isAnimating() && moving!=toggle.grab().toImage(),"switch: animation changes frames and settles");
        toggle.setEnabled(false); key(&toggle,Qt::Key_Space); toggle.click();
        check(toggle.isChecked(),"switch: disabled controls cannot be toggled");
        toggle.setEnabled(true); QSettings().setValue("appearance/studio3ReducedMotion",true);
        key(&toggle,Qt::Key_Space);
        check(!toggle.isChecked() && !toggle.isAnimating(),"switch: reduced motion changes state immediately");
        const QPointF labelPoint(toggle.width()-5,toggle.height()/2.0);
        QMouseEvent down(QEvent::MouseButtonPress,labelPoint,toggle.mapToGlobal(labelPoint.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QMouseEvent up(QEvent::MouseButtonRelease,labelPoint,toggle.mapToGlobal(labelPoint.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(&toggle,&down); QApplication::sendEvent(&toggle,&up);
        check(toggle.isChecked(),"switch: clicking the label activates the control");
        toggle.setLayoutDirection(Qt::RightToLeft);
        check(toggle.minimumSizeHint().height()>=32 && toggle.minimumSizeHint().width()>=42,"switch: target size accommodates the track and text in RTL");
        QSettings().setValue("appearance/studio3ReducedMotion",false); toggle.hide();
    }
    ModelsPanel models; TrainingPanel training; RagPanel knowledge;
    LibraryPanel adapters(new ModelsPanel); ChatPanel chat; SettingsPanel settings;   // "adapters": Library's sections (Task 5.1)
    models.setBackendClient(&client); training.setBackendClient(&client);
    knowledge.setBackendClient(&client); adapters.setBackendClient(&client); chat.setBackendClient(&client);
    pump(200);
    {
        auto telemetry=[](const char *json) { return QJsonDocument::fromJson(json).object(); };
        training.applyTelemetry(telemetry(R"({"accelerator":"CUDA","device":"GPU","utilization_percent":94,"cpu_percent":10,"used_bytes":6442450944,"total_bytes":12884901888})"));
        check(training.computeText("utilizationTitle")=="GPU utilization" && training.computeText("utilization")=="94%" && training.litUtilizationSegments()==30,"compute card prefers the GPU reading when the device reports one");
        training.applyTelemetry(telemetry(R"({"accelerator":"SYSTEM","device":"Local system","cpu_percent":40,"used_bytes":6000000000,"total_bytes":8000000000})"));
        check(training.computeText("utilizationTitle")=="CPU utilization" && training.computeText("utilization")=="40%" && training.litUtilizationSegments()==13,"compute card shows system CPU when there is no GPU reading");
        check(training.computeText("memory")=="6.0 GB of 8.0 GB","compute card shows measured system memory in the app's decimal units: "+training.computeText("memory"));
        training.applyTelemetry(telemetry(R"({"accelerator":"SYSTEM","cpu_percent":1.2})"));
        check(training.litUtilizationSegments()==1,"any measured utilization above zero lights at least one segment");
        training.applyTelemetry(telemetry(R"({"accelerator":"SYSTEM","cpu_percent":0})"));
        check(training.computeText("utilization")=="0%" && training.litUtilizationSegments()==0,"zero utilization lights nothing but still reads 0%");
        training.applyTelemetry(telemetry("{}"));
        check(training.computeText("utilizationTitle")=="GPU utilization" && training.computeText("utilization")=="—" && training.litUtilizationSegments()==0,"compute card never invents a utilization value");
    }
    const QList<QPair<QString,QWidget *>> panels={{"library",&models},{"training",&training},{"knowledge",&knowledge},{"adapters",&adapters},{"chat",&chat},{"settings",&settings}};
    bool allSwitches=true;
    for (const auto &entry : panels)
        for (auto *checkbox : entry.second->findChildren<QCheckBox *>()) allSwitches &= qobject_cast<ToggleSwitch *>(checkbox)!=nullptr;
    check(allSwitches,"every checkbox setting uses the shared switch presentation");
    for (const auto &entry : panels) {
        const QSize size=entry.second->size(); const bool shown=entry.second->isVisible();
        entry.second->resize(1100,760); entry.second->show(); pump(120);
        const auto found=FrameAudit::nativeFrames(entry.second);
        check(found.isEmpty(),"frame audit ["+entry.first+"]: no platform-style borders"+(found.isEmpty()?QString():" — "+found.join("; ")));
        if (!shown) entry.second->hide();
        entry.second->resize(size);
    }
    if (!captures.isEmpty()) QDir().mkpath(captures);
    auto capture = [&](QWidget *widget,const QString &name) {
        if (!captures.isEmpty()) check(widget->grab().save(captures+"/"+name+".png"),"capture "+name);
    };
    {
        QWidget components; components.setObjectName("componentPreview");
        auto *layout=new QVBoxLayout(&components); layout->setContentsMargins(20,20,20,20); layout->setSpacing(14);
        auto *title=new QLabel("Magnite · shared components",&components); title->setObjectName("panelTitle"); layout->addWidget(title);
        auto *description=new QLabel("Short transitions, quiet surfaces and clear keyboard focus.",&components); description->setObjectName("cardMeta"); layout->addWidget(description);
        auto *actions=new QHBoxLayout();
        auto *primary=new Button("Primary action",&components); primary->setObjectName("primaryBtn");
        auto *secondary=new Button("Secondary",&components);
        auto *danger=new Button("Remove",&components); danger->setObjectName("destructiveBtn");
        auto *disabled=new Button("Unavailable",&components); disabled->setEnabled(false);
        for (auto *action : {primary,secondary,danger,disabled}) actions->addWidget(action);
        layout->addLayout(actions);
        auto *fields=new QHBoxLayout();
        auto *input=new QLineEdit(&components); input->setPlaceholderText("Search models…"); input->setAccessibleName("Search models");
        auto *select=new ComboBox(&components); select->addItems({"Balanced","Fast","Quality"});
        auto *number=new SpinBox(&components); number->setRange(1,128); number->setValue(16);
        fields->addWidget(input,2); fields->addWidget(select,1); fields->addWidget(number,1); layout->addLayout(fields);
        auto *tabs=new TabWidget(&components);
        tabs->addTab(new QLabel("Overview of the selected run."),"Overview");
        tabs->addTab(new QLabel("Measured training and validation metrics."),"Metrics");
        tabs->addTab(new QLabel("Settings are saved using the existing controls."),"Settings");
        layout->addWidget(tabs);
        auto *switcher=new ToggleSwitch("Live visualisation",&components); switcher->setChecked(true); layout->addWidget(switcher);
        auto *progress=new ProgressBar(&components); progress->setTextVisible(false); progress->setFixedHeight(8); progress->setValue(64); layout->addWidget(progress);
        components.resize(680,340); components.show(); components.activateWindow(); pump(60);
        QSettings().setValue("appearance/studio3ReducedMotion",false);
        int activations=0; QObject::connect(primary,&QPushButton::clicked,[&] { ++activations; });
        primary->setFocus(Qt::TabFocusReason); key(primary,Qt::Key_Space);
        check(activations==1,"button: keyboard activation retains native click behavior");
        primary->setEnabled(false); primary->click(); check(activations==1,"button: disabled actions cannot activate"); primary->setEnabled(true);
        QEnterEvent enter(QPointF(4,4),QPointF(4,4),primary->mapToGlobal(QPoint(4,4))); QApplication::sendEvent(primary,&enter); pump(30);
        const auto early=primary->grab().toImage(); const bool animating=primary->isAnimating(); pump(200);
        check(animating && !primary->isAnimating() && early!=primary->grab().toImage(),"button: hover transitions change frames and settle");
        tabs->setCurrentIndex(1); pump(30);
        auto *bar=qobject_cast<SegmentedTabBar *>(tabs->tabBar());
        const auto tabEarly=bar->grab().toImage(); const bool tabMoving=bar->isAnimating(); pump(220);
        check(tabs->currentIndex()==1 && tabMoving && !bar->isAnimating() && tabEarly!=bar->grab().toImage(),"tabs: selected pill slides while the native page changes immediately");
        tabs->setCurrentIndex(0); tabs->setTabEnabled(1,false); bar->setFocus(); key(bar,Qt::Key_Right); pump(220);
        check(tabs->currentIndex()==2,"tabs: keyboard navigation skips disabled pages"); tabs->setTabEnabled(1,true);
        progress->setValue(85); pump(30);
        check(progress->value()==85 && progress->isAnimating(),"progress: presentation animates while the real value stays current");
        progress->setValue(0); check(progress->value()==0 && !progress->isAnimating(),"progress: a new operation resets immediately");
        QSettings().setValue("appearance/studio3ReducedMotion",true);
        QEvent leave(QEvent::Leave); QApplication::sendEvent(primary,&leave); progress->setValue(64); tabs->setCurrentIndex(0);
        check(!primary->isAnimating() && !progress->isAnimating() && !bar->isAnimating(),"components: reduced motion settles transitions immediately");
        const auto filledProgress=progress->grab().toImage(); progress->reset();
        check(progress->value()<progress->minimum() && progress->grab().toImage()!=filledProgress,"progress: native reset clears the rendered fill");
        progress->setValue(64);
        input->setFocus(); pump(40);
        QKeyEvent typing(QEvent::KeyPress,Qt::Key_A,Qt::NoModifier,"a"); QApplication::sendEvent(input,&typing);
        auto *halo=input->findChild<QWidget *>("componentFocusHalo");
        check(!halo && input->text()=="a","input: typing works without a highlighting focus border"); input->clear();
        {
        // Compare with an empty render: all changed pixels must stay inside
        // the button's padded content area, even for a constrained long label.
        QSettings().setValue("appearance/studio3ReducedMotion",true);
        Button narrow("A long action label that must stay inside its control");
        narrow.setFixedSize(150,36); narrow.show(); pump(30);
        const auto label=narrow.text();
        const auto content=narrow.labelRect();
        const auto withLabel=narrow.grab().toImage(); narrow.setText(QString());
        const auto empty=narrow.grab().toImage();
        bool contained=true,hasInk=false;
        const qreal scale=withLabel.devicePixelRatio();
        for (int y=0;y<withLabel.height();++y) for (int x=0;x<withLabel.width();++x)
            if (withLabel.pixel(x,y)!=empty.pixel(x,y)) {
                hasInk=true; contained &= content.contains(QPoint(int(x/scale),int(y/scale)));
            }
        check(hasInk && contained && content.left()>=6 && content.right()<narrow.width()-5,"button: long text is contained within its padded content box");
        narrow.setText(label); narrow.grab();
        auto *accessible=QAccessible::queryAccessibleInterface(&narrow);
        check(accessible && accessible->text(QAccessible::Name)==label,"button: shortened visual text retains the complete accessible label");
        narrow.hide();
        Button multiline("A descriptive action\nthat wraps on a narrow card"); multiline.setObjectName("promptSuggestion");
        check(multiline.heightForWidth(160)>multiline.heightForWidth(400),"button: multiline actions request enough height when constrained");
        {
            // Wrapping buttons must show "&&" as one "&", exactly like single-line ones do.
            QWidget host; host.setStyleSheet("QWidget { background: #000000; }"); host.resize(360,80);
            auto *plain=new Button("Models && learning",&host), *wrapped=new Button("Models && learning",&host);
            for (auto *b : {plain,wrapped}) { b->setFlat(true); b->setProperty("leftAligned",true); b->setAttribute(Qt::WA_StyledBackground,false); }
            wrapped->setProperty("wordWrap",true);
            plain->setGeometry(0,0,360,36); wrapped->setGeometry(0,40,360,36);
            host.show(); pump(80);
            const auto inkWidth=[](Button *button) {
                const QImage label = button->grab().toImage();
                const QString text = button->text();
                button->setText(QString());
                const QImage background = button->grab().toImage();
                button->setText(text);
                int left = label.width(), right = -1;
                for (int y = 0; y < label.height(); ++y) {
                    for (int x = 0; x < label.width(); ++x) {
                        if (label.pixel(x, y) != background.pixel(x, y)) {
                            left = qMin(left, x);
                            right = qMax(right, x);
                        }
                    }
                }
                return right < left ? 0 : int((right - left) / label.devicePixelRatio());
            };
            const int a=inkWidth(plain), b=inkWidth(wrapped);
            check(a>40 && qAbs(a-b)<=2,QString("button: a wrapping button shows && as one & (ink %1px vs %2px)").arg(b).arg(a));
        }
        TabWidget tabs; tabs.addTab(new QWidget(),"Runtime"); tabs.addTab(new QWidget(),"Storage & privacy"); tabs.addTab(new QWidget(),"Appearance");
        tabs.resize(520,120); tabs.show(); tabs.setCurrentIndex(2); tabs.clearFocus(); pump(40);
        auto *bar=tabs.tabBar(); const auto image=bar->grab().toImage();
        QRegion allowed; for (int index=0;index<bar->count();++index) allowed+=bar->tabRect(index).adjusted(10,2,-10,-2);
        bool tabInkContained=true;
        const qreal tabScale=image.devicePixelRatio();
        for (int y=0;y<image.height();++y) for (int x=0;x<image.width();++x) {
            const auto pixel=image.pixelColor(x,y);
            if (pixel==QColor(Theme::textPrimary()) || pixel==QColor(Theme::textSecondary()))
                tabInkContained &= allowed.contains(QPoint(int(x/tabScale),int(y/tabScale)));
        }
        check(tabInkContained,"tabs: label ink stays inside each padded tab");
        capture(&tabs,"text-bounds-tabs"); tabs.hide();
        QSettings().setValue("appearance/studio3ReducedMotion",false);
    }
    for (bool dark : {true,false}) {
            Theme::setDark(dark); pump(60); capture(&components,dark?"components-dark":"components-light");
        }
        Theme::setDark(true);
        QMenu menu; menu.addAction("Open run"); auto *unavailable=menu.addAction("Unavailable"); unavailable->setEnabled(false); menu.addSeparator(); auto *rename=menu.addAction("Rename");
        menu.popup(components.mapToGlobal(QPoint(240,80))); pump(50); key(&menu,Qt::Key_Down); key(&menu,Qt::Key_Down);
        check(menu.activeAction()==rename,"menu: keyboard navigation skips disabled actions and separators");
        capture(&menu,"component-menu"); key(&menu,Qt::Key_Escape); check(!menu.isVisible(),"menu: Escape dismisses the menu");
        QSettings().setValue("appearance/studio3ReducedMotion",false); components.hide();
    }
    for (bool dark : {true,false}) {
        Theme::setDark(dark);
        for (int width : {848,1104}) {
            for (const auto &[name,panel] : panels) {
                panel->resize(width,628); panel->show(); pump();
                auto *scroll = panel->findChild<QScrollArea *>("cardScroll");
                if (!scroll) scroll = panel->findChild<QScrollArea *>("trainingRunScroll");   // Training scrolls its run view (Task 6.1)
                check(panel->width() <= width && panel->height() <= 628 && (!scroll || scroll->horizontalScrollBar()->maximum()==0),
                      QString("%1 fits %2px in %3 mode").arg(name).arg(width).arg(dark?"dark":"light"));
                capture(panel,QString("%1-%2-%3").arg(dark?"dark":"light").arg(width).arg(name));
                if (name == "settings") {
                    for (int category = 1; category < 9; ++category) {
                        settings.selectCategory(category); pump();
                        capture(panel, QString("%1-%2-settings-category-%3").arg(dark?"dark":"light").arg(width).arg(category));
                    }
                    settings.selectCategory(3); pump();
                }
                if (width == 848 && (name == "settings" || name == "training")) {
                    QComboBox *combo = panel->findChild<QComboBox *>();
                    if (name=="training") {   // the comparison's run picker: Training's visible dropdown (Task 6.1)
                        training.findChild<QPushButton *>("trainingCompareAction")->click(); pump();
                        combo = training.findChild<QComboBox *>("compareRunA");
                    }
                    if(name=="settings")for(auto *candidate:settings.findChildren<QComboBox *>())if(candidate->accessibleName()=="Default inference engine")combo=candidate;
                    const int previous = combo->currentIndex();
                    combo->setFocus();
                    key(combo, Qt::Key_Down, Qt::AltModifier);
                    pump();
                    check(combo->view()->isVisible(), name + " dropdown opens with keyboard");
                    check(combo->view()->sizeHintForRow(0) >= 32,
                          name + " dropdown has readable row spacing");
                    capture(combo->view()->window(), QString("%1-%2-dropdown")
                            .arg(dark?"dark":"light").arg(name));
                    key(combo->view(), Qt::Key_Escape);
                    check(!combo->view()->isVisible() && combo->currentIndex() == previous,
                          name + " dropdown Escape preserves selection");
                    if (combo->count() > 1) {
                        combo->setCurrentIndex(0);
                        combo->showPopup(); pump();
                        key(combo->view(), Qt::Key_Down);
                        key(combo->view(), Qt::Key_Return);
                        // macOS flashes the chosen row and fades the popup out, so closing takes a few hundred milliseconds.
                        waitUntil([&] { return !combo->view()->isVisible(); }, 1500);
                        check(combo->currentIndex() == 1 && !combo->view()->isVisible(),
                              name + " dropdown supports keyboard selection");
                        combo->setCurrentIndex(previous);
                    }
                    if (name=="training") if (auto *close=training.findChild<QPushButton *>("trainingCompareClose")) close->click();
                }
                panel->hide();
            }
        }
    }
    Theme::setDark(true);
    models.show(); pump();
    auto cards=models.findChildren<ModelCard *>();
    check(cards.size()==2,"populated model cards");
    if (!cards.isEmpty()) { cards.first()->setFocus(); key(cards.first(),Qt::Key_Space); check(cards.first()->isCardSelected(),"keyboard model selection"); }
    for (auto *edit:models.findChildren<QLineEdit *>())
        if (edit->accessibleName()=="Search models") edit->setText("example");
    QMetaObject::invokeMethod(&models,"onSearch"); pump();
    cards=models.findChildren<ModelCard *>();
    check(cards.size()==1,"search replaces model cards");
    if (!cards.isEmpty()) {
        key(cards.first(),Qt::Key_Space);
        QMetaObject::invokeMethod(&models,"onDownload"); pump();
        check(button(&models,"Download")->isEnabled(),"failed download restores retry action");
    }
    // ---- Hub search paging and "already downloaded" markers ----------------
    {
        auto loadMore = [&models]() -> QPushButton * {
            for (auto *b : models.findChildren<QPushButton *>()) if (b->accessibleName()=="Load more results") return b;
            return nullptr;
        };
        auto setQuery = [&models](const QString &text) {
            for (auto *edit : models.findChildren<QLineEdit *>())
                if (edit->accessibleName()=="Search models") edit->setText(text);
        };
        auto hubCards = [&models]() { return models.findChildren<ModelCard *>(); };
        auto cardFor = [&hubCards](const QString &repo) -> ModelCard * {
            for (auto *c : hubCards()) if (c->id()==repo) return c;
            return nullptr;
        };
        auto hasLabel = [](ModelCard *card,const QString &text) {
            if (!card) return false;
            for (auto *l : card->findChildren<QLabel *>()) if (l->text()==text) return true;
            return false;
        };
        auto actionText = [](ModelCard *card) {
            for (auto *b : card->findChildren<QPushButton *>()) if (b->objectName()=="primaryBtn") return b->text();
            return QString();
        };
        auto lastParam = [&fixture](const QString &name) {
            return QUrlQuery(fixture.searchRequests.last().section('?',1)).queryItemValue(name);
        };
        auto statusText = [&models]() { return models.findChild<QLabel *>("statusLabel")->text(); };
        auto searchDone = [&models]() { for (auto *b : models.findChildren<QPushButton *>()) if (b->text()=="Search") return b->isEnabled(); return false; };

        fixture.hubTotal = 120;
        fixture.downloadedRepos = {"studio/hub-model-001","studio/hub-model-060"};
        fixture.searchRequests.clear();
        setQuery("hub"); QMetaObject::invokeMethod(&models,"onSearch"); waitUntil(searchDone);
        check(hubCards().size()==50,"first search page shows 50 results, not 25");
        check(lastParam("limit")=="50" && lastParam("offset")=="0" && lastParam("q")=="hub","first page requests limit=50 offset=0");
        check(loadMore() && loadMore()->isVisible() && loadMore()->isEnabled(),"full page offers Load more results");
        check(statusText().contains("50") && statusText().contains("1 already downloaded"),"status reports result and downloaded counts");

        { const QSize original=models.size(); models.resize(original.width(),1300); pump(120);
          capture(&models,"models-hub-results"); models.resize(original); pump(); }
        ModelCard *done = cardFor("studio/hub-model-001"), *fresh = cardFor("studio/hub-model-002");
        check(done && done->isDownloaded() && hasLabel(done,"✓ Downloaded") && actionText(done)=="Load model","downloaded result is marked and offers Load model");
        check(fresh && !fresh->isDownloaded() && hasLabel(fresh,"Available on the Hub") && actionText(fresh)=="Download","new result still offers Download");
        check(done && done->localId()=="huggingface:studio--hub-model-001","downloaded result maps to its library id");

        if (done && fresh) {
            key(done,Qt::Key_Space);
            check(!button(&models,"Download")->isEnabled(),"toolbar Download is disabled for a downloaded model");
            key(fresh,Qt::Key_Space);
            check(button(&models,"Download")->isEnabled(),"toolbar Download is enabled for a model not yet downloaded");
            QString loaded; auto conn=QObject::connect(&models,&ModelsPanel::loadRequested,[&loaded](const QString &id){ loaded=id; });
            QMetaObject::invokeMethod(&models,"onDownload"); pump(); // run a real download attempt (fixture rejects it)
            QPushButton *act=nullptr; for (auto *b : done->findChildren<QPushButton *>()) if (b->objectName()=="primaryBtn") act=b;
            if (act) act->click();
            pump();
            check(loaded=="huggingface:studio--hub-model-001","Load model on a downloaded result loads the library model");
            QObject::disconnect(conn);
            const int before=fixture.searchRequests.size();
            check(before>=1,"fixture saw the search request");
        }

        key(cardFor("studio/hub-model-000"),Qt::Key_Space);
        loadMore()->click(); check(loadMore() && !loadMore()->isEnabled() && loadMore()->text()=="Loading…","Load more is disabled and shows progress while a page is loading");
        waitUntil([&]() { return hubCards().size()==100; });
        check(hubCards().size()==100,"Load more appends the next 50 results");
        check(lastParam("offset")=="50","second page requests offset=50");
        check(cardFor("studio/hub-model-000") && cardFor("studio/hub-model-000")->isCardSelected(),"Load more keeps the current selection");
        ModelCard *later = cardFor("studio/hub-model-060");
        check(later && later->isDownloaded() && hasLabel(later,"✓ Downloaded"),"downloaded marker also applies on later pages");
        check(loadMore() && loadMore()->isVisible() && loadMore()->isEnabled(),"Load more is usable again after a page arrives");

        loadMore()->click(); waitUntil([&]() { return hubCards().size()==120; });
        QSet<QString> unique; for (auto *c : hubCards()) unique.insert(c->id());
        check(hubCards().size()==120 && unique.size()==120,"all 120 results are shown exactly once");
        check(!loadMore() || !loadMore()->isVisible(),"short final page hides Load more");

        // A failed page must keep what is on screen and allow a retry.
        setQuery("hub"); QMetaObject::invokeMethod(&models,"onSearch"); waitUntil(searchDone);
        check(hubCards().size()==50 && lastParam("offset")=="0","a new search starts again from the first page");
        fixture.searchStatus=502; loadMore()->click(); waitUntil([&]() { return loadMore()->isEnabled(); });
        check(hubCards().size()==50,"failed page keeps the results already shown");
        check(statusText().contains("Hugging Face Hub") && models.findChild<QLabel *>("statusLabel")->property("state")=="error","failed page explains why");
        check(loadMore()->isEnabled() && loadMore()->isVisible(),"failed page can be retried");
        fixture.searchStatus=200; loadMore()->click(); waitUntil([&]() { return hubCards().size()==100; });
        check(hubCards().size()==100,"retry after failure loads the page");

        // The Hub can reorder between pages: never show the same model twice,
        // and still advance by what the server returned.
        fixture.repeatLastOfPrevPage=true; fixture.hubTotal=400;
        setQuery("hub"); QMetaObject::invokeMethod(&models,"onSearch"); waitUntil(searchDone);
        loadMore()->click(); waitUntil([&]() { return hubCards().size()>=99; });
        unique.clear(); for (auto *c : hubCards()) unique.insert(c->id());
        check(hubCards().size()==99 && unique.size()==99,"overlapping pages do not duplicate cards");
        loadMore()->click(); waitUntil([&]() { return fixture.searchRequests.size()>0 && lastParam("offset")=="100"; });
        check(lastParam("offset")=="100","paging advances by the number the server returned");
        fixture.repeatLastOfPrevPage=false;

        // Paging stops at the backend's offset ceiling instead of erroring.
        fixture.hubTotal=5000; fixture.searchRequests.clear();
        setQuery("hub"); QMetaObject::invokeMethod(&models,"onSearch"); waitUntil(searchDone);
        for (int i=0;i<60 && loadMore() && loadMore()->isVisible();++i) { const int n=hubCards().size(); loadMore()->click(); waitUntil([&]() { return hubCards().size()>n; }); }
        int maxOffset=0; for (const auto &r : fixture.searchRequests) maxOffset=qMax(maxOffset,QUrlQuery(r.section('?',1)).queryItemValue("offset").toInt());
        check(maxOffset<=1000,"offset never exceeds the backend limit of 1000");
        check(!loadMore() || !loadMore()->isVisible(),"Load more disappears at the offset ceiling");

        // Empty and local-view states.
        fixture.emptySearch=true; setQuery("nothing"); QMetaObject::invokeMethod(&models,"onSearch"); waitUntil(searchDone);
        check(hubCards().isEmpty() && (!loadMore() || !loadMore()->isVisible()),"empty search shows no cards and no Load more");
        fixture.emptySearch=false; fixture.hubTotal=120; setQuery("hub"); QMetaObject::invokeMethod(&models,"onSearch"); waitUntil(searchDone);
        check(loadMore() && loadMore()->isVisible(),"Load more is back after a fresh search");
        for (auto *combo : models.findChildren<QComboBox *>()) combo->setCurrentIndex(0);
        pump(200);
        check(!loadMore() || !loadMore()->isVisible(),"switching to Local Models hides Load more");
        fixture.hubTotal=0; fixture.downloadedRepos.clear();
    }
    // ---- Download sizes in search results ------------------------------------
    {
        auto setQuery = [&models](const QString &text) {
            for (auto *edit : models.findChildren<QLineEdit *>())
                if (edit->accessibleName()=="Search models") edit->setText(text);
        };
        auto searchDone = [&models]() { for (auto *b : models.findChildren<QPushButton *>()) if (b->text()=="Search") return b->isEnabled(); return false; };
        auto loadMore = [&models]() -> QPushButton * {
            for (auto *b : models.findChildren<QPushButton *>()) if (b->accessibleName()=="Load more results") return b;
            return nullptr;
        };
        auto stats = [&models](const QString &repo) {
            for (auto *c : models.findChildren<ModelCard *>())
                if (c->id()==repo)
                    for (auto *l : c->findChildren<QLabel *>()) if (l->text().contains("downloads")) return l->text();
            return QString();
        };
        auto cardCount = [&models]() { return models.findChildren<ModelCard *>().size(); };
        QLocale::setDefault(QLocale(QLocale::English,QLocale::UnitedStates));

        // The card on its own: nothing until known, then next to downloads and likes.
        {
            const QJsonObject hit{{"repo_id","a/b"},{"downloads",12},{"likes",3},{"license","mit"}};
            ModelCard card(hit,true);
            auto text=[&card]() { for (auto *l : card.findChildren<QLabel *>()) if (l->text().contains("downloads")) return l->text(); return QString(); };
            check(text()=="12 downloads · 3 likes","a result shows no size until it is known");
            card.setSize(1800000000);
            check(text()=="12 downloads · 3 likes · 1.8 GB","size appears next to downloads and likes");
            card.setSize(412000000);
            check(text()=="12 downloads · 3 likes · 412.0 MB","a later size replaces the earlier one");
            card.setSize(0);
            check(text()=="12 downloads · 3 likes · size unknown","a size the Hub could not give reads size unknown");
            ModelCard local(QJsonObject{{"id","studio/x"},{"source","local"},{"size_mb",5}},false);
            local.setSize(123456789);
            bool leaked=false; for (auto *l : local.findChildren<QLabel *>()) if (l->text().contains("123")) leaked=true;
            check(!leaked,"local cards ignore Hub sizes");
        }

        fixture.hubTotal=120; fixture.downloadedRepos={"studio/hub-model-001"}; fixture.sizesRequests.clear(); fixture.sizesStatus=200;
        fixture.hubSizes={{"studio/hub-model-000",412000000.0},{"studio/hub-model-001",1800000000.0},{"studio/hub-model-003",5000.0}};
        setQuery("size"); QMetaObject::invokeMethod(&models,"onSearch"); waitUntil(searchDone);
        waitUntil([&]() { return stats("studio/hub-model-000").contains("412.0 MB"); });
        check(fixture.sizesRequests.size()==1 && fixture.sizesRequests.first().count("repo=")==50,"one request asks for the sizes of all 50 results");
        check(stats("studio/hub-model-000")=="1000 downloads · 0 likes · 412.0 MB","results show their download size");
        check(stats("studio/hub-model-001").endsWith("· 1.8 GB"),"already-downloaded results show a size too");
        check(stats("studio/hub-model-002").endsWith("· size unknown"),"a result the Hub gave no size for says so");
        check(stats("studio/hub-model-003").endsWith("· 5.0 kB"),"small sizes use the right unit");
        {   // On a card this wide the whole line fits; it must not wrap at a narrow default width.
            bool oneLine=false;
            for (auto *c : models.findChildren<ModelCard *>()) if (c->id()=="studio/hub-model-000")
                for (auto *l : c->findChildren<QLabel *>()) if (l->text().contains("downloads"))
                    oneLine = c->width() > 400 && l->height() < l->fontMetrics().lineSpacing()*3/2;
            check(oneLine,"downloads, likes and size share one line when there is room");
        }
        { const QSize original=models.size(); models.resize(original.width(),900); pump(120);
          capture(&models,"models-hub-sizes"); models.resize(original); pump(); }

        // Load more asks only about the new page.
        loadMore()->click(); waitUntil([&]() { return cardCount()==100; }); waitUntil([&]() { return fixture.sizesRequests.size()==2; });
        const QString second=fixture.sizesRequests.value(1);
        check(second.count("repo=")==50 && !second.contains("hub-model-000") && second.contains("hub-model-050"),"Load more asks for the new results' sizes only");
        waitUntil([&]() { return stats("studio/hub-model-050").contains("size unknown"); });
        check(stats("studio/hub-model-050").endsWith("· size unknown") && stats("studio/hub-model-000").contains("412.0 MB"),"sizes on earlier pages are kept");

        // A failing size lookup never disturbs the results or the status line.
        fixture.sizesStatus=500; fixture.sizesRequests.clear();
        setQuery("size"); QMetaObject::invokeMethod(&models,"onSearch"); waitUntil(searchDone);
        waitUntil([&]() { return fixture.sizesRequests.size()==1; }); pump(150);
        check(cardCount()==50 && stats("studio/hub-model-000")=="1000 downloads · 0 likes","a failed size lookup leaves results without sizes");
        check(models.findChild<QLabel *>("statusLabel")->property("state").toString()!="error","a failed size lookup is not reported as an error");

        // Browsing the local library asks the Hub for nothing.
        fixture.sizesStatus=200; fixture.sizesRequests.clear();
        for (auto *combo : models.findChildren<QComboBox *>()) combo->setCurrentIndex(0);
        pump(300);
        check(fixture.sizesRequests.isEmpty(),"the local library makes no size requests");
        fixture.hubTotal=0; fixture.downloadedRepos.clear(); fixture.hubSizes.clear();
    }
    // ---- Download progress, size and cancel --------------------------------
    {
        auto setQuery = [&models](const QString &text) {
            for (auto *edit : models.findChildren<QLineEdit *>())
                if (edit->accessibleName()=="Search models") edit->setText(text);
        };
        auto searchDone = [&models]() { for (auto *b : models.findChildren<QPushButton *>()) if (b->text()=="Search") return b->isEnabled(); return false; };
        auto cardFor = [&models](const QString &repo) -> ModelCard * {
            for (auto *c : models.findChildren<ModelCard *>()) if (c->id()==repo) return c;
            return nullptr;
        };
        auto toolbarCancel = [&models]() { return models.findChild<QPushButton *>("cancelDownload"); };
        auto cardCancel = [&cardFor](const QString &repo) -> QPushButton * {
            if (auto *card = cardFor(repo))
                for (auto *b : card->findChildren<QPushButton *>()) if (b->accessibleName().startsWith("Cancel download ")) return b;
            return nullptr;
        };
        auto progressText = [&cardFor](const QString &repo) {
            if (auto *card = cardFor(repo))
                for (auto *l : card->findChildren<QLabel *>()) if (l->objectName()=="monoLabel") return l->text();
            return QString();
        };
        auto progressShown = [&cardFor](const QString &repo) {
            auto *card = cardFor(repo);
            auto *bar = card ? card->findChild<QProgressBar *>() : nullptr;
            return bar && bar->isVisible();
        };
        auto statusText = [&models]() { return models.findChild<QLabel *>("statusLabel")->text(); };
        auto statusState = [&models]() { return models.findChild<QLabel *>("statusLabel")->property("state").toString(); };
        auto actionEnabled = [&cardFor](const QString &repo) {
            if (auto *card = cardFor(repo))
                for (auto *b : card->findChildren<QPushButton *>()) if (b->objectName()=="primaryBtn") return b->isEnabled();
            return false;
        };
        const QString repo = "studio/hub-model-002";
        auto startDownload = [&]() {
            fixture.pullMode="run"; fixture.pullStatus="running";
            if (!cardFor(repo)) { fixture.hubTotal=60; setQuery("dl"); QMetaObject::invokeMethod(&models,"onSearch"); waitUntil(searchDone); }
            if (auto *card = cardFor(repo)) key(card,Qt::Key_Space);
            QMetaObject::invokeMethod(&models,"onDownload");
        };
        auto finish = [&](const QString &state) { fixture.pullStatus=state; QMetaObject::invokeMethod(&models,"onPullPoll"); pump(120); };

        // formatBytes: SI units like the Hub, with the locale pinned for a stable check.
        const QLocale previousLocale = QLocale();
        QLocale::setDefault(QLocale(QLocale::English,QLocale::UnitedStates));
        check(ModelCard::formatBytes(0)=="0 bytes" && ModelCard::formatBytes(999)=="999 bytes" &&
              ModelCard::formatBytes(1500)=="1.5 kB" && ModelCard::formatBytes(412000000)=="412.0 MB" &&
              ModelCard::formatBytes(1800000000LL)=="1.8 GB" && ModelCard::formatBytes(-5)=="0 bytes","byte sizes are formatted in SI units");

        fixture.hubTotal=60; fixture.downloadedRepos.clear(); fixture.pullDone=412000000; fixture.pullTotal=1800000000; fixture.pullProgress=22.9;
        setQuery("dl"); QMetaObject::invokeMethod(&models,"onSearch"); waitUntil(searchDone);
        check(toolbarCancel() && toolbarCancel()->isHidden() && !cardFor(repo)->findChild<QProgressBar *>()->isVisible(),"no Cancel or progress before a download starts");

        // 1. Running download: bytes, percent, status, Cancel available, nothing else startable.
        startDownload();
        waitUntil([&]() { return progressText(repo).contains("412.0 MB"); });
        check(progressShown(repo) && progressText(repo)=="412.0 MB / 1.8 GB · 22%","card shows downloaded size, total size and percent");
        check(statusText().contains("412.0 MB of 1.8 GB") && statusText().contains("22%"),"status line shows downloaded and total size");
        check(toolbarCancel()->isVisible() && toolbarCancel()->isEnabled(),"Cancel download is offered while downloading");
        check(cardCancel(repo) && cardCancel(repo)->isVisible() && cardCancel(repo)->isEnabled(),"the downloading card has its own Cancel button");
        check(!button(&models,"Download")->isEnabled(),"Download is disabled while a download runs");
        check(!actionEnabled(repo),"the downloading card cannot start the same download again");
        { const QSize original=models.size(); models.resize(original.width(),1300); pump(120);
          capture(&models,"models-downloading"); models.resize(original); pump(); }

        // 2. Cancel: sent once, controls lock, polling continues until the server confirms.
        toolbarCancel()->click(); waitUntil([&]() { return fixture.cancelCalls==1; });
        check(fixture.cancelCalls==1,"Cancel download asks the backend to cancel");
        check(!toolbarCancel()->isEnabled() && cardCancel(repo)->text()=="Cancelling…" && !cardCancel(repo)->isEnabled(),"controls show Cancelling… and cannot be pressed twice");
        check(statusText().contains("Cancelling"),"status explains the download is being cancelled");
        QMetaObject::invokeMethod(&models,"onCancelDownload"); pump(120);
        check(fixture.cancelCalls==1,"a second Cancel is ignored while one is in flight");
        finish("cancelled");
        check(!progressShown(repo) && toolbarCancel()->isHidden(),"cancelled download clears progress and Cancel");
        check(button(&models,"Download")->isEnabled() && actionEnabled(repo),"Download is available again after a cancel, on the toolbar and the card");
        check(statusText().contains("cancelled") && statusState()!="error","status says the download was cancelled");
        check(!models.findChildren<ModelCard *>().isEmpty() && cardCancel(repo) && cardCancel(repo)->isEnabled() && cardCancel(repo)->text()=="Cancel","results stay on screen and the card's Cancel button is reset");
        { const int polls=fixture.pollCount; pump(1000); check(fixture.pollCount==polls,"polling stops once the download is cancelled"); }

        // 3. The card's own Cancel button does the same.
        startDownload(); waitUntil([&]() { return progressText(repo).contains("412.0 MB"); });
        cardCancel(repo)->click(); waitUntil([&]() { return fixture.cancelCalls==2; });
        check(fixture.cancelCalls==2,"card Cancel asks the backend to cancel");
        finish("cancelled");
        check(!progressShown(repo) && toolbarCancel()->isHidden(),"card Cancel ends the download cleanly");

        // 4. Cancel pressed before the start request has answered is not lost.
        startDownload();
        QMetaObject::invokeMethod(&models,"onCancelDownload");
        waitUntil([&]() { return fixture.cancelCalls==3; });
        check(fixture.cancelCalls==3,"Cancel during start-up is delivered once the job exists");
        finish("cancelled");
        check(toolbarCancel()->isHidden() && button(&models,"Download")->isEnabled(),"start-up cancel leaves the panel ready");

        // 5. A cancel the server rejects leaves the download running and Cancel usable.
        fixture.cancelStatus=500; startDownload(); waitUntil([&]() { return progressText(repo).contains("412.0 MB"); });
        toolbarCancel()->click(); waitUntil([&]() { return fixture.cancelCalls==4; }); pump(150);
        check(statusState()=="error" && statusText().contains("Could not cancel"),"failed cancel is reported");
        check(toolbarCancel()->isEnabled() && cardCancel(repo)->text()=="Cancel","failed cancel can be retried");
        check(progressShown(repo),"failed cancel does not hide a download that is still running");
        fixture.cancelStatus=202; toolbarCancel()->click(); waitUntil([&]() { return fixture.cancelCalls==5; });
        finish("cancelled");
        check(toolbarCancel()->isHidden(),"retried cancel succeeds");

        // 6. Unknown total: percent only.
        fixture.pullDone=0; fixture.pullTotal=0; fixture.pullProgress=35;
        startDownload(); waitUntil([&]() { return progressText(repo)=="35%"; });
        check(progressText(repo)=="35%" && !statusText().contains(" of "),"unknown size shows percent only");

        // 7. Leaving the results mid-download keeps Cancel reachable.
        for (auto *combo : models.findChildren<QComboBox *>()) combo->setCurrentIndex(0);
        pump(200);
        check(toolbarCancel()->isVisible() && toolbarCancel()->isEnabled(),"Cancel stays available after switching to Local Models");
        { bool anyDeleteEnabled=false; for (auto *c : models.findChildren<ModelCard *>()) for (auto *b : c->findChildren<QPushButton *>()) if (b->accessibleName().startsWith("Delete model ") && b->isEnabled()) anyDeleteEnabled=true;
          check(!anyDeleteEnabled,"deleting is disabled on every card while a download runs"); }
        toolbarCancel()->click(); waitUntil([&]() { return fixture.cancelCalls==6; });
        finish("cancelled");
        check(toolbarCancel()->isHidden(),"cancel from the Local Models view finishes cleanly");

        // 8. Failure and conflict are explained and recoverable.
        fixture.pullDone=412000000; fixture.pullTotal=1800000000; fixture.pullProgress=22.9; fixture.pullError="Disk full";
        startDownload(); waitUntil([&]() { return progressText(repo).contains("412.0 MB"); });
        finish("error");
        check(statusState()=="error" && statusText().contains("Disk full") && toolbarCancel()->isHidden() && !progressShown(repo),"failed download is explained and controls recover");
        fixture.pullError.clear(); fixture.pullMode="conflict"; fixture.pullStatus="running";
        if (auto *card = cardFor(repo)) key(card,Qt::Key_Space);
        QMetaObject::invokeMethod(&models,"onDownload"); pump(250);
        check(statusState()=="error" && statusText().contains("Another download is in progress"),"a refused start shows the server's reason");
        check(toolbarCancel()->isHidden() && button(&models,"Download")->isEnabled(),"refused start leaves the panel ready");

        // 9. Completion still returns to the library.
        for (auto *combo : models.findChildren<QComboBox *>()) combo->setCurrentIndex(1);
        fixture.pullMode="run"; setQuery("dl"); QMetaObject::invokeMethod(&models,"onSearch"); waitUntil(searchDone);
        startDownload(); waitUntil([&]() { return progressShown(repo); });
        finish("done");
        check(toolbarCancel()->isHidden() && models.findChild<QComboBox *>()->currentIndex()==0,"completed download shows the local library and hides Cancel");
        QLocale::setDefault(previousLocale);
        fixture.hubTotal=0; fixture.pullMode="fail";
    }
    // ---- Deleting models ---------------------------------------------------
    {
        auto toolbarDelete = [&models]() { return button(&models,"Delete"); };
        auto cardFor = [&models](const QString &id) -> ModelCard * {
            for (auto *c : models.findChildren<ModelCard *>()) if (c->id()==id) return c;
            return nullptr;
        };
        auto cardDelete = [&cardFor](const QString &id) -> QPushButton * {
            if (auto *card = cardFor(id))
                for (auto *b : card->findChildren<QPushButton *>()) if (b->accessibleName().startsWith("Delete model ")) return b;
            return nullptr;
        };
        auto statusText = [&models]() { return models.findChild<QLabel *>("statusLabel")->text(); };
        auto statusState = [&models]() { return models.findChild<QLabel *>("statusLabel")->property("state").toString(); };
        auto cardCount = [&models]() { return models.findChildren<ModelCard *>().size(); };
        // Answer the confirmation dialog when it appears, recording what it said.
        auto armDialog = [](bool accept,QString *text) {
            auto *timer = new QTimer; timer->setInterval(20);
            QObject::connect(timer,&QTimer::timeout,[=]() {
                for (auto *w : QApplication::topLevelWidgets())
                    if (auto *d = qobject_cast<QDialog *>(w); d && d->objectName()=="appMessageDialog" && d->isVisible()) {
                        if (text) *text = d->findChild<QLabel *>("appMessageBody")->text();
                        if (accept) { for (auto *b : d->findChildren<QPushButton *>()) if (b->text()=="Delete") { b->click(); break; } }
                        else d->reject();
                        timer->stop(); timer->deleteLater(); return;
                    }
            });
            timer->start();
        };
        int changed=0; auto conn=QObject::connect(&models,&ModelsPanel::modelsChanged,[&changed]() { ++changed; });
        const QString sample="studio/sample-model", layout="studio/long-model-name-for-layout-review-in-a-small-window";

        fixture.removedModels.clear(); fixture.deleteRequests.clear(); fixture.deleteStatus=204;
        for (auto *combo : models.findChildren<QComboBox *>()) combo->setCurrentIndex(0);
        waitUntil([&]() { return cardCount()==2; });
        check(cardCount()==2 && cardDelete(sample) && cardDelete(layout) && cardDelete(sample)->isEnabled(),"every local model card offers Delete");
        { const QSize original=models.size(); models.resize(original.width(),900); pump(120);
          capture(&models,"models-local-delete"); models.resize(original); pump(); }
        check(!toolbarDelete()->isEnabled(),"toolbar Delete needs a selection");

        // Declining changes nothing, and the dialog explains the consequences.
        key(cardFor(sample),Qt::Key_Space);
        QString text; armDialog(false,&text);
        toolbarDelete()->click(); waitUntil([&]() { return !text.isEmpty(); }); pump(100);
        check(text.contains(sample) && text.contains("512 MB"),"confirmation names the model and the space it frees");
        check(text.contains("Hugging Face cache") && text.contains("other tools"),"confirmation warns the Hugging Face cache is shared");
        check(text.contains("1 adapter"),"confirmation warns that adapters depend on the model");
        check(fixture.deleteRequests.isEmpty() && cardCount()==2,"declining the confirmation deletes nothing");

        // A model nothing depends on gets a plain confirmation.
        QString plain; armDialog(false,&plain);
        cardDelete(layout)->click(); waitUntil([&]() { return !plain.isEmpty(); }); pump(100);
        check(plain.contains("Layout review") && plain.contains("original GGUF file stays in place") && !plain.contains("Hugging Face cache") && !plain.contains("adapter"),"imported model confirmation explains that the original file stays in place");
        check(fixture.deleteRequests.isEmpty(),"declining from a card deletes nothing either");

        // A refusal from the backend is explained and leaves everything in place.
        fixture.deleteStatus=409; QString t409; armDialog(true,&t409);
        cardDelete(sample)->click(); waitUntil([&]() { return fixture.deleteRequests.size()==1; }); pump(150);
        check(statusState()=="error" && statusText().contains("Unload this model before deleting it"),"a refused delete shows the server's reason");
        check(cardCount()==2 && cardDelete(sample)->isEnabled() && toolbarDelete()->isEnabled(),"a refused delete leaves the library and buttons intact");

        // Success removes it, reports what was freed, and tells other panels.
        fixture.deleteStatus=204; changed=0; QString ok; armDialog(true,&ok);
        cardDelete(sample)->click(); waitUntil([&]() { return fixture.deleteRequests.size()==2; });
        waitUntil([&]() { return cardCount()==1; });
        check(fixture.deleteRequests.last()=="/models/"+sample,"Delete asks the backend to delete that model");
        check(cardCount()==1 && !cardFor(sample) && cardFor(layout),"the deleted model leaves the library");
        check(statusText().contains("Deleted") && statusText().contains("512 MB"),"status reports what was deleted and freed");
        check(changed>0,"other panels are told the model list changed");
        check(!toolbarDelete()->isEnabled(),"nothing stays selected after a delete");

        // Already gone: refresh instead of failing.
        fixture.deleteStatus=404; QString gone; armDialog(true,&gone);
        cardDelete(layout)->click(); waitUntil([&]() { return fixture.deleteRequests.size()==3; }); pump(150);
        check(statusText().contains("already") && statusState()!="error","a model that was already removed is not an error");

        QObject::disconnect(conn);
        fixture.removedModels.clear(); fixture.deleteStatus=204;
    }
    knowledge.show(); pump();
    {   // Documents first; embedding and chunking detail waits behind Retrieval settings.
        auto *disclosure=knowledge.findChild<QPushButton *>("ragDisclosure");
        auto *modelCard=knowledge.findChild<QWidget *>("ragModelCard");
        check(disclosure && modelCard && !modelCard->isVisibleTo(&knowledge) && knowledge.findChild<QLineEdit *>("documentQuery")->isVisibleTo(&knowledge),
              "Knowledge leads with documents and a question box; model detail is folded away");
        if (disclosure) disclosure->setChecked(true);
        pump();
        check(modelCard && modelCard->isVisibleTo(&knowledge),"Retrieval settings reveals the embedding model");
    }
    {
        // The panel shows what GET /rag/status reports, never hardcoded or stored values.
        auto *modelInfo=knowledge.findChild<QLabel *>("ragModelInfo");
        auto *chunkInfo=knowledge.findChild<QLabel *>("ragChunkingInfo");
        auto *clampHint=knowledge.findChild<QLabel *>("ragClampHint");
        auto *sizeSpin=knowledge.findChild<QSpinBox *>("ragChunkSize");
        auto *overlapSpin=knowledge.findChild<QSpinBox *>("ragChunkOverlap");
        auto *topK=knowledge.findChild<QSpinBox *>("ragTopK");
        check(modelInfo && chunkInfo && clampHint && sizeSpin && overlapSpin && topK,"knowledge exposes model, chunking and retrieval controls");
        if (modelInfo && chunkInfo && clampHint && sizeSpin && overlapSpin && topK) {
            const QString info=modelInfo->text();
            check(info.contains("Light") && info.contains("all-MiniLM-L6-v2") && info.contains("384 dimensions") && info.contains("256 tokens") && info.contains("cpu"),
                  "knowledge shows the configured embedder's label, id, dimensions, token limit and device");
            check(sizeSpin->value()==149 && sizeSpin->maximum()==149 && overlapSpin->value()==37 && overlapSpin->maximum()==148 && topK->value()==4,
                  "chunk settings show the effective values and the model's limits");
            check(chunkInfo->text().contains("149") && chunkInfo->text().contains("37") && clampHint->isVisibleTo(&knowledge) && clampHint->text().contains("256"),
                  "clamped chunking is explained for this model");
            // Search mode line: shown from status.search, narrow-drawer safe, hidden when the backend does not report it.
            auto *searchInfo=knowledge.findChild<QLabel *>("ragSearchInfo");
            check(searchInfo && searchInfo->isVisibleTo(&knowledge) && searchInfo->text()=="Search: keyword + vector (hybrid)",
                  "knowledge shows that search is hybrid (keyword + vector)");
            if (searchInfo) {
                const int narrow=260;
                check(searchInfo->wordWrap() && searchInfo->heightForWidth(narrow)>=searchInfo->fontMetrics().height(),
                      "the search mode line wraps instead of clipping in the narrow drawer");
                fixture.ragKeywordAvailable=false; knowledge.refresh(); waitUntil([&]() { return searchInfo->text().contains("unavailable"); },2000);
                check(searchInfo->text()=="Search: vector only (keyword index unavailable)" && TextFit::clippedText(&knowledge).isEmpty(),
                      "knowledge says why search is vector only when the keyword index is unavailable");
                fixture.ragSearchBlock=false; knowledge.refresh(); waitUntil([&]() { return !searchInfo->isVisibleTo(&knowledge); },2000);
                check(!searchInfo->isVisibleTo(&knowledge),"an older backend without a search block shows no search line");
                fixture.ragSearchBlock=true; fixture.ragKeywordAvailable=true; knowledge.refresh();
                waitUntil([&]() { return searchInfo->isVisibleTo(&knowledge); },2000);
            }
            bool stale=false; for (auto *label:knowledge.findChildren<QLabel *>()) stale=stale||label->text().contains("512");
            check(!stale && sizeSpin->value()!=512 && overlapSpin->value()!=64,"no hardcoded 512/64 chunk values are shown");

            fixture.ragModel="BAAI/bge-m3"; knowledge.refresh(); waitUntil([&]() { return modelInfo->text().contains("Quality"); },2000);
            check(modelInfo->text().contains("1024 dimensions") && modelInfo->text().contains("BAAI/bge-m3") && modelInfo->text().contains("Not loaded") && sizeSpin->value()==320 &&
                  sizeSpin->maximum()==601 && overlapSpin->maximum()==319 && !clampHint->isVisibleTo(&knowledge),
                  "after a model change every parameter is refreshed from status");

            topK->setValue(6); waitUntil([&]() { return fixture.ragConfigRequests.size()==1; },2000);
            const QJsonObject sent=QJsonDocument::fromJson(fixture.ragConfigRequests.value(0).toUtf8()).object();
            check(sent.value("top_k").toInt()==6 && !sent.contains("chunk_size") && !sent.contains("model"),"changing Top-K saves only Top-K");
            fixture.ragConfigStatus=422; overlapSpin->setValue(50); waitUntil([&]() { return fixture.ragConfigRequests.size()==2; },2000); pump(200);
            auto *status=knowledge.findChild<QLabel *>("statusLabel");
            check(status->text().contains("Chunk overlap must be smaller than chunk size") && status->property("state")=="error",
                  "a rejected setting shows the backend's message");
            fixture.ragConfigStatus=200; fixture.ragConfigRequests.clear(); fixture.ragModel="all-MiniLM-L6-v2";
            knowledge.refresh(); waitUntil([&]() { return modelInfo->text().contains("Light"); },2000);
        }
        // Model picker: presets from GET /rag/embedders; a switch with documents goes through reindex.
        auto *picker=knowledge.findChild<QComboBox *>("ragModelPicker");
        auto *hint=knowledge.findChild<QLabel *>("ragModelHint");
        check(picker && hint && picker->count()==3 && picker->currentIndex()==0 && picker->itemText(0)=="Light" && picker->itemText(1)=="Quality",
              "model picker lists the backend's presets by name (short enough for the drawer), current model selected");
        if (picker && picker->count()==3) {
            QStyleOptionViewItem option; option.initFrom(picker->view());
            const QSize row=picker->view()->itemDelegate()->sizeHint(option,picker->model()->index(0,0));
            const QString detail=picker->itemData(0,Qt::ToolTipRole).toString();
            check(detail.contains("450 MB") && detail.contains("256 tokens") &&
                  row.width()>=picker->fontMetrics().horizontalAdvance("Light · ~450 MB RAM · 256 tokens") &&
                  picker->view()->minimumWidth()>=row.width(),
                  "picker rows show each preset's RAM and token limit, and the list is wide enough for them");
        }
        if (picker && hint && modelInfo && picker->count()==3) {
            check(!hint->isVisibleTo(&knowledge),"the machine's default model shows no warning");
            picker->setCurrentIndex(1); pump();
            check(hint->isVisibleTo(&knowledge) && hint->text().contains("3 GB") && hint->text().contains("0.2 chunks/s") &&
                  hint->text().contains("1,000 pages") && picker->isEnabled(),
                  "a heavy preset warns about RAM and indexing speed without blocking");
            const auto respond=[](bool accept,QString *text) -> QPointer<QTimer> {
                auto *timer=new QTimer; timer->setInterval(20);
                QObject::connect(timer,&QTimer::timeout,[=]() {
                    for (auto *w : QApplication::topLevelWidgets())
                        if (auto *d=qobject_cast<QDialog *>(w); d && d->objectName()=="appMessageDialog" && d->isVisible()) {
                            if (text) *text=d->findChild<QLabel *>("appMessageBody")->text();
                            accept ? d->accept() : d->reject();
                            timer->stop(); timer->deleteLater(); return;
                        }
                });
                timer->start();
                return timer;
            };
            QString asked; respond(false,&asked);
            emit picker->activated(1); pump(200);
            check(asked.contains("36 chunks") && asked.contains("Quality") && asked.contains("0.2 chunks/s") && fixture.ragReindexRequests.isEmpty() &&
                  fixture.ragConfigRequests.isEmpty() && picker->currentIndex()==0,
                  "declining the re-index sends nothing and keeps the configured model");

            respond(true,nullptr); picker->setCurrentIndex(1); emit picker->activated(1);
            waitUntil([&]() { return modelInfo->text().contains("Quality"); },3000);
            check(fixture.ragReindexRequests==QStringList{"BAAI/bge-m3"} && fixture.ragConfigRequests.isEmpty() && picker->currentIndex()==1 &&
                  modelInfo->text().contains("1024 dimensions"),
                  "switching models with documents re-indexes (never POST /rag/config) and refreshes from status");

            fixture.ragReindexRequests.clear(); fixture.ragReindexStatus=503;
            fixture.ragReindexDetail="Not enough free memory to load Qwen/Qwen3-Embedding-0.6B: needs about 4500 MB, 2100 MB available.";
            respond(true,nullptr); picker->setCurrentIndex(2); emit picker->activated(2);
            auto *status=knowledge.findChild<QLabel *>("statusLabel");
            waitUntil([&]() { return status->text().contains("Not enough free memory"); },3000); pump(200);
            check(status->text()==fixture.ragReindexDetail && status->property("state")=="error" && picker->currentIndex()==1 && picker->isEnabled(),
                  "a memory-guard refusal is shown verbatim and the configured model stays selected");

            fixture.ragReindexStatus=200; fixture.ragReindexRequests.clear(); fixture.ragModel="all-MiniLM-L6-v2";
            fixture.ragDocuments=0; fixture.ragChunks=0; knowledge.refresh(); waitUntil([&]() { return picker->currentIndex()==0; },2000);
            QString unexpected; const QPointer<QTimer> watcher=respond(false,&unexpected);
            picker->setCurrentIndex(1); emit picker->activated(1);
            waitUntil([&]() { return !fixture.ragConfigRequests.isEmpty(); },2000); pump(200);
            check(unexpected.isEmpty() && fixture.ragReindexRequests.isEmpty() &&
                  QJsonDocument::fromJson(fixture.ragConfigRequests.value(0).toUtf8()).object().value("model").toString()=="BAAI/bge-m3",
                  "with no documents a model change is a plain config change, without a dialog");
            if (watcher) watcher->deleteLater();
            fixture.ragConfigRequests.clear(); fixture.ragModel="all-MiniLM-L6-v2"; fixture.ragDocuments=2; fixture.ragChunks=36;
            knowledge.refresh(); waitUntil([&]() { return modelInfo->text().contains("Light"); },2000);

            // Progress: while ingest/reindex requests are open the panel polls GET /rag/activity.
            auto *progress=knowledge.findChild<QWidget *>("ragProgress");
            auto *progressLabel=knowledge.findChild<QLabel *>("ragProgressLabel");
            auto *progressBar=knowledge.findChild<QProgressBar *>("ragProgressBar");
            auto *cancel=button(&knowledge,"Cancel");
            check(progress && progressLabel && progressBar && cancel && !progress->isVisibleTo(&knowledge),"progress is hidden while nothing runs");
            if (progress && progressLabel && progressBar && cancel) {
                fixture.holdRagWork=true; fixture.ragIngests=0;
                fixture.ragActivity=QJsonObject{{"active",true},{"kind","ingest"},{"name","handbook.pdf"},{"phase","embedding"},{"done",120},{"total",3000},{"waiting",2}};
                knowledge.ingestFiles({"/fixture/handbook.pdf","/fixture/notes.txt","/fixture/plan.md"});
                waitUntil([&]() { return progressLabel->text().contains("120 of 3,000"); },3000);
                check(progress->isVisibleTo(&knowledge) && progressLabel->text().contains("Embedding") && progressLabel->text().contains("handbook.pdf") &&
                      progressLabel->text().contains("2 queued") && progressBar->maximum()==3000 && progressBar->value()==120 && fixture.ragIngests==3,
                      "ingest shows phase, done/total and the queue from GET /rag/activity");
                check(!button(&knowledge,"Add files…")->isEnabled() && !picker->isEnabled() && cancel->isEnabled(),"other changes wait while documents are indexed");
                fixture.ragActivity=QJsonObject{{"active",true},{"kind","ingest"},{"name","notes.txt"},{"phase","extracting"},{"done",0},{"total",0},{"waiting",1}};
                waitUntil([&]() { return progressLabel->text().contains("Reading notes.txt"); },3000);
                auto *dots=knowledge.findChild<BusyDots *>("ragProgressDots");
                check(progressLabel->text().contains("Reading notes.txt") && !progressBar->isVisibleTo(&knowledge) &&
                      dots && dots->isVisibleTo(&knowledge) && dots->isRunning(),
                      "indexing without a chunk count shows busy dots instead of a bar");
                fixture.ragActivity=QJsonObject{{"active",true},{"kind","ingest"},{"name","handbook.pdf"},{"phase","embedding"},{"done",240},{"total",3000},{"waiting",1}};
                waitUntil([&]() { return progressLabel->text().contains("240 of 3,000"); },3000);
                check(progressBar->isVisibleTo(&knowledge) && progressBar->value()==240 && dots && !dots->isVisibleTo(&knowledge),
                      "a known chunk count brings the progress bar back");
                cancel->click(); pump(200);
                auto *status=knowledge.findChild<QLabel *>("statusLabel");
                const int polls=fixture.ragActivityRequests; pump(900);
                check(!progress->isVisibleTo(&knowledge) && status->text().startsWith("Cancelled") && status->property("state")!="error" &&
                      button(&knowledge,"Add files…")->isEnabled() && picker->isEnabled() && fixture.ragActivityRequests==polls,
                      "Cancel aborts every ingest, stops polling and restores the controls");

                fixture.ragActivity=QJsonObject{{"active",true},{"kind","reindex"},{"name","BAAI/bge-m3"},{"phase","embedding"},{"done",8},{"total",36},{"waiting",0}};
                respond(true,nullptr); picker->setCurrentIndex(1); emit picker->activated(1);
                waitUntil([&]() { return progressLabel->text().contains("8 of 36"); },3000);
                check(progress->isVisibleTo(&knowledge) && progressLabel->text().contains("Re-indexing") && !progressLabel->text().contains("queued"),
                      "reindex progress is shown the same way");
                cancel->click(); pump(200); knowledge.refresh(); waitUntil([&]() { return picker->currentIndex()==0; },2000);
                check(!progress->isVisibleTo(&knowledge) && status->text().contains("unchanged") && fixture.ragModel=="all-MiniLM-L6-v2" && picker->currentIndex()==0,
                      "cancelling a re-index keeps the current model and index");
                fixture.holdRagWork=false; fixture.heldRagWork.clear(); fixture.ragReindexRequests.clear();
                fixture.ragActivity=QJsonObject{{"active",false},{"waiting",0}};
            }
        }
    }
    auto docs=knowledge.findChildren<RagDocCard *>();
    check(docs.size()==2,"populated document cards");
    if (docs.size()==2) {
        key(docs[0],Qt::Key_Space); key(docs[1],Qt::Key_Space,Qt::ControlModifier);
        check(docs[0]->isCardSelected() && docs[1]->isCardSelected(),"keyboard document multi-selection");
        key(docs[1],Qt::Key_Space,Qt::ControlModifier);
        check(!docs[1]->isCardSelected(),"keyboard document deselection");
        bool literal=false; for (auto *label:docs[1]->findChildren<QLabel *>()) if(label->text().startsWith("<b>")) literal=label->textFormat()==Qt::PlainText;
        check(literal,"filenames display literally");
    }
    {
        // K3–K5: the chat's compact pane: a SOURCES heading with the count, rows of icon, name and passages,
        // a full-width Add files, and one "Try a question" box with no Search button.
        RagPanel compact; compact.setCompact(true); compact.setBackendClient(&client);
        compact.resize(316,640); compact.show(); compact.refresh();
        waitUntil([&]{ return compact.findChildren<RagDocCard *>().size()==2; },3000); pump(60);
        auto *eyebrow=compact.findChild<QLabel *>("ragSourcesTitle");
        auto *on=compact.findChild<QLabel *>("ragSourcesOn");
        auto rows=compact.findChildren<RagDocCard *>();
        bool rowsOk=rows.size()==2;
        for (auto *row : rows) {
            auto *passages=row->findChild<QLabel *>("ragSourcePassages");
            rowsOk&=row->sourceToggle() && !row->sourceToggle()->isVisibleTo(row) && passages && passages->isVisibleTo(row) &&
                    passages->text().endsWith("passages") && passages->mapTo(row,QPoint(passages->width(),0)).x()>=row->width()-20;
        }
        check(eyebrow && eyebrow->text()=="SOURCES" && on && on->text()=="2 ON" && rowsOk,
              "K3: SOURCES with 2 ON, and each source row has its name and passages at the right, without a switch");
        auto *add=compact.findChild<QPushButton *>("ragAddFiles");
        const QImage plus=add ? add->icon().pixmap(14,14).toImage() : QImage(); QColor plusInk;
        for (int y=0;y<plus.height() && !plusInk.isValid();++y) for (int x=0;x<plus.width();++x) if (plus.pixelColor(x,y).alpha()>200) { plusInk=plus.pixelColor(x,y); break; }
        const QColor secondary(Theme::textSecondary());
        check(plusInk.isValid() && qAbs(plusInk.red()-secondary.red())+qAbs(plusInk.green()-secondary.green())+qAbs(plusInk.blue()-secondary.blue())<=24,
              "K4: the Add files plus is drawn in the secondary text colour, not the old accent button's dark ink");
        check(add && add->isVisibleTo(&compact) && add->text()=="Add files" && withoutOutline(add) &&
              add->width()>=compact.width()-48,"K4: Add files is a full-width button");
        auto *queryBox=compact.findChild<QLineEdit *>("documentQuery");
        bool searchVisible=false; for (auto *b : compact.findChildren<QPushButton *>()) searchVisible|=b->isVisibleTo(&compact) && b->text()=="Search";
        bool removeVisible=false; for (auto *b : compact.findChildren<QPushButton *>()) removeVisible|=b->isVisibleTo(&compact) && (b->text()=="Remove" || b->text()=="Clear all" || b->text()=="Retrieval settings");
        check(queryBox && queryBox->placeholderText()=="Try a question" && !searchVisible && !removeVisible && compact.documentScope().isNull() &&
              compact.enabledSourceCount()==2,"K5: one Try a question box, no Search, Remove, Clear all or settings; every source is on");
        compact.setDocumentScope(QJsonArray{rows.value(0) ? rows.value(0)->id() : QString()});
        check(compact.documentScope().isNull(),"K3: the compact pane keeps every source on (a chat's saved scope is not applied)");
        if (!captures.isEmpty()) { QDir().mkpath(captures); compact.grab().save(QDir(captures).filePath("knowledge-compact.png")); }
    }
    QTimer::singleShot(0,[](){ for(auto *widget:QApplication::topLevelWidgets()) if(auto *dialog=qobject_cast<QDialog *>(widget); dialog && dialog->objectName()=="appMessageDialog") dialog->reject(); });
    QMetaObject::invokeMethod(&knowledge,"onClearAll"); pump();
    check(fixture.clears==0,"Cancel preserves Knowledge contents");
    {
        const int before=fixture.ragStatusRequests;
        QTimer::singleShot(0,[](){ for(auto *widget:QApplication::topLevelWidgets()) if(auto *dialog=qobject_cast<QDialog *>(widget); dialog && dialog->objectName()=="appMessageDialog") dialog->accept(); });
        QMetaObject::invokeMethod(&knowledge,"onClearAll");
        waitUntil([&]() { return fixture.clears==1 && fixture.ragStatusRequests>before; },2000);
        check(fixture.clears==1 && fixture.ragStatusRequests>before,"clearing Knowledge re-reads the status it shows");
        fixture.clears=0; pump(150);
    }
    auto *query=knowledge.findChild<QLineEdit *>("documentQuery"); query->setText("What is Magnite?");
    QMetaObject::invokeMethod(&knowledge,"onTestQuery"); pump();
    check(knowledge.findChild<QLabel *>("statusLabel")->text().startsWith("Retrieved"),"document query succeeds");
    fixture.failQuery=true; QMetaObject::invokeMethod(&knowledge,"onTestQuery"); pump();
    check(button(&knowledge,"Search")->isEnabled() && knowledge.findChild<QLabel *>("statusLabel")->property("state")=="error","document query failure recovers controls");
    knowledge.hide(); models.hide();

    {
        // Before the run list arrives (no backend yet): the header keeps its height and the loading note sits under it.
        TrainingPanel loading; loading.resize(1104,760); loading.show(); pump(80);
        auto *header=loading.findChild<QWidget *>("trainingHeader"); auto *note=loading.findChild<QWidget *>("trainingLoading");
        const int headerBottom=header?header->geometry().bottom():0;
        check(header && note && note->isVisible() && header->height()<=80 && note->mapTo(&loading,QPoint()).y()<headerBottom+60,
              "while runs load, the header stays its own height and the loading note sits under it: header "+QString::number(header?header->height():-1)+
              "px, note at "+QString::number(note?note->mapTo(&loading,QPoint()).y():-1));
    }
    int completed=0;
    QObject::connect(&training,&TrainingPanel::trainingCompleted,[&completed](){ ++completed; });
    training.resize(1104,760); training.show(); pump();
    auto *start=button(&training,"Start Training");
    auto *lossChart=training.findChild<TrainingChart *>("trainingLossChart");
    auto *runs=training.findChild<QListWidget *>("trainingRuns");
    auto *inspector=training.findChild<QWidget *>("trainingInspector");
    auto inspectorText=[inspector] { QStringList t; for (auto *l : inspector->findChildren<QLabel *>()) t << l->text(); return t.join("|"); };
    auto rawAction=[&training]() -> QAction * {
        auto *menu=training.findChild<QMenu *>("trainingRunMenu"); emit menu->aboutToShow();
        for (auto *action : menu->actions()) if (action->text()=="Raw job data") return action;
        return nullptr;
    };
    check(rawAction() && !rawAction()->isChecked(),"a run opens on its charts, not its raw data");
    check(lossChart->sampleCount()==6,"Training shows the most recent saved run when nothing is training");
    auto *compareA=training.findChild<QComboBox *>("compareRunA");
    auto *compareB=training.findChild<QComboBox *>("compareRunB");
    auto *compareAction=training.findChild<QPushButton *>("trainingCompareAction");
    auto *center=training.findChild<QStackedWidget *>("trainingCenter");
    auto *compareView=training.findChild<QWidget *>("trainingCompareView");
    check(compareAction && center && compareView && !compareView->isVisible(),"Compare runs is a header action and the comparison starts closed");
    compareAction->click(); pump(250);
    check(compareView->isVisible() && compareA->isVisible(),"Compare runs opens the comparison view in place of the run");
    compareA->setCurrentIndex(1); compareB->setCurrentIndex(2); pump(650);
    auto *comparisonLoss=training.findChild<TrainingChart *>("comparisonLossChart");
    check(comparisonLoss->sampleCount()==7,"comparison overlays both measured histories without interpolation");
    auto *comparisonTable=training.findChild<QTableWidget *>("trainingComparison");
    check(comparisonTable->item(8,1)->text()=="8" && comparisonTable->item(8,2)->text()=="16",
          "comparison shows each run's saved rank rather than current setup");
    check(comparisonTable->item(6,2)->text()=="—","comparison leaves missing validation unmeasured");
    capture(&training,"training-compare");
    compareB->setCurrentIndex(1); pump();
    check(comparisonLoss->sampleCount()==0,"comparison requires distinct runs");
    compareB->setCurrentIndex(2);
    training.refreshOptions(); pump();
    check(compareB->currentData().toString()=="older-job","comparison selection survives history refresh by identity");
    auto *closeCompare=training.findChild<QPushButton *>("trainingCompareClose");
    check(closeCompare,"the comparison view has a way back to the run");
    if (closeCompare) closeCompare->click();
    pump(100);
    check(!compareView->isVisible() && training.findChild<QWidget *>("trainingRunView")->isVisible(),"closing the comparison shows the run again");
    auto *method=training.findChild<QComboBox *>("trainingMethod");
    check(!(method->model()->flags(method->model()->index(2,0)) & Qt::ItemIsEnabled),"full fine-tuning is unavailable in the method chooser");
    const auto preset=QJsonDocument::fromJson(training.settingsJson().toUtf8()).object();
    auto changed=preset; changed["dropout"]=0.12; changed["validationSplit"]=10;
    training.applySettingsJson(QString::fromUtf8(QJsonDocument(changed).toJson()));
    QMetaObject::invokeMethod(&training,"onStart"); QMetaObject::invokeMethod(&training,"onStart"); pump();
    check(fixture.starts==1 && !start->isEnabled(),"training ignores duplicate starts");
    check(runs->isEnabled(),"past run review remains available during active training");
    check(method->isEnabled(),"the next recipe stays editable while the active run keeps its saved settings");
    check(lossChart->sampleCount()==6 && lossChart->accessibleDescription().contains("measured samples"),"live loss chart uses raw history including validation");
    check(inspectorText().contains("8 / 16"),"the inspector reads the run's saved backend configuration: "+inspectorText());
    {
        QStringList ids; for (int i=0;i<runs->count();++i) if (!runs->item(i)->data(Qt::UserRole).toString().isEmpty()) ids << runs->item(i)->data(Qt::UserRole).toString();
        check(!ids.isEmpty() && ids.first()=="fixture-job","a started run is pinned first in the list: "+ids.join(","));
    }
    auto *metricTabs=training.findChild<SegmentedTabBar *>("trainingMetricTabs");
    metricTabs->setCurrentIndex(1); pump(220);
    check(!lossChart->isVisible(),"metric tabs select a single primary chart");
    metricTabs->setCurrentIndex(0); pump(100);
    check(fixture.trainingRequest["dropout"].toDouble()==0.12 && fixture.trainingRequest["validation_split"].toDouble()==0.1,"training sends configured dropout and validation fraction");
    pollTraining(training);
    check(lossChart->sampleCount()==6,"repeated status polls do not duplicate chart samples");
    pump(600);
    capture(&training,"training-running");
    rawAction()->trigger(); pump();
    check(training.findChild<QPlainTextEdit *>("trainingRawData")->isVisible() && !lossChart->isVisible(),"raw data replaces the charts");
    check(QJsonDocument::fromJson(training.findChild<QPlainTextEdit *>("trainingRawData")->toPlainText().toUtf8()).object()["history"].toArray().size()==6,"raw view contains actual run history");
    rawAction()->trigger(); pump(600);
    Theme::setDark(false); pump(); capture(&training,"training-running-light");
    Theme::setDark(true); training.resize(848,628); pump();
    check(training.findChild<QWidget *>("trainingCharts")->isVisible(),"the selected chart stays visible in a compact window");
    fixture.trainingStatusCode=503;
    pollTraining(training);
    check(!start->isEnabled() && lossChart->sampleCount()==6,"status outage keeps run tracked and preserves measurements");
    fixture.trainingStatusCode=200;
    fixture.omitTrainingHistory=true;
    pollTraining(training);
    check(lossChart->sampleCount()==0,"absent telemetry stays empty without fabricated samples");
    fixture.omitTrainingHistory=false;
    pollTraining(training);
    QMetaObject::invokeMethod(&training,"onStop"); pump(); pollTraining(training);
    check(start->isEnabled() && completed==0 && training.findChild<QLabel *>("metricValue")->text()=="Training stopped","cancelled training resets controls without reporting completion");
    auto *reuse=training.findChild<QPushButton *>("trainingReuseRun");
    check(reuse->isVisibleTo(&training) && reuse->isEnabled() && lossChart->sampleCount()==6,"stopped run retains measurements and can seed another recipe");
    reuse->click(); pump();
    auto *reuseDialog=training.findChild<QDialog *>("trainingNewRun");
    check(reuseDialog->findChild<QSpinBox *>("trainingDraft_rank")->value()==8 &&
          reuseDialog->findChild<QLineEdit *>("trainingDraft_adapterName")->text()=="support-tone-v2-next",
          "use as next run creates a draft of the saved settings with a new name");
    reuseDialog->reject();
    check(inspectorText().contains("8 / 16"),"next recipe editing leaves the run's configuration intact");
    auto *runSearch=training.findChild<QLineEdit *>("trainingRunSearch");
    runSearch->setText("no-such-experiment"); pump();
    bool allHidden=true; for(int i=0;i<runs->count();++i) allHidden &= runs->item(i)->isHidden();
    check(allHidden,"run search filters the local run list"); runSearch->clear();
    fixture.failTraining=true; QMetaObject::invokeMethod(&training,"onStart"); pump();
    check(start->isEnabled() && training.findChild<QLabel *>("statusLabel")->property("state")=="error","training submission failure is recoverable");
    fixture.failTraining=false; fixture.trainingState="done"; QMetaObject::invokeMethod(&training,"onStart"); pump();
    check(start->isEnabled() && completed==1,"training completion resets controls");
    fixture.trainingState="running"; fixture.serveActiveTraining=true;
    training.refreshOptions(); pump();
    check(!start->isEnabled() && lossChart->sampleCount()==6,"training page reconnects to an existing active backend job");
    {
        // Recents lists the live run with its percent, plus at most five runs finished in the last 14 days.
        const auto recents=training.recentRuns();
        QStringList recentIds; for (const auto &item : recents) recentIds << item.id;
        const bool liveListed=std::any_of(recents.cbegin(),recents.cend(),[](const RecentItem &item) { return item.id=="fixture-job" && item.live && item.meta.endsWith("%"); });
        const bool allRuns=std::all_of(recents.cbegin(),recents.cend(),[](const RecentItem &item) { return item.kind=="run"; });
        const bool recentOnly=std::all_of(recents.cbegin(),recents.cend(),[](const RecentItem &item) {
            return item.live || (item.updated.isValid() && item.updated.daysTo(QDateTime::currentDateTimeUtc())<=14); });
        check(liveListed && allRuns && recentOnly && recents.size()<=6,"Recents gets the live run with its percent and only recent finished runs: "+recentIds.join(","));
    }
    fixture.serveActiveTraining=false;
    QMetaObject::invokeMethod(&training,"onStop"); pump();
    pollTraining(training);
    check(start->isEnabled() && completed==1,"reattached run supports cancellation");
    // Runs opened from elsewhere (Home, Library, status bar, search, Recents) select the run here.
    training.showRun("older-job"); pump(150);
    check(training.findChild<QLabel *>("trainingRunTitle")->text()=="support-tone-baseline" && runs->currentItem() && runs->currentItem()->data(Qt::UserRole)=="older-job",
          "showRun selects that run in the list and shows it");
    training.showRun("no-such-run"); pump(150);
    check(training.findChild<QLabel *>("statusLabel")->text().contains("no longer in the local training history"),"a run that is gone says so");
    training.resize(848,628); pump();
    bool trainingFits=true; for(auto *scroll:training.findChildren<QScrollArea *>()) if (scroll->isVisible()) trainingFits &= scroll->horizontalScrollBar()->maximum()==0;
    check(trainingFits,"Training fits 848px without horizontal scrolling");
    capture(&training,"training-compact"); training.hide();
    TrainingChart animated("loss"); animated.resize(420,180); animated.show();
    QSettings().setValue("appearance/studio3ReducedMotion",false);
    QJsonArray animationSamples{QJsonObject{{"step",1},{"loss",2.0}},QJsonObject{{"step",10},{"loss",1.0}}};
    animated.setHistory(animationSamples,10); pump(60);
    check(animated.isAnimating(),"new measurements animate into the chart");
    const auto early=animated.grab().toImage(); pump(650);
    check(!animated.isAnimating() && early!=animated.grab().toImage(),"chart animation changes frames and settles");
    animated.setHistory(animationSamples,10);
    check(!animated.isAnimating(),"unchanged polls do not replay animation");
    QSettings().setValue("appearance/studio3ReducedMotion",true);
    animationSamples.append(QJsonObject{{"step",11},{"loss",0.9}}); animated.setHistory(animationSamples,12);
    check(!animated.isAnimating(),"reduced motion displays measurements immediately");
    // Simulate a long run after the backend has trimmed its early history.
    QJsonArray retained;
    for (int step=6900; step<=7900; step+=10)
        retained.append(QJsonObject{{"step",step},{"loss",1.2 + (step%30)*0.01},
                                   {"eval_loss",1.1}});
    animated.setHistory(retained,20000);
    const QPointF middle(230,85);
    QMouseEvent retainedHover(QEvent::MouseMove,middle,middle,Qt::NoButton,Qt::NoButton,Qt::NoModifier);
    QApplication::sendEvent(&animated,&retainedHover);
    auto *retainedReadout=animated.findChild<QLabel *>("trainingChartHover");
    const int hoveredStep=retainedReadout->text().section(' ',1,1).toInt();
    check(hoveredStep>7200 && hoveredStep<7600,"long-run hover maps the middle of the plot to the retained step window");
    capture(&animated,"training-retained-history");
    const auto retainedImage=animated.grab().toImage().scaled(animated.size());
    bool curveAtLeft=false;
    const QColor series(Theme::accentPrimary());
    for (int x=80; x<140; ++x) for (int y=36; y<145; ++y) {
        const QColor pixel=retainedImage.pixelColor(x,y);
        if (qAbs(pixel.red()-series.red())<12 && qAbs(pixel.green()-series.green())<12 && qAbs(pixel.blue()-series.blue())<12)
            curveAtLeft=true;
    }
    check(curveAtLeft,"retained long-run curve fills the left side of the plot");
    check(!animated.findChild<QPushButton *>("trainingChartExpand"),"the graph has no floating Expand link (TR7)");
    animated.expand(); pump();
    auto *expandedDialog=animated.findChild<QDialog *>("trainingChartExpanded");
    auto *expandedChart=expandedDialog?expandedDialog->findChild<TrainingChart *>():nullptr;
    check(expandedDialog && expandedDialog->isVisible() && !expandedDialog->isFullScreen() &&
          expandedChart && expandedChart->width()>animated.width() && animated.width()==420,
          "expand opens only the graph in a larger window");
    if (expandedChart) {
        capture(expandedDialog,"training-expanded-graph");
        retained.append(QJsonObject{{"step",7910},{"loss",0.8}});
        animated.setHistory(retained,20000);
        check(expandedChart->sampleCount()==animated.sampleCount(),"expanded graph follows live history updates");
        expandedDialog->resize(1000,600); pump();
        check(expandedChart->width()>900,"expanded graph follows window resizing");
        expandedDialog->close(); pump();
        animated.expand(); pump();
        check(animated.findChild<QDialog *>("trainingChartExpanded")->isVisible(),"expanded graph can be closed and reopened");
        animated.findChild<QDialog *>("trainingChartExpanded")->close(); pump();
    }
    QSettings().setValue("appearance/studio3ReducedMotion",false); animated.hide();

    {
        // Every vertical scrollbar floats over its area's edge, so none takes layout width; popups and Training's own bars are left alone.
        QWidget host; auto *hostLayout=new QVBoxLayout(&host);
        auto *text=new QPlainTextEdit(&host); text->setPlainText(QString("line\n").repeated(200)); text->setFixedHeight(120);
        auto *list=new QListWidget(&host); for (int i=0;i<60;++i) list->addItem(QString("Conversation %1").arg(i)); list->setFixedHeight(160);
        auto *table=new QTableWidget(40,2,&host); table->setFixedHeight(160);
        auto *combo=new ComboBox(&host); for (int i=0;i<30;++i) combo->addItem(QString("Choice %1").arg(i));
        for (QWidget *w : {static_cast<QWidget *>(text),static_cast<QWidget *>(list),static_cast<QWidget *>(table),static_cast<QWidget *>(combo)}) hostLayout->addWidget(w);
        host.resize(420,620); host.show(); pump(150);
        bool floating=true, noFootprint=true, barOnEdge=true;
        for (auto *area : std::initializer_list<QAbstractScrollArea *>{text,list,table}) {
            auto *edge=EdgeScrollBar::of(area);
            floating&=edge!=nullptr&&!area->verticalScrollBar()->isVisible();
            // With a native bar the gap right of the viewport is the frame plus the 12px bar; floating leaves just the frame.
            noFootprint&=area->width()-1-area->viewport()->geometry().right()<=area->frameWidth()+1;
            barOnEdge&=edge&&edge->bar()->isVisible()&&edge->bar()->parentWidget()==area&&edge->bar()->geometry().right()==area->width()-1;
        }
        check(floating,"scrollbars: text, list and table areas get the floating bar automatically");
        check(noFootprint,"scrollbars: a floating bar takes no width from its area's content");
        check(barOnEdge,"scrollbars: the floating bar sits on the area's right edge");
        combo->showPopup(); pump(100);
        check(combo->view()->isVisible() && EdgeScrollBar::of(qobject_cast<QAbstractScrollArea *>(combo->view()))==nullptr,"scrollbars: dropdown popups keep their own scrolling");
        combo->hidePopup(); waitUntil([&] { return !combo->view()->isVisible(); },1500);
        auto *eventLog=training.findChild<QPlainTextEdit *>("trainingEventLog");
        check(eventLog && EdgeScrollBar::of(eventLog)==nullptr,"scrollbars: the Training event log keeps its own show-while-scrolling bar");
    }
    {
        // Negative control: the guard must notice a scroll area whose content is wider than what is visible.
        QScrollArea area; area.setWidgetResizable(true); area.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto *content=new QWidget; auto *contentLayout=new QVBoxLayout(content);
        auto *wide=new QPushButton("A button that needs a lot of room",content); wide->setMinimumWidth(320); contentLayout->addWidget(wide);
        for (int i=0;i<40;++i) contentLayout->addWidget(new QLabel("row",content));
        area.setWidget(content); area.resize(240,200); area.show(); pump(80);
        const auto squeezed=TextFit::clippedText(&area);
        check(!squeezed.isEmpty(),"text-fit guard: it reports a scroll area whose content is wider than its viewport");
        area.resize(420,200); pump(80);
        check(TextFit::clippedText(&area).isEmpty(),"text-fit guard: it stays quiet once the scroll area is wide enough");
    }
    {
        // Text-fit guard: at every interface size, in both themes and at a wide and a small window, nothing may be elided or cut.
        const int storedSize=QSettings().value("appearance/interfaceSize",1).toInt();
        const bool wasDark=Theme::isDark();
        auto *compareAction=training.findChild<QPushButton *>("trainingCompareAction");
        auto *closeCompare=training.findChild<QPushButton *>("trainingCompareClose");
        const QList<QPair<QString,QWidget *>> pages={{"library",&models},{"training",&training},{"adapters",&adapters},{"knowledge",&knowledge},{"chat",&chat}};
        ChatPanel drawerChat; auto *drawerKnowledge=new RagPanel; drawerChat.setKnowledgePanel(drawerKnowledge);   // the real chat page with its Knowledge drawer
        drawerKnowledge->setBackendClient(&client);   // real model details, so wrapped text is measured at every size
        auto *drawerToggle=drawerChat.findChild<QPushButton *>("conversationKnowledgeToggle");
        for (int size : {1,0,2}) {
            for (bool dark : {true,false}) {
                QSettings().setValue("appearance/interfaceSize",size); Theme::applyPreferences(); Theme::setDark(dark); pump(60);
                const QString sizeName=QString("%1 %2").arg(TextFit::sizeName(size),dark?"dark":"light");
                for (int width : {1104,800}) {
                    for (const auto &page : pages) {
                        page.second->resize(width,760); page.second->show(); pump(120);
                        const auto found=TextFit::clippedText(page.second);
                        check(found.isEmpty(),TextFit::describe(sizeName,QString("%1 page, %2px wide").arg(page.first).arg(width),found));
                        const bool shoot=size==2 && width==1104 && !captures.isEmpty();   // Large-size review images
                        const QString shotName=QString("large-%1-").arg(dark?"dark":"light");
                        if (shoot) capture(page.second,shotName+page.first);
                        if (page.second==&training && compareAction && closeCompare) {
                            compareAction->click(); pump(150);
                            auto comparison=TextFit::clippedText(&training);
                            check(comparison.isEmpty(),TextFit::describe(sizeName,QString("training comparison, %1px wide").arg(width),comparison));
                            if (shoot) capture(&training,shotName+"training-compare");
                            closeCompare->click(); pump(100);
                        }
                        page.second->hide();
                    }
                    if (size==1 && dark && width==1104 && qEnvironmentVariableIsSet("MAGNITE_SCROLLBAR_INVENTORY")) {
                        // Inventory (informational): every scroll area per page and whether its bar takes layout width.
                        auto list=[&](const QString &pageName,QWidget *root) {
                            for (auto *area : root->findChildren<QAbstractScrollArea *>()) {
                                if (!area->isVisible()) continue;
                                auto *bar=area->verticalScrollBar();
                                const bool shown=bar->isVisible(), floating=EdgeScrollBar::of(area)!=nullptr;
                                fprintf(stderr,"[scrollbars] %-10s %-22s %-18s vbar=%s viewport=%dpx\n",qUtf8Printable(pageName),area->metaObject()->className(),
                                        qUtf8Printable(area->objectName().isEmpty()?QString("-"):area->objectName()),floating?"floating(0px)":shown?"inline(12px)":"none",area->viewport()->width());
                            }
                        };
                        for (const auto &page : pages) { page.second->resize(width,760); page.second->show(); pump(150); list(page.first,page.second); page.second->hide(); }
                        drawerChat.resize(width,760); drawerChat.show(); drawerToggle->setChecked(true); pump(150); list("drawer",&drawerChat); drawerToggle->setChecked(false); drawerChat.hide();
                    }
                    if (drawerToggle) {
                        drawerChat.resize(width,760); drawerChat.show(); drawerToggle->setChecked(true); pump(150);
                        const auto found=TextFit::clippedText(&drawerChat);
                        check(found.isEmpty(),TextFit::describe(sizeName,QString("chat with Knowledge drawer open, %1px wide").arg(width),found));
                        if (size==2 && width==1104 && !captures.isEmpty()) capture(&drawerChat,QString("large-%1-chat-drawer").arg(dark?"dark":"light"));
                        drawerToggle->setChecked(false); drawerChat.hide();
                    }
                }
            }
        }
        QSettings().setValue("appearance/interfaceSize",storedSize); Theme::applyPreferences(); Theme::setDark(wasDark); pump(60);
    }
    chat.show(); pump();
    {
        // The welcome suggestion cards must be as tall as their wrapped text needs, at any panel width.
        const QSize before=chat.size(); bool tall=true; int seen=0; QString detail;
        for (int width : {420,560,760,1104}) {
            chat.resize(width,700); pump(80);
            for (auto *card : chat.findChildren<Button *>("promptSuggestion")) {
                if (!card->isVisible()) continue;
                ++seen;
                const int need=card->heightForWidth(card->width());
                if (card->height()<need) { tall=false; detail+=QString(" w%1:%2<%3").arg(width).arg(card->height()).arg(need); }
            }
        }
        chat.resize(before); pump(80);
        check(tall&&seen>0,"chat welcome: suggestion cards are tall enough for their wrapped text at every width"+detail);
    }
    auto *input=chat.findChild<QPlainTextEdit *>("chatInput"); auto *send=chat.findChild<QPushButton *>("primaryBtn");
    check(!send->isEnabled(),"empty chat cannot be sent");
    input->setPlainText("How can I use my documents?"); send->click(); pump();
    check(chat.findChild<QWidget *>("chatActivity")->isHidden() && chat.findChildren<ChatBubble *>().size()==2,"chat success ends animation and displays response");
    capture(&chat,"chat-conversation");
    fixture.holdChat=true; input->setPlainText("Continue"); send->click(); pump();
    auto *picker = chat.findChild<ModelPicker *>("conversationModelPicker");
    // The picker's list: Unload sits at its bottom; a row (or a typed ID) is chosen with Enter.
    const auto pickerUnload = [&] {
        picker->showPopup(); pump();
        auto *unload = picker->popup() ? picker->popup()->findChild<QPushButton *>("modelPickerUnload") : nullptr;
        if (unload && unload->isVisible()) unload->click();   // no pump: the checks below see the request in flight
        else picker->hidePopup();
    };
    const auto pickerChoose = [&](const QString &filter) {
        picker->showPopup(); pump();
        auto *field = picker->popup() ? picker->popup()->findChild<QLineEdit *>("modelPickerFilter") : nullptr;
        if (!field) { picker->hidePopup(); return; }
        field->setText(filter); pump();
        key(field, Qt::Key_Return); pump();
    };
    check(!chat.findChild<QWidget *>("chatActivity")->isHidden() && picker && !picker->isEnabled()
          && picker->currentText() != "Choose a model",
          "streaming prevents model loads and unloads");
    QMetaObject::invokeMethod(&chat,"onClearChat"); pump();
    check(chat.findChild<QWidget *>("chatActivity")->isHidden() && chat.findChild<QLabel *>("emptyConversation")->isVisible(),"new chat stops a live stream and restores welcome");
    {
        auto *status = chat.findChild<QLabel *>("statusLabel");
        const QString loadedText = picker->currentText();
        input->setPlainText("Draft to keep");
        fixture.unloadStatus = 409;
        pickerUnload();
        check(chat.isBusy() && !picker->isEnabled() && !send->isEnabled(), "unloading blocks concurrent model and chat actions");
        check(waitUntil([&] { return picker->isEnabled() && picker->currentText() == loadedText
                                      && status->text().contains("Unload failed: Model is busy"); }),
              "a refused unload reports the error and keeps the loaded model available");
        fixture.unloadStatus = 200;
        pickerUnload();
        check(waitUntil([&] { return !chat.isBusy() && picker->isEnabled() && picker->currentText() == "Choose a model"; })
              && picker->property("primary").toBool()
              && !fixture.inferenceLoaded && !send->isEnabled() && input->toPlainText() == "Draft to keep",
              "unload clears the loaded model, makes choosing one the next step and preserves the draft");
        QString loadedName;
        const auto announce = QObject::connect(&chat, &ChatPanel::modelLoaded, &chat, [&](const QString &name) { loadedName = name; });
        pickerChoose("Sample local");
        check(waitUntil([&] { return picker->isEnabled() && picker->currentText() == "Sample local model"; })
              && fixture.inferenceLoaded && !picker->property("primary").toBool(), "choosing a model in the picker loads it");
        // The toast uses the picker's readable name ("Sample local model"), never an ID or a cache path.
        check(!loadedName.isEmpty() && loadedName == picker->currentText() && !loadedName.contains('/')
              && !status->text().startsWith("Loaded"),
              "a finished load is announced for a toast by its short name, not as a status line");
        QObject::disconnect(announce);
        input->clear();
    }
    {
        // The picker is a button with a list: no text field of its own, so no cursor after a choice.
        // Its list opens upward over the conversation and marks the loaded model.
        check(picker->findChildren<QLineEdit *>().size() <= 1 && !qobject_cast<QComboBox *>(static_cast<QWidget *>(picker)),
              "the composer's model picker has no text field of its own");
        chat.activateWindow();
        // C3, C5: with a model loaded the composer has no picker; the list drops from the title bar's chip,
        // and the message box offers to reply to that model.
        auto *chip=new QPushButton("chip",&chat); chip->setGeometry(chat.width()-200,4,180,30); chip->show();
        chat.setModelPickerAnchor(chip); pump();
        auto *input=chat.findChild<QPlainTextEdit *>("chatInput");
        check(!picker->isVisible() && input && input->placeholderText()=="Reply to Sample local model…",
              "C3/C5: a loaded model leaves the composer without a picker and the box reads Reply to Sample local model…: "+(input?input->placeholderText():QString()));
        picker->showPopup(); pump();
        auto *popup = picker->popup();
        auto *list = popup ? popup->findChild<QListWidget *>("modelPickerList") : nullptr;
        check(popup && popup->isVisible() && popup->geometry().top() >= chip->mapToGlobal(QPoint(0,chip->height())).y(),
              "C3: the model list drops down from the title bar's model chip");
        bool marked = false;
        if (list) for (int i = 0; i < list->count(); ++i)
            marked |= list->item(i)->text() == "Sample local model" && list->item(i)->data(Qt::AccessibleDescriptionRole).toString() == "Loaded";
        check(marked, "the loaded model is marked in the list");
        if (popup) { capture(popup, "chat-model-picker-list"); capture(&chat, "chat-model-picker"); }
        picker->hidePopup(); pump();
        auto *focus = chat.window()->focusWidget();
        check(!qobject_cast<QLineEdit *>(focus) || !picker->isAncestorOf(focus), "closing the list leaves no cursor in the picker");
        chat.setModelPickerAnchor(nullptr); delete chip;
    }
    {
        // On its own: the arrow keys move through the list from the filter, Enter picks, and a filter
        // that matches nothing offers to load the typed text as a model ID.
        QWidget host; auto *row = new QHBoxLayout(&host);
        auto *alone = new ModelPicker(&host); row->addWidget(alone);
        alone->setModels({{"First model", "org/first"}, {"Second model", "org/second"}});
        host.resize(400, 300); host.show(); pump();
        QStringList chosen;
        QObject::connect(alone, &ModelPicker::chosen, &host, [&](const QString &id) { chosen << id; });
        alone->showPopup(); pump();
        auto *field = alone->popup()->findChild<QLineEdit *>("modelPickerFilter");
        key(field, Qt::Key_Down); key(field, Qt::Key_Return); pump();
        check(chosen == QStringList{"org/second"} && !alone->isPopupVisible(), "picker: Down then Enter picks the next model and closes the list");
        alone->showPopup(); pump();
        field->setText("someone/unlisted-model"); pump();
        auto *list = alone->popup()->findChild<QListWidget *>("modelPickerList");
        check(list && list->count() == 1 && list->item(0)->text() == "Load “someone/unlisted-model”", "picker: an unmatched filter offers to load it as a model ID");
        key(field, Qt::Key_Return); pump();
        check(chosen.size() == 2 && chosen.last() == "someone/unlisted-model", "picker: Enter loads the typed model ID");
        alone->showPopup(); pump();
        key(field, Qt::Key_Escape); pump();
        check(!alone->isPopupVisible() && chosen.size() == 2, "picker: Escape closes the list without choosing");
        auto *unload = alone->popup()->findChild<QPushButton *>("modelPickerUnload");
        alone->showPopup(); pump();
        check(unload && !unload->isVisible(), "picker: Unload is offered only while a model is loaded");
        alone->hidePopup();
        alone->setLoadedId("org/first");
        alone->showPopup(); pump();
        check(unload && unload->isVisible(), "picker: Unload shows while a model is loaded");
        alone->hidePopup();
    }
    // Rewritten (Phase 4): GPU use moved to the sidebar and status bar; Chat no longer repeats it.
    check(!chat.findChild<QLabel *>("conversationUtilization"), "Chat leaves device telemetry to the sidebar");
    QWidget host; host.resize(350,700);
    ChatBubble token(ChatBubble::Assistant,QString(600,'x'),&host); host.show(); pump();
    check(token.width()<=350 && token.height()>150,"long unbroken responses wrap without clipping height");
    host.hide(); chat.hide();

    {
        // Under the composer, Knowledge is one database icon: a click flips it for this conversation
        // (orange on, grey off), mirrors the drawer's switch, never opens the drawer, and follows each chat.
        QTemporaryDir knowledgeChats; ChatStore store(knowledgeChats.path() + "/chats");
        const auto savedChat = [&](bool enabled) {
            ChatTree tree; tree.addChild(ChatTree::kRoot, "user", enabled ? "with knowledge" : "without knowledge");
            tree.setKnowledge(QJsonObject{{"enabled", enabled}});
            const QString id = store.create(); store.save(id, tree); return id;
        };
        const QString withKnowledge = savedChat(true), withoutKnowledge = savedChat(false);
        ChatPanel panel; panel.setKnowledgePanel(new RagPanel); panel.setChatStore(&store);
        panel.resize(900, 640); panel.show(); pump();
        auto *icon = panel.findChild<QPushButton *>("composerKnowledgeToggle");
        auto *use = panel.findChild<QFrame *>("knowledgeUseCard");
        auto *drawerSwitch = use ? use->findChild<QCheckBox *>() : nullptr;
        auto *drawer = panel.findChild<QWidget *>("conversationKnowledge");
        auto *drawerToggle = panel.findChild<QPushButton *>("conversationKnowledgeToggle");
        auto *composer = panel.findChild<QWidget *>("chatComposer");
        const auto tinted = [&](const QString &token) {   // the icon's strokes are drawn in this colour
            const QImage image = icon->icon().pixmap(18, 18).toImage();
            const QColor want(token); int hits = 0;
            for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x) {
                const QColor c = image.pixelColor(x, y);
                if (c.alpha() > 200 && qAbs(c.red() - want.red()) < 12 && qAbs(c.green() - want.green()) < 12 && qAbs(c.blue() - want.blue()) < 12) ++hits;
            }
            return hits > 3;
        };
        const auto drawerClosed = [&] { return drawer && !drawer->isVisibleTo(&panel) && drawerToggle && !drawerToggle->isChecked(); };
        // An icon alone, with its state in the tooltip and accessible name; it is the composer's only Knowledge control.
        bool onlyIcon = icon && composer && icon->text().isEmpty() && !icon->icon().isNull() && icon->width() == icon->height() && composer->isAncestorOf(icon) && icon->isVisibleTo(&panel);
        if (composer) for (auto *button : composer->findChildren<QAbstractButton *>())
            onlyIcon &= button == icon || !button->isVisibleTo(&panel) || !button->text().contains("nowledge");
        check(onlyIcon && drawerSwitch && !composer->isAncestorOf(drawerSwitch),
              "the composer shows Knowledge as one icon without a label; the switch lives in the drawer");

        panel.openChat(withoutKnowledge); pump();
        check(!drawerSwitch->isChecked() && tinted(Theme::textSecondary()) && !tinted(Theme::accentPrimary())
              && icon->accessibleName() == "Knowledge off" && icon->toolTip().startsWith("Knowledge off"),
              "Knowledge off: the composer icon is grey and says it is off");
        icon->click(); pump();
        check(drawerSwitch->isChecked() && tinted(Theme::accentPrimary()) && drawerClosed()
              && icon->accessibleName() == "Knowledge on · select sources",
              "clicking the composer icon turns Knowledge on (orange, names the sources) without opening the drawer");
        const bool wasDark = Theme::isDark();
        Theme::setDark(!wasDark); pump();
        const bool keptOnFlip = tinted(Theme::accentPrimary());
        Theme::setDark(wasDark); pump();
        check(keptOnFlip && tinted(Theme::accentPrimary()), "a theme change keeps the on icon orange");
        if (!captures.isEmpty()) {
            Theme::setDark(true); pump(120);
            capture(composer, "composer-knowledge-on-dark");
        }
        icon->click(); pump();
        check(!drawerSwitch->isChecked() && tinted(Theme::textSecondary()) && drawerClosed(),
              "clicking it again turns Knowledge off without opening the drawer");
        if (!captures.isEmpty()) {
            capture(composer, "composer-knowledge-off-dark");
            Theme::setDark(wasDark); pump();
        }
        drawerSwitch->click(); pump();
        const bool followsOn = tinted(Theme::accentPrimary()) && icon->accessibleName().startsWith("Knowledge on");
        drawerSwitch->click(); pump();
        check(followsOn && tinted(Theme::textSecondary()) && icon->accessibleName() == "Knowledge off",
              "the composer icon follows the drawer's Use in this conversation switch");

        panel.openChat(withKnowledge); pump();
        check(drawerSwitch->isChecked() && tinted(Theme::accentPrimary()), "opening a chat saved with Knowledge on shows the icon on");
        panel.openChat(withoutKnowledge); pump();
        check(!drawerSwitch->isChecked() && tinted(Theme::textSecondary()), "opening a chat saved with Knowledge off shows the icon off");
        icon->click(); pump();
        panel.openChat(withKnowledge); pump();
        icon->click(); pump();   // and off here
        panel.openChat(withoutKnowledge); pump();
        const bool keptOn = drawerSwitch->isChecked() && tinted(Theme::accentPrimary());
        panel.openChat(withKnowledge); pump();
        check(keptOn && !drawerSwitch->isChecked() && tinted(Theme::textSecondary())
              && store.load(withoutKnowledge)->knowledge()["enabled"].toBool() && !store.load(withKnowledge)->knowledge()["enabled"].toBool(),
              "a composer-icon change is saved with that chat and restored when switching back");
        panel.flushSave(); panel.hide();
    }

    if (!captures.isEmpty()) {
        ChatPanel header;
        header.setKnowledgePanel(new RagPanel);
        header.setBackendClient(&client);
        header.resize(800, 628);
        header.show();
        auto *settingsIcon = header.findChild<QPushButton *>("chatSettingsButton");
        auto *knowledgeIcon = header.findChild<QPushButton *>("conversationKnowledgeToggle");
        const bool wasDark = Theme::isDark();
        for (bool dark : {false, true}) {
            Theme::setDark(dark);
            const QString tone = dark ? "dark" : "light";
            settingsIcon->click();
            pump();
            capture(&header, "conversation-model-settings-" + tone);
            knowledgeIcon->click();
            pump();
            capture(&header, "conversation-knowledge-" + tone);
        }
        Theme::setDark(wasDark);
    }

    {
        // Earlier streaming/clear-chat callbacks must not enter the debounce
        // request counts. Give these checks their own panel and HTTP fixture.
        Fixture fixture;
        if (!fixture.listen(QHostAddress::LocalHost,0)) {
            check(false,"context usage fixture server: "+fixture.errorString());
            return 1;
        }
        BackendClient client;
        client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
        ChatPanel chat;
        chat.resize(1104,628);
        chat.setBackendClient(&client);
        QSettings().remove("chat/meterStyle"); QSettings().remove("chat/autoCompactPercent");
        QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection);
        chat.reloadContextSettings(); chat.show(); pump();
        auto *ring=chat.findChild<QWidget *>("contextRing"); auto *bar=chat.findChild<QWidget *>("contextBar"); auto *banner=chat.findChild<QWidget *>("contextBanner");
        auto *input=chat.findChild<QPlainTextEdit *>("chatInput"); auto *statusLine=chat.findChild<QLabel *>("statusLabel");
        auto *tokensSpin=chat.findChild<QSpinBox *>(); auto *sendButton=chat.findChild<QPushButton *>("primaryBtn");
        check(ring && bar && banner && input && statusLine && tokensSpin && sendButton,"chat panel hosts the context meter pieces");
        if (ring && bar && banner && input && statusLine && tokensSpin && sendButton) {
            auto lastUsage=[&fixture]() { return QJsonDocument::fromJson(fixture.usageRequests.value(fixture.usageRequests.size()-1).toUtf8()).object(); };
            auto requests=[&fixture]() { return int(fixture.usageRequests.size()); };
            auto status=[statusLine]() { return statusLine->text(); };
            fixture.usageUsed=1000; fixture.usageLimit=4096; fixture.usageStatus=200;
            AppState appState; chat.setAppState(&appState);
            int before=requests();
            chat.refreshEngineStatus();
            check(waitUntil([&]{ return requests()>before && ring->isVisible(); }),"meter appears once a model is known to be loaded");
            check(appState.model()==AppState::Model::Loaded && appState.loadedModel().name=="Sample local model" &&
                  appState.loadedModel().engine=="torch" && appState.loadedModel().adapter=="Support assistant",
                  "chat reports the loaded model, engine and adapter to the app state: "+appState.loadedModel().name+" · "+
                  appState.loadedModel().engine+" · "+appState.loadedModel().adapter+" · "+QString::number(int(appState.model())));
            check(ring->accessibleDescription().startsWith("31% used, 2,840 tokens left, of 4,096") && ring->accessibleDescription().contains("This chat: 1,000") && ring->accessibleDescription().contains("Kept for the reply: 256") && !bar->isVisible() && !banner->isVisible(),"default Ring tells how much context is left; bar and banner stay hidden: "+ring->accessibleDescription());
            check(lastUsage().value("max_tokens").toInt()==256,"usage request carries the Response tokens reserve");

            fixture.usageUsed=3000; chat.refreshContextUsage();
            check(waitUntil([&]{ return status().contains("getting full"); }) && statusLine->property("state")=="warn","70-90% shows the warning in the status line");
            fixture.usageUsed=3900; chat.refreshContextUsage();
            check(waitUntil([&]{ return status().contains("almost full"); }),"above 90% the warning says it is almost full");

            fixture.usageUsed=1000; before=requests();
            input->setPlainText("a"); input->setPlainText("ab"); input->setPlainText("abc"); pump(100);
            check(requests()==before,"typing waits for a pause before asking for usage");
            check(waitUntil([&]{ return requests()==before+1; }),"typing asks for usage once after the pause");
            pump(700);
            check(requests()==before+1,"quick typing sends exactly one usage request");
            const QJsonArray typed=lastUsage().value("messages").toArray();
            check(!typed.isEmpty() && typed.last().toObject().value("content").toString()=="abc" && typed.last().toObject().value("role").toString()=="user","the typed draft is counted as a pending user message");
            input->clear();

            fixture.usageUsed=1000; fixture.holdUsageOnce=true; before=requests();
            chat.refreshContextUsage(); waitUntil([&]{ return requests()==before+1; });
            fixture.usageUsed=2000; chat.refreshContextUsage();
            check(waitUntil([&]{ return ring->accessibleDescription().contains("This chat: 2,000"); }),"the newer usage reply is shown");
            fixture.releaseHeldUsage(); pump(300);
            check(ring->accessibleDescription().contains("This chat: 2,000"),"a late, older usage reply is ignored");

            fixture.usageStatus=409; chat.refreshContextUsage();
            check(waitUntil([&]{ return !ring->isVisible(); }),"a backend that reports no model hides the meter");
            input->setPlainText("still sendable"); pump(50);
            check(sendButton->isEnabled() && statusLine->property("state")!="error","no usage never blocks sending or reports an error");
            input->clear(); fixture.usageStatus=200;

            QSettings().setValue("chat/meterStyle","bar"); chat.reloadContextSettings(); fixture.usageUsed=1000;
            check(waitUntil([&]{ return bar->isVisible() && !ring->isVisible(); }),"switching the setting to Bar swaps the meter without restarting");
            QSettings().setValue("chat/meterStyle","off"); chat.reloadContextSettings(); pump(100);
            check(!bar->isVisible() && !ring->isVisible() && !banner->isVisible(),"Off hides every meter piece");
            QSettings().setValue("chat/meterStyle","ringBanner"); chat.reloadContextSettings(); fixture.usageUsed=3900; chat.refreshContextUsage();
            check(waitUntil([&]{ return banner->isVisible(); }),"Ring + banner shows the banner when nearly full");
            pump(100); check(!status().contains("almost full"),"with the banner showing, the status line does not repeat the warning");
            QSettings().remove("chat/meterStyle"); chat.reloadContextSettings(); fixture.usageUsed=1000; chat.refreshContextUsage();
            check(waitUntil([&]{ return ring->isVisible() && !banner->isVisible(); }),"removing the setting returns to Ring");

            fixture.usageLimit=2048; tokensSpin->setValue(8192);
            check(waitUntil([&]{ return status().contains("Reduce Response tokens"); }),"Response tokens larger than the window asks to reduce them");
            fixture.usageLimit=4096; tokensSpin->setValue(256); pump(700);

            before=requests();
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection);
            check(waitUntil([&]{ return requests()>before; }) && lastUsage().value("messages").toArray().isEmpty(),"clearing the chat measures an empty conversation");
            if (!captures.isEmpty()) {
                const bool wasDark=Theme::isDark();
                chat.resize(1104,628);
                struct Shot { const char *style; int used; const char *name; };
                for (bool dark : {true,false}) {
                    Theme::setDark(dark);
                    for (const Shot &shot : {Shot{"ring",1000,"ring-ok"},Shot{"ring",3000,"ring-warn"},Shot{"ringBanner",3900,"banner-critical"},Shot{"bar",3000,"bar-warn"}}) {
                        QSettings().setValue("chat/meterStyle",shot.style); chat.reloadContextSettings();
                        fixture.usageUsed=shot.used; const int n=requests(); chat.refreshContextUsage();
                        waitUntil([&]{ return requests()>n; }); pump(150);
                        capture(&chat,QString("chat-meter-%1-%2").arg(shot.name,dark?"dark":"light"));
                    }
                }
                Theme::setDark(wasDark);
                QSettings().remove("chat/meterStyle"); chat.reloadContextSettings();
            }
        }
        chat.hide();
    }
    {
        QSettings().remove("chat/meterStyle"); QSettings().remove("chat/autoCompactPercent");
        chat.reloadContextSettings();
        QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection);
        chat.show(); pump();
        auto *input=chat.findChild<QPlainTextEdit *>("chatInput"); auto *statusLine=chat.findChild<QLabel *>("statusLabel");
        auto *sendButton=chat.findChild<QPushButton *>("primaryBtn"); auto *stopButton=chat.findChild<QPushButton *>("chatStop"); auto *ring=chat.findChild<QWidget *>("contextRing");
        auto *tokensSpin=chat.findChild<QSpinBox *>();
        check(input && statusLine && sendButton && stopButton && ring && tokensSpin,"compaction checks can find the chat controls");
        if (input && statusLine && sendButton && stopButton && ring && tokensSpin) {
            fixture.holdChat=false; if (fixture.chatSocket) { fixture.chatSocket->disconnectFromHost(); fixture.chatSocket.clear(); }
            fixture.usageStatus=200; fixture.usageUsed=1000; fixture.usageLimit=4096; fixture.compactStatus=200;
            fixture.compactMethod="summary"; fixture.compactCovered=4; fixture.holdCompact=false;
            fixture.compactRequests.clear(); fixture.chatRequests.clear();
            auto sendAndWait=[&](const QString &text) {
                const int n=fixture.chatRequests.size();
                input->setPlainText(text); pump(20); sendButton->click();
                const bool sent=waitUntil([&]{ return fixture.chatRequests.size()>n && sendButton->accessibleName()=="Send"; });
                waitUntil([&]{ bool settled=true; for (auto *bubble : chat.findChildren<ChatBubble *>()) settled&=bubble->settled(); return settled; });   // the last words come in
                pump(150); return sent;
            };
            auto json=[](const QStringList &list) { return QJsonDocument::fromJson(list.value(list.size()-1).toUtf8()).object(); };
            auto dividers=[&chat]() { return chat.findChildren<QLabel *>("contextDivider"); };
            auto status=[statusLine]() { return statusLine->text(); };

            bool seeded=true; for (int i=0;i<4;++i) seeded&=sendAndWait(QString("turn %1").arg(i));
            check(seeded && fixture.chatRequests.size()==4,"four ordinary turns are sent");
            check(fixture.compactRequests.isEmpty() && dividers().isEmpty(),"below the threshold nothing is compacted");

            fixture.usageUsed=3600; // (3600+256)/4096 = 94%, above the 85% default
            check(sendAndWait("turn 4"),"a send at the threshold still goes through");
            check(fixture.compactRequests.size()==1,"a send at or above the threshold compacts exactly once");
            {
                const QJsonObject request=json(fixture.compactRequests); const QJsonArray posted=request.value("messages").toArray();
                check(request.value("keep_recent").toInt()==4 && qAbs(request.value("target_fill").toDouble()-0.85)<1e-9 && request.value("previous_summary").toString().isEmpty() && request.value("max_tokens").toInt()==256,
                      "compact request carries keep_recent 4, the 85% target, no earlier summary and the reserve");
                check(posted.size()==9 && posted.last().toObject().value("content").toString()=="turn 4","the new message is part of what is compacted, as the last message");
                const QJsonArray sent=json(fixture.chatRequests).value("messages").toArray();
                check(sent.size()==6 && sent.at(0).toObject().value("role").toString()=="system" &&
                      sent.at(0).toObject().value("content").toString()=="Summary of the earlier conversation: The user asked about X." &&
                      sent.at(1).toObject().value("content").toString()=="turn 2" && sent.last().toObject().value("content").toString()=="turn 4",
                      "the model receives the summary plus only the messages after the compacted ones");
            }
            check(dividers().size()==1 && dividers().first()->text().contains("summarized"),"a divider says the earlier messages were summarized");
            check(chat.findChildren<ChatBubble *>().size()==10,"every earlier message stays on screen");

            fixture.compactCovered=3;
            check(sendAndWait("turn 5"),"a second compaction goes through");
            {
                const QJsonObject request=json(fixture.compactRequests); const QJsonArray posted=request.value("messages").toArray();
                check(fixture.compactRequests.size()==2 && request.value("previous_summary").toString()=="The user asked about X." && posted.size()==7 && posted.at(0).toObject().value("content").toString()=="turn 2",
                      "a repeat compaction posts only the uncompacted tail and the earlier summary");
                check(json(fixture.chatRequests).value("messages").toArray().size()==5,"covered messages accumulate across compactions");
            }

            fixture.compactMethod="dropped"; fixture.compactCovered=2;
            check(sendAndWait("turn 6"),"a fallback that drops old messages still sends");
            check(dividers().size()==3 && dividers().last()->text().contains("dropped"),"the divider says messages were dropped when the fallback ran");
            {
                const QJsonArray sent=json(fixture.chatRequests).value("messages").toArray();
                check(sent.size()==5 && sent.at(0).toObject().value("content").toString()=="Summary of the earlier conversation: The user asked about X.","dropping keeps the earlier summary and advances the covered count");
            }

            fixture.compactMethod="summary"; fixture.compactCovered=0;
            const int dividersBefore=dividers().size();
            check(sendAndWait("turn 7") && dividers().size()==dividersBefore,"a compaction that covers nothing adds no divider");

            fixture.compactCovered=4; fixture.compactStatus=500;
            check(sendAndWait("turn 8") && dividers().size()==dividersBefore+1 && dividers().last()->text().contains("Could not compact"),"a failed compaction says so in the transcript and sends anyway");
            check(json(fixture.chatRequests).value("messages").toArray().at(0).toObject().value("role").toString()=="system","after a failed compaction the earlier summary is still sent");
            fixture.compactStatus=200;

            const int compactsBeforeUnknown=fixture.compactRequests.size();
            fixture.usageStatus=409;
            check(sendAndWait("turn 9") && fixture.compactRequests.size()==compactsBeforeUnknown,"when usage is unknown the message is sent without compacting");
            check(json(fixture.chatRequests).value("messages").toArray().at(0).toObject().value("role").toString()=="system","the existing summary survives a model/usage hiccup");
            fixture.usageStatus=200;

            QSettings().setValue("chat/autoCompactPercent",0); chat.reloadContextSettings(); fixture.usageUsed=3900;
            const int compactsBeforeOff=fixture.compactRequests.size();
            check(sendAndWait("turn 10") && fixture.compactRequests.size()==compactsBeforeOff,"auto-compact Off never compacts, even when nearly full");
            QSettings().setValue("chat/autoCompactPercent",90); chat.reloadContextSettings(); fixture.usageUsed=3600; // (3600+256)/4096 = 94% still >= 90
            const int compactsAt90=fixture.compactRequests.size();
            check(sendAndWait("turn 11") && fixture.compactRequests.size()==compactsAt90+1 && qAbs(json(fixture.compactRequests).value("target_fill").toDouble()-0.90)<1e-9,"the chosen percentage is used as the target");
            QSettings().remove("chat/autoCompactPercent"); chat.reloadContextSettings();

            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            check(dividers().isEmpty(),"clearing the chat removes the dividers");
            check(sendAndWait("fresh start"),"a new chat sends");
            {
                const QJsonArray sent=json(fixture.chatRequests).value("messages").toArray();
                check(sent.size()==1 && sent.at(0).toObject().value("role").toString()=="user","clearing the chat also forgets the summary");
            }

            fixture.usageUsed=3900;
            const int compactsShort=fixture.compactRequests.size();
            check(sendAndWait("short one") && fixture.compactRequests.size()==compactsShort,"a short history is never compacted, even when nearly full");

            bool grown=true; fixture.usageUsed=1000; for (int i=0;i<3;++i) grown&=sendAndWait(QString("more %1").arg(i));
            fixture.usageLimit=2048; tokensSpin->setValue(8192); pump(700); fixture.usageUsed=3900;
            const int compactsReserve=fixture.compactRequests.size();
            check(grown && sendAndWait("reserve too big") && fixture.compactRequests.size()==compactsReserve,"Response tokens at or above the window never start a compaction");
            fixture.usageLimit=4096; tokensSpin->setValue(256); pump(700);

            fixture.usageUsed=3600; fixture.holdCompact=true;
            const int chatsBeforeStop=fixture.chatRequests.size(), compactsBeforeStop=fixture.compactRequests.size();
            input->setPlainText("stop me"); pump(20); sendButton->click();
            check(waitUntil([&]{ return fixture.compactRequests.size()==compactsBeforeStop+1 && fixture.heldCompactSocket; }) && status().contains("Compacting") && stopButton->isEnabled() && !sendButton->isEnabled(),
                  "while compacting, status says so, Stop is available and Send is not");
            stopButton->click();
            // The stop notice is set the moment Stop is pressed; a debounced context-usage refresh may replace it a little later,
            // so it is read straight away rather than after a wait that a busy machine can overrun.
            const bool stopNoticeShown=status().contains("Compaction stopped");
            pump(300);
            check(input->toPlainText()=="stop me" && sendButton->isEnabled() && stopNoticeShown && fixture.chatRequests.size()==chatsBeforeStop,
                  "Stop during compaction keeps the typed text, re-enables Send and sends nothing");
            fixture.holdCompact=false; fixture.heldCompactSocket.clear();
            check(sendAndWait("stop me") && fixture.compactRequests.size()==compactsBeforeStop+2 && json(fixture.chatRequests).value("messages").toArray().last().toObject().value("content").toString()=="stop me",
                  "after stopping a compaction the same message can be sent");

            QSettings().setValue("chat/meterStyle","off"); chat.reloadContextSettings(); fixture.usageUsed=3600; fixture.holdCompact=true;
            const int compactsOff=fixture.compactRequests.size();
            input->setPlainText("quiet compaction"); pump(20); sendButton->click();
            check(waitUntil([&]{ return fixture.compactRequests.size()==compactsOff+1; }) && status().contains("Compacting") && !ring->isVisible(),
                  "with the meter Off, compaction still says Compacting… and shows no meter");
            stopButton->click(); pump(300); fixture.holdCompact=false; fixture.heldCompactSocket.clear();
            QSettings().remove("chat/meterStyle"); chat.reloadContextSettings();

            // Cancelling a compaction aborts only that request.
            fixture.usageUsed=3600; fixture.holdCompact=true; fixture.holdOther=true; fixture.heldCompactSocket.clear();
            int otherStatus=-1; client.get("/held-other",[&otherStatus](int code,const QJsonDocument &){ otherStatus=code; });
            const int compactsNarrow=fixture.compactRequests.size();
            input->setPlainText("cancel narrowly"); pump(20); sendButton->click();
            check(waitUntil([&]{ return fixture.heldOtherSocket && fixture.compactRequests.size()==compactsNarrow+1 && fixture.heldCompactSocket; }),"a compaction and an unrelated request are in flight together");
            stopButton->click(); pump(300);
            check(otherStatus==-1,"stopping a compaction leaves other in-flight requests alone");
            fixture.releaseHeldOther(); pump(200);
            check(otherStatus==200,"the unrelated request still completes normally");
            fixture.holdOther=false; fixture.holdCompact=false; input->clear();

            // Starting a new chat while compacting cancels the compaction; the late reply changes nothing.
            fixture.holdCompact=true; fixture.heldCompactSocket.clear(); fixture.usageUsed=3600;
            const int chatsBeforeClear=fixture.chatRequests.size(), compactsBeforeClear=fixture.compactRequests.size();
            input->setPlainText("clear while compacting"); pump(20); sendButton->click();
            check(waitUntil([&]{ return fixture.compactRequests.size()==compactsBeforeClear+1 && fixture.heldCompactSocket; }),"a compaction is in flight before the chat is cleared");
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            fixture.releaseHeldCompact(); pump(300);
            check(fixture.chatRequests.size()==chatsBeforeClear && dividers().isEmpty() && sendButton->isEnabled(),"clearing the chat during compaction cancels it and a late reply changes nothing");
            fixture.holdCompact=false; input->clear();

            // Transcript rows: the screen is a drawing of the conversation tree's active path.
            fixture.usageUsed=1000; fixture.compactStatus=200; fixture.compactMethod="summary"; fixture.compactCovered=4;
            fixture.chatRequests.clear(); fixture.compactRequests.clear();
            auto rows=[&chat]() { return chat.findChildren<MessageRow *>(); };
            check(sendAndWait("row one") && sendAndWait("row two"),"two turns are sent for the row checks");
            check(rows().size()==4 && rows().at(0)->bubble()->text()=="row one" && rows().at(2)->bubble()->text()=="row two" &&
                  rows().at(1)->bubble()->text().startsWith("A local model") && rows().at(0)->bubble()->role()==ChatBubble::User && rows().at(1)->bubble()->role()==ChatBubble::Assistant,
                  "messages render as rows, one per path message, bubble text matches");
            {
                QSet<int> ids; bool all=true; for (auto *row : rows()) { all&=row->node()!=0; ids.insert(row->node()); }
                check(all && ids.size()==4,"every row knows its own conversation node, replies included once committed");
            }
            fixture.usageUsed=3600;
            check(sendAndWait("row three") && fixture.compactRequests.size()==1 && dividers().size()==1,"a compaction draws its divider");
            const QString dividerText=dividers().isEmpty()?QString():dividers().first()->text();
            check(rows().size()==6 && chat.findChildren<ChatBubble *>().size()==6,"six rows and six bubbles after three turns");
            QMetaObject::invokeMethod(&chat,"redrawForTest",Qt::DirectConnection); pump(100);
            check(dividers().size()==1 && dividers().first()->text()==dividerText && dividerText.contains("summarized"),"a divider is shown again when the transcript is redrawn");
            check(rows().size()==6 && chat.findChildren<ChatBubble *>().size()==6 && rows().at(4)->bubble()->text()=="row three","redrawing leaves no stale rows or bubbles");
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            check(rows().isEmpty() && dividers().isEmpty(),"clearing the chat leaves no rows");

            // Editing a message you already sent.
            fixture.usageUsed=1000; fixture.compactStatus=200; fixture.compactMethod="summary"; fixture.compactCovered=4; fixture.holdCompact=false;
            fixture.chatReply="reply A"; fixture.chatRequests.clear(); fixture.compactRequests.clear(); fixture.usageRequests.clear();
            auto pencilOf=[](MessageRow *row) { return row->findChild<QPushButton *>("editButton"); };
            auto boxOf=[](MessageRow *row) { return row->findChild<QPlainTextEdit *>("messageEditBox"); };
            auto sendKey=[](QWidget *target,int key,Qt::KeyboardModifiers modifiers=Qt::NoModifier) { QKeyEvent press(QEvent::KeyPress,key,modifiers); QApplication::sendEvent(target,&press); };
            auto openEditor=[&](int index) { const auto all=rows(); if (index>=all.size() || !pencilOf(all.at(index))) return false; pencilOf(all.at(index))->click(); pump(40); return all.at(index)->isEditing(); };
            auto saveEdit=[&](int index,const QString &text) { auto *row=rows().at(index); boxOf(row)->setPlainText(text); row->findChild<QPushButton *>("editSave")->click(); };
            auto waitDone=[&](int requestsBefore) { return waitUntil([&]{ return fixture.chatRequests.size()>requestsBefore && sendButton->accessibleName()=="Send"; }) && (pump(150),true); };
            auto messagesOf=[](const QString &body) { return QJsonDocument::fromJson(body.toUtf8()).object().value("messages").toArray(); };
            auto mentions=[](const QJsonArray &messages,const QString &text) { for (const auto &m : messages) if (m.toObject().value("content").toString().contains(text)) return true; return false; };

            check(sendAndWait("turn one") && sendAndWait("turn two") && sendAndWait("turn three") && rows().size()==6,"three turns are on screen before editing");
            {
                int pencils=0, onReplies=0;
                for (auto *row : rows()) if (pencilOf(row)) { ++pencils; if (row->bubble()->role()==ChatBubble::Assistant) ++onReplies; }
                check(pencils==3 && onReplies==0,"every message you sent has an edit pencil, replies have none");
            }
            {
                auto *row=rows().at(2); auto *pencil=pencilOf(row);
                QEnterEvent enter(QPointF(5,5),QPointF(5,5),QPointF(5,5)); QApplication::sendEvent(row,&enter); pump(20);
                const bool shown=pencil->isVisibleTo(row);
                QEvent leave(QEvent::Leave); QApplication::sendEvent(row,&leave); pump(20);
                check(shown && !pencil->isVisibleTo(row),"hovering a row shows its pencil, leaving hides it");
            }
            check(openEditor(2) && boxOf(rows().at(2)) && boxOf(rows().at(2))->toPlainText()=="turn two" && !rows().at(2)->bubble()->isVisibleTo(rows().at(2)),"clicking the pencil opens the editor pre-filled and hides the bubble");
            pump(80); capture(&chat,"chat-editing");
            check(openEditor(0) && !rows().at(2)->isEditing() && rows().at(0)->isEditing(),"opening a second editor closes the first");
            sendKey(boxOf(rows().at(0)),Qt::Key_Escape); pump(40);
            check(!rows().at(0)->isEditing() && rows().at(0)->bubble()->isVisibleTo(rows().at(0)) && rows().size()==6 && fixture.chatRequests.size()==3,"Esc cancels and changes nothing");
            {
                openEditor(2); saveEdit(2,"   \n "); pump(200);
                const bool blankCancelled=!rows().at(2)->isEditing() && fixture.chatRequests.size()==3;
                openEditor(2); rows().at(2)->findChild<QPushButton *>("editSave")->click(); pump(200);
                check(blankCancelled && !rows().at(2)->isEditing() && fixture.chatRequests.size()==3 && rows().size()==6,"empty or unchanged text counts as cancel");
            }
            input->setPlainText("my draft"); pump(20);
            check(openEditor(2) && !sendButton->isEnabled(),"while an editor is open the composer's Send is off, so a typed edit cannot be lost");
            fixture.chatReply="reply to edit";
            const int beforeEdit=fixture.chatRequests.size();
            saveEdit(2,"  turn two edited\nsecond line é ✓  ");
            check(waitDone(beforeEdit),"saving an edit sends it");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.size()==3 && sent.at(0).toObject().value("content").toString()=="turn one" && sent.at(1).toObject().value("role").toString()=="assistant" &&
                      sent.at(2).toObject().value("role").toString()=="user" && sent.at(2).toObject().value("content").toString()==QString("turn two edited\nsecond line é ✓"),
                      "an edit sends the messages before it plus the edited text, with only outer whitespace trimmed");
            }
            check(rows().size()==4 && rows().at(2)->bubble()->text()==QString("turn two edited\nsecond line é ✓") && rows().at(3)->bubble()->text()=="reply to edit","the screen shows the edited message and a fresh reply");
            {
                bool gone=true; for (auto *row : rows()) gone&=!row->bubble()->text().contains("turn three");
                check(gone,"the old continuation is gone from the screen");
            }
            check(input->toPlainText()=="my draft" && sendButton->isEnabled(),"the draft in the main composer is untouched by editing");
            input->clear();
            const int beforeFirst=fixture.chatRequests.size();
            check(openEditor(0),"the first message can be edited too");
            saveEdit(0,"turn one edited");
            check(waitDone(beforeFirst),"editing the first message sends it");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.size()==1 && sent.at(0).toObject().value("content").toString()=="turn one edited" && rows().size()==2 && rows().at(0)->bubble()->text()=="turn one edited",
                      "editing the first message branches from the start: just it and its reply remain");
            }

            // A long chat, edited at the compaction threshold.
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            fixture.usageUsed=1000; fixture.chatReply="reply A";
            bool grownLong=true; for (int i=1;i<=5;++i) grownLong&=sendAndWait(QString("long %1").arg(i));
            check(grownLong && rows().size()==10,"a five-turn chat is built for the threshold checks");
            pump(700); fixture.usageUsed=3600; fixture.usageRequests.clear(); fixture.compactRequests.clear();
            const int beforeLong=fixture.chatRequests.size();
            check(openEditor(6),"turn four can be edited");
            saveEdit(6,"long 4 edited");
            check(waitDone(beforeLong) && fixture.compactRequests.size()==1,"an edit at the threshold compacts first");
            {
                QJsonArray measured; for (const QString &body : fixture.usageRequests) if (measured.isEmpty() && mentions(messagesOf(body),"long 4 edited")) measured=messagesOf(body);   // the first one is the measurement made when the edit was saved
                check(measured.size()==7 && !mentions(measured,"long 5") && measured.last().toObject().value("content").toString()=="long 4 edited","the usage request for an edit excludes the old continuation");
                const QJsonObject compact=json(fixture.compactRequests); const QJsonArray posted=compact.value("messages").toArray();
                check(posted.size()==7 && !mentions(posted,"long 5") && posted.last().toObject().value("content").toString()=="long 4 edited" && compact.value("previous_summary").toString().isEmpty(),
                      "compaction for an edit uses only the messages before the edit point");
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.size()==4 && sent.at(0).toObject().value("role").toString()=="system" && !mentions(sent,"long 5") && sent.last().toObject().value("content").toString()=="long 4 edited","the model gets the summary, the messages kept before the edit and the edited text");
            }
            check(dividers().size()==1 && rows().size()==8,"the compaction divider and the shortened conversation are on screen");

            // Stop during a compaction started by an edit.
            fixture.holdCompact=true; fixture.heldCompactSocket.clear(); fixture.usageUsed=3600;
            const int chatsBeforeEditStop=fixture.chatRequests.size(), compactsBeforeEditStop=fixture.compactRequests.size(), rowsBeforeEditStop=rows().size();
            openEditor(6); saveEdit(6,"another try");
            check(waitUntil([&]{ return fixture.compactRequests.size()==compactsBeforeEditStop+1 && fixture.heldCompactSocket; }) && status().contains("Compacting"),"saving an edit at the threshold starts a compaction");
            stopButton->click(); pump(300);
            check(rows().size()==rowsBeforeEditStop && rows().at(6)->isEditing() && boxOf(rows().at(6))->toPlainText()=="another try" && rows().at(6)->bubble()->text()=="long 4 edited" && fixture.chatRequests.size()==chatsBeforeEditStop,
                  "Stop during that compaction reopens the editor with the typed text and leaves the conversation unchanged");
            // Clearing the chat while an edit is being compacted.
            fixture.heldCompactSocket.clear();
            rows().at(6)->findChild<QPushButton *>("editSave")->click();
            check(waitUntil([&]{ return fixture.compactRequests.size()==compactsBeforeEditStop+2 && fixture.heldCompactSocket; }),"the edit is compacting again");
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            fixture.releaseHeldCompact(); pump(300);
            check(fixture.chatRequests.size()==chatsBeforeEditStop && rows().isEmpty() && dividers().isEmpty() && sendButton->isEnabled()==false,"clearing the chat while an edit is being compacted cancels it and a late reply changes nothing");
            fixture.holdCompact=false; input->clear();

            // Backend not ready.
            fixture.usageUsed=1000;
            check(sendAndWait("ready check") && rows().size()==2,"a chat exists for the offline check");
            openEditor(0); client.setBaseUrl(QString());
            saveEdit(0,"edited offline"); pump(100);
            check(rows().at(0)->isEditing() && boxOf(rows().at(0))->toPlainText()=="edited offline" && status().contains("Backend not connected") && rows().at(0)->bubble()->text()=="ready check",
                  "with the backend not ready the editor stays open with its text");
            client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
            sendKey(boxOf(rows().at(0)),Qt::Key_Escape); pump(40);

            // Pencils follow the streaming state.
            fixture.holdChat=true; input->setPlainText("stream me"); pump(20); sendButton->click();
            check(waitUntil([&]{ return fixture.chatSocket && sendButton->accessibleName()=="Responding…"; }),"a held reply is streaming");
            {
                bool off=true; for (auto *row : rows()) if (auto *p=pencilOf(row)) off&=!p->isEnabled();
                check(off,"pencils are disabled while a reply is streaming");
            }
            fixture.holdChat=false; if (fixture.chatSocket) { fixture.chatSocket->disconnectFromHost(); fixture.chatSocket.clear(); }
            waitUntil([&]{ return sendButton->accessibleName()=="Send"; }); pump(200);
            {
                bool on=true; for (auto *row : rows()) if (auto *p=pencilOf(row)) on&=p->isEnabled();
                check(on,"pencils are enabled again once the reply ends");
            }

            // Clearing the chat while an editor is open.
            openEditor(0);
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            input->setPlainText("after clear"); pump(20);
            check(rows().isEmpty() && sendButton->isEnabled(),"clearing the chat while an editor is open leaves no rows and Send works");
            input->clear();

            // Switching between versions.
            fixture.usageUsed=1000; fixture.chatReply="orig reply"; fixture.usageRequests.clear(); fixture.chatRequests.clear();
            auto versionOf=[](MessageRow *row) { auto *sw=row->findChild<VersionSwitcher *>("versionSwitcher"); auto *l=sw?sw->findChild<QLabel *>("versionLabel"):nullptr; return (!sw || sw->isHidden() || !l)?QString():l->text(); };
            auto arrow=[](MessageRow *row,const char *name) { return row->findChild<QPushButton *>(name); };
            auto texts=[&]() { QStringList out; for (auto *row : rows()) out << row->bubble()->text(); return out; };
            check(sendAndWait("s1") && sendAndWait("s2") && sendAndWait("s3") && rows().size()==6,"a three-turn chat exists for the version checks");
            bool noneYet=true; for (auto *row : rows()) noneYet&=versionOf(row).isEmpty();
            check(noneYet,"a message with one version shows no switcher");
            input->setPlainText("draft stays"); pump(20);
            fixture.chatReply="edit reply";
            const int beforeV=fixture.chatRequests.size();
            input->clear(); openEditor(2); saveEdit(2,"s2 edited"); input->setPlainText("draft stays"); // the composer's Send is off while editing, so the draft is typed after saving
            check(waitDone(beforeV) && rows().size()==4,"editing turn two leaves its new version on screen");
            check(versionOf(rows().at(2))=="2 / 2" && versionOf(rows().at(0)).isEmpty() && versionOf(rows().at(1)).isEmpty() && versionOf(rows().at(3)).isEmpty(),"an edited message shows 2 / 2 below its bubble, nothing else shows a switcher");
            fixture.usageRequests.clear();
            arrow(rows().at(2),"versionPrev")->click(); pump(200);
            check(texts()==QStringList({"s1","orig reply","s2","orig reply","s3","orig reply"}) && versionOf(rows().at(2))=="1 / 2","previous shows the original message and its whole conversation");
            check(waitUntil([&]{ return !fixture.usageRequests.isEmpty(); }) && messagesOf(fixture.usageRequests.last()).size()==7 && messagesOf(fixture.usageRequests.last()).last().toObject().value("content").toString()=="draft stays",
                  "after a switch the usage request matches the conversation on screen (plus the draft)");
            arrow(rows().at(2),"versionNext")->click(); pump(200);
            check(texts()==QStringList({"s1","orig reply","s2 edited","edit reply"}) && versionOf(rows().at(2))=="2 / 2","next returns to the edit and its continuation");
            { QEnterEvent hover(QPointF(5,5),QPointF(5,5),QPointF(5,5)); QApplication::sendEvent(rows().at(2),&hover); pump(60); capture(&chat,"chat-versions"); QEvent unhover(QEvent::Leave); QApplication::sendEvent(rows().at(2),&unhover); }
            check(input->toPlainText()=="draft stays","switching leaves the draft in the main composer alone");
            input->clear();
            const int beforeCont=fixture.chatRequests.size();
            fixture.chatReply="edit branch reply";
            check(sendAndWait("s4"),"a message is sent on the edited version");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.size()==5 && sent.at(2).toObject().value("content").toString()=="s2 edited" && !mentions(sent,"s3") && sent.last().toObject().value("content").toString()=="s4" && fixture.chatRequests.size()==beforeCont+1,
                      "the next send continues from the version on screen");
            }
            arrow(rows().at(2),"versionPrev")->click(); pump(200);
            fixture.chatReply="orig branch reply";
            check(sendAndWait("s5"),"a message is sent on the original version");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.size()==7 && sent.at(2).toObject().value("content").toString()=="s2" && mentions(sent,"s3") && !mentions(sent,"s4") && !mentions(sent,"s2 edited"),"after switching back, the next send continues the original conversation");
            }
            fixture.chatReply="third reply";
            openEditor(2); saveEdit(2,"s2 again");
            check(waitDone(fixture.chatRequests.size()-1) && versionOf(rows().at(2))=="3 / 3" && rows().size()==4,"a second edit of the same message shows 3 / 3");
            check(!arrow(rows().at(2),"versionNext")->isEnabled() && arrow(rows().at(2),"versionPrev")->isEnabled(),"next is off at the last version");
            arrow(rows().at(2),"versionPrev")->click(); pump(200);
            check(versionOf(rows().at(2))=="2 / 3" && texts()==QStringList({"s1","orig reply","s2 edited","edit reply","s4","edit branch reply"}),"stepping back goes through the middle version with its own continuation");
            arrow(rows().at(2),"versionPrev")->click(); pump(200);
            check(versionOf(rows().at(2))=="1 / 3" && !arrow(rows().at(2),"versionPrev")->isEnabled() && rows().size()==8,"previous is off at the first version and the original conversation is whole");

            // Arrows follow what the panel is doing.
            {
                auto switchers=[&chat]() { QList<VersionSwitcher *> shown; for (auto *sw : chat.findChildren<VersionSwitcher *>()) if (!sw->isHidden()) shown << sw; return shown; };
                auto allOff=[&]() { auto all=switchers(); if (all.isEmpty()) return false; for (auto *sw : all) if (sw->findChild<QPushButton *>("versionPrev")->isEnabled() || sw->findChild<QPushButton *>("versionNext")->isEnabled()) return false; return true; };
                fixture.holdChat=true; input->setPlainText("hold me"); pump(20); sendButton->click();
                check(waitUntil([&]{ return fixture.chatSocket && sendButton->accessibleName()=="Responding…"; }) && allOff(),"arrows are disabled while a reply is streaming");
                fixture.holdChat=false; if (fixture.chatSocket) { fixture.chatSocket->disconnectFromHost(); fixture.chatSocket.clear(); }
                waitUntil([&]{ return sendButton->accessibleName()=="Send"; }); pump(200);
                check(!allOff() && !switchers().isEmpty(),"arrows work again once the reply ends");

                fixture.usageUsed=3600; fixture.holdCompact=true; fixture.heldCompactSocket.clear();
                const int compactsV=fixture.compactRequests.size();
                input->setPlainText("compact me"); pump(20); sendButton->click();
                check(waitUntil([&]{ return fixture.compactRequests.size()==compactsV+1 && fixture.heldCompactSocket; }) && allOff(),"arrows are disabled while a send is being prepared");
                stopButton->click(); pump(300); fixture.holdCompact=false; fixture.heldCompactSocket.clear(); fixture.usageUsed=1000; input->clear();
                check(!allOff(),"arrows work again after the compaction is stopped");

                check(openEditor(0) && allOff(),"arrows are disabled while an editor is open, so the edit cannot be lost");
                sendKey(boxOf(rows().at(0)),Qt::Key_Escape); pump(40);
                check(!allOff(),"arrows work again once the editor closes");
            }
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            check(chat.findChildren<VersionSwitcher *>().isEmpty(),"clearing the chat removes the switchers");

            // A version switch brings back that version's compaction.
            fixture.usageUsed=1000; fixture.compactStatus=200; fixture.compactMethod="summary"; fixture.compactCovered=4; fixture.chatReply="c reply";
            bool grownC=true; for (int i=1;i<=5;++i) grownC&=sendAndWait(QString("c%1").arg(i));
            fixture.usageUsed=3600;
            check(grownC && sendAndWait("c6") && dividers().size()==1 && rows().size()==12,"a six-turn chat is compacted once");
            fixture.usageUsed=1000;
            const int beforeC=fixture.chatRequests.size();
            openEditor(2); saveEdit(2,"c2 edited");
            check(waitDone(beforeC) && rows().size()==4 && dividers().isEmpty(),"editing before the compaction leaves the divider behind");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.size()==3 && sent.at(0).toObject().value("role").toString()=="user" && sent.last().toObject().value("content").toString()=="c2 edited","the edited version is sent without the other version's summary");
            }
            arrow(rows().at(2),"versionPrev")->click(); pump(200);
            check(rows().size()==12 && dividers().size()==1 && dividers().first()->text().contains("summarized"),"switching back shows the compaction divider again");
            check(sendAndWait("c7"),"a message is sent after switching back");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.at(0).toObject().value("role").toString()=="system" && sent.at(0).toObject().value("content").toString()=="Summary of the earlier conversation: The user asked about X." && sent.last().toObject().value("content").toString()=="c7",
                      "switching back restores that version's summary for the next send");
            }
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            input->clear();

            // Retrying the latest reply.
            fixture.usageUsed=1000; fixture.chatEmpty=false; fixture.chatStatus=200; fixture.usageStatus=200; fixture.holdChat=false; fixture.holdCompact=false;
            fixture.chatRequests.clear(); fixture.compactRequests.clear(); fixture.usageRequests.clear();
            auto retryOf=[](MessageRow *row) { return row->findChild<QPushButton *>("retryButton"); };
            auto clickRetry=[&](MessageRow *row) { if (auto *b=retryOf(row)) b->click(); };
            auto retryOn=[&]() { QList<MessageRow *> on; for (auto *row : rows()) if (auto *b=retryOf(row)) if (b->isEnabled()) on << row; return on; };
            fixture.chatReply="old reply";
            check(sendAndWait("t1") && sendAndWait("t2") && rows().size()==4,"a two-turn chat exists for the retry checks");
            check(retryOn().size()==1 && retryOn().first()==rows().last() && !retryOf(rows().at(0)),"only the latest reply has a retry button");
            {
                // The action row under a reply is always visible: no hovering needed.
                auto *row=rows().last(); auto *b=retryOf(row); auto *copy=row->findChild<QPushButton *>("copyButton");
                check(b && copy && b->isVisibleTo(row) && copy->isVisibleTo(row) && b->isEnabled(),"the latest reply shows copy and retry without hovering");
                const QPoint copyAt=copy->mapTo(row,QPoint(0,0)), retryAt=b->mapTo(row,QPoint(0,0));
                check(copyAt.x()<=row->bubble()->x()+24 && copyAt.y()>=row->bubble()->geometry().bottom()-12 && retryAt.y()==copyAt.y() && copyAt.x()<retryAt.x(),
                      "copy and retry sit under the reply at its left, copy first");
                auto *older=rows().at(1); auto *olderCopy=older->findChild<QPushButton *>("copyButton"); auto *olderRetry=retryOf(older);
                check(olderCopy && olderCopy->isVisibleTo(older) && olderRetry && !olderRetry->isVisibleTo(older),"an older reply shows copy but no retry");
                check(!rows().at(0)->findChild<QPushButton *>("copyButton"),"a message of the user's has no copy button");
                check(copy->size()==QSize(24,24) && b->size()==QSize(24,24),"the copy and retry buttons keep their 24px box, so their icons are not clipped");
                QApplication::clipboard()->setText("before");
                copy->click(); pump(20);
                check(QApplication::clipboard()->text()==row->bubble()->text() && copy->toolTip()=="Copied","copy puts the reply on the clipboard and confirms");
                // C6: the model and its speed, right-aligned in the reply's action row.
                auto *meta=row->findChild<QLabel *>("replyMeta");
                const auto actionsBox=row->findChild<QWidget *>("replyActions");
                check(ChatPanel::replySpeed(42,1.0)==41 && ChatPanel::replySpeed(1,0)==0 && ChatPanel::replyMetaText({"Qwen3-0.6B",{},41})=="Qwen3-0.6B · 41 tok/s" &&
                      ChatPanel::replyMetaText({"Qwen3-0.6B","my-tone",0})=="Qwen3-0.6B + my-tone" && ChatPanel::replyMetaText({}).isEmpty(),
                      "C6: the reply's speed counts the streamed pieces after the first over the time they took");
                check(meta && meta->isVisibleTo(row) && meta->text().startsWith("Sample local model") && actionsBox &&
                      meta->mapTo(row,QPoint(0,0)).y()>=row->bubble()->geometry().bottom()-12 &&
                      meta->mapTo(row,QPoint(0,0)).x()>=b->mapTo(row,QPoint(b->width(),0)).x() && meta->mapTo(row,QPoint(0,0)).x()<=row->bubble()->x()+110,
                      "C6: a reply names its model and speed below it, at the left beside its actions: "+(meta?meta->text():QString()));
                if (!captures.isEmpty()) { QDir().mkpath(captures); chat.grab().save(QDir(captures).filePath("chat-reply-actions.png")); }
            }
            input->setPlainText("retry draft"); pump(20);
            fixture.chatReply="new reply"; const int beforeRetry=fixture.chatRequests.size();
            clickRetry(rows().last());
            check(waitDone(beforeRetry),"retry sends a request");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.size()==3 && sent.at(0).toObject().value("content").toString()=="t1" && sent.at(1).toObject().value("role").toString()=="assistant" && sent.at(2).toObject().value("role").toString()=="user" && sent.at(2).toObject().value("content").toString()=="t2",
                      "retry sends the conversation up to the user message, with no extra user message");
            }
            check(rows().size()==4 && rows().last()->bubble()->text()=="new reply" && versionOf(rows().last())=="2 / 2" && versionOf(rows().at(2)).isEmpty(),"retry shows the new reply as version 2 / 2 and the message above keeps one version");
            check(input->toPlainText()=="retry draft","retry leaves the draft in the main composer alone");
            input->clear();
            arrow(rows().last(),"versionPrev")->click(); pump(200);
            check(rows().last()->bubble()->text()=="old reply" && versionOf(rows().last())=="1 / 2","previous returns to the old reply");
            arrow(rows().last(),"versionNext")->click(); pump(200);
            check(rows().last()->bubble()->text()=="new reply" && retryOn().size()==1,"next returns to the new reply, which can be retried again");

            // While a retry streams.
            fixture.chatReply="streaming retry"; fixture.holdChat=true; fixture.chatSocket.clear();
            clickRetry(rows().last());
            check(waitUntil([&]{ return fixture.chatSocket && rows().size()==4 && rows().last()->bubble()->text().contains("streaming retry"); }),"the retry streams into the place of the old reply");
            check(!texts().contains("new reply") && retryOn().isEmpty(),"the old reply is not shown while the retry streams, and retry is off");
            pump(500); fixture.usageRequests.clear();   // from here on every usage request is made while the retry streams
            chat.refreshContextUsage();
            check(waitUntil([&]{ return !fixture.usageRequests.isEmpty(); }) && messagesOf(fixture.usageRequests.last()).size()==3,"the usage request during a retry excludes the old reply");
            { bool off=true; for (auto *sw : chat.findChildren<VersionSwitcher *>()) if (!sw->isHidden()) off&=!sw->findChild<QPushButton *>("versionNext")->isEnabled() && !sw->findChild<QPushButton *>("versionPrev")->isEnabled(); check(off,"version arrows are off while a retry streams"); }
            fixture.holdChat=false; if (fixture.chatSocket) { fixture.chatSocket->write("data: {\"done\":true}\n\n"); fixture.chatSocket->disconnectFromHost(); fixture.chatSocket.clear(); }
            waitUntil([&]{ return sendButton->accessibleName()=="Send"; }); pump(200);
            check(rows().size()==4 && versionOf(rows().last())=="3 / 3" && rows().last()->bubble()->text().contains("streaming retry"),"the finished retry is the third version of the reply");

            // A retry that gives nothing back keeps the previous reply.
            fixture.chatEmpty=true;
            clickRetry(rows().last());
            waitUntil([&]{ return sendButton->accessibleName()=="Send" && fixture.chatRequests.size()>beforeRetry+1 && status().contains("Retry failed"); }); pump(150);
            check(rows().size()==4 && versionOf(rows().last())=="3 / 3" && rows().last()->bubble()->text().contains("streaming retry") && status().contains("Retry failed"),"a retry that returns no text keeps the previous reply and its count");
            fixture.chatEmpty=false;
            fixture.chatStatus=500; fixture.usageStatus=409; const int errorsBefore=fixture.chatRequests.size();
            clickRetry(rows().last());
            waitUntil([&]{ return fixture.chatRequests.size()>errorsBefore && sendButton->accessibleName()=="Send"; }); pump(150);
            check(rows().size()==4 && versionOf(rows().last())=="3 / 3" && rows().last()->bubble()->text().contains("streaming retry"),"a failed retry request (no model loaded) keeps the previous reply");
            fixture.chatStatus=200; fixture.usageStatus=200;

            // Stop before any text, then after some text.
            fixture.chatEmpty=true; fixture.holdChat=true; fixture.chatSocket.clear();
            clickRetry(rows().last());
            check(waitUntil([&]{ return fixture.chatSocket && sendButton->accessibleName()=="Responding…"; }),"a silent retry is held open");
            stopButton->click(); pump(300);
            check(rows().size()==4 && versionOf(rows().last())=="3 / 3" && rows().last()->bubble()->text().contains("streaming retry") && retryOn().size()==1,"Stop before any text keeps the previous reply");
            fixture.chatSocket.clear(); fixture.chatEmpty=false; fixture.chatReply="partial retry";
            clickRetry(rows().last());
            check(waitUntil([&]{ return fixture.chatSocket && rows().last()->bubble()->text().contains("partial retry"); }),"a retry streams some text");
            stopButton->click(); pump(300);
            fixture.holdChat=false; fixture.chatSocket.clear();
            check(rows().size()==4 && versionOf(rows().last())=="4 / 4" && rows().last()->bubble()->text().contains("partial retry"),"Stop after some text keeps the partial reply as a new version");

            // Retry is not offered without a backend.
            {
                const int requestsBefore=fixture.chatRequests.size();
                client.setBaseUrl(QString());
                clickRetry(rows().last()); pump(100);
                check(status().contains("Backend not connected") && fixture.chatRequests.size()==requestsBefore && rows().size()==4 && versionOf(rows().last())=="4 / 4","retry with the backend not connected changes nothing");
                client.setBaseUrl(QString("http://127.0.0.1:%1").arg(fixture.serverPort()));
            }

            // Clearing the chat while a retry streams.
            fixture.chatReply="held again"; fixture.holdChat=true; fixture.chatSocket.clear();
            clickRetry(rows().last());
            check(waitUntil([&]{ return fixture.chatSocket && sendButton->accessibleName()=="Responding…"; }),"a retry is streaming before the chat is cleared");
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(150);
            fixture.holdChat=false; if (fixture.chatSocket) { fixture.chatSocket->disconnectFromHost(); fixture.chatSocket.clear(); } pump(150);
            input->setPlainText("after retry clear"); pump(20);
            check(rows().isEmpty() && dividers().isEmpty() && sendButton->isEnabled(),"clearing the chat while a retry streams leaves nothing behind");
            input->clear();

            // Retry at the compaction threshold.
            fixture.chatReply="turn reply"; fixture.usageUsed=1000; fixture.compactStatus=200; fixture.compactMethod="summary"; fixture.compactCovered=4;
            bool grownR=true; for (int i=1;i<=4;++i) grownR&=sendAndWait(QString("r%1").arg(i));
            fixture.chatReply="last old"; grownR&=sendAndWait("r5");
            pump(700); fixture.compactRequests.clear(); fixture.usageRequests.clear();
            check(grownR && rows().size()==10,"a five-turn chat exists for the retry-at-threshold check");
            fixture.usageUsed=3600; fixture.chatReply="retry result";
            const int beforeRC=fixture.chatRequests.size();
            clickRetry(rows().last());
            check(waitDone(beforeRC) && fixture.compactRequests.size()==1,"retry at the threshold compacts first");
            {
                const QJsonObject compact=json(fixture.compactRequests); const QJsonArray posted=compact.value("messages").toArray();
                check(posted.size()==9 && posted.last().toObject().value("content").toString()=="r5" && !mentions(posted,"last old"),"compaction for a retry posts only the messages up to the user message");
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.size()==6 && sent.at(0).toObject().value("role").toString()=="system" && sent.last().toObject().value("content").toString()=="r5" && !mentions(sent,"last old"),"the retry request carries the summary and the kept messages");
            }
            check(dividers().size()==1 && rows().size()==10 && versionOf(rows().last())=="2 / 2","the compaction divider is shown and the reply is a new version");
            fixture.usageUsed=1000; fixture.chatReply="follow up reply";
            check(sendAndWait("r6"),"a message is sent after the retry");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.at(0).toObject().value("role").toString()=="system" && mentions(sent,"retry result") && !mentions(sent,"last old") && sent.last().toObject().value("content").toString()=="r6",
                      "the next send uses the new reply and the summary made during the retry");
            }
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            input->clear();

            // Thinking: a reply with <think>…</think> keeps its thinking behind a collapsible header, and
            // only the answer goes back to the model as history.
            fixture.usageUsed=1000; fixture.chatReply="<think>\nThe user greets me.\n</think>\n\nHello there!";
            check(sendAndWait("think greeting") && rows().size()==2,"a reply with thinking is received");
            {
                auto *row=rows().last(); auto *bubble=row->bubble();
                auto *toggle=bubble->findChild<QPushButton *>("thinkToggle"); auto *thought=bubble->findChild<QLabel *>("chatThinkingText");
                check(bubble->hasThinking() && toggle && toggle->isVisibleTo(bubble) && toggle->text().startsWith("Thought") && bubble->answerText()=="Hello there!",
                      "the reply shows a Thought header and the answer without the tags");
                check(bubble->text().contains("<think>") && thought && !thought->isVisibleTo(bubble) && !bubble->thinkingExpanded(),"the thinking starts collapsed and the stored reply keeps it");
                const int closedHeight=bubble->height();
                if (!captures.isEmpty()) { QDir().mkpath(captures); chat.grab().save(QDir(captures).filePath("chat-thinking-collapsed.png")); }
                if (toggle) toggle->click();
                pump(50);
                if (!captures.isEmpty()) chat.grab().save(QDir(captures).filePath("chat-thinking-expanded.png"));
                check(bubble->thinkingExpanded() && thought && thought->isVisibleTo(bubble) && thought->text()=="The user greets me." && bubble->height()>closedHeight,
                      "clicking the header expands the thinking and grows the bubble");
                if (toggle) toggle->click();
                pump(50);
                check(!bubble->thinkingExpanded() && thought && !thought->isVisibleTo(bubble) && bubble->height()==closedHeight,"clicking again collapses it back to the same size");
                check(!rows().first()->bubble()->hasThinking(),"a message without thinking has no header");
            }
            fixture.chatReply="second reply";
            check(sendAndWait("after thinking"),"a message is sent after a reply with thinking");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.size()==3 && sent.at(1).toObject().value("content").toString()=="Hello there!","the thinking is not sent back to the model");
            }
            // The user's show/hide choice carries over to later replies; hidden until they show it.
            fixture.chatReply="<think>\nsecond thought\n</think>\n\nSecond answer";
            check(sendAndWait("again"),"another reply with thinking is received");
            {
                auto *bubble=rows().last()->bubble(); auto *thought=bubble->findChild<QLabel *>("chatThinkingText");
                check(bubble->hasThinking() && !bubble->thinkingExpanded() && thought && !thought->isVisibleTo(bubble),"after the user hid it, the next reply keeps its thinking hidden");
                if (auto *toggle=bubble->findChild<QPushButton *>("thinkToggle")) toggle->click();
                pump(50);
                fixture.chatReply="<think>\nthird thought\n</think>\n\nThird answer";
                check(sendAndWait("once more"),"a third reply with thinking is received");
                auto *next=rows().last()->bubble(); auto *nextThought=next->findChild<QLabel *>("chatThinkingText");
                check(next->thinkingExpanded() && nextThought && nextThought->isVisibleTo(next) && nextThought->text()=="third thought","after the user showed it, the next reply shows its thinking");
                if (auto *toggle=next->findChild<QPushButton *>("thinkToggle")) toggle->click();
                pump(50);   // back to the default
                fixture.chatReply="<think>\nfourth\n</think>\n\nFourth answer";
                check(sendAndWait("last"),"a fourth reply with thinking is received");
                check(!rows().last()->bubble()->thinkingExpanded(),"hiding it again hides it for the replies after");
            }
            // A reply cut off at its length limit says so; a finished one does not.
            {
                auto *status=chat.findChild<QLabel *>("statusLabel");
                fixture.chatReply="The answer is"; fixture.chatFinish="length";
                check(sendAndWait("cut off") && status && status->isVisibleTo(&chat) && status->text().contains("stopped at its length limit") && status->text().contains("Response tokens (now "),"a cut-off reply says it reached its length limit");
                fixture.chatReply="<think>\nstill thinking";
                check(sendAndWait("cut off thinking") && status && status->isVisibleTo(&chat) && status->text().contains("while thinking"),"a reply that ended while thinking says why there is no answer");
                fixture.chatReply="Complete."; fixture.chatFinish="stop";
                check(sendAndWait("complete") && status && !status->isVisibleTo(&chat),"a complete reply shows no notice");
                fixture.chatFinish.clear();
            }
            // Replies are rendered as Markdown (bold, lists, code), sized so nothing is clipped; the user's text is not.
            fixture.chatReply="Key features:\n- **Multilingual Support**: many languages\n- **Strong Reasoning**: problem solving\n\n1. first step\n2. second step\n\n```\ncode line one\ncode line two\n```\nDone with `inline code`.\nPlain next line <b>not bold</b>";
            check(sendAndWait("markdown please"),"a reply with Markdown is received");
            {
                auto *bubble=rows().last()->bubble(); auto *text=bubble->findChild<ReplyView *>("chatBubbleText");
                auto *mine=rows().at(rows().size()-2)->bubble()->findChild<QLabel *>("chatBubbleText");
                check(text && text->codeTexts()==QStringList{"code line one\ncode line two"} && mine && mine->textFormat()==Qt::PlainText,"replies render Markdown while the user's message stays plain text");
                check(text && text->document()->size().height()<=text->height()+1,"the Markdown reply is sized to its rendered height, nothing is clipped");
                if (!captures.isEmpty()) { QDir().mkpath(captures); chat.grab().save(QDir(captures).filePath("chat-markdown.png")); }
            }
            {   // A reply that arrives in pieces: the view goes along with it until the reader scrolls up.
                const QList<MessageRow *> before=rows();
                fixture.chatReply="Once."; fixture.holdChat=true; fixture.chatSocket.clear();
                input->setPlainText("a long story"); pump(20); sendButton->click();
                check(waitUntil([&]{ return fixture.chatSocket && sendButton->accessibleName()=="Responding…"; }) && stopButton->isVisible() && !sendButton->isVisible(),"Stop takes Send's place while a reply is written");
                check(rows().mid(0,before.size())==before,"sending leaves the messages above as they are");
                auto *bubble=rows().last()->bubble();
                auto *scroll=qobject_cast<QScrollArea *>(rows().last()->parentWidget()->parentWidget()->parentWidget());
                auto *bar=scroll ? scroll->verticalScrollBar() : nullptr; auto *jump=chat.findChild<QPushButton *>("chatJumpToEnd");
                check(bar && jump && jump->isHidden(),"the transcript and its button are found");
                if (bar && jump && fixture.chatSocket) {
                    const auto say=[&](const QString &text) { fixture.chatSocket->write("data: "+QJsonDocument(QJsonObject{{"delta",text}}).toJson(QJsonDocument::Compact)+"\n\n"); fixture.chatSocket->flush(); };
                    const QString paragraph="\n\nThe keeper climbed the stairs again that night, one hand on the cold rail, and counted the boats as they came home.";
                    int leap=0, last=bar->value(); bool behind=false; double slowest=0;
                    const auto watch=QObject::connect(bar,&QScrollBar::valueChanged,&chat,[&](int value){ leap=qMax(leap,value-last); behind|=value<last; last=value; });
                    for (int i=0;i<14;++i) { say(paragraph); QElapsedTimer step; for (int k=0;k<6;++k) { step.start(); QApplication::processEvents(QEventLoop::AllEvents,20); slowest=qMax(slowest,step.nsecsElapsed()/1e6); pump(12); } }
                    check(waitUntil([&]{ return bar->value()==bar->maximum() && bar->maximum()>200; }) && !behind,"the view goes along with a reply as it grows");
                    check(MotionValue::reduced() || leap<90,QString("in small steps (at most %1 px, slowest turn %2 ms)").arg(leap).arg(slowest,0,'f',1));
                    bar->triggerAction(QAbstractSlider::SliderPageStepSub); pump(60);
                    const int reading=bar->value(); QObject::disconnect(watch);
                    for (int i=0;i<4;++i) { say(paragraph); pump(80); }
                    check(bar->value()==reading,"it stays where the reader scrolled to");
                    check(jump->isVisible(),"a button leads back to the end");
                    if (!captures.isEmpty()) chat.grab().save(QDir(captures).filePath("chat-stream-scrolled-up.png"));
                    jump->click();
                    check(waitUntil([&]{ return bar->value()==bar->maximum(); }) && jump->isHidden(),"and it does");
                    say(paragraph); pump(300);
                    check(waitUntil([&]{ return bar->value()==bar->maximum(); }),"and the view goes along again");
                    fixture.chatSocket->write("data: {\"done\":true}\n\n"); fixture.chatSocket->disconnectFromHost();
                    check(waitUntil([&]{ return bubble->settled() && sendButton->isVisible(); }) && bubble->text().count("keeper")==19,"the finished reply has all of the text and Send is back");
                    check(waitUntil([&]{ return bar->value()==bar->maximum(); }),"with its end in view");
                }
                fixture.holdChat=false; fixture.chatSocket.clear();
            }
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            input->clear();

            // Review fix 1: a retry that fails after compacting must leave the conversation exactly as it was,
            // and a successful one must keep its summary with its own reply.
            fixture.chatEmpty=false; fixture.chatStatus=200; fixture.usageStatus=200; fixture.holdChat=false; fixture.holdCompact=false;
            fixture.chatReply="turn reply"; fixture.usageUsed=1000; fixture.compactStatus=200; fixture.compactMethod="summary"; fixture.compactCovered=4;
            bool grownF=true; for (int i=1;i<=5;++i) grownF&=sendAndWait(QString("f%1").arg(i));
            pump(700); fixture.compactRequests.clear();
            check(grownF && rows().size()==10,"a five-turn chat exists for the failed-retry checks");
            fixture.usageUsed=3600; fixture.chatEmpty=true;
            const int beforeFailedRetry=fixture.chatRequests.size();
            clickRetry(rows().last());
            waitUntil([&]{ return fixture.compactRequests.size()==1 && fixture.chatRequests.size()>beforeFailedRetry && sendButton->accessibleName()=="Send"; }); pump(250);
            check(fixture.compactRequests.size()==1 && rows().size()==10 && dividers().isEmpty() && versionOf(rows().last()).isEmpty(),"a retry that compacts and then returns nothing leaves the conversation as it was");
            fixture.chatEmpty=false; fixture.usageUsed=1000; fixture.chatReply="after failed retry";
            check(sendAndWait("f6"),"a message is sent after the failed retry");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.size()==11 && sent.at(0).toObject().value("role").toString()=="user" && !mentions(sent,"Summary of the earlier"),"a failed retry leaves no summary behind for the next send");
            }
            fixture.usageUsed=3600; fixture.chatReply="retry won"; fixture.compactRequests.clear();
            const int beforeGoodRetry=fixture.chatRequests.size();
            clickRetry(rows().last());
            check(waitDone(beforeGoodRetry) && fixture.compactRequests.size()==1 && versionOf(rows().last())=="2 / 2" && dividers().size()==1,"a retry that compacts and succeeds is a new version with its divider");
            arrow(rows().last(),"versionPrev")->click(); pump(200);
            check(rows().last()->bubble()->text()=="after failed retry" && dividers().isEmpty(),"the old reply comes back without the new reply's divider");
            fixture.usageUsed=1000; fixture.chatReply="on the old reply";
            check(sendAndWait("f7"),"a message is sent on the old reply");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.at(0).toObject().value("role").toString()=="user" && !mentions(sent,"Summary of the earlier") && mentions(sent,"after failed retry"),"the old reply is not sent with the summary made for the other reply");
            }
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            input->clear();

            // Review fix 2: a message that got no reply can be sent again from its editor, without a second copy.
            fixture.chatStatus=500; fixture.usageStatus=409; fixture.usageUsed=1000;
            const int beforeNoReply=fixture.chatRequests.size();
            input->setPlainText("no reply yet"); pump(20); sendButton->click();
            waitUntil([&]{ return fixture.chatRequests.size()>beforeNoReply && sendButton->accessibleName()=="Send"; }); pump(250);
            fixture.chatStatus=200; fixture.usageStatus=200; fixture.chatReply="finally";
            check(openEditor(0),"the unanswered message can be opened for editing");
            rows().at(0)->findChild<QPushButton *>("editSave")->click();
            check(waitDone(beforeNoReply+1),"saving it unchanged sends it again");
            {
                const QJsonArray sent=messagesOf(fixture.chatRequests.last());
                check(sent.size()==1 && sent.at(0).toObject().value("content").toString()=="no reply yet","it is sent once, not as a second copy of the message");
            }
            check(rows().size()==2 && rows().at(1)->bubble()->text()=="finally" && versionOf(rows().at(0)).isEmpty(),"the reply arrives under the same message and it gets no new version");
            openEditor(0); rows().at(0)->findChild<QPushButton *>("editSave")->click(); pump(200);
            check(!rows().at(0)->isEditing() && fixture.chatRequests.size()==beforeNoReply+2,"once it has a reply, saving it unchanged is a cancel again");
            QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(100);
            input->clear();

            // Chat history: the panel saves every change and can open, rename and delete saved chats.
            {
                QTemporaryDir historyDir; const QString chatsPath=historyDir.path()+"/chats"; ChatStore history(chatsPath);
                chat.setChatStore(&history);
                fixture.chatReply="reply A"; fixture.usageUsed=1000; fixture.usageLimit=4096; fixture.compactStatus=200; fixture.compactMethod="summary"; fixture.compactCovered=4;
                fixture.holdChat=false; fixture.holdCompact=false;
                QStringList announced; const auto announcedLink=QObject::connect(&chat,&ChatPanel::currentChatChanged,[&announced](const QString &id) { announced << id; });
                int busyFlips=0; const auto busyLink=QObject::connect(&chat,&ChatPanel::busyChanged,[&busyFlips](bool) { ++busyFlips; });
                auto chatFiles=[&]() { return QDir(chatsPath).entryList({"*.json"},QDir::Files); };
                auto savedTexts=[&](const QString &id) { QStringList out; if (const auto t=history.load(id)) for (const auto &m : t->messages()) out << m.value("content").toString(); return out; };
                auto releaseChat=[&]() { fixture.holdChat=false; if (fixture.chatSocket) { fixture.chatSocket->disconnectFromHost(); fixture.chatSocket.clear(); } pump(100); };
                auto usageMessages=[&]() {
                    const int n=fixture.usageRequests.size(); chat.refreshContextUsage(); waitUntil([&]{ return fixture.usageRequests.size()>n; });
                    return QJsonDocument::fromJson(fixture.usageRequests.last().toUtf8()).object().value("messages").toArray();
                };
                auto newChat=[&]() { QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(60); };
                auto versions=[&]() { QStringList out; for (auto *row : rows()) out << versionOf(row); return out; };
                auto dividerTexts=[&]() { QStringList out; for (auto *label : dividers()) out << label->text(); return out; };

                newChat();
                check(chat.currentChatId().isEmpty() && chatFiles().isEmpty() && history.list().isEmpty() && button(&chat,"+  New chat")==nullptr,"history: a blank chat writes nothing, and the toolbar has no New chat button any more");

                // The first message creates the file at once; a half-streamed reply is not saved.
                fixture.holdChat=true; input->setPlainText("history one"); pump(20); sendButton->click();
                check(waitUntil([&]{ return fixture.chatSocket && sendButton->accessibleName()=="Responding…"; }),"history: the first reply is streaming");
                const QString id1=chat.currentChatId();
                check(!id1.isEmpty() && chatFiles()==QStringList({id1+".json"}) && savedTexts(id1)==QStringList({"history one"}) && announced.size()==2 && announced.last()==id1,"history: the first message creates the chat file at once, ending at the user's message");
                pump(400);
                check(savedTexts(id1)==QStringList({"history one"}) && history.list().at(0).title=="history one","history: a reply still streaming is not saved");
                stopButton->click(); pump(400);
                check(savedTexts(id1)==QStringList({"history one","reply A"}),"history: Stop keeps the partial reply and saves it");
                {
                    const auto t=history.load(id1);
                    check(t && !t->author(t->lastOnPath()).model.isEmpty(),"history: a stopped reply also records its model");
                }
                releaseChat();

                // Every kind of change is saved.
                // Stream completion and the debounced disk save are separate events.
                check(sendAndWait("history two") && waitUntil([&] {
                    return savedTexts(id1)==QStringList({"history one","reply A","history two","reply A"});
                }),"history: a finished reply is saved");
                fixture.chatReply="reply B"; int before=fixture.chatRequests.size();
                check(openEditor(2),"history: the second message can be edited"); saveEdit(2,"history two edited"); check(waitDone(before),"history: the edit is sent"); pump(300);
                {
                    const auto t=history.load(id1);
                    check(t && savedTexts(id1)==QStringList({"history one","reply A","history two edited","reply B"}) && t->versionCount(t->activePath().at(2))==2,"history: an edit is saved with both versions");
                }
                fixture.chatReply="reply C"; before=fixture.chatRequests.size();
                clickRetry(rows().last()); check(waitDone(before),"history: the reply is retried"); pump(300);
                {
                    const auto t=history.load(id1);
                    check(t && savedTexts(id1).last()=="reply C" && t->versionCount(t->activePath().last())==2,"history: a retry is saved with both versions");
                }
                arrow(rows().last(),"versionPrev")->click(); pump(400);
                check(savedTexts(id1).last()=="reply B","history: switching to an older version is saved");
                arrow(rows().last(),"versionNext")->click(); pump(400);
                check(savedTexts(id1).last()=="reply C","history: switching back is saved");
                fixture.usageUsed=3600; fixture.chatReply="reply D";
                check(sendAndWait("history three") && dividers().size()==1,"history: a compaction happens in the chat to be saved");
                fixture.usageUsed=1000; pump(300);
                {
                    const auto t=history.load(id1);
                    check(t && t->compaction().covered>0 && !t->compaction().summary.isEmpty(),"history: the compaction snapshot is saved");
                    int noteCount=0; if (t) for (auto id : t->activePath()) noteCount+=t->notes(id).size();
                    check(noteCount==1,"history: the compaction divider note is saved");
                }

                // Reopening restores the chat exactly.
                const QStringList beforeTexts=texts(), beforeVersions=versions(), beforeDividers=dividerTexts();
                const QJsonArray beforeRequest=usageMessages();
                newChat();
                check(rows().isEmpty() && chat.currentChatId().isEmpty() && history.list().size()==1 && announced.last().isEmpty(),"history: starting a new chat keeps the old one saved");
                input->setPlainText("my draft"); pump(20);
                check(chat.openChat(id1) && chat.currentChatId()==id1 && announced.last()==id1,"history: a saved chat can be opened");
                check(texts()==beforeTexts && versions()==beforeVersions && dividerTexts()==beforeDividers && input->toPlainText()=="my draft","history: the reopened chat shows the same messages, versions and dividers, and the draft is untouched");
                input->clear(); pump(20);
                check(usageMessages()==beforeRequest && beforeRequest.size()>0 && beforeRequest.at(0).toObject().value("role").toString()=="system","history: the reopened chat would send exactly what it sent before, summary included");
                arrow(rows().at(2),"versionPrev")->click(); pump(300);
                check(texts().at(2)=="history two","history: older versions are still reachable after reopening");
                arrow(rows().at(2),"versionNext")->click(); pump(300);
                check(chat.openChat(id1),"history: opening the chat that is already open is fine");

                // A second chat, then the busy guards.
                newChat(); fixture.chatReply="reply A";
                check(sendAndWait("second chat") && history.list().size()==2,"history: a second chat is saved next to the first");
                const QString id2=chat.currentChatId();
                check(!id2.isEmpty() && id2!=id1 && history.list().at(0).id==id2,"history: the newest chat is listed first");
                fixture.holdChat=true; input->setPlainText("busy one"); pump(20); sendButton->click();
                check(waitUntil([&]{ return fixture.chatSocket && sendButton->accessibleName()=="Responding…"; }) && chat.isBusy(),"history: a reply is streaming and the chat is busy");
                const QStringList rowsBusy=texts();
                check(!chat.openChat(id1) && chat.currentChatId()==id2 && texts()==rowsBusy,"history: a chat cannot be opened while a reply streams");
                check(!chat.deleteChat(id2) && history.list().size()==2 && !chat.renameChat(id2,"nope"),"history: the busy chat can neither be deleted nor renamed");
                auto titleOf=[&](const QString &id) { for (const auto &row : history.list()) if (row.id==id) return row.title; return QString("<missing>"); };
                check(chat.renameChat(id1,"First chat") && titleOf(id1)=="First chat","history: another, idle chat can be renamed meanwhile");
                stopButton->click(); pump(300); releaseChat();
                check(!chat.isBusy() && busyFlips>=2,"history: busy turns on and off");
                check(openEditor(0) && !chat.openChat(id1) && chat.isBusy(),"history: a chat cannot be opened while a message editor is open");
                sendKey(boxOf(rows().at(0)),Qt::Key_Escape); pump(60);
                check(!rows().at(0)->isEditing() && !chat.isBusy(),"history: closing the editor ends the busy state");
                QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(60);
                check(chat.openChat(id1),"history: the first chat is opened again");
                check(sendAndWait("pad 1") && sendAndWait("pad 2") && sendAndWait("pad 3"),"history: the chat is long enough to be compacted");
                fixture.holdCompact=true; fixture.heldCompactSocket.clear(); fixture.usageUsed=3600;
                input->setPlainText("prepare me"); pump(20); sendButton->click();
                check(waitUntil([&]{ return fixture.heldCompactSocket; }) && chat.isBusy() && !chat.openChat(id2) && chat.currentChatId()==id1,"history: a chat cannot be opened while a send is being prepared");
                newChat(); fixture.releaseHeldCompact(); pump(200); fixture.holdCompact=false; fixture.usageUsed=1000; input->clear();

                // Rename and delete.
                check(chat.openChat(id1) && chat.renameChat(id1,"  Renamed chat ") && titleOf(id1)=="Renamed chat" && !chat.renameChat(id1,"   ") && !chat.renameChat("not-an-id","x"),"history: a chat can be renamed; an empty title or unknown id cannot");
                fixture.chatReply="reply E";
                check(sendAndWait("history four"),"history: the renamed chat continues");
                pump(300);
                bool renamedKept=false; for (const auto &row : history.list()) if (row.id==id1) renamedKept=row.title=="Renamed chat" && row.customTitle;
                check(renamedKept,"history: a renamed chat keeps its name as it grows");
                arrow(rows().last(),"versionPrev")->click();   // a change that is still waiting to be saved ...
                check(chat.deleteChat(id1) && !history.load(id1) && chat.currentChatId().isEmpty() && rows().isEmpty() && announced.last().isEmpty(),"history: deleting the open chat leaves a blank chat");
                pump(500);
                check(!chatFiles().contains(id1+".json") && history.list().size()==1 && history.list().at(0).id==id2,"history: a deleted chat is not brought back by a late save");
                check(sendAndWait("after delete") && chat.currentChatId()!=id1 && !chat.currentChatId().isEmpty() && history.list().size()==2,"history: the next message starts a new chat, not the deleted one");
                const QString id3=chat.currentChatId();
                check(chat.deleteChat(id2) && chat.currentChatId()==id3 && rows().size()==2 && history.list().size()==1,"history: deleting another chat leaves the open one alone");
                check(!chat.deleteChat(id2) && !chat.deleteChat("../x"),"history: deleting an unknown chat does nothing");

                // Bad files and failures.
                newChat(); input->setPlainText("keep this draft"); pump(20);
                { QFile f(chatsPath+"/"+id3+".json"); check(f.open(QIODevice::WriteOnly|QIODevice::Truncate),"open corrupt-chat fixture"); f.write("junk"); }
                const QStringList rowsBefore=texts();
                check(!chat.openChat(id3) && chat.currentChatId().isEmpty() && texts()==rowsBefore && status().contains("could not be opened") && !chat.openChat("0b6c3a52-9d0e-4f1c-8a77-0123456789ab"),"history: an unreadable chat does not open and nothing changes");
                check(input->toPlainText()=="keep this draft","history: the draft survives a failed open"); input->clear();
                history.remove(id3);
                ChatTree victimTree; victimTree.addChild(victimTree.addChild(ChatTree::kRoot,"user","victim chat"),"assistant","ok");
                const QString victim=history.create(); history.save(victim,victimTree);
                // A directory's read-only flag does not prevent writes on Windows.
                // Preserve the files and put a regular file in the directory's place.
                const QString savedChatsPath=chatsPath+".saved";
                check(QDir().rename(chatsPath,savedChatsPath),"preserve chats before blocking storage");
                QFile storageBlocker(chatsPath);
                check(storageBlocker.open(QIODevice::WriteOnly),"block the chats directory with a file");
                storageBlocker.close();
                check(sendAndWait("cannot be saved") && rows().size()==2 && !history.lastError().isEmpty(),"history: a chat that cannot be saved still works");
                const QString id4=chat.currentChatId();
                check(storageBlocker.remove() && QDir().rename(savedChatsPath,chatsPath),"restore chats after the failed save");
                {   // a failure to rename or delete is reported, not silent
                    const QString victimPath=chatsPath+"/"+victim+".json";
                    check(QFile::rename(victimPath,victimPath+".saved") && QDir().mkdir(victimPath),"block a chat file with a directory");
                    const bool renamedOk=chat.renameChat(victim,"cannot rename"); const QString renameStatus=status();
                    const bool deletedOk=chat.deleteChat(victim); const QString deleteStatus=status();
                    check(!renamedOk && renameStatus.contains("Could not rename") && statusLine->property("state")=="warn","history: a rename that fails says so");
                    check(!deletedOk && deleteStatus.contains("Could not delete") && statusLine->property("state")=="warn" && history.list().size()>=1,"history: a delete that fails says so and keeps the chat");
                    check(QDir().rmdir(victimPath) && QFile::rename(victimPath+".saved",victimPath),"restore the blocked chat file");
                }
                chat.flushSave(); pump(100);
                check(savedTexts(id4).size()==2,"history: a save that failed is tried again when the chat is flushed (switching chats or closing)");
                check(sendAndWait("now it can"),"history: the next message after the folder is fixed is sent"); pump(300);
                check(chat.currentChatId()==id4 && savedTexts(id4).size()==4,"history: the chat is saved in full once the folder is writable again");

                // The meter's prompt starts a new chat and keeps the old one.
                if (auto *meter=chat.findChild<ContextMeter *>()) {
                    emit meter->newChatRequested(); pump(60);
                    check(rows().isEmpty() && chat.currentChatId().isEmpty() && !savedTexts(id4).isEmpty(),"history: the meter's new-chat prompt starts a new chat and keeps the old one");
                }

                // Without a store nothing is written and nothing breaks.
                chat.setChatStore(nullptr); newChat();
                const int filesBefore=chatFiles().size();
                check(sendAndWait("no store") && chat.currentChatId().isEmpty() && rows().size()==2,"history: without a store a chat still works");
                fixture.chatReply="reply F"; before=fixture.chatRequests.size();
                clickRetry(rows().last()); check(waitDone(before) && rows().last()->bubble()->text()=="reply F","history: retry works without a store");
                check(openEditor(0),"history: editing works without a store"); sendKey(boxOf(rows().at(0)),Qt::Key_Escape); pump(60);
                check(chatFiles().size()==filesBefore && !chat.openChat(id4) && !chat.renameChat(id4,"x") && !chat.deleteChat(id4),"history: without a store nothing is written and nothing can be opened, renamed or deleted");
                newChat();
                QObject::disconnect(announcedLink); QObject::disconnect(busyLink);
            }

            // The greeting on every blank chat.
            {
                QSettings().remove("profile/name"); Greeting::setUserName("Archit");
                int hour=9; chat.setHourProviderForTest([&hour]() { return hour; });
                auto greeting=[&chat]() { auto *label=chat.findChild<QLabel *>("emptyConversation"); return label?label->text():QString(); };
                auto blank=[&]() { QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection); pump(40); };
                blank();
                check(Greeting::variants(9,"Archit").contains(greeting()) && !greeting().contains("Your model. Your way.") && chat.findChild<QLabel *>("emptyConversation")->isVisible(),"greeting: a blank chat greets by name for the time of day");
                // C7 (rewritten): a blank chat greets exactly as Home does for the same hour, every time.
                bool same=true;
                for (int i=0;i<4;++i) { blank(); same&=greeting()==Greeting::variants(9,"Archit").first(); }
                check(same,"C7: a blank chat's greeting matches Home's for the same hour: "+greeting());
                blank(); const QString fixedText=greeting();
                QMetaObject::invokeMethod(&chat,"redrawForTest",Qt::DirectConnection); chat.resize(900,640); Theme::setDark(!Theme::isDark()); pump(60); Theme::setDark(!Theme::isDark()); pump(60);
                check(greeting()==fixedText,"greeting: the wording stays put while the blank chat is on screen (redraw, resize, theme change)");
                hour=23; blank();
                check(Greeting::variants(23,"Archit").contains(greeting()),"greeting: a late-night chat says so");
                hour=14; fixture.chatReply="hello there";
                check(sendAndWait("greeting test") && !chat.findChild<QLabel *>("emptyConversation")->isVisible(),"greeting: a chat with messages shows no greeting");
                blank();
                check(chat.findChild<QLabel *>("emptyConversation")->isVisible() && Greeting::variants(14,"Archit").contains(greeting()),"greeting: going back to a blank chat greets again");
                // Changing the name in Settings re-greets the blank chat.
                SettingsPanel nameSettings;
                auto *nameEdit=nameSettings.findChild<QLineEdit *>("profileName");
                check(nameEdit && nameEdit->text()=="Archit" && nameEdit->accessibleName()=="Your name","greeting: Settings shows the stored name in a 'Your name' box");
                if (nameEdit) {
                    const auto link=QObject::connect(&nameSettings,&SettingsPanel::settingsChanged,&chat,&ChatPanel::reloadContextSettings);
                    nameEdit->setText("  Ada  "); emit nameEdit->editingFinished(); pump(40);
                    check(Greeting::userName()=="Ada" && Greeting::variants(14,"Ada").contains(greeting()),"greeting: renaming yourself in Settings changes the greeting at once");
                    nameEdit->setText(""); emit nameEdit->editingFinished(); pump(40);
                    check(Greeting::userName().isEmpty() && Greeting::variants(14,"").contains(greeting()),"greeting: clearing the name drops it from the greeting");
                    nameEdit->setText(QString(60,'n')); emit nameEdit->editingFinished(); pump(40);
                    check(Greeting::userName().size()==40,"greeting: a very long name is capped at 40 characters");
                    QObject::disconnect(link);
                }
                // A name saved after the panel was built (the first-launch question) shows up in Settings.
                {
                    QSettings().remove("profile/name"); SettingsPanel late; Greeting::setUserName("Zed");
                    auto *edit=late.findChild<QLineEdit *>("profileName");
                    late.show(); pump(40);
                    check(edit && edit->text()=="Zed","settings: the name box shows a name saved after the panel was built");
                    if (edit) { edit->setFocus(); emit edit->editingFinished(); pump(20); check(Greeting::userName()=="Zed","settings: pressing Return in the name box keeps the name"); }
                    late.hide(); Greeting::setUserName("Archit");
                }
                // Opening a saved chat does not use up a greeting: New chat afterwards never repeats the one last shown.
                {
                    QTemporaryDir greetDir; ChatStore greetStore(greetDir.path()+"/chats"); chat.setChatStore(&greetStore);
                    blank(); fixture.chatReply="hi";
                    check(sendAndWait("greet me"),"greeting: a chat to reopen is sent");
                    const QString greetId=chat.currentChatId();
                    // Rewritten for C7: the greeting is Home's wording, before and after reopening a saved chat.
                    blank(); const QString before=greeting(); chat.openChat(greetId); blank();
                    check(greeting()==before && Greeting::variants(hour,"Archit").contains(greeting()),
                          "C7: opening a saved chat between two blank chats keeps Home's greeting");
                    chat.setChatStore(nullptr); blank();
                }
                chat.setHourProviderForTest({}); QSettings().remove("profile/name");
                blank();
            }
            input->clear();
        }
        QMetaObject::invokeMethod(&chat,"onClearChat",Qt::DirectConnection);
        chat.hide();
    }
    settings.show(); pump();
    // No hosted-inference API keys. The one secret field is the Hugging Face download token.
    bool hosted=false; for(auto *edit:settings.findChildren<QLineEdit *>()) hosted|=edit->echoMode()==QLineEdit::Password && edit->objectName()!="hubAccountToken";
    QComboBox *engineCombo=nullptr; for(auto *combo:settings.findChildren<QComboBox *>()) if(combo->accessibleName()=="Default inference engine") engineCombo=combo;
    check(!hosted && engineCombo && engineCombo->count()==3,"Settings exposes only supported local engines");
    QComboBox *contextCombo=nullptr; for(auto *combo:settings.findChildren<QComboBox *>()) if(combo->accessibleName()=="Context size") contextCombo=combo;
    check(contextCombo && contextCombo->currentData().toInt()==0,"Context size starts on Automatic");
    if(contextCombo) {
        int saved=0; const auto link=QObject::connect(&settings,&SettingsPanel::settingsChanged,&settings,[&saved]{++saved;});
        contextCombo->setCurrentIndex(contextCombo->findData(32768));
        check(QSettings().value("engine/contextSize").toInt()==32768 && saved==1,"Context size saves immediately"); QObject::disconnect(link);
        settings.selectCategory(3); pump(); capture(&settings,"settings-runtime");
        QSettings().setValue("engine/contextSize",12345); settings.loadFromSettings();
        check(contextCombo->currentData().toInt()==0,"an unknown saved Context size reads as Automatic");
        contextCombo->setCurrentIndex(contextCombo->findData(4096)); contextCombo->setCurrentIndex(0);
        check(QSettings().value("engine/contextSize").toInt()==0,"Context size returns to Automatic");
    }
    auto *motion=settings.findChild<QCheckBox *>("reducedMotionToggle"); motion->setChecked(true);
    check(QSettings().value("appearance/studio3ReducedMotion").toBool(),"reduced motion saves immediately");
    settings.selectCategory(1); pump(); capture(&settings,"settings-appearance"); settings.hide();
    LogoAnimation logo;
    check(logo.frameCount()==540 && logo.framesPerSecond()==30,"restored logo has 540 frames at 30 fps");
    auto renderLogo = [&logo](qint64 ms, int size = 420) {
        QImage image(size,size,QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        logo.paint(painter,QRectF(0,0,size,size),ms);
        return image;
    };
    const auto firstLogoFrame = renderLogo(0);
    check(firstLogoFrame != renderLogo(1000),"restored logo changes frames");
    check(firstLogoFrame == renderLogo(18000),"restored logo loops after 18 seconds");
    bool allFrames = true;
    for (int i=0;i<540;++i) {
        QImage image(32,32,QImage::Format_ARGB32_Premultiplied); image.fill(Qt::transparent);
        QPainter painter(&image);
        allFrames = logo.paint(painter,QRectF(0,0,32,32),(i*1000+29)/30) && allFrames;
    }
    check(allFrames,"all restored vector frames decode");
    check(firstLogoFrame.pixelColor(210,210).alpha()>0 && firstLogoFrame.pixelColor(0,0).alpha()==0,
          "logo background is transparent");
    check(renderLogo(0,840).pixelColor(420,420).alpha()>0,"restored logo renders at high DPI");
    if (!captures.isEmpty()) renderLogo(0,840).save(captures+"/restored-logo.png");
    StudioCanvas wheel; wheel.setProperty("brandMark",true); wheel.setProperty("activityIndicator",true);
    wheel.resize(210,210); wheel.show(); wheel.activateWindow(); pump();
    for(auto activity:{StudioCanvas::Training,StudioCanvas::Chat}) {
        wheel.setActivity(activity); wheel.setMotionEnabled(true);
        auto image=wheel.grab().toImage(); pump(180); check(image!=wheel.grab().toImage(),"activity wheel animates");
        wheel.setMotionEnabled(false); image=wheel.grab().toImage(); pump(180);
        check(image==wheel.grab().toImage(),"reduced motion wheel stays still");
    }
    wheel.setActivity(StudioCanvas::Idle); wheel.setMotionEnabled(true);
    auto image=wheel.grab().toImage(); pump(180); check(image==wheel.grab().toImage(),"idle training wheel stays still");
    capture(&wheel,"konark-wheel"); wheel.hide();
    if(!captures.isEmpty()) {
        QSvgGenerator svg; svg.setFileName(captures+"/konark-wheel.svg"); svg.setSize(QSize(216,216)); svg.setViewBox(QRect(0,0,216,216));
        svg.setTitle("Magnite · Konark-inspired wheel"); QPainter painter(&svg);
        BrandMark::paint(painter,QRectF(0,0,216,216),QColor(Theme::accentPrimary()));
    }
    {
        using Ids=QList<ChatTree::NodeId>;
        ChatTree tree;
        check(tree.isEmpty() && tree.activePath().isEmpty() && tree.messages().isEmpty() && tree.lastOnPath()==ChatTree::kRoot,"chat tree: an empty tree has an empty path and no messages");
        const auto q1=tree.addChild(ChatTree::kRoot,"user","q1"); const auto a1=tree.addChild(q1,"assistant","a1");
        const auto q2=tree.addChild(a1,"user","q2"); const auto a2=tree.addChild(q2,"assistant","a2");
        {
            const auto msgs=tree.messages();
            check(!tree.isEmpty() && tree.activePath()==Ids({q1,a1,q2,a2}) && msgs.size()==4 && msgs.at(0).value("role").toString()=="user" && msgs.at(0).value("content").toString()=="q1" &&
                  msgs.at(3).value("role").toString()=="assistant" && msgs.at(3).value("content").toString()=="a2" && tree.lastOnPath()==a2 && tree.pathIndexOf(q2)==2 &&
                  tree.parentOf(a1)==q1 && tree.parentOf(q1)==ChatTree::kRoot && tree.role(a1)=="assistant" && tree.content(q2)=="q2",
                  "chat tree: messages added in turn form the path in order");
            check(tree.messages(2).size()==2 && tree.messages(2).at(1).value("content").toString()=="a1" && tree.messages(0).isEmpty() && tree.messages(99).size()==4,
                  "chat tree: messages(pathCount) returns only the leading messages");
        }
        const auto q2b=tree.addChild(a1,"user","q2 edited");
        check(tree.activePath()==Ids({q1,a1,q2b}) && tree.versionCount(q2b)==2 && tree.versionIndex(q2b)==1 && tree.versionIndex(q2)==0 &&
              tree.versionsOf(q2)==Ids({q2,q2b}) && tree.pathIndexOf(q2)==-1 && tree.messages().size()==3 && tree.versionCount(q1)==1 && tree.versionIndex(q1)==0,
              "chat tree: a sibling becomes the newest, active version and counts n of n");
        const auto q2c=tree.addChild(a1,"user","q2 again");
        check(tree.versionCount(q2c)==3 && tree.versionIndex(q2c)==2 && tree.versionIndex(q2)==0,"chat tree: a second edit of the same message counts 3 of 3");
        tree.activate(q2);
        check(tree.activePath()==Ids({q1,a1,q2,a2}) && tree.versionIndex(q2)==0,"chat tree: activating an older version restores its whole continuation");
        const auto q1b=tree.addChild(ChatTree::kRoot,"user","q1 edited");
        check(tree.activePath()==Ids({q1b}) && tree.parentOf(q1b)==ChatTree::kRoot && tree.versionCount(q1)==2 && tree.versionIndex(q1b)==1,"chat tree: editing the first message branches from the root");
        tree.activate(q1);
        check(tree.activePath()==Ids({q1,a1,q2,a2}),"chat tree: switching the first message back restores the whole earlier conversation");
        const auto a2c=tree.addChild(q2,"assistant","a2 retried");
        const auto a2b=tree.addChild(q2b,"assistant","a2 for edit");
        tree.activate(q2b);
        check(tree.activePath()==Ids({q1,a1,q2b,a2b}) && tree.versionCount(a2c)==2 && tree.versionsOf(a2b)==Ids({a2b}) && tree.versionCount(a2b)==1,
              "chat tree: an edit inside an older version branches again");
        tree.activate(q2);
        check(tree.activePath()==Ids({q1,a1,q2,a2c}) && tree.versionsOf(a2c)==Ids({a2,a2c}),"chat tree: each version remembers its own latest reply");

        ChatTree t2;
        const auto u1=t2.addChild(ChatTree::kRoot,"user","u1"); const auto r1=t2.addChild(u1,"assistant","r1");
        const auto u2=t2.addChild(r1,"user","u2"); const auto r2=t2.addChild(u2,"assistant","r2"); const auto u3=t2.addChild(r2,"user","u3");
        check(t2.compaction().covered==0 && t2.compaction().summary.isEmpty(),"chat tree: no snapshot means no compaction");
        t2.setCompaction(u2,{"S0",1}); t2.setCompaction(u3,{"S",2});
        check(t2.compaction().summary=="S" && t2.compaction().covered==2,"chat tree: compaction is the last snapshot on the path");
        check(t2.compaction(4).summary=="S0" && t2.compaction(4).covered==1 && t2.compaction(3).summary=="S0" && t2.compaction(2).covered==0,
              "chat tree: compaction(pathCount) ignores nodes at or after pathCount");
        t2.addNote(u3,"Context compacted");
        check(t2.notes(u3)==QStringList({"Context compacted"}) && t2.notes(u2).isEmpty(),"chat tree: notes stay with their node");
        const auto u3b=t2.addChild(r2,"user","u3 edited");
        check(t2.compaction().summary=="S0" && t2.compaction().covered==1 && t2.notes(u3b).isEmpty(),"chat tree: a snapshot on a node that left the path no longer applies");
        t2.activate(u3);
        check(t2.compaction().summary=="S" && t2.compaction().covered==2 && t2.notes(u3)==QStringList({"Context compacted"}),"chat tree: switching back restores the snapshot and the notes");

        t2.clear();
        check(t2.isEmpty() && t2.activePath().isEmpty() && t2.compaction().covered==0 && t2.addChild(ChatTree::kRoot,"user","fresh")==1,"chat tree: clear resets everything");

        // JSON round-trip: the whole tree, including versions that are not on screen, comes back unchanged.
        {
            ChatTree c; // compacted conversation with an edited first message, an edited reply branch and a retried reply
            const auto c1=c.addChild(ChatTree::kRoot,"user","c1 é世 \"quoted\"\nline2"); const auto d1=c.addChild(c1,"assistant","d1");
            const auto c2=c.addChild(d1,"user","c2"); const auto d2=c.addChild(c2,"assistant","d2"); const auto c3=c.addChild(d2,"user","c3");
            c.setCompaction(c3,{"summary of c1..d1",2}); c.addNote(c3,"Context compacted"); c.addNote(c3,"second note");
            c.addChild(c2,"assistant","d2 retried"); c.addChild(d1,"user","c2 edited"); c.addChild(ChatTree::kRoot,"user","c1 edited");
            c.activate(c1); c.activate(c2); // a non-trivial active choice: older versions active, newer ones parked
            const QJsonObject json=c.toJson();
            const auto back=ChatTree::fromJson(json);
            check(back.has_value() && back->toJson()==json,"chat tree json: a reloaded tree writes exactly the same json");
            if (back) {
                bool same=back->activePath()==c.activePath() && back->lastOnPath()==c.lastOnPath() && back->messages()==c.messages() &&
                          back->compaction().summary==c.compaction().summary && back->compaction().covered==c.compaction().covered;
                for (ChatTree::NodeId id=1; id<=12; ++id)
                    same &= back->role(id)==c.role(id) && back->content(id)==c.content(id) && back->parentOf(id)==c.parentOf(id) &&
                            back->versionsOf(id)==c.versionsOf(id) && back->versionIndex(id)==c.versionIndex(id) && back->notes(id)==c.notes(id);
                check(same,"chat tree json: path, messages, versions, notes and compaction match after a reload");
                ChatTree reloaded=*back;
                c.activate(d2); reloaded.activate(d2);
                check(reloaded.activePath()==c.activePath() && reloaded.messages()==c.messages() && reloaded.compaction().covered==c.compaction().covered && reloaded.compaction().covered==2,
                      "chat tree json: the request a reloaded conversation would send equals the original's, after switching versions too");
                reloaded.activate(ChatTree::NodeId(8)); c.activate(ChatTree::NodeId(8)); // the edited first message: another branch
                check(reloaded.messages()==c.messages() && reloaded.compaction().covered==0,"chat tree json: a parked first-message version comes back with its own continuation");
                check(reloaded.addChild(reloaded.lastOnPath(),"assistant","after reload")==9,"chat tree json: new messages continue the ids after a reload");
            }
            ChatTree empty;
            const auto emptyBack=ChatTree::fromJson(empty.toJson());
            check(emptyBack.has_value() && emptyBack->isEmpty() && emptyBack->activePath().isEmpty(),"chat tree json: an empty tree round-trips");

            ChatTree g; const auto gq=g.addChild(ChatTree::kRoot,"user","hi"); const auto gr=g.addChild(gq,"assistant","yo");
            g.addNote(gq,"n"); g.setCompaction(gr,{"S",1});
            const QJsonObject good=g.toJson();
            check(ChatTree::fromJson(good).has_value(),"chat tree json: the small good tree is accepted");
            auto withNode=[&good](int index,const QString &name,const QJsonValue &value) {
                QJsonObject o=good; QJsonArray nodes=o.value("nodes").toArray(); QJsonObject n=nodes.at(index).toObject();
                n.insert(name,value); nodes.replace(index,n); o.insert("nodes",nodes); return o;
            };
            auto withTop=[&good](const QString &name,const QJsonValue &value) { QJsonObject o=good; o.insert(name,value); return o; };
            auto rejects=[&check](const QJsonObject &o,const QString &why) { check(!ChatTree::fromJson(o).has_value(),"chat tree json: rejects "+why); };
            rejects(withNode(1,"parent",99),"a parent id out of range");
            rejects(withNode(1,"parent",0),"a child whose parent field disagrees with its parent's child list");
            rejects(withNode(0,"children",QJsonArray{2,2}),"a child listed twice");
            rejects(withNode(0,"children",QJsonArray{1}),"a node that is its own child");
            rejects(withNode(0,"activeChild",5),"an active child that is not one of the children");
            rejects(withNode(0,"activeChild",0),"a node with children but no active child");
            rejects(withTop("rootActive",7),"a root active child that is not a root child");
            rejects(withTop("rootChildren",QJsonArray()),"nodes that cannot be reached from the root");
            rejects(withTop("rootChildren",QJsonArray{1,2}),"a root child that is not parented by the root");
            rejects(withNode(0,"role","robot"),"an unknown role");
            rejects(withNode(0,"content",5),"a content that is not text");
            rejects(withNode(0,"notes",QJsonArray{1}),"a note that is not text");
            rejects(withNode(1,"compaction",QJsonObject{{"summary","x"},{"covered",-1}}),"a negative covered count");
            rejects(withNode(1,"compaction",QJsonObject{{"summary","x"},{"covered",5}}),"a covered count larger than the conversation up to that message");
            rejects(withNode(0,"id",9),"a node whose id is not its position");
            rejects(withTop("nodes","nope"),"nodes of the wrong type");
            rejects(QJsonObject(),"an object with nothing in it");
            QJsonObject missing=good; missing.remove("nodes"); rejects(missing,"a missing nodes list");
            QJsonObject missingRoot=good; missingRoot.remove("rootChildren"); rejects(missingRoot,"missing rootChildren");
        }
    }
    {
        // ChatStore at scale: how long does launching with a big history take? (report #13, measured not assumed)
        QTemporaryDir tmp; const QString dir=tmp.path()+"/chats";
        {
            ChatStore seed(dir); const int chats=2000;
            for(int i=0;i<chats;++i) {
                ChatTree t; ChatTree::NodeId at=ChatTree::kRoot;
                for(int m=0;m<3;++m) { at=t.addChild(at,"user",QString("question %1 of chat %2 — a few more words so the file has a realistic size").arg(m).arg(i)); at=t.addChild(at,"assistant",QString("answer %1 ").arg(m).repeated(40)); }
                seed.save(seed.create(),t);
            }
        }
        QElapsedTimer timer; timer.start();
        ChatStore cold(dir);   // first launch with this many chats: every file is parsed and the index is written
        const qint64 coldMs=timer.elapsed();
        timer.restart();
        ChatStore warm(dir);   // the next launch: titles and dates come from the index
        const qint64 warmMs=timer.elapsed();
        fprintf(stderr,"[ui-check] chat store: 2000 chats listed in %lld ms on the first launch and %lld ms on the next\n",static_cast<long long>(coldMs),static_cast<long long>(warmMs));
        check(cold.list().size()==2000 && warm.list().size()==2000 && warm.list().first().id==cold.list().first().id,"chat store: 2000 saved chats are all listed, in the same order, after a relaunch");
        // Keep timings diagnostic: scheduling and filesystem caches can change the ratio on CI.
    }
    {
        // ChatStore: damaged chats are reported and never touched; a sibling index keeps launch cheap and heals itself.
        QTemporaryDir tmp; const QString dir=tmp.path()+"/chats"; QDir().mkpath(dir);
        auto raw=[&dir](const QString &id) { QFile f(dir+"/"+id+".json"); (void)f.open(QIODevice::ReadOnly); return f.readAll(); };
        auto writeRaw=[&dir](const QString &id,const QByteArray &bytes) { QFile f(dir+"/"+id+".json"); (void)f.open(QIODevice::WriteOnly|QIODevice::Truncate); f.write(bytes); };
        QStringList good;
        {
            ChatStore seed(dir);
            for(int i=0;i<5;++i) { const QString id=seed.create(); ChatTree t; t.addChild(ChatTree::kRoot,"user",QString("chat %1").arg(i)); seed.save(id,t); good<<id; }
        }
        const QString truncated=QUuid::createUuid().toString(QUuid::WithoutBraces), garbage=QUuid::createUuid().toString(QUuid::WithoutBraces), newer=QUuid::createUuid().toString(QUuid::WithoutBraces);
        writeRaw(truncated,"{\"version\":1,\"id\":"); writeRaw(garbage,"this is not json"); writeRaw(newer,"{\"version\":999}");
        { QFile notes(dir+"/notes.json"); (void)notes.open(QIODevice::WriteOnly); notes.write("not a chat"); }
        const QByteArray before1=raw(truncated), before2=raw(garbage), before3=raw(newer);
        QStringList damaged={truncated,garbage,newer}; damaged.sort();
        {
            ChatStore store(dir);
            check(store.list().size()==5 && store.unreadableIds()==damaged,"chat store: damaged chats are counted, healthy ones listed, and a non-chat json file is ignored");
            check(raw(truncated)==before1 && raw(garbage)==before2 && raw(newer)==before3 && QFile::exists(dir+"/notes.json"),"chat store: damaged files are left exactly as they were");
        }
        check(QFile::exists(dir+".index") && !QFile::exists(dir+"/index.json"),"chat store: the launch index lives beside the chats folder, not inside it");
        {
            // Same size and modification time: the index is trusted, the file is not parsed again.
            const QString victim=good.first(); const QByteArray original=raw(victim);
            const QFileInfo info(dir+"/"+victim+".json"); const QDateTime stampBefore=info.lastModified();
            writeRaw(victim,QByteArray(original.size(),'x'));
            { QFile f(dir+"/"+victim+".json"); (void)f.open(QIODevice::ReadWrite); f.setFileTime(stampBefore,QFileDevice::FileModificationTime); }
            ChatStore cached(dir);
            check(cached.list().size()==5 && cached.unreadableIds()==damaged,"chat store: an unchanged file (same size and time) is taken from the index, not re-read");
            // A changed file is re-read: the damage shows up.
            writeRaw(victim,QByteArray("changed on disk and damaged"));
            ChatStore healed(dir);
            check(healed.list().size()==4 && healed.unreadableIds().contains(victim),"chat store: a file that changed since the index was written is read again");
            writeRaw(victim,original);
            ChatStore repaired(dir);
            check(repaired.list().size()==5 && repaired.unreadableIds()==damaged,"chat store: repairing the file brings the chat back");
        }
        {
            // A read that fails only for a moment (a sync client or antivirus holding the file) is not damage and must not be remembered as damage.
            QString held; { ChatStore s(dir); held=s.create(); ChatTree t; t.addChild(ChatTree::kRoot,"user","a chat on a synced folder"); s.save(held,t); }
            const QString path=dir+"/"+held+".json";
#ifdef Q_OS_WIN
            // QFile permissions cannot deny read access on Windows; hold the file without sharing instead.
            const HANDLE heldFile=CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),GENERIC_READ,0,nullptr,
                                               OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
            check(heldFile!=INVALID_HANDLE_VALUE,"chat store: the fixture exclusively locks its chat file");
#else
            const auto original=QFile::permissions(path);
            check(QFile::setPermissions(path,QFileDevice::Permissions()),"chat store: the fixture removes read permissions");
#endif
            ChatStore during(dir);
            check(during.unreadableIds().contains(held) && during.list().size()==5,"chat store: a file that cannot be opened is reported while it is locked");
#ifdef Q_OS_WIN
            if (heldFile!=INVALID_HANDLE_VALUE) CloseHandle(heldFile);
#else
            check(QFile::setPermissions(path,original),"chat store: the fixture restores read permissions");
#endif
            ChatStore after(dir);
            check(after.list().size()==6 && after.unreadableIds()==damaged,"chat store: once the file can be opened again the chat is back (a failed read is not cached as damage)");
        }
        {
            { QFile f(dir+".index"); (void)f.open(QIODevice::WriteOnly|QIODevice::Truncate); f.write("garbage, not json"); }
            ChatStore rebuilt(dir);
            check(rebuilt.list().size()==6 && rebuilt.unreadableIds()==damaged,"chat store: a damaged index is ignored and rebuilt");
            QFile::remove(dir+"/"+good.at(1)+".json");
            ChatStore afterDelete(dir);
            check(afterDelete.list().size()==5 && !afterDelete.unreadableIds().contains(good.at(1)),"chat store: a chat deleted outside the app drops out of the list");
        }
        {
            ChatHistoryList history; ChatStore store(dir);
            history.setUnreadableCount(store.unreadableIds().size());
            auto *notice=history.findChild<QLabel *>("historyNotice");
            check(notice && !notice->isHidden() && notice->text()=="3 chats could not be read","sidebar: a visible notice counts the chats that could not be read");
            history.setUnreadableCount(1); check(notice && notice->text()=="1 chat could not be read","sidebar: the notice is singular for one chat");
            history.setUnreadableCount(0); check(notice && notice->isHidden(),"sidebar: no notice when every chat is readable");
        }
    }
    {
        // ChatStore: one json file per chat, atomic writes, bad files skipped and never touched.
        const bool hadHome=qEnvironmentVariableIsSet("MAGNITE_HOME");
        const QByteArray savedHome=qgetenv("MAGNITE_HOME");
        QSettings storageSettings;
        const QVariant savedDir=storageSettings.value("storage/dataDir");
        qunsetenv("MAGNITE_HOME"); storageSettings.remove("storage/dataDir");
#ifdef Q_OS_WIN
        QString expectedHome=qEnvironmentVariable("APPDATA");
        if (expectedHome.isEmpty()) expectedHome=QDir::homePath()+"/.magnite";
        expectedHome+="/Magnite";
#else
        const QString expectedHome=QDir::homePath()+"/.magnite";
#endif
        check(ChatStore::defaultDir()==QFileInfo(expectedHome).absoluteFilePath()+"/chats","saved chats use the platform backend data home");
        storageSettings.setValue("storage/dataDir","settings-chats-home");
        check(ChatStore::defaultDir()==QFileInfo("settings-chats-home").absoluteFilePath()+"/chats","saved chats respect the configured data directory");
        qputenv("MAGNITE_HOME","env-chats-home");
        check(ChatStore::defaultDir()==QFileInfo("env-chats-home").absoluteFilePath()+"/chats","saved chats prefer MAGNITE_HOME over saved settings");
        if (hadHome) qputenv("MAGNITE_HOME",savedHome); else qunsetenv("MAGNITE_HOME");
        if (savedDir.isValid()) storageSettings.setValue("storage/dataDir",savedDir); else storageSettings.remove("storage/dataDir");
        QTemporaryDir tmp; const QString dir=tmp.path()+"/chats";
        auto makeTree=[](const QString &question,const QString &answer) { ChatTree t; const auto q=t.addChild(ChatTree::kRoot,"user",question); if(!answer.isEmpty()) t.addChild(q,"assistant",answer); return t; };
        auto files=[&dir]() { return QDir(dir).entryList(QDir::Files|QDir::NoDotAndDotDot,QDir::Name); };
        auto ids=[](const QList<ChatSummary> &rows) { QStringList out; for(const auto &r:rows) out<<r.id; return out; };
        auto loneSurrogate=[](const QString &text) {
            for(int i=0;i<text.size();++i) { if(text.at(i).isHighSurrogate()) { if(i+1>=text.size()||!text.at(i+1).isLowSurrogate()) return true; ++i; } else if(text.at(i).isLowSurrogate()) return true; }
            return false;
        };
        int changes=0;
        ChatStore store(dir);
        QObject::connect(&store,&ChatStore::changed,[&changes]() { ++changes; });
        check(store.list().isEmpty() && !QDir(dir).exists(),"chat store: a new store on a fresh folder is empty and creates nothing yet");
        check(ChatStore::validId("0b6c3a52-9d0e-4f1c-8a77-0123456789ab") && !ChatStore::validId("") && !ChatStore::validId("../x") && !ChatStore::validId("a/b") &&
              !ChatStore::validId("0B6C3A52-9D0E-4F1C-8A77-0123456789AB") && !ChatStore::validId("0b6c3a52-9d0e-4f1c-8a77-0123456789a") && !ChatStore::validId("0b6c3a52-9d0e-4f1c-8a77-0123456789ab.json"),
              "chat store: only real lowercase uuids are valid ids");
        const QString idA=store.create();
        check(ChatStore::validId(idA) && idA!=store.create() && store.list().isEmpty() && !QDir(dir).exists() && changes==0,"chat store: create gives a fresh valid id and writes nothing");
        const ChatTree treeA=makeTree("How do I join two tables?","Use JOIN.");
        check(store.save(idA,treeA) && files()==QStringList({idA+".json"}) && changes==1,"chat store: saving writes exactly one file and announces the change");
        check(store.list().size()==1 && store.list().at(0).id==idA && store.list().at(0).title=="How do I join two tables?" && !store.list().at(0).customTitle && store.list().at(0).created.isValid() && store.list().at(0).updated.isValid(),
              "chat store: the saved chat is listed with a title from its first message");
        const auto loadedA=store.load(idA);
        check(loadedA.has_value() && loadedA->toJson()==treeA.toJson(),"chat store: a saved chat loads back identical");
        const QString idB=store.create(); store.save(idB,makeTree("Second chat",""));
        check(ids(store.list())==QStringList({idB,idA}),"chat store: the chat saved most recently is listed first");
        ChatTree longer=treeA; longer.addChild(longer.lastOnPath(),"user","and left joins?");
        const QDateTime createdA=store.list().at(1).created;
        store.save(idA,longer);
        check(ids(store.list())==QStringList({idA,idB}) && store.list().at(0).created==createdA && store.list().at(0).updated>store.list().at(1).updated,"chat store: saving again moves the chat to the top and keeps its creation time");
        changes=0;
        check(store.rename(idB,"  My renamed chat  ") && changes==1 && ids(store.list())==QStringList({idA,idB}),"chat store: renaming changes the title but not the order");
        {
            const auto row=store.list().at(1);
            check(row.title=="My renamed chat" && row.customTitle,"chat store: a renamed chat is trimmed and marked custom");
        }
        ChatTree moreB=makeTree("Second chat","reply"); store.save(idB,moreB);
        check(store.list().at(0).id==idB && store.list().at(0).title=="My renamed chat","chat store: a renamed chat keeps its name when saved again");
        check(!store.rename(idB,"   ") && !store.rename(idB,"") && !store.rename("not-an-id","x") && !store.rename("0b6c3a52-9d0e-4f1c-8a77-0123456789ab","x") && store.list().at(0).title=="My renamed chat",
              "chat store: an empty title, a bad id or an unknown chat cannot rename");
        {   // pinning
            const auto order=ids(store.list()); changes=0;
            check(!store.list().at(0).pinned && !store.list().at(1).pinned,"chat store: chats start unpinned, including files written before pinning existed");
            check(store.setPinned(idA,true) && changes==1 && ids(store.list())==order && store.list().at(order.indexOf(idA)).pinned,"chat store: pinning keeps the order and marks the chat");
            store.save(idA,makeTree("First chat","reply again"));
            bool stillPinned=false; for(const auto &r:store.list()) if(r.id==idA) stillPinned=r.pinned;
            check(stillPinned,"chat store: saving a pinned chat again keeps it pinned");
            { ChatStore reopened(dir); bool pinnedAfter=false,otherPinned=false; for(const auto &r:reopened.list()){ if(r.id==idA) pinnedAfter=r.pinned; else otherPinned|=r.pinned; }
              check(pinnedAfter && !otherPinned,"chat store: a pin survives a restart"); }
            check(store.setPinned(idA,false) && !store.list().at(0).pinned && !store.list().at(1).pinned,"chat store: unpinning clears the mark");
            check(!store.setPinned("not-an-id",true) && !store.setPinned("0b6c3a52-9d0e-4f1c-8a77-0123456789ab",true),"chat store: a bad id or unknown chat cannot be pinned");
        }
        check(!store.remove("0b6c3a52-9d0e-4f1c-8a77-0123456789ab") && !store.remove("../x"),"chat store: removing an unknown or invalid id does nothing");
        {
            ChatStore again(dir);
            check(ids(again.list())==ids(store.list()) && again.list().at(0).title==store.list().at(0).title && again.list().at(0).updated==store.list().at(0).updated && again.list().at(1).created==store.list().at(1).created,
                  "chat store: a new store on the same folder lists the same chats in the same order");
        }
        check(files().size()==2 && files().filter(QRegularExpression("\\.json$")).size()==2,"chat store: no temporary files are left behind");

        // titles
        check(ChatStore::titleFor(ChatTree())=="New chat" && ChatStore::titleFor(makeTree("   \n\t ",""))=="New chat","chat store: an empty chat or a blank first message is titled New chat");
        check(ChatStore::titleFor(makeTree("a\n\nb\t\tc   d",""))=="a b c d","chat store: line breaks and runs of spaces collapse in a title");
        check(ChatStore::titleFor(makeTree(QString(40,'x'),""))==QString(40,'x') && ChatStore::titleFor(makeTree(QString(100,'y'),""))==QString(40,'y')+QString::fromUtf8("\u2026"),"chat store: a title is cut to 40 characters plus an ellipsis only when longer");
        {
            QString emoji; for(int i=0;i<100;++i) emoji+=QString::fromUtf8("\U0001F600");
            const QString cut=ChatStore::titleFor(makeTree(emoji,""));
            check(!loneSurrogate(cut) && cut.endsWith(QString::fromUtf8("\u2026")) && cut.size()<=41,"chat store: a long title of non-ASCII characters is never cut inside a character");
            check(ChatStore::titleFor(makeTree("Caf\u00e9 \u4e16\u754c \"quoted\"",""))=="Caf\u00e9 \u4e16\u754c \"quoted\"","chat store: accents, CJK and quotes survive in a title");
        }
        {
            ChatTree edited=makeTree("original first message","r"); edited.addChild(ChatTree::kRoot,"user","edited first message");
            check(ChatStore::titleFor(edited)=="original first message","chat store: the title comes from the first version of the first message");
        }

        // removal
        check(store.remove(idA) && !files().contains(idA+".json") && ids(store.list())==QStringList({idB}) && !store.load(idA).has_value(),"chat store: removing a chat deletes its file and its row");

        // bad files
        {
            const QString good=store.create(); store.save(good,makeTree("good chat","ok"));
            auto write=[&dir,&check](const QString &name,const QByteArray &bytes) { QFile f(dir+"/"+name); check(f.open(QIODevice::WriteOnly),"open chat-store fixture"); f.write(bytes); };
            const QString idJunk="11111111-1111-4111-8111-111111111111", idEmpty="22222222-2222-4222-8222-222222222222", idNewer="33333333-3333-4333-8333-333333333333",
                          idMismatch="44444444-4444-4444-8444-444444444444", idBroken="55555555-5555-4555-8555-555555555555";
            write("garbage.json","not json at all"); write(idJunk+".json","{ truncated"); write(idEmpty+".json","");
            QJsonObject newer; { QFile f(dir+"/"+good+".json"); check(f.open(QIODevice::ReadOnly),"read chat-store fixture"); newer=QJsonDocument::fromJson(f.readAll()).object(); }
            QJsonObject n2=newer; n2["version"]=99; n2["id"]=idNewer; write(idNewer+".json",QJsonDocument(n2).toJson());
            QJsonObject n3=newer; n3["id"]="66666666-6666-4666-8666-666666666666"; write(idMismatch+".json",QJsonDocument(n3).toJson());
            QJsonObject n4=newer; n4["id"]=idBroken; QJsonObject tree=n4["tree"].toObject(); tree["rootActive"]=42; n4["tree"]=tree; write(idBroken+".json",QJsonDocument(n4).toJson());
            const int before=files().size();
            ChatStore withBad(dir);
            const QStringList listed=ids(withBad.list());
            check(listed.contains(good) && listed.contains(idB) && listed.size()==2,"chat store: unreadable, empty, newer-version, mismatched and broken files are left out of the list");
            check(!withBad.load(idJunk) && !withBad.load(idEmpty) && !withBad.load(idNewer) && !withBad.load(idMismatch) && !withBad.load(idBroken) && withBad.load(good).has_value(),"chat store: loading a bad file gives nothing, loading a good one still works");
            check(files().size()==before && files().contains("garbage.json") && files().contains(idJunk+".json") && files().contains(idEmpty+".json") && files().contains(idNewer+".json"),"chat store: bad files stay on disk untouched");
            check(withBad.save(good,makeTree("good chat","ok again")) && withBad.rename(good,"still works"),"chat store: saving and renaming still work next to bad files");
            for(const auto &name:{"garbage.json"}) QFile::remove(dir+"/"+name);
            for(const auto &id:{idJunk,idEmpty,idNewer,idMismatch,idBroken}) QFile::remove(dir+"/"+id+".json");
        }

        // failures
        {
            QFile blocker(tmp.path()+"/blocker"); check(blocker.open(QIODevice::WriteOnly),"open blocked-store fixture"); blocker.write("x"); blocker.close();
            ChatStore blocked(tmp.path()+"/blocker/chats");
            check(!blocked.save(blocked.create(),makeTree("x","y")) && !blocked.lastError().isEmpty() && blocked.list().isEmpty(),"chat store: a folder that cannot be created fails the save with a message");
            const QString keep=ids(store.list()).first();
            const auto before=store.load(keep);
            check(QDir().rename(dir,dir+".saved"),"preserve the store before blocking writes");
            QFile storageBlocker(dir);
            check(storageBlocker.open(QIODevice::WriteOnly),"block the store directory with a file");
            storageBlocker.close();
            const bool saved=store.save(keep,makeTree("changed","changed"));
            const QString error=store.lastError();
            check(storageBlocker.remove() && QDir().rename(dir+".saved",dir),"restore the store after the failed save");
            const auto after=store.load(keep);
            check(!saved && !error.isEmpty() && before.has_value() && after.has_value() && before->toJson()==after->toJson(),"chat store: a failed save reports an error and leaves the previous file intact");
        }
    }
    {
        // Greeting: time-of-day wording and the stored name.
        QSettings().remove("profile/name"); QSettings().remove("profile/nameAsked");
        const QStringList morning=Greeting::variants(5,"Archit");
        check(morning.size()==3 && morning.at(0)=="Good morning, Archit" && morning.at(1)=="Morning, Archit" && morning.at(2)=="Rise and shine, Archit","greeting: the morning wordings use the name");
        check(Greeting::variants(14,"Archit")==QStringList({"Good afternoon, Archit","Afternoon, Archit","Hope your day is going well, Archit"}),"greeting: the afternoon wordings");
        check(Greeting::variants(19,"Archit")==QStringList({"Good evening, Archit","Evening, Archit","Winding down, Archit?"}),"greeting: the evening wordings");
        check(Greeting::variants(23,"Archit")==QStringList({"Up late, Archit?","Burning the midnight oil, Archit?","Still up, Archit?"}),"greeting: the late-night wordings, ending in a question");
        const QMap<int,QString> bands={{0,"Up late"},{3,"Up late"},{4,"Up late"},{5,"Good morning"},{11,"Good morning"},{12,"Good afternoon"},{16,"Good afternoon"},{17,"Good evening"},{21,"Good evening"},{22,"Up late"},{23,"Up late"}};
        bool edges=true; for(auto it=bands.begin();it!=bands.end();++it) edges&=Greeting::variants(it.key(),"A").at(0).startsWith(it.value());
        check(edges,"greeting: every hour lands in the right band, including 4/5, 11/12, 16/17, 21/22 and midnight");
        check(Greeting::variants(-3,"A").at(0).startsWith("Up late") && Greeting::variants(27,"A").at(0).startsWith("Up late"),"greeting: an hour outside 0-23 does not crash");
        check(Greeting::variants(5,"").at(0)=="Good morning" && Greeting::variants(5,"   ").at(1)=="Morning" && Greeting::variants(5,"").at(2)=="Rise and shine","greeting: without a name the wording drops it");
        check(Greeting::variants(23,"").at(0)=="Up late?" && Greeting::variants(23,"").at(1)=="Burning the midnight oil?" && Greeting::variants(19,"").at(2)=="Winding down?","greeting: without a name the question marks stay");
        {
            const QStringList options=Greeting::variants(5,"A");
            bool never=true; for(int r=0;r<=20;++r) for(const QString &previous:options) never&=Greeting::pick(options,previous,r)!=previous;
            check(never,"greeting: pick never repeats the previous wording");
            check(Greeting::pick({"only"},"only",7)=="only" && Greeting::pick(options,QString(),1)==options.at(1) && Greeting::pick(options,QString(),4)==options.at(1),"greeting: pick uses the random number, and a single option is returned even if repeated");
            check(!Greeting::pick(options,"x",-5).isEmpty() && !Greeting::pick(options,"x",2000000000).isEmpty() && Greeting::pick({}, "x", 3).isEmpty(),"greeting: pick copes with negative, huge and empty input");
        }
        check(Greeting::cleanName("  Ada  ")=="Ada" && Greeting::cleanName("   ").isEmpty() && Greeting::cleanName(QString(60,'n')).size()==40 && Greeting::cleanName("Zo\u00eb \u4e16\u754c")=="Zo\u00eb \u4e16\u754c","greeting: names are trimmed, capped at 40 characters and keep non-ASCII");
        {
            QString emoji; for(int i=0;i<30;++i) emoji+=QString::fromUtf8("\U0001F600");
            const QString cut=Greeting::cleanName(emoji);
            bool lone=false; for(int i=0;i<cut.size();++i) { if(cut.at(i).isHighSurrogate()) { if(i+1>=cut.size()||!cut.at(i+1).isLowSurrogate()) lone=true; ++i; } else if(cut.at(i).isLowSurrogate()) lone=true; }
            check(!lone && cut.size()<=40,"greeting: a long name is never cut inside a character");
        }
        check(Greeting::userName().isEmpty() && !Greeting::nameAsked(),"greeting: no name and not asked before anything is stored");
        Greeting::setUserName("  Archit "); Greeting::setNameAsked(true);
        check(Greeting::userName()=="Archit" && Greeting::nameAsked() && QSettings().value("profile/name").toString()=="Archit","greeting: the name and the asked flag are stored in Settings");
        Greeting::setUserName("   ");
        check(Greeting::userName().isEmpty(),"greeting: a blank name clears it");
        QSettings().remove("profile/name"); QSettings().remove("profile/nameAsked");
        const QString suggestion=Greeting::accountNameSuggestion();
        check(suggestion.isEmpty() || suggestion.at(0).isUpper() || !suggestion.at(0).isLetter(),"greeting: the account name suggestion starts with a capital letter");
    }
    {
        // Sidebar state: the decisions behind the collapsible left menu.
        const QString key=SidebarState::kSettingsKey;
        QSettings().remove(key);
        SidebarState s;
        check(!s.collapsed() && s.width()==SidebarState::kExpandedWidth && s.showLabels() && s.showHistory(true) && !s.showHistory(false) && !s.showNewChatButton(true),"sidebar state: expanded by default");
        s.setCollapsed(true);
        check(s.width()==52 && !s.showLabels() && !s.showHistory(true) && s.showNewChatButton(true) && !s.showNewChatButton(false),"sidebar state: collapsed hides labels and list, offers + only on Playground");
        check(s.toggleTooltip()=="Expand sidebar \u00b7 Ctrl+B","sidebar state: the collapsed toggle offers to expand");
        check(s.toggle()==false && !s.collapsed() && s.toggleTooltip()=="Collapse sidebar \u00b7 Ctrl+B" && s.toggle()==true && s.collapsed(),"sidebar state: toggle returns the new state and flips back and forth");
        check(!SidebarState::load().collapsed(),"sidebar state: nothing stored means expanded");
        SidebarState(true).save();
        check(SidebarState::load().collapsed() && QSettings().value(key).toBool(),"sidebar state: a collapsed choice is stored and loaded");
        SidebarState(false).save();
        check(!SidebarState::load().collapsed(),"sidebar state: an expanded choice is stored and loaded");
        QSettings().setValue(key,"true");
        check(SidebarState::load().collapsed(),"sidebar state: a stored text \"true\" counts as collapsed");
        QSettings().setValue(key,"banana");
        check(!SidebarState::load().collapsed(),"sidebar state: a garbage value counts as expanded");
        QSettings().remove(key);
    }
    {
        // The sidebar widget, expanded: the left menu as the main window used to build it inline.
        const bool wasDark=Theme::isDark();
        QSettings().remove(SidebarState::kSettingsKey);
        const QList<Sidebar::NavItem> items={{"Home","house",0},{"Chat","message-circle",1},{"Models","box",2},{"Training","chart-line",3},{"Blueprints","workflow",4}};
        Sidebar sidebar(items,1);
        QList<int> requested; QObject::connect(&sidebar,&Sidebar::panelRequested,[&](int panel){ requested<<panel; });
        QList<ChatSummary> saved; for (int i=0;i<7;++i) saved.append({QString("00000000-0000-4000-8000-00000000000%1").arg(i),QString("Chat %1").arg(i),false,QDateTime::currentDateTime(),QDateTime::currentDateTime()});
        sidebar.history()->setChats(saved,QString());
        sidebar.resize(SidebarState::kExpandedWidth,680); sidebar.show(); pump();
        auto navButtons=[&]{ QMap<int,QPushButton *> out; for (auto *b : sidebar.findChildren<QPushButton *>("navBtn")) out.insert(b->property("panel").toInt(),b); return out; };
        auto nav=navButtons();
        QStringList tips;
        const QStringList names={"Home","Chat","Models","Training","Blueprints"};
        for(int i=0;i<names.size();++i)tips<<names[i]+" · "+QKeySequence(Qt::CTRL | (Qt::Key_1+i)).toString(QKeySequence::NativeText);
        bool tipsOk=nav.size()==5; for (int i=0;i<5&&tipsOk;++i) tipsOk=nav.contains(i)&&nav[i]->toolTip()==tips[i]&&nav[i]->isCheckable();
        check(tipsOk&&sidebar.width()==SidebarState::kExpandedWidth,"sidebar: five nav buttons with their shortcuts in a 220px column");
        {
            QStringList shown; for (auto *b : sidebar.findChildren<QPushButton *>("navBtn")) shown<<b->text();
            check(shown==names,"sidebar lists the five workspaces: "+shown.join(", "));
            bool retired=false;
            for (auto *label : sidebar.findChildren<QLabel *>())
                retired|=label->text().contains("Your machine. Your models.")||label->text()=="WORKSPACE"||label->text()=="LOCAL STUDIO";
            check(!retired && !sidebar.findChild<QWidget *>("sidebarLocalCard"),"sidebar: no local-workspace card and no WORKSPACE / LOCAL STUDIO labels");
        }
        nav[1]->click();
        check(requested==QList<int>({1}),"sidebar: clicking a button asks for its panel");
        requested.clear(); bool shortcutsOk=true;
        for (int n=1;n<=5;++n) {
            QShortcut *found=nullptr; for (auto *sc : sidebar.findChildren<QShortcut *>()) if (sc->key().toString()==QString("Ctrl+%1").arg(n)) found=sc;
            shortcutsOk&=found!=nullptr; if (found) emit found->activated();
        }
        check(shortcutsOk&&requested==QList<int>({0,1,2,3,4}),"sidebar: Ctrl+1..5 ask for their panels");
        sidebar.setCurrentPanel(1);
        bool onlyChat=true; for (auto it=nav.begin();it!=nav.end();++it) onlyChat&=it.value()->isChecked()==(it.key()==1);
        check(onlyChat&&sidebar.history()->isVisibleTo(&sidebar),"sidebar: the open workspace is checked and Recents shows under the workspaces");
        sidebar.setCurrentPanel(3);
        bool onlyTraining=true; for (auto it=nav.begin();it!=nav.end();++it) onlyTraining&=it.value()->isChecked()==(it.key()==3);
        check(onlyTraining&&sidebar.history()->isVisibleTo(&sidebar),"sidebar: Recents stays visible whichever workspace is open");
        check(!sidebar.findChild<QWidget *>("logoLabel") && !sidebar.findChild<QWidget *>("sidebarToggle") &&
              [&]{ for (auto *w : sidebar.findChildren<QWidget *>()) if (w->accessibleName()=="Magnite Space logo") return false; return true; }(),
              "sidebar: no logo or collapse button of its own (T2: they sit in the title bar)");
        bool iconsOk=true;
        for (bool dark : {true,false}) {
            Theme::setDark(dark); sidebar.refreshIcons();
            iconsOk&=nav[1]->icon().pixmap(18,18).toImage()!=nav[0]->icon().pixmap(18,18).toImage();
            pump();
            capture(&sidebar, dark?"brand-sidebar-dark":"brand-sidebar-light");
        }
        check(iconsOk,"sidebar: the open workspace's icon is tinted differently in both themes");
        {
            // S1: an orange New chat button with a Ctrl N keycap leads the sidebar; Recents has no New conversation row.
            sidebar.setCurrentPanel(1); pump();
            auto *newChat=sidebar.findChild<QPushButton *>("sidebarNewChat");
            auto *cap=newChat ? newChat->findChild<QLabel *>("keycap") : nullptr;
            int asked=0; auto c=QObject::connect(&sidebar,&Sidebar::newChatRequested,[&]{ ++asked; });
            if (newChat) newChat->click();
            QObject::disconnect(c);
            bool first=newChat && newChat->isVisibleTo(&sidebar);
            for (auto *b : nav) first&=newChat && newChat->geometry().bottom()<b->geometry().top();
            auto *listNew=sidebar.history()->findChild<QPushButton *>("historyNew");
            const QString newChatKeys=QKeySequence(QKeySequence::New).toString(QKeySequence::NativeText).replace('+',' ');   // "Ctrl N", "⌘N" on macOS
            check(first && newChat->height()==34 && newChat->text()=="New chat" && newChat->property("primary").toBool() && cap && cap->text()==newChatKeys &&
                  asked==1 && !(listNew && listNew->isVisibleTo(&sidebar)),
                  "S1: an orange New chat button with a Ctrl N keycap sits above the nav and starts a chat; the New conversation row is gone");
            // S2: nav rows at most 30px high.
            bool compact=true; for (auto *b : nav) compact&=b->height()<=30 && b->height()>=26;
            check(compact,QString("S2: nav rows are at most 30px high (%1px)").arg(nav[0]->height()));
            // S3: the open row is filled with surfaceFillActive, its text primary, its icon accent.
            const QImage shot=sidebar.grab().toImage(); const qreal dpr=shot.devicePixelRatio();
            const QRect r=nav[1]->geometry();
            const QColor fill=shot.pixelColor(qRound((r.right()-6)*dpr),qRound(r.center().y()*dpr));
            const QColor want(Theme::surfaceFillActive());
            const QColor ink(Theme::textPrimary()); bool primaryInk=false;
            for (int x=qRound((r.left()+36)*dpr); x<qRound((r.left()+80)*dpr) && !primaryInk; ++x)
                for (int y=qRound(r.top()*dpr); y<qRound(r.bottom()*dpr); ++y) {
                    const QColor c=shot.pixelColor(x,y);
                    if (qAbs(c.red()-ink.red())+qAbs(c.green()-ink.green())+qAbs(c.blue()-ink.blue())<=40) { primaryInk=true; break; }
                }
            check(qAbs(fill.red()-want.red())+qAbs(fill.green()-want.green())+qAbs(fill.blue()-want.blue())<=12 && primaryInk,
                  "S3: the open nav row has a filled background and primary text");
            // S4: counts, right-aligned and muted; Training shows a green dot while a run is live.
            sidebar.setNavCount(2,6,false); sidebar.setNavCount(3,1,true); sidebar.setNavCount(0,0,false); pump();
            auto *models=nav[2]->findChild<QLabel *>("navCount"); auto *training=nav[3]->findChild<QLabel *>("navCount");
            auto *dot=nav[3]->findChild<QLabel *>("navLiveDot"); auto *home=nav[0]->findChild<QLabel *>("navCount");
            check(models && training && dot && models->text()=="6" && training->text()=="1" && dot->isVisibleTo(nav[3]) &&
                  !nav[2]->findChild<QLabel *>("navLiveDot")->isVisibleTo(nav[2]) && !(home && home->isVisibleTo(nav[0])) &&
                  models->palette().color(QPalette::WindowText)==QColor(Theme::textMuted()) &&
                  models->mapTo(nav[2],QPoint(models->width(),0)).x()>=nav[2]->width()-14,
                  "S4: Models 6 and Training \u25cf 1, right-aligned and muted; nothing on Home");
            sidebar.setNavCount(3,0,false); pump();
            check(!training->isVisibleTo(nav[3]) && !dot->isVisibleTo(nav[3]),"S4: no live run hides Training's count");
            // S11: the sidebar's own fill, with a full-height divider at its right edge.
            const QColor back=shot.pixelColor(qRound(4*dpr),qRound((sidebar.height()/2)*dpr));
            const QColor edge=shot.pixelColor(int((sidebar.width()-0.5)*dpr),qRound((sidebar.height()/2)*dpr));
            const QColor side(Theme::sidebarFill()), line(Theme::divider());
            check(qAbs(back.red()-side.red())+qAbs(back.green()-side.green())+qAbs(back.blue()-side.blue())<=6 &&
                  qAbs(edge.red()-line.red())+qAbs(edge.green()-line.green())+qAbs(edge.blue()-line.blue())<=24,
                  "S11: the sidebar uses its own fill with a divider along its right edge");
            if (!captures.isEmpty()) { QDir().mkpath(captures); sidebar.grab().save(QDir(captures).filePath(Theme::isDark()?"sidebar-nav-dark.png":"sidebar-nav-light.png")); }
        }
        sidebar.setCurrentPanel(1); pump();
        auto *profile=sidebar.findChild<QPushButton *>("profileButton");
        auto *hardware=sidebar.findChild<QPushButton *>("sidebarHardware");
        bool fits=profile&&hardware; QList<QWidget *> column; for (int i=0;i<5;++i) column<<nav[i]; column<<sidebar.history();
        if (fits) column<<hardware<<profile;
        for (int i=0;i<column.size()&&fits;++i) {
            fits&=sidebar.rect().contains(column[i]->geometry());
            if (i+1<column.size()) fits&=column[i]->geometry().bottom()<column[i+1]->geometry().top();
        }
        check(fits,"sidebar: everything fits 220x680 with a populated Recents, the hardware meter and the profile, nothing overlapping");
        Theme::setDark(wasDark);
    }
    {
        // Page scrollbars sit at the window's far right, stay draggable and swell on hover.
        QWidget window; window.setStyleSheet(Theme::qss()); window.resize(900,500);
        auto *layout=new QVBoxLayout(&window); layout->setContentsMargins(40,60,120,20);
        auto *area=new QScrollArea(&window); area->setWidgetResizable(true); area->setFrameShape(QFrame::NoFrame);
        auto *body=new QWidget; auto *bodyLayout=new QVBoxLayout(body);
        for (int i=0;i<60;++i) bodyLayout->addWidget(new QLabel(QString("Row %1").arg(i)));
        area->setWidget(body); layout->addWidget(area);
        auto *edge=EdgeScrollBar::attach(area);
        window.show(); pump();
        auto *bar=edge->bar();
        check(EdgeScrollBar::attach(area)==edge,"edge scrollbar: attaching twice reuses one bar");
        check(bar->isVisible()&&bar->parentWidget()==&window&&bar->geometry().right()==window.width()-1&&bar->width()==EdgeScrollBar::kWidth,
              "edge scrollbar: the bar sits on the window's far right edge, outside the page margins");
        check(bar->geometry().top()==area->mapTo(&window,QPoint(0,0)).y()&&bar->height()==area->height(),"edge scrollbar: it spans the scroll area's height");
        check(!area->verticalScrollBar()->isVisible()&&bar->maximum()==area->verticalScrollBar()->maximum()&&bar->maximum()>0,"edge scrollbar: the built-in bar is off and the range matches");
        bar->setValue(bar->maximum()/2); pump();
        check(area->verticalScrollBar()->value()==bar->value()&&area->verticalScrollBar()->value()>0,"edge scrollbar: dragging the bar scrolls the area");
        area->verticalScrollBar()->setValue(0); pump();
        check(bar->value()==0,"edge scrollbar: scrolling the area (wheel, keys) moves the bar");
        window.resize(1100,520); pump();
        check(bar->geometry().right()==window.width()-1,"edge scrollbar: it follows the window's right edge when resized");
        {
            const QPoint at(bar->width()-3,bar->height()-6);
            QMouseEvent press(QEvent::MouseButtonPress,at,bar->mapToGlobal(at),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease,at,bar->mapToGlobal(at),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
            QApplication::sendEvent(bar,&press); QApplication::sendEvent(bar,&release); pump();
        }
        check(bar->value()>0,"edge scrollbar: clicking the track pages the content");
        area->hide(); pump();
        check(!bar->isVisible(),"edge scrollbar: hiding the page hides its bar");
        area->show(); area->verticalScrollBar()->setValue(0); pump();
        {
            const auto handleWidth=[&]() {
                const QImage img=bar->grab().toImage();
                const double ratio=img.devicePixelRatio();
                const int y=int(24*ratio); int count=0;
                for (int x=0;x<img.width();++x) if (qAlpha(img.pixel(x,y))>128) ++count;
                return int(count/ratio+0.5);
            };
            const bool reducedBefore=QSettings().value("appearance/studio3ReducedMotion",false).toBool();
            QSettings().setValue("appearance/studio3ReducedMotion",false);   // the glide is skipped under reduced motion
            const int rest=handleWidth();
            const QPoint at(bar->width()-4,24);
            QEnterEvent enter{QPointF(at), QPointF(at), QPointF(bar->mapToGlobal(at))};
            QApplication::sendEvent(bar,&enter);
            int mid=rest; bool sawBetween=false;
            const bool glides=waitUntil([&]{ const int w=handleWidth(); if (w>rest&&w<8) { sawBetween=true; mid=w; } return w>=8; },800);
            const int hover=handleWidth();
            check(rest>=3&&rest<=5&&hover>=7&&hover<=9,QString("edge scrollbar: the handle is slim at rest and swells on hover (%1px -> %2px)").arg(rest).arg(hover));
            check(glides&&sawBetween,QString("edge scrollbar: the swell glides through in-between widths (saw %1px)").arg(mid));
            QEvent leave(QEvent::Leave); QApplication::sendEvent(bar,&leave);
            check(waitUntil([&]{ return handleWidth()<=rest; },800),"edge scrollbar: the handle glides back to slim when the pointer leaves");
            QSettings().setValue("appearance/studio3ReducedMotion",reducedBefore);
        }
    }
    {
        // The sidebar widget, collapsed into a slim icon strip.
        const bool wasDark=Theme::isDark();
        const QString key=SidebarState::kSettingsKey;
        QSettings().remove(key);
        const QList<Sidebar::NavItem> items={{"Home","house",0},{"Chat","message-circle",1},{"Models","box",2},{"Training","chart-line",3},{"Blueprints","workflow",4}};
        const QStringList labels={"Home","Chat","Models","Training","Blueprints"};
        Sidebar strip(items,1);
        QList<ChatSummary> saved; for (int i=0;i<3;++i) saved.append({QString("00000000-0000-4000-8000-00000000000%1").arg(i),QString("Chat %1").arg(i),false,QDateTime::currentDateTime(),QDateTime::currentDateTime()});
        strip.history()->setChats(saved,QString());
        strip.show(); strip.setCurrentPanel(1); pump();
        int collapsedSignals=0; bool lastCollapsed=false;
        QObject::connect(&strip,&Sidebar::collapsedChanged,[&](bool c){ ++collapsedSignals; lastCollapsed=c; });
        auto nav=[&]{ QMap<int,QPushButton *> out; for (auto *b : strip.findChildren<QPushButton *>("navBtn")) out.insert(b->property("panel").toInt(),b); return out; };
        QPushButton toggleButton; strip.bindToggle(&toggleButton);
        auto *toggle=&toggleButton;
        check(!strip.isCollapsed()&&strip.width()==SidebarState::kExpandedWidth&&toggle->toolTip()=="Collapse sidebar \u00b7 Ctrl+B"&&toggle->accessibleName()=="Collapse sidebar","sidebar: the expanded toggle offers to collapse");
        strip.setCollapsed(true); pump();
        auto buttons=nav();
        bool strippedOk=strip.width()==52&&strip.minimumWidth()==52&&strip.maximumWidth()==52&&buttons.size()==5;
        for (int i=0;i<5&&strippedOk;++i) {
            strippedOk=buttons[i]->text().isEmpty()&&buttons[i]->accessibleName()==labels[i]&&
                       buttons[i]->toolTip()==labels[i];
        }
        check(strippedOk,"sidebar: collapsing makes a 52px icon strip; the labels stay as tooltips and accessible names");
        bool hidden=true;
        auto *stripProfile=strip.findChild<QPushButton *>("profileButton");
        auto *avatar=strip.findChild<QLabel *>("profileAvatar");
        hidden&=!strip.findChild<QWidget *>("sidebarHardware")->isVisibleTo(&strip);
        check(hidden,"sidebar: the strip hides the hardware meter");
        check(stripProfile&&avatar&&avatar->isVisibleTo(&strip)&&!strip.findChild<QLabel *>("profileButtonName")->isVisibleTo(&strip)&&
              strip.rect().contains(stripProfile->geometry()),"sidebar: the collapsed rail keeps the profile avatar");
        {   // Its hover fill is a square with the avatar in the middle, so the highlight is even on every side.
            const QRect box=stripProfile->rect(), face=avatar->geometry();
            check(box.width()==box.height() && face.left()==box.right()-face.right() && face.top()==box.bottom()-face.bottom(),
                  QString("sidebar: the collapsed profile highlight is centred on the avatar (%1x%2, avatar at %3,%4)").arg(box.width()).arg(box.height()).arg(face.x()).arg(face.y()));
        }
        {
            // The collapsed strip keeps its icons at the top instead of spreading them down the column.
            auto firstNav=nav();
            check(firstNav[0]->geometry().top()<=64,"sidebar: collapsed, the icons stay at the top");
        }
        strip.setCurrentPanel(1);
        check(!strip.history()->isVisibleTo(&strip),"sidebar: Recents stays hidden while collapsed even on Chat");
        check(toggle->toolTip()=="Expand sidebar"&&toggle->accessibleName()=="Expand sidebar"&&collapsedSignals==1&&lastCollapsed,"sidebar: the collapsed toggle offers to expand and the change is announced once");
        strip.setCollapsed(false); pump();
        buttons=nav(); bool backOk=strip.width()==SidebarState::kExpandedWidth&&strip.history()->isVisibleTo(&strip);
        for (int i=0;i<5&&backOk;++i) backOk=buttons[i]->text()==labels[i];
        check(backOk,"sidebar: expanding brings back the text and the chat list");
        strip.setCollapsed(true); pump();
        for (bool dark : {true,false}) {
            Theme::setDark(dark); strip.refreshIcons(); pump();
            buttons=nav(); strip.setCurrentPanel(1);
            strip.resize(52,680); pump();
            QList<QWidget *> column; for (int i=0;i<5;++i) column<<buttons[i];
            column<<strip.findChild<QWidget *>("profileButton");
            bool fits=true; for (int i=0;i<column.size();++i) {
                fits&=strip.rect().contains(column[i]->geometry());
                if (i+1<column.size()) fits&=column[i]->geometry().bottom()<column[i+1]->geometry().top();
            }
            check(fits,QString("sidebar: the strip fits 52x680 in %1 mode").arg(dark?"dark":"light"));
            const QImage shot=strip.grab().toImage();
            auto hasAccent=[&](QPushButton *b) {
                const QColor accent(Theme::accentPrimary()); const qreal dpr=shot.devicePixelRatio(); const QRect r=b->geometry();
                for (int x=qRound(r.left()*dpr);x<qRound((r.left()+5)*dpr);++x) for (int y=qRound(r.top()*dpr);y<=qRound(r.bottom()*dpr);++y) {
                    const QColor c=shot.pixelColor(x,y);
                    if (qAbs(c.red()-accent.red())<=12&&qAbs(c.green()-accent.green())<=12&&qAbs(c.blue()-accent.blue())<=12) return true;
                }
                return false;
            };
            check(!hasAccent(buttons[1])&&!hasAccent(buttons[0]),QString("sidebar: active workspace uses its icon without a highlighting border (%1)").arg(dark?"dark":"light"));
            {
                // Icon centring: the ink of an idle button's icon sits in the middle of the button.
                const qreal dpr=shot.devicePixelRatio(); const QRect r=buttons[0]->geometry();
                const QColor back=shot.pixelColor(qRound((r.left()+2)*dpr),qRound((r.top()-4)*dpr));
                int minX=100000,maxX=-1;
                for (int x=qRound((r.left()+4)*dpr);x<qRound((r.right()-2)*dpr);++x) for (int y=qRound((r.top()+4)*dpr);y<qRound((r.bottom()-4)*dpr);++y) {
                    const QColor c=shot.pixelColor(x,y);
                    if (qAbs(c.red()-back.red())+qAbs(c.green()-back.green())+qAbs(c.blue()-back.blue())>90) { minX=qMin(minX,x); maxX=qMax(maxX,x); }
                }
                const qreal inkCentre=(minX+maxX)/2.0/dpr, buttonCentre=r.left()+r.width()/2.0;
                check(maxX>minX&&qAbs(inkCentre-buttonCentre)<=2.5,QString("sidebar: the strip's icons sit in the middle of their buttons (%1)").arg(dark?"dark":"light"));
            }
            check(buttons[1]->icon().pixmap(18,18).toImage()!=buttons[0]->icon().pixmap(18,18).toImage(),QString("sidebar: the strip's icons are re-tinted after a theme switch (%1)").arg(dark?"dark":"light"));
        }
        Theme::setDark(wasDark);
        strip.setCollapsed(false); collapsedSignals=0; QSettings().remove(key);
        toggle->click(); pump();
        check(strip.isCollapsed()&&collapsedSignals==1&&QSettings().value(key).toBool()&&strip.width()==52,"sidebar: clicking the toggle collapses, announces it and stores the choice");
        check(toggle->toolTip()=="Expand sidebar","sidebar: the toggle's tooltip follows the state");
        toggle->click(); pump();
        check(!strip.isCollapsed()&&!QSettings().value(key).toBool()&&strip.width()==SidebarState::kExpandedWidth,"sidebar: clicking again expands and stores the choice");
        QShortcut *ctrlB=nullptr; for (auto *sc : strip.findChildren<QShortcut *>()) if (sc->key().toString()=="Ctrl+B") ctrlB=sc;
        bool ctrlBOk=ctrlB&&ctrlB->context()==Qt::WindowShortcut;
        if (ctrlB) { emit ctrlB->activated(); pump(); ctrlBOk&=strip.isCollapsed(); emit ctrlB->activated(); pump(); ctrlBOk&=!strip.isCollapsed(); }
        check(ctrlBOk,"sidebar: Ctrl+B toggles the sidebar from anywhere in the window");
        QPlainTextEdit box; QKeyEvent override(QEvent::ShortcutOverride,Qt::Key_B,Qt::ControlModifier); override.ignore();
        QApplication::sendEvent(&box,&override);
        check(!override.isAccepted(),"sidebar: the chat box does not swallow Ctrl+B");
        QSettings().setValue(key,true);
        Sidebar saved1(items,1); saved1.show();
        bool startOk=saved1.width()==52&&saved1.isCollapsed();
        for (auto *b : saved1.findChildren<QPushButton *>("navBtn")) startOk&=b->text().isEmpty();
        check(startOk,"sidebar: a stored collapsed choice shows at once, before anything is processed");
        QSettings().setValue(key,"banana");
        Sidebar garbage(items,1); garbage.show();
        check(!garbage.isCollapsed()&&garbage.width()==SidebarState::kExpandedWidth,"sidebar: a garbage stored value starts expanded");
        QSettings().remove(key);
    }
    {
        // The + under Playground, the busy state, focus and the slide.
        const QString key=SidebarState::kSettingsKey, reducedKey="appearance/studio3ReducedMotion";
        QSettings().remove(key); QSettings().remove(reducedKey);
        const QList<Sidebar::NavItem> items={{"Home","house",0},{"Chat","message-circle",1},{"Models","box",2},{"Training","chart-line",3},{"Blueprints","workflow",4}};
        Sidebar bar(items,1);
        bar.setAnimationsEnabled(false);
        QList<ChatSummary> saved; for (int i=0;i<3;++i) saved.append({QString("00000000-0000-4000-8000-00000000000%1").arg(i),QString("Chat %1").arg(i),false,QDateTime::currentDateTime(),QDateTime::currentDateTime()});
        bar.history()->setChats(saved,QString());
        bar.show(); pump();
        auto nav=[&]{ QMap<int,QPushButton *> out; for (auto *b : bar.findChildren<QPushButton *>("navBtn")) out.insert(b->property("panel").toInt(),b); return out; };
        auto *plus=bar.findChild<QPushButton *>("sidebarNewChat");
        bool matrix=plus!=nullptr;
        for (bool collapsed : {false,true}) for (int panel : {1,3}) {
            bar.setCollapsed(collapsed); bar.setCurrentPanel(panel);
            matrix&=plus&&plus->isVisibleTo(&bar);
        }
        check(matrix,"S1: New chat shows expanded and collapsed, on any workspace");
        bar.setCollapsed(true); bar.setCurrentPanel(1); pump();
        auto buttons=nav();
        const QRect pr=plus->geometry(), first=buttons[0]->geometry();
        check(plus->accessibleName()=="New chat"&&plus->text().isEmpty()&&!plus->icon().isNull()&&plus->property("primary").toBool()&&
              pr.bottom()<first.top()&&qAbs(pr.center().x()-bar.width()/2)<=2&&pr.width()<=40,
              "S1: collapsed, New chat is an orange + square, centred above the workspaces");
        // Where the + itself is drawn: the bounds of its strokes, against the middle of the button.
        const auto inkBounds=[](QPushButton *button) {
            const QImage image=button->grab().toImage().convertToFormat(QImage::Format_RGB32);
            const qreal scale=image.devicePixelRatio();
            const QColor ink(Theme::accentText()), fill(Theme::accentPrimary());
            const auto distance=[](const QColor &x,const QColor &y) { return qAbs(x.red()-y.red())+qAbs(x.green()-y.green())+qAbs(x.blue()-y.blue()); };
            const int edge=qRound(4*scale);   // skip the border and the rounded corners
            int left=image.width(), right=-1, top=image.height(), bottom=-1;
            for (int y=edge;y<image.height()-edge;++y) for (int x=edge;x<image.width()-edge;++x) {
                const QColor c=image.pixelColor(x,y);
                if (distance(c,ink)<distance(c,fill)) { left=qMin(left,x); right=qMax(right,x); top=qMin(top,y); bottom=qMax(bottom,y); }
            }
            return right<0 ? QRectF() : QRectF(left/scale,top/scale,(right-left+1)/scale,(bottom-top+1)/scale);
        };
        const QRectF plusInk=inkBounds(plus);
        check(!plusInk.isEmpty()&&qAbs(plusInk.center().x()-plus->width()/2.0)<=1&&qAbs(plusInk.center().y()-plus->height()/2.0)<=1,
              QString("sidebar: collapsed, the + is drawn in the middle of its button (%1,%2 in %3x%4)").arg(plusInk.center().x()).arg(plusInk.center().y()).arg(plus->width()).arg(plus->height()));
        bar.setCollapsed(false); pump();
        const QRectF rowInk=inkBounds(plus);
        check(!rowInk.isEmpty()&&rowInk.left()<=20,"sidebar: expanded again, New chat keeps its + at the left edge");
        bar.setCollapsed(true); pump();
        int asked=0; QObject::connect(&bar,&Sidebar::newChatRequested,[&]{ ++asked; });
        plus->click();
        check(asked==1,"sidebar: the + asks for a new chat");
        bar.setCurrentPanel(1); pump();
        {
            // A dialog's close button takes focus when the dialog opens; that must not fill it.
            // Keyboard focus (Tab) still shows.
            SettingsDetailDialog dialog;
            auto *layout=new QVBoxLayout(&dialog);
            auto *close=Ui::dialogCloseButton(&dialog);
            layout->addWidget(close);
            dialog.resize(120,80); dialog.show(); pump();
            close->clearFocus(); pump();
            const QImage resting=close->grab().toImage();
            close->setFocus(Qt::ActiveWindowFocusReason); pump();
            const QImage opened=close->grab().toImage();
            close->clearFocus(); close->setFocus(Qt::TabFocusReason); pump();
            const QImage tabbed=close->grab().toImage();
            check(close->property("quietFocus").toBool()&&resting==opened,"dialog close: focus from opening the dialog leaves the ✕ unhighlighted");
            check(resting!=tabbed,"dialog close: keyboard focus still highlights the ✕");
            dialog.close();
        }
        auto *listNew=bar.history()->findChild<QPushButton *>("historyNew");
        bar.setBusy(true);
        check(listNew&&!plus->isEnabled()&&!listNew->isEnabled(),"sidebar: busy turns off the + and the list's New chat row together");
        bar.setBusy(false);
        check(plus->isEnabled()&&listNew->isEnabled(),"sidebar: not busy turns both back on");
        bar.setCollapsed(false); bar.setCurrentPanel(1); pump();
        bar.history()->findChild<QListWidget *>("historyList")->setFocus(); pump();
        check(bar.focusWidget()==bar.history()->findChild<QListWidget *>("historyList"),"sidebar: the chat list can hold focus (setup for the next check)");
        bar.setCollapsed(true); pump();
        check(bar.focusWidget()==nav()[1],"sidebar: collapsing moves focus off the hidden Recents list to Chat");
        bar.setCollapsed(false); bar.setCurrentPanel(1); nav()[0]->setFocus(); bar.setCollapsed(true); pump();
        check(bar.focusWidget()==nav()[0],"sidebar: collapsing leaves focus alone when it was not in the chat list");
        {
            // Focus that moved out of the sidebar after the chat list had it must stay where it is (e.g. the chat box).
            QWidget host; auto *row=new QHBoxLayout(&host); row->setContentsMargins(0,0,0,0);
            Sidebar inner(items,1); inner.setAnimationsEnabled(false); inner.history()->setChats(saved,QString());
            auto *box=new QLineEdit; row->addWidget(&inner); row->addWidget(box);
            host.resize(600,680); host.show(); inner.setCurrentPanel(1); pump();
            inner.history()->findChild<QListWidget *>("historyList")->setFocus(); box->setFocus(); pump();
            inner.setCollapsed(true); pump();
            check(host.focusWidget()==box,"sidebar: collapsing does not steal focus that already moved to the chat box");
        }
        // The slide.
        bar.setCollapsed(false); pump();
        bar.setAnimationsEnabled(true);
        bar.toggle();
        check(bar.isCollapsed()&&bar.width()==SidebarState::kExpandedWidth,"sidebar: a slide starts from the current width (state flips at once)");
        bool inRange=true; for (int i=0;i<40&&bar.width()!=52;++i) { pump(10); inRange&=bar.width()>=52&&bar.width()<=SidebarState::kExpandedWidth; }
        check(waitUntil([&]{ return bar.width()==52; },1000)&&inRange&&bar.minimumWidth()==52&&bar.maximumWidth()==52,"sidebar: collapsing slides down to exactly 52px");
        bar.toggle();
        check(!bar.isCollapsed()&&bar.width()==52,"sidebar: expanding starts from the strip width");
        check(waitUntil([&]{ return bar.width()==SidebarState::kExpandedWidth&&bar.maximumWidth()==SidebarState::kExpandedWidth; },1000),"sidebar: expanding slides up to exactly 220px");
        bool textBack=true; for (auto *b : bar.findChildren<QPushButton *>("navBtn")) textBack&=!b->text().isEmpty();
        check(textBack,"sidebar: the text is back once the slide ends");
        bar.toggle(); bar.toggle(); pump(300);
        bool looksExpanded=bar.width()==SidebarState::kExpandedWidth&&!bar.isCollapsed()&&!QSettings().value(key).toBool()&&bar.property("collapsed")==false;
        for (auto *b : bar.findChildren<QPushButton *>("navBtn")) looksExpanded&=!b->text().isEmpty();
        check(looksExpanded,"sidebar: two quick toggles end expanded, 220px, drawn expanded, stored as expanded");
        bar.toggle(); bar.toggle(); bar.toggle();
        check(waitUntil([&]{ return bar.width()==52; },1000)&&bar.isCollapsed()&&QSettings().value(key).toBool(),"sidebar: three quick toggles end collapsed, 52px, stored as collapsed");
        QSettings().setValue(reducedKey,true);
        bar.toggle();
        check(!bar.isCollapsed()&&bar.width()==SidebarState::kExpandedWidth,"sidebar: with reduced motion the change is instant");
        QSettings().remove(reducedKey); QSettings().remove(key);
    }
    {
        // Footer: the profile menu (keyboard driven), the hardware meter, and Recents rows.
        QSettings().remove(SidebarState::kSettingsKey);
        const QList<Sidebar::NavItem> items={{"Home","house",0},{"Chat","message-circle",1},{"Models","box",2},{"Training","chart-line",3},{"Blueprints","workflow",4}};
        Sidebar bar(items,1); bar.setAnimationsEnabled(false);
        bar.resize(SidebarState::kExpandedWidth,680); bar.show(); pump();
        auto *profile=bar.profile();
        profile->setProfileName("Ada Lovelace");
        auto *name=bar.findChild<QLabel *>("profileButtonName");
        check(profile->objectName()=="profileButton" && name && name->text()=="Ada Lovelace" &&
              bar.findChild<QLabel *>("profileButtonHint")->text()=="Settings and help","profile button shows the profile name over Settings and help");
        profile->setProfileName(QString());
        check(name->text()=="Profile","profile button reads Profile when no name is set");
        QStringList actions; for (auto *action : profile->menu()->actions()) if (!action->isSeparator() && !qobject_cast<QWidgetAction *>(action)) actions<<action->text().section('\t',0,0);
        const QStringList expected{"Settings","Theme","Keyboard shortcuts","Help and docs","What's new","Check for updates","About Magnite"};
        key(profile,Qt::Key_Return); pump(40);
        const bool opened=profile->menu()->isVisible();
        key(profile->menu(),Qt::Key_Escape); pump(40);
        check(actions==expected && opened && !profile->menu()->isVisible(),"profile menu opens by keyboard and lists settings and help: "+actions.join(", "));
        int help=0; QString theme;
        QObject::connect(profile,&ProfileMenu::helpRequested,[&help] { ++help; });
        QObject::connect(profile,&ProfileMenu::themeRequested,[&theme](const QString &mode) { theme=mode; });
        for (auto *action : profile->menu()->actions()) if (action->text().section('\t',0,0)=="Help and docs") action->trigger();
        for (auto *action : profile->menu()->actions()) if (action->menu()) for (auto *mode : action->menu()->actions()) if (mode->text()=="Dark") mode->trigger();
        check(help==1 && theme=="dark","Help and docs and Theme reach the window");
        {
            // P1–P5: the header, an icon on every item, the hints, the divider between groups, and where it opens.
            const QString wasMode=QSettings().value("appearance/themeMode").toString();
            QSettings().setValue("appearance/themeMode","dark");
            profile->setProfileName("Guardian");
            profile->setDataDirectory(QDir::homePath()+"/.magnite");
            profile->openMenu(); pump(60);
            QMenu *menu=profile->menu();
            const auto all=menu->actions();
            auto *header=qobject_cast<QWidgetAction *>(all.value(0));
            QLabel *headName=header ? header->defaultWidget()->findChild<QLabel *>("profileMenuName") : nullptr;
            QLabel *headDetail=header ? header->defaultWidget()->findChild<QLabel *>("profileMenuDetail") : nullptr;
            check(headName && headDetail && headName->text()=="Guardian" && headDetail->text()=="Local profile · "+QDir::toNativeSeparators("~/.magnite") && all.value(1)->isSeparator(),
                  "P1: the menu opens with the name and Local profile · ~/.magnite over a divider");
            bool icons=true; QMap<QString,QString> hints; int keyboardAt=-1;
            for (int i=0;i<all.size();++i) {
                auto *action=all[i]; if (action->isSeparator() || action==header) continue;
                icons&=!action->icon().isNull();
                hints.insert(action->text().section('\t',0,0),action->text().section('\t',1));
                if (action->text().startsWith("Keyboard shortcuts")) keyboardAt=i;
            }
            QString version=QCoreApplication::applicationVersion().section('-',0,0).section('.',0,1);
            if (version.startsWith('v')) version.remove(0,1);
            version="v"+version;
            const bool oneV=version.count('v')==1 && version.size()>1 && version[1].isDigit();
            check(icons,"P2: every menu item has an icon");
            const auto native=[](const QKeySequence &keys) { return keys.toString(QKeySequence::NativeText).replace('+',' '); };   // ⌘ on macOS
            check(hints.value("Settings")==native(QKeySequence(Qt::CTRL | Qt::Key_Comma)) && hints.value("Theme")=="Dark" &&
                  hints.value("Keyboard shortcuts")==native(QKeySequence(Qt::CTRL | Qt::Key_Slash)) &&
                  hints.value("Help and docs")=="F1" && hints.value("What's new")==version && oneV,
                  "P3: hints read Ctrl , · Dark · Ctrl / · F1 · "+version);
            check(keyboardAt>0 && all.value(keyboardAt+1) && all.value(keyboardAt+1)->isSeparator(),"P4: a divider parts the Settings group from the Help group");
            const QRect row(profile->mapToGlobal(QPoint(0,0)),profile->size());
            auto *card=bar.findChild<QWidget *>("sidebarHardware");
            const int natural=[&]{ const int w=menu->width(); menu->setMinimumWidth(0); menu->setMaximumWidth(QWIDGETSIZE_MAX); const int hint=menu->sizeHint().width(); menu->setFixedWidth(w); return hint; }();
            check(menu->isVisible() && menu->geometry().bottom()<=row.top() && menu->width()>=card->width() && menu->width()>=natural &&
                  menu->geometry().left()==card->mapToGlobal(QPoint(0,0)).x(),
                  QString("P5: the menu opens above the profile row, lined up with the hardware card, never narrower than it or its hints (%1 vs card %2, needs %3)")
                      .arg(menu->width()).arg(card->width()).arg(natural));
            if (!captures.isEmpty()) { QDir().mkpath(captures); menu->grab().save(QDir(captures).filePath("profile-menu.png")); }
            menu->hide(); pump(20);
            QSettings().setValue("appearance/themeMode",wasMode);
        }
        bar.setHardware(QJsonObject{{"utilization_percent",94},{"used_bytes",7.3e9},{"total_bytes",12e9},{"kind","VRAM"},
                                    {"device","NVIDIA GeForce RTX 3060 Laptop GPU"},{"temperature_c",68}});
        auto *hardware=bar.findChild<QPushButton *>("sidebarHardware");
        auto *gpuBar=bar.findChild<QProgressBar *>("sidebarGpuMeter");
        auto *memoryBar=bar.findChild<QProgressBar *>("sidebarHardwareMeter");
        const auto text=[&](const char *name) { auto *l=bar.findChild<QLabel *>(name); return l && l->isVisibleTo(&bar) ? l->text() : QString(); };
        int asked=0; QObject::connect(&bar,&Sidebar::hardwareRequested,[&asked] { ++asked; });
        if (hardware) hardware->click();
        auto *gpuValue=bar.findChild<QLabel *>("sidebarGpuValue");
        check(hardware && hardware->height()==76 && withoutOutline(hardware) && text("sidebarHardwareDevice")=="RTX 3060" && text("sidebarHardwareTemp")=="68°C" &&
              text("sidebarGpuValue")=="94%" && text("sidebarMemoryValue")=="7.3G" && gpuBar && gpuBar->value()==94 &&
              memoryBar && memoryBar->value()==61 && gpuValue && QFontInfo(gpuValue->font()).family()==Theme::monoFont() &&
              bar.findChild<QLabel *>("sidebarMemoryValue")->toolTip()=="7.3 GB of 12.0 GB" && hardware->toolTip().contains("RTX 3060") && asked==1,
              "S9: a card with no outline reads RTX 3060 68°C, GPU 94% and VRAM 7.3G (mono) and opens the details");
        bar.setHardware(QJsonObject{{"utilization_percent",5},{"used_bytes",1.0e9},{"total_bytes",8e9},{"device","Radeon RX 7600"}});
        check(text("sidebarHardwareTemp").isEmpty() && text("sidebarHardwareDevice")=="Radeon RX 7600","S9: no temperature reading hides the temperature");
        {
            // S10: the profile row has a tinted round avatar and an up-down chevron at the right.
            auto *chevrons=bar.findChild<QLabel *>("profileChevrons");
            auto *avatar=bar.findChild<QLabel *>("profileAvatar");
            check(chevrons && chevrons->isVisibleTo(&bar) && avatar && chevrons->geometry().left()>avatar->geometry().right() &&
                  profile->width()-chevrons->geometry().right()<=16,"S10: the profile row ends with an up-down chevron");
            if (!captures.isEmpty()) { QDir().mkpath(captures); bar.grab().save(QDir(captures).filePath("sidebar-footer.png")); }
        }
        const QString longTitle="A very long conversation title about comparing support tone adapters v1 and v2 in detail";
        QList<ChatSummary> chats{{"00000000-0000-4000-8000-000000000001",longTitle,false,QDateTime::currentDateTime(),QDateTime::currentDateTime()}};
        bar.history()->setChats(chats,QString()); pump();
        auto *list=bar.history()->findChild<QListWidget *>("historyList");
        QListWidgetItem *row=nullptr; for (int i=0;list && i<list->count();++i) if (list->item(i)->data(Qt::UserRole).toString()==chats.first().id) row=list->item(i);
        check(row && row->toolTip()==longTitle && list->visualItemRect(row).width()<=list->viewport()->width() &&
              list->fontMetrics().horizontalAdvance(longTitle)>list->viewport()->width() && row->data(ChatHistoryList::kRecentKindRole).toString()=="chat",
              "a long chat title in Recents is elided in its row and kept whole in the tooltip");
        check(bar.history()->extraItems().isEmpty(),"Recents holds only chats until runs and projects report in");
        {
            // Task 6.1: training runs join the chats in Recents, newest first, a live one with its percent.
            RecentItem live{"run-live","run","support-tone-v3","42%",true,QDateTime::currentDateTimeUtc().addSecs(60)};
            RecentItem old{"run-old","run","support-tone-v1","",false,QDateTime::currentDateTimeUtc().addDays(-2)};
            bar.history()->setExtraItems({old,live}); pump();
            QStringList order; for (int i=0;list && i<list->count();++i) if (!list->item(i)->data(Qt::UserRole).toString().isEmpty()) order << list->item(i)->data(Qt::UserRole).toString();
            check(order==QStringList{"run-live",chats.first().id,"run-old"},"Recents mixes runs and chats newest first: "+order.join(","));
            QListWidgetItem *liveRow=nullptr; for (int i=0;list && i<list->count();++i) if (list->item(i)->data(Qt::UserRole)=="run-live") liveRow=list->item(i);
            check(liveRow && liveRow->data(ChatHistoryList::kRecentKindRole).toString()=="run" && liveRow->data(ChatHistoryList::kLiveRole).toBool() &&
                  liveRow->data(ChatHistoryList::kMetaRole).toString()=="42%","a live run row carries its kind, live state and percent");
            QStringList headings; for (int i=0;list && i<list->count();++i) if (!list->item(i)->data(ChatHistoryList::kSectionKeyRole).toString().isEmpty()) headings << list->item(i)->text();
            check(headings.isEmpty(),"S6: Recents is one flat list with no sub-heading: "+headings.join(","));
            QString openedKind,openedId; int chatOpens=0;
            const auto items=QObject::connect(bar.history(),&ChatHistoryList::itemOpenRequested,[&](const QString &kind,const QString &id) { openedKind=kind; openedId=id; });
            const auto opens=QObject::connect(bar.history(),&ChatHistoryList::openRequested,[&chatOpens](const QString &) { ++chatOpens; });
            if (liveRow) emit list->itemClicked(liveRow);
            QObject::disconnect(items); QObject::disconnect(opens);   // they write to this block's variables
            check(openedKind=="run" && openedId=="run-live" && chatOpens==0,"clicking a run in Recents asks to open that run, not a chat");
            bar.history()->setExtraItems({}); pump();
        }
        {
            // S7, S8: chats, runs and blueprints mixed by recency; a live run reads 42%, the rest short ages;
            // runs or blueprints of the same name are listed once (the newest).
            const QDateTime now=QDateTime::currentDateTimeUtc();
            bar.history()->setChats({{"c1","Summarise release notes",false,now.addSecs(-2*3600),now.addSecs(-2*3600)},
                                     {"c2","Handbook Q&A",false,now.addSecs(-5*3600),now.addSecs(-5*3600)}},QString());
            bar.history()->setExtraItems({{"r1","run","support-tone-v2","42%",true,now},
                                          {"b1","blueprint","Rename invoice files","",false,now.addDays(-1)},
                                          {"r2","run","selftest-adapter","",false,now.addDays(-4)},
                                          {"r3","run","selftest-adapter","",false,now.addDays(-9)}});
            pump();
            QStringList ids, ages;
            for (int i=0;list && i<list->count();++i) {
                const auto *item=list->item(i); if (item->data(Qt::UserRole).toString().isEmpty()) continue;
                ids << item->data(Qt::UserRole).toString();
                ages << (item->data(ChatHistoryList::kLiveRole).toBool() ? item->data(ChatHistoryList::kMetaRole).toString()
                                                                         : ChatHistoryList::relativeAge(item->data(ChatHistoryList::kUpdatedRole).toDateTime(),now));
            }
            check(ids==QStringList{"r1","c1","c2","b1","r2"} && ages==QStringList{"42%","2h","5h","1d","4d"},
                  "S7/S8: Recents mixes chats, runs and blueprints newest first with short metas: "+ids.join(",")+" / "+ages.join(","));
            if (!captures.isEmpty()) { QDir().mkpath(captures); bar.grab().save(QDir(captures).filePath("sidebar-recents.png")); }
            {
                // A project with an active run shows a green dot where its age would be; clicking it asks for that project.
                bar.history()->setChats({},QString());
                bar.history()->setExtraItems({{"p1","blueprint","Invoice sorter","",true,now},{"p2","blueprint","Reading list","",false,now.addDays(-1)}}); pump();
                const auto green=[&](const QString &id) {
                    int count=0; const QColor want(Theme::statusSuccess());
                    for (int i=0;list && i<list->count();++i) {
                        if (list->item(i)->data(Qt::UserRole)!=id) continue;
                        const QRect rect=list->visualItemRect(list->item(i));
                        const QImage image=list->viewport()->grab(rect).toImage();
                        for (int y=0;y<image.height();++y) for (int x=image.width()*3/4;x<image.width();++x) {
                            const QColor at=image.pixelColor(x,y);
                            count+=qAbs(at.red()-want.red())+qAbs(at.green()-want.green())+qAbs(at.blue()-want.blue())<=12;
                        }
                    }
                    return count;
                };
                check(green("p1")>=20 && green("p2")==0,QString("a project with an active run has a live dot in Recents: %1 / %2").arg(green("p1")).arg(green("p2")));
                QString kind,id; auto c=QObject::connect(bar.history(),&ChatHistoryList::itemOpenRequested,[&](const QString &k,const QString &i) { kind=k; id=i; });
                for (int i=0;list && i<list->count();++i) if (list->item(i)->data(Qt::UserRole)=="p1") emit list->itemClicked(list->item(i));
                QObject::disconnect(c);
                check(kind=="blueprint" && id=="p1","clicking a project in Recents asks to open that project: "+kind+" "+id);
                if (!captures.isEmpty()) bar.grab().save(QDir(captures).filePath("sidebar-projects.png"));
            }
            bar.history()->setExtraItems({}); bar.history()->setChats(chats,QString()); pump();
        }
        auto *recentsTitle=bar.findChild<QLabel *>("hubSectionTitle");
        auto *filter=bar.findChild<QPushButton *>("conversationSearchToggle");
        check(recentsTitle && recentsTitle->accessibleName()=="Recents" && recentsTitle->text()=="RECENTS" && recentsTitle->property("eyebrow").toBool() &&
              filter && filter->toolTip()=="Search recents" && !bar.findChild<QFrame *>("sidebarDivider"),
              "S6: the list is headed by a small-caps RECENTS with a search button and no divider above it");
    }
    {
        // The first-launch question.
        NameDialog asked("Archit");
        auto *edit=asked.findChild<QLineEdit *>("nameInput"); auto *save=button(&asked,"Save"); auto *skip=button(&asked,"Skip");
        bool heading=false; for (auto *label : asked.findChildren<QLabel *>()) heading|=label->text()=="What should I call you?";
        check(edit && save && skip && heading && edit->text()=="Archit" && edit->accessibleName()=="Your name","name dialog: asks 'What should I call you?' with the suggestion filled in, plus Save and Skip");
        asked.show(); pump(40);
        if (edit && save && skip) {
            edit->setText("  Ada  "); save->click(); pump(20);
            check(asked.result()==QDialog::Accepted && asked.name()=="Ada","name dialog: Save accepts the trimmed name");
            NameDialog skipped("Archit"); skipped.show(); button(&skipped,"Skip")->click(); pump(20);
            check(skipped.result()==QDialog::Rejected,"name dialog: Skip rejects");
            NameDialog escaped("Archit"); escaped.show(); key(&escaped,Qt::Key_Escape); pump(20);
            check(escaped.result()==QDialog::Rejected,"name dialog: Esc counts as Skip");
            NameDialog longName(QString(60,'z')); check(longName.name().size()==40 && NameDialog("").name().isEmpty(),"name dialog: a long suggestion is capped and an empty one stays empty");
            NameDialog blank(""); blank.show(); button(&blank,"Save")->click(); pump(20);
            check(blank.name().isEmpty(),"name dialog: saving an empty name gives no name");
        }
    }
    {
        // The saved-chats list under Playground.
        ChatHistoryList list; list.resize(220,420);
        auto *newButton=list.findChild<QPushButton *>("historyNew"); auto *view=list.findChild<QListWidget *>("historyList");
        check(newButton && view && view->accessibleName()=="Saved chats" && newButton->accessibleName()=="New chat" && !newButton->icon().isNull(),"history list: has a New chat button and a Saved chats list");
        if (newButton && view) {
            auto makeChats=[](int n) { QList<ChatSummary> out; for (int i=0;i<n;++i) { ChatSummary c; c.id=QString("id%1").arg(i); c.title=QString("Chat number %1").arg(i); out << c; } return out; };
            QStringList opened, renamed, deleted; int newRequests=0;
            QObject::connect(&list,&ChatHistoryList::openRequested,[&opened](const QString &id) { opened << id; });
            QObject::connect(&list,&ChatHistoryList::renameRequested,[&renamed](const QString &id) { renamed << id; });
            QObject::connect(&list,&ChatHistoryList::deleteRequested,[&deleted](const QString &id) { deleted << id; });
            QObject::connect(&list,&ChatHistoryList::newChatRequested,[&newRequests]() { ++newRequests; });
            auto clickRow=[&](int row) {
                const QPoint pos=view->visualItemRect(view->item(row)).center(); const QPoint global=view->viewport()->mapToGlobal(pos);
                QMouseEvent press(QEvent::MouseButtonPress,QPointF(pos),QPointF(global),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease,QPointF(pos),QPointF(global),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
                QApplication::sendEvent(view->viewport(),&press); QApplication::sendEvent(view->viewport(),&release); pump(20);
            };
            auto currentId=[&]() { return view->currentItem()?view->currentItem()->data(Qt::UserRole).toString():QString(); };
            list.setChats({},QString()); list.show(); pump(40);
            check(view->count()==0 && !view->isVisibleTo(&list) && newButton->isVisibleTo(&list),"history list: with no chats only the New chat button shows");
            list.setChats(makeChats(12),"id2"); pump(60);
            check(view->count()==12 && view->item(0)->text()=="Chat number 0" && view->item(11)->data(Qt::UserRole).toString()=="id11" && currentId()=="id2","history list: rows appear in the order given and the open chat is the current one");
            check(view->height()==ChatHistoryList::kVisibleRows*ChatHistoryList::kRowHeight && view->verticalScrollBar()->maximum()>0,"history list: with many chats it shows five rows and scrolls");
            {
                int fullyVisible=0; for (int i=0;i<view->count();++i) if (view->viewport()->rect().contains(view->visualItemRect(view->item(i)))) ++fullyVisible;
                check(fullyVisible==5,"history list: exactly five rows are visible at once");
            }
            view->verticalScrollBar()->setValue(60); list.setChats(makeChats(12),"id2"); pump(30);
            check(view->verticalScrollBar()->value()==60,"history list: refreshing the same chats keeps the scroll position");
            list.setChats(makeChats(3),"id1"); pump(60);
            check(view->height()==3*ChatHistoryList::kRowHeight && view->verticalScrollBar()->maximum()==0 && currentId()=="id1","history list: with three chats the list is three rows tall and does not scroll");
            list.setChats(makeChats(12),"id2"); pump(60);

            clickRow(3);
            check(opened==QStringList({"id3"}),"history list: clicking a row asks to open that chat, once");
            newButton->click(); check(newRequests==1,"history list: New chat asks for a new chat");
            view->setCurrentRow(5); key(view,Qt::Key_Return); key(view,Qt::Key_Delete);
            check(opened==QStringList({"id3","id5"}) && deleted==QStringList({"id5"}),"history list: Enter opens the current row and Delete asks to delete it");
            {
                QMenu *menu=list.contextMenuFor("id4"); QStringList names; for (auto *a : menu->actions()) names << a->text();
                check(names==QStringList({"Pin","Rename","Archive","Delete"}),"history list: the row menu offers Pin, Rename, Archive and Delete");
                menu->actions().at(1)->trigger(); menu->actions().at(3)->trigger();
                check(renamed==QStringList({"id4"}) && deleted==QStringList({"id5","id4"}),"history list: the menu actions ask to rename and delete that chat");
                delete menu;
            }

            opened.clear(); deleted.clear(); renamed.clear(); list.setBusy(true);
            clickRow(3); view->setCurrentRow(5); key(view,Qt::Key_Return); view->setCurrentRow(2); key(view,Qt::Key_Delete);
            check(!newButton->isEnabled() && opened.isEmpty() && deleted.isEmpty(),"history list: while busy nothing can be opened or deleted from the keyboard, and New chat is off");
            list.setChats(makeChats(12),"id2"); clickRow(4);
            check(opened.isEmpty() && currentId()=="id2","history list: a refused click does not move the highlight off the open chat");
            {
                QMenu *openMenu=list.contextMenuFor("id2"); QMenu *otherMenu=list.contextMenuFor("id4");
                check(!openMenu->actions().at(0)->isEnabled() && !openMenu->actions().at(1)->isEnabled() && otherMenu->actions().at(0)->isEnabled() && otherMenu->actions().at(1)->isEnabled(),"history list: while busy the open chat's menu is off, other chats' menus still work");
                delete openMenu; delete otherMenu;
            }
            view->setCurrentRow(7); key(view,Qt::Key_Delete);
            check(deleted==QStringList({"id7"}),"history list: another chat can still be deleted while busy");
            list.setBusy(false); clickRow(6);
            check(newButton->isEnabled() && opened==QStringList({"id6"}),"history list: busy off restores opening and New chat");

            {
                QList<ChatSummary> long1=makeChats(2); long1[0].title=QString(200,'w'); list.setChats(long1,"id1"); pump(40);
                check(view->item(0)->toolTip()==QString(200,'w') && view->textElideMode()==Qt::ElideRight && view->horizontalScrollBarPolicy()==Qt::ScrollBarAlwaysOff,"history list: a very long title is elided on the row and complete in its tooltip");
            }
            for (bool dark : {true,false}) { Theme::setDark(dark); list.setChats(makeChats(9),"id3"); list.refreshIcons(); pump(80); capture(&list,dark?"history-list-dark":"history-list-light"); }
            Theme::setDark(true); list.hide();
        }
    }
    {
        // The controller joins store, panel and list; dialogs are replaceable so no window pops up.
        QTemporaryDir dir; ChatStore store(dir.path()+"/chats");
        auto sample=[](const QString &question) { ChatTree t; const auto q=t.addChild(ChatTree::kRoot,"user",question); t.addChild(q,"assistant","answer to "+question); return t; };
        QStringList savedIds; for (const QString question : {"alpha chat","beta chat","gamma chat"}) { const QString id=store.create(); store.save(id,sample(question)); savedIds << id; }
        ChatPanel hostedChat; hostedChat.setBackendClient(&client); hostedChat.setChatStore(&store);
        ChatHistoryList historyList; QWidget dialogParent;
        ChatHistoryController controller(&store,&hostedChat,&historyList,&dialogParent);
        auto *view=historyList.findChild<QListWidget *>("historyList"); auto *newButton=historyList.findChild<QPushButton *>("historyNew");
        historyList.resize(220,400); historyList.show(); pump(40);
        auto titles=[&]() { QStringList out; for (int i=0;i<view->count();++i) out << view->item(i)->text(); return out; };
        auto titleOf=[&](const QString &id) { for (const auto &row : store.list()) if (row.id==id) return row.title; return QString("<missing>"); };
        check(view && newButton && view->count()==3 && titles()==QStringList({"gamma chat","beta chat","alpha chat"}) && view->selectedItems().isEmpty(),"history controller: the list shows exactly what the store holds, newest first, with nothing open");
        const QString idNew=store.create(); store.save(idNew,sample("delta chat")); pump(20);
        check(view->count()==4 && view->item(0)->text()=="delta chat","history controller: a chat saved later appears in the list");
        emit historyList.openRequested(savedIds.at(0)); pump(40);
        check(hostedChat.currentChatId()==savedIds.at(0) && view->currentItem() && view->currentItem()->data(Qt::UserRole).toString()==savedIds.at(0) && hostedChat.findChildren<MessageRow *>().size()==2,"history controller: opening from the list opens the chat and highlights its row");
        emit historyList.newChatRequested(); pump(40);
        check(hostedChat.currentChatId().isEmpty() && view->selectedItems().isEmpty() && view->count()==4 && hostedChat.findChildren<MessageRow *>().isEmpty(),"history controller: New chat shows a blank chat and keeps every saved chat listed");
        QString askedWith; QString answer="Renamed by check";
        controller.askTitle=[&](const QString &current) { askedWith=current; return answer; };
        emit historyList.renameRequested(savedIds.at(1)); pump(40);
        check(askedWith=="beta chat" && titleOf(savedIds.at(1))=="Renamed by check" && titles().contains("Renamed by check"),"history controller: rename asks with the current title and applies the answer");
        answer="  "; emit historyList.renameRequested(savedIds.at(1)); pump(40);
        check(titleOf(savedIds.at(1))=="Renamed by check","history controller: an empty answer changes nothing");
        QString confirmedFor; bool agree=false;
        controller.confirmDelete=[&](const QString &title) { confirmedFor=title; return agree; };
        emit historyList.deleteRequested(savedIds.at(2)); pump(40);
        check(confirmedFor=="gamma chat" && titleOf(savedIds.at(2))=="gamma chat" && view->count()==4,"history controller: a refused delete changes nothing");
        agree=true; emit historyList.deleteRequested(savedIds.at(2)); pump(40);
        check(titleOf(savedIds.at(2))=="<missing>" && view->count()==3,"history controller: a confirmed delete removes the chat and its row");
        emit historyList.openRequested(savedIds.at(0)); pump(40); emit historyList.deleteRequested(savedIds.at(0)); pump(40);
        check(hostedChat.currentChatId().isEmpty() && titleOf(savedIds.at(0))=="<missing>" && view->count()==2 && hostedChat.findChildren<MessageRow *>().isEmpty(),"history controller: deleting the open chat leaves a blank chat");
        // Busy state reaches the list.
        {
            fixture.holdChat=true; fixture.chatReply="held";
            auto *typed=hostedChat.findChild<QPlainTextEdit *>("chatInput"); typed->setPlainText("a held question"); pump(20);
            QMetaObject::invokeMethod(&hostedChat,"onSend",Qt::DirectConnection);
            check(waitUntil([&]{ return fixture.chatSocket && !newButton->isEnabled(); }),"history controller: while a reply streams the list's New chat is off");
            const QString streaming=hostedChat.currentChatId(); emit historyList.openRequested(savedIds.at(1)); pump(40);
            check(hostedChat.currentChatId()==streaming,"history controller: opening another chat while a reply streams is refused");
            QMetaObject::invokeMethod(&hostedChat,"onClearChat",Qt::DirectConnection); pump(60);
            fixture.holdChat=false; if (fixture.chatSocket) { fixture.chatSocket->disconnectFromHost(); fixture.chatSocket.clear(); } pump(100);
            check(newButton->isEnabled() && hostedChat.currentChatId().isEmpty(),"history controller: when the reply ends the list is usable again");
        }
        QMetaObject::invokeMethod(&hostedChat,"onClearChat",Qt::DirectConnection);
        historyList.hide();
        hostedChat.setBackendClient(nullptr); pump(500); client.abortAll(); pump(100);   // no request may outlive the panel it reports to
    }
    {
        QWidget host; auto *hostLayout=new QVBoxLayout(&host);
        auto *switcher=new VersionSwitcher(&host); hostLayout->addWidget(switcher);
        auto *messageRow=new MessageRow(ChatBubble::User,5,"hello",&host); hostLayout->addWidget(messageRow);
        host.resize(400,200); host.show(); pump();
        auto *prev=switcher->findChild<QPushButton *>("versionPrev"); auto *next=switcher->findChild<QPushButton *>("versionNext"); auto *label=switcher->findChild<QLabel *>("versionLabel");
        check(prev && next && label && switcher->objectName()=="versionSwitcher","switcher: has its previous, next and label parts");
        if (prev && next && label) {
            switcher->setVersion(0,1); pump();
            check(switcher->isHidden(),"switcher: hidden for one version");
            switcher->setVersion(1,3); pump();
            check(!switcher->isHidden() && label->text()=="2 / 3" && prev->isEnabled() && next->isEnabled(),"switcher: shows '2 / 3' for index 1 of 3 with both arrows on");
            switcher->setVersion(0,3); check(!prev->isEnabled() && next->isEnabled() && label->text()=="1 / 3","switcher: previous is disabled at the first version");
            switcher->setVersion(2,3); check(prev->isEnabled() && !next->isEnabled() && label->text()=="3 / 3","switcher: next is disabled at the last version");
            QList<int> steps; QObject::connect(switcher,&VersionSwitcher::step,[&steps](int delta) { steps << delta; });
            switcher->setVersion(1,3); prev->click(); next->click();
            check(steps==QList<int>({-1,1}),"switcher: step emits -1 and +1");
            switcher->setEnabledForUse(false);
            check(!prev->isEnabled() && !next->isEnabled(),"switcher: disabled for use disables both arrows");
            switcher->setEnabledForUse(true); check(prev->isEnabled() && next->isEnabled(),"switcher: enabling for use restores the arrows by position");
            check(prev->accessibleName()=="Previous version" && next->accessibleName()=="Next version","switcher: arrows have accessible names");
        }
        auto *replyRow=new MessageRow(ChatBubble::Assistant,6,"hi there",&host); hostLayout->addWidget(replyRow); host.resize(400,300); pump(40);
        {
            auto *pencil=messageRow->findChild<QPushButton *>("editButton"); auto *retry=replyRow->findChild<QPushButton *>("retryButton"); auto *box=messageRow->findChild<QPlainTextEdit *>("messageEditBox");
            check(pencil && retry && box && pencil->accessibleName()=="Edit message" && retry->accessibleName()=="Retry reply" && box->accessibleName()=="Edit your message","row: pencil, retry and editor have accessible names");
            check(pencil && retry && pencil->focusPolicy()!=Qt::NoFocus && retry->focusPolicy()!=Qt::NoFocus,"row: pencil and retry accept keyboard focus");
            check(messageRow->focusPolicy()==Qt::TabFocus && replyRow->focusPolicy()==Qt::NoFocus,"row: a user row with an action is a tab stop, a reply row is not");
            replyRow->setRetryAvailable(true);
            check(replyRow->focusPolicy()==Qt::NoFocus && retry->isVisibleTo(replyRow),"row: a reply's retry button is always shown and takes focus itself, so the row is not a tab stop");
            auto *outside=new QPushButton("Outside message rows",&host); hostLayout->addWidget(outside);
            host.activateWindow(); pump(40);
            // A test run in the background is not the frontmost macOS app, so the OS never activates the window;
            // marking it active inside Qt lets real focus (hasFocus) behave as it does for a user at the keyboard.
            if (!host.isActiveWindow()) host.activateWindow();
            pump(20);
            // Move Qt's real focus, rather than sending synthetic focus events
            // that leave QApplication::focusWidget() pointing at the old row.
            QEvent leave(QEvent::Leave); QApplication::sendEvent(messageRow,&leave); QApplication::sendEvent(replyRow,&leave);
            messageRow->setFocus(Qt::TabFocusReason); pump(20);
            const bool editRevealed=messageRow->hasFocus() && pencil->isVisibleTo(messageRow);
            pencil->setFocus(Qt::TabFocusReason); pump(20);
            check(pencil->hasFocus() && pencil->isVisibleTo(messageRow),"row: moving focus to its action keeps the pencil visible");
            check(editRevealed,"row: tabbing to a row reveals its pencil");
            outside->setFocus(Qt::TabFocusReason); pump(40);
            check(outside->hasFocus() && !pencil->isVisibleTo(messageRow) && retry->isVisibleTo(replyRow),"row: leaving a row hides its pencil, while a reply's buttons stay shown");
            replyRow->setRetryAvailable(false);
        }
        auto *rowSwitcher=messageRow->findChild<VersionSwitcher *>("versionSwitcher");
        check(rowSwitcher && rowSwitcher->isHidden(),"row: no switcher is shown while a message has one version");
        if (rowSwitcher) {
            messageRow->setVersion(1,2); pump();
            auto *rowLabel=rowSwitcher->findChild<QLabel *>("versionLabel");
            check(!rowSwitcher->isHidden() && rowLabel && rowLabel->text()=="2 / 2" && rowSwitcher->y()>=messageRow->bubble()->geometry().bottom(),"row: shows '2 / 2' below its bubble");
            QList<QPair<int,int>> stepped; QObject::connect(messageRow,&MessageRow::versionStep,[&stepped](ChatTree::NodeId node,int delta) { stepped << qMakePair(int(node),delta); });
            rowSwitcher->findChild<QPushButton *>("versionPrev")->click();
            check(stepped.size()==1 && stepped.first().first==5 && stepped.first().second==-1,"row: a version step reports the row's node and direction");
            messageRow->setActionsEnabled(false);
            check(!rowSwitcher->findChild<QPushButton *>("versionPrev")->isEnabled() && !rowSwitcher->findChild<QPushButton *>("versionNext")->isEnabled(),"row: disabling actions disables the arrows");
        }
    }
    {
        using namespace ContextMeterLogic;
        check(levelFor(0.69)==Level::Ok && levelFor(0.70)==Level::Warn && levelFor(0.90)==Level::Warn &&
              levelFor(0.91)==Level::Critical && levelFor(1.5)==Level::Critical,"meter levels switch at 70% and above 90%");
        check(!shouldCompact(0.84,85) && shouldCompact(0.85,85) && !shouldCompact(0.99,0) &&
              !shouldCompact(0.99,86) && shouldCompact(0.70,70),"auto-compact fires at or above the chosen percentage only");
        check(parseAutoCompact(QVariant())==85 && parseAutoCompact(QVariant("abc"))==85 && parseAutoCompact(60)==85 &&
              parseAutoCompact(95)==85 && parseAutoCompact(0)==0 && parseAutoCompact(75)==75 && parseAutoCompact(QVariant("90"))==90,
              "stored auto-compact values outside Off/70-90 step 5 fall back to 85");
        check(parseStyle("bar")==Style::Bar && parseStyle("")==Style::Ring && parseStyle("garbage")==Style::Ring &&
              parseStyle(styleKey(Style::RingBanner))==Style::RingBanner && parseStyle("off")==Style::Off,"meter style keys round-trip; unknown keys mean Ring");
        check(usageText(1390,256,4096,true)=="1,390 / 4,096 tokens" && usageText(1390,256,4096,false)=="~1,390 / 4,096 tokens","usage text groups digits and marks estimates with ~");

        ContextMeter meter; QWidget host; auto *hostLayout=new QVBoxLayout(&host);
        hostLayout->addWidget(meter.ring()); hostLayout->addWidget(meter.bar()); hostLayout->addWidget(meter.banner());
        host.show(); pump();
        check(meter.ring()->objectName()=="contextRing" && meter.bar()->objectName()=="contextBar" && meter.banner()->objectName()=="contextBanner","meter widgets have stable object names");
        check(!meter.ring()->isVisible() && !meter.bar()->isVisible() && !meter.banner()->isVisible(),"meter shows nothing before the first usage");
        meter.setUsage(1400,256,4096,true);
        check(meter.level()==Level::Ok && meter.warningText().isEmpty(),"under 70% is quiet");
        meter.setUsage(3000,256,4096,true);
        check(meter.level()==Level::Warn && !meter.warningText().isEmpty(),"70-90% warns");
        meter.setUsage(3900,256,4096,true);
        check(meter.level()==Level::Critical,"over 90% is critical");
        meter.setAutoCompact(85); check(meter.warningText().contains("compact",Qt::CaseInsensitive),"critical warning mentions auto-compact when on");
        meter.setAutoCompact(0); check(!meter.warningText().contains("will compact",Qt::CaseInsensitive) && meter.warningText().contains("fail",Qt::CaseInsensitive),"critical warning says the next message may fail when auto-compact is off");
        meter.setUsage(0,5000,2048,true);
        check(meter.warningText()=="Reduce Response tokens","reserve larger than the window asks to reduce Response tokens");
        meter.setStyle(Style::Ring); meter.setUsage(3100,256,8192,true); pump();
        {
            auto *text=meter.ring()->findChild<QLabel *>("contextRingText");
            check(text && text->text()=="3.1k / 8.2k","C1: the context ring reads its use beside the dial: "+(text?text->text():QString()));
            meter.setUsage(3100,256,8192,false); pump();
            check(text && text->text()=="~3.1k / 8.2k","C1: an estimated use is marked ~: "+(text?text->text():QString()));
        }
        meter.setStyle(Style::Ring); meter.setUsage(1400,256,4096,true); pump();
        check(meter.ring()->isVisible() && !meter.bar()->isVisible() && !meter.banner()->isVisible(),"Ring style shows only the ring");
        check(meter.remaining()==2440 && meter.details().mid(0,5)==QStringList({"40% used","2,440 tokens left","of 4,096","This chat: 1,400","Kept for the reply: 256"}),"the ring's details give the exact numbers: "+meter.details().join(" | "));
        meter.setUsage(4000,256,4096,true);
        check(meter.remaining()==0 && meter.details().value(1)=="0 tokens left","a full window never reports negative room");
        meter.setUsage(1400,256,4096,true);
        meter.setStyle(Style::Bar); pump();
        check(!meter.ring()->isVisible() && meter.bar()->isVisible(),"Bar style shows only the bar");
        auto *barLabel=meter.bar()->findChild<QLabel *>("contextBarText");
        check(barLabel && barLabel->text().contains("1,400 / 4,096 tokens") && barLabel->text().contains("256 reserved"),"bar shows the numbers without hovering");
        meter.setStyle(Style::RingBanner); meter.setUsage(3900,256,4096,true); pump();
        check(meter.ring()->isVisible() && meter.banner()->isVisible(),"Ring + banner shows the banner when critical");
        meter.setUsage(1400,256,4096,true); pump();
        check(meter.ring()->isVisible() && !meter.banner()->isVisible(),"Ring + banner hides the banner below critical");
        meter.setStyle(Style::Ring); meter.setUsage(3900,256,4096,true); pump();
        check(!meter.banner()->isVisible(),"Ring style never shows the banner");
        meter.setStyle(Style::Off); pump();
        check(!meter.ring()->isVisible() && !meter.bar()->isVisible() && !meter.banner()->isVisible(),"Off hides every meter widget");
        meter.setStyle(Style::Ring); meter.clearUsage(); pump();
        check(!meter.ring()->isVisible() && meter.warningText().isEmpty() && !meter.hasUsage(),"clearing usage hides the meter and its warning");
        bool asked=false; QObject::connect(&meter,&ContextMeter::newChatRequested,[&asked](){ asked=true; });
        meter.setStyle(Style::RingBanner); meter.setUsage(3900,256,4096,true); pump();
        if (auto *button=meter.banner()->findChild<QPushButton *>("contextBannerNewChat")) button->click();
        check(asked,"banner offers Start new chat");
        host.hide();
    }
    {
        QSettings().remove("chat/meterStyle"); QSettings().remove("chat/autoCompactPercent");
        SettingsPanel chatSettings;
        auto *styleCombo=chatSettings.findChild<QComboBox *>("meterStyleCombo");
        auto *compactCombo=chatSettings.findChild<QComboBox *>("autoCompactCombo");
        check(styleCombo && compactCombo,"Settings has a Chat card with meter style and auto-compact");
        if (styleCombo && compactCombo) {
            check(styleCombo->currentData().toString()=="ring" && compactCombo->currentText()=="85%","chat settings default to Ring and 85%");
            check(styleCombo->count()==4 && compactCombo->count()==6 && compactCombo->itemText(0)=="Off","meter styles and auto-compact choices are offered");
            int changes=0; QObject::connect(&chatSettings,&SettingsPanel::settingsChanged,[&changes](){ ++changes; });
            styleCombo->setCurrentIndex(styleCombo->findData("bar"));
            check(QSettings().value("chat/meterStyle").toString()=="bar" && changes==1,"changing the meter style saves immediately and notifies once");
            compactCombo->setCurrentIndex(compactCombo->findData(0));
            check(QSettings().value("chat/autoCompactPercent").toInt()==0 && changes==2,"turning auto-compact Off saves 0 and notifies once");
            compactCombo->setCurrentIndex(compactCombo->findData(70));
            check(QSettings().value("chat/autoCompactPercent").toInt()==70,"auto-compact accepts 70%");
            QSettings().setValue("chat/autoCompactPercent",61); QSettings().setValue("chat/meterStyle","nonsense");
            SettingsPanel reopened;
            auto *reopenedStyle=reopened.findChild<QComboBox *>("meterStyleCombo"); auto *reopenedCompact=reopened.findChild<QComboBox *>("autoCompactCombo");
            check(reopenedStyle && reopenedCompact && reopenedStyle->currentData().toString()=="ring" && reopenedCompact->currentText()=="85%","invalid stored chat settings load as the defaults");
        }
        QSettings().remove("chat/meterStyle"); QSettings().remove("chat/autoCompactPercent");
    }
    ClickFeedback feedback(qApp);
    QPushButton click("Run"); click.resize(120,44); click.show(); click.activateWindow(); pump();
    int clicks=0; QObject::connect(&click,&QPushButton::clicked,[&clicks](){ ++clicks; });
    QSettings().setValue("appearance/studio3ReducedMotion",false); key(&click,Qt::Key_Space);
    check(clicks==1 && !click.findChildren<QWidget *>().isEmpty(),"keyboard click preserves activation and adds feedback");
    pump(400); check(click.findChildren<QWidget *>().isEmpty(),"click feedback releases its overlay");
    QSettings().setValue("appearance/studio3ReducedMotion",true); key(&click,Qt::Key_Space);
    check(clicks==2 && click.findChildren<QWidget *>().isEmpty(),"reduced motion preserves activation without ripple");
    click.hide();

    QTemporaryDir temporary;
    const QString path=temporary.filePath("export.zip");
    QFile file(path); check(file.open(QIODevice::WriteOnly),"prepare export fixture"); file.write("original"); file.close();
    bool done=false; QString error;
    client.download("/export-fail",path,[&](const QString &e){error=e;done=true;});
    for(int i=0;i<40 && !done;++i) pump(25);
    check(file.open(QIODevice::ReadOnly),"read export destination"); const auto original=file.readAll(); file.close();
    check(done && !error.isEmpty() && original=="original","failed export preserves destination file");
    done=false; client.download("/export-ok",path,[&](const QString &e){error=e;done=true;});
    for(int i=0;i<40 && !done;++i) pump(25);
    check(file.open(QIODevice::ReadOnly),"read export destination"); const auto archive=file.readAll(); file.close();
    check(done && error.isEmpty() && archive=="test-archive-payload","successful export writes complete archive");
    // Deliver pending callbacks while their panels still exist.
    client.abortAll(); pump();
    failures += runModelHubChecks(captures);
    failures += runAttachmentChecks();
    failures += runChatUiChecks(captures);
    // Blueprints are not part of switched-off builds; dev builds keep covering them.
    if (Features::blueprintsAndTools) failures += runBlueprintChecks(captures) + runBlueprintEditorChecks(captures) + runToolModeChecks();
    else std::printf("[blueprints] SKIP: switched off in this build\n");
    pump(20);
    qApp->removeEventFilter(&frameWatcher);
    qApp->removeEventFilter(&barWatcher);
    qApp->removeEventFilter(&dotWatcher);
    {
        QStringList found(dotWatcher.findings.begin(),dotWatcher.findings.end()); found.sort();
        check(found.isEmpty(),"no text shown with three dots instead of …"+(found.isEmpty()?QString():" — "+found.join(" | ")));
    }
    {
        // Packaged smoke runs have no source tree, so the audit runs over the widgets that were shown.
        for (auto *widget : QApplication::allWidgets()) barWatcher.inspect(widget);
        QStringList found(barWatcher.findings.begin(),barWatcher.findings.end()); found.sort();
        check(found.isEmpty(),"no indeterminate progress bars remain"+(found.isEmpty()?QString():" — "+found.join("; ")));
    }
    {
        QStringList found(frameWatcher.findings.begin(),frameWatcher.findings.end()); found.sort();
        check(found.isEmpty(),"frame audit [every window shown]: no platform-style borders"+(found.isEmpty()?QString():" — "+found.join("; ")));
    }
    fprintf(stderr,"[ui-check] %s (%d failures)\n",failures?"FAIL":"PASS",failures);
    return failures?1:0;
}
