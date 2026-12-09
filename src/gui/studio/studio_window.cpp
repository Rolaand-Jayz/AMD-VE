#include "studio_window.hpp"

#include <algorithm>
#include <cmath>
#include <thread>

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>
#include <QEventLoop>
#include <QPointer>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#include "ave/encoder_args.hpp"
#include "ave/backend_manager.hpp"
#include "ave/runtime_diagnostics.hpp"
#include "ave/telemetry.hpp"
#include "ave/video_probe.hpp"
#include "compare_viewer.hpp"
#include "control_panel.hpp"
#include "filter_browser.hpp"
#include "main_window.hpp"
#include "media_list.hpp"
#include "media_tools.hpp"
#include "model_manager_dialog.hpp"
#include "settings_dialog.hpp"
#include "log_capture.hpp"
#include "studio_theme.hpp"
#include "timeline_widget.hpp"

namespace studio {

namespace {

const QStringList& videoExtensions() {
    static const QStringList exts = {
        QStringLiteral("mp4"), QStringLiteral("mkv"), QStringLiteral("mov"),
        QStringLiteral("avi"), QStringLiteral("webm"), QStringLiteral("m4v"),
        QStringLiteral("mpg"), QStringLiteral("mpeg"), QStringLiteral("ts"),
        QStringLiteral("m2ts"), QStringLiteral("mts"), QStringLiteral("wmv"),
        QStringLiteral("flv"), QStringLiteral("vob"), QStringLiteral("3gp"),
        QStringLiteral("dv"), QStringLiteral("mxf"), QStringLiteral("y4m"),
    };
    return exts;
}

QString formatDuration(double sec) {
    if (sec <= 0.0 || !std::isfinite(sec)) {
        return QStringLiteral("—");
    }
    if (sec < 60.0) {
        return QStringLiteral("%1 s").arg(sec, 0, 'f', sec < 10 ? 1 : 0);
    }
    const auto s = static_cast<long long>(sec);
    if (s < 3600) {
        return QStringLiteral("%1m %2s").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1h %2m").arg(s / 3600).arg((s / 60) % 60, 2, 10, QLatin1Char('0'));
}

QToolButton* modeButton(const QString& text, const QString& tip, QWidget* parent) {
    auto* b = new QToolButton(parent);
    b->setText(text);
    b->setToolTip(tip);
    b->setCheckable(true);
    b->setAutoExclusive(true);
    b->setObjectName(QStringLiteral("Segment"));
    return b;
}

QTableWidgetItem* cell(const QString& text, const QString& id = QString()) {
    auto* item = new QTableWidgetItem(text);
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    if (!id.isEmpty()) {
        item->setData(Qt::UserRole, id);
    }
    item->setToolTip(text);
    return item;
}

// Plain-language advice for the most common render failures. Empty when
// there is nothing more useful to say than the error itself.
QString renderFailureHint(const QString& error, const QString& engineName) {
    const auto has = [&](const char* needle) {
        return error.contains(QLatin1String(needle), Qt::CaseInsensitive);
    };
    if (has("cannot fall back") || has("deferred AI processing") || has("CompileFailure") ||
        has("Unable to compile model")) {
        return QObject::tr(
            "The %1 engine could not run the AI model for this stage (the model failed to "
            "load or compile on this GPU).\n\n"
            "• Pick a different model under Enhancement → \"AI models per stage\", or\n"
            "• set Engine to \"Auto (best available)\": stages the engine cannot run then use "
            "the FFmpeg filter for that stage instead of AI.")
            .arg(engineName);
    }
    if (has("has no FFmpeg fallback")) {
        return QObject::tr("No engine on this system can run this stage. Try another model under "
                           "\"AI models per stage\" or another engine.");
    }
    if (has("Unknown encoder") || has("Error while opening encoder") ||
        has("Error initializing output stream")) {
        return QObject::tr("The selected codec failed to start. Choose another codec under "
                           "Export settings.");
    }
    if (has("Permission denied") || has("No such file or directory")) {
        return QObject::tr("Check that the output folder exists and is writable.");
    }
    if (has("out of memory") || has("hipErrorOutOfMemory")) {
        return QObject::tr("The GPU ran out of memory. Try a smaller output size or close other "
                           "GPU applications.");
    }
    return {};
}

}  // namespace

QString StudioWindow::newId() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
}

QString StudioWindow::statusText(ItemStatus s) {
    switch (s) {
        case ItemStatus::Queued:    return tr("Queued");
        case ItemStatus::Running:   return tr("Running");
        case ItemStatus::Done:      return tr("Done");
        case ItemStatus::Failed:    return tr("Failed");
        case ItemStatus::Cancelled: return tr("Cancelled");
    }
    return {};
}

// ─────────────────────────────────────────────────────────────────
// Construction
// ─────────────────────────────────────────────────────────────────

StudioWindow::StudioWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(tr("AMD Video Enhancer"));
    setAcceptDrops(true);
    appSettings_.load();
    modelManager_.refresh();

    runner_ = new TaskRunner(this);
    connect(runner_, &TaskRunner::progress, this, &StudioWindow::onRunnerProgress);
    connect(runner_, &TaskRunner::finished, this, &StudioWindow::onRunnerFinished);
    connect(runner_, &TaskRunner::liveFrame, this, &StudioWindow::onLiveFrame);
    connect(runner_, &TaskRunner::logLine, this, &StudioWindow::log);
    // Pipeline detail (backend choice, model compile output, fallbacks) is
    // printed on stdout/stderr; mirror it here. The capture lives for the
    // whole process because detached render threads may still print while
    // the window shuts down.
    static LogCapture* const capture = new LogCapture();
    connect(capture, &LogCapture::line, this, &StudioWindow::log, Qt::QueuedConnection);

    originalStream_ = new FrameStream(this);
    enhancedStream_ = new FrameStream(this);

    buildUi();
    buildShortcuts();
    buildStatusBar();
    resize(1600, 960);

    connect(originalStream_, &FrameStream::frameReady, this, [this](const QImage& img, double t) {
        Clip* clip = currentClip();
        if (clip == nullptr || !playing_) return;
        viewer_->setOriginal(img, QSize(clip->info.width, clip->info.height));
        clip->position = std::min(t, clip->info.durationSec);
        timeline_->setPosition(clip->position);
        updateTransportLabels();
        // Pick up a preview range the playhead just entered, drop one it left.
        if (const PreviewItem* p = previewCovering(clip->id, t)) {
            if (playEnhancedPreviewId_ != p->id && t < p->start + p->duration - 0.15) {
                playEnhancedPreviewId_ = p->id;
                playEnhancedOffset_ = p->start;
                enhancedStream_->start(p->outputPath, t - p->start, img.size(), clip->info.fps);
            }
        } else if (!playEnhancedPreviewId_.isEmpty()) {
            enhancedStream_->stop();
            playEnhancedPreviewId_.clear();
            viewer_->clearEnhanced(tr("No preview here"));
        } else if (!active_) {
            viewer_->clearEnhanced(tr("No preview here"));
        }
    });
    connect(originalStream_, &FrameStream::ended, this, [this]() {
        if (playing_) {
            stopPlayback();
        }
    });
    connect(enhancedStream_, &FrameStream::frameReady, this, [this](const QImage& img, double) {
        if (!playing_) return;
        if (const PreviewItem* p = previewById(playEnhancedPreviewId_)) {
            viewer_->setEnhanced(img, enhancedLabelFor(*p));
        }
    });

    QTimer::singleShot(0, this, [this]() {
        loadSession();
        sessionLoaded_ = true;
        if (!pendingImports_.isEmpty()) {
            const QStringList pending = pendingImports_;
            pendingImports_.clear();
            importFiles(pending);
        }
        removeStaleWorkDirs();
        probeEncoders();
        probeEngines();
        log(tr("Ready. Import videos with Ctrl+I or drop them on the window."));
    });
}

StudioWindow::~StudioWindow() = default;

void StudioWindow::buildUi() {
    auto* central = new QWidget(this);
    auto* root = new QVBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addWidget(buildTopBar());

    auto* hsplit = new QSplitter(Qt::Horizontal, central);
    hsplit->setChildrenCollapsible(false);
    hsplit->addWidget(buildMediaPanel());

    auto* vsplit = new QSplitter(Qt::Vertical, hsplit);
    vsplit->setChildrenCollapsible(false);
    vsplit->addWidget(buildCenter());
    vsplit->addWidget(buildBottomTabs());
    vsplit->setStretchFactor(0, 4);
    vsplit->setStretchFactor(1, 1);
    vsplit->setSizes({700, 220});
    hsplit->addWidget(vsplit);

    panel_ = new ControlPanel(modelManager_, hsplit);
    panel_->setMinimumWidth(320);
    hsplit->addWidget(panel_);
    hsplit->setStretchFactor(0, 0);
    hsplit->setStretchFactor(1, 1);
    hsplit->setStretchFactor(2, 0);
    hsplit->setSizes({290, 960, 360});
    root->addWidget(hsplit, 1);
    setCentralWidget(central);

    connect(panel_, &ControlPanel::settingsChanged, this, &StudioWindow::onPanelSettingsChanged);
    connect(panel_, &ControlPanel::previewRequested, this, &StudioWindow::requestPreview);
    connect(panel_, &ControlPanel::cancelPreviewRequested, this, &StudioWindow::cancelPreview);
    connect(panel_, &ControlPanel::exportRequested, this, &StudioWindow::exportCurrent);
    connect(panel_, &ControlPanel::exportAsRequested, this, &StudioWindow::exportCurrentAs);
    connect(panel_, &ControlPanel::exportAllRequested, this, &StudioWindow::exportAll);
    connect(panel_, &ControlPanel::applyToAllRequested, this, &StudioWindow::applySettingsToAll);
    connect(panel_, &ControlPanel::manageModelsRequested, this, &StudioWindow::openModelManager);
    connect(panel_, &ControlPanel::editFiltersRequested, this, &StudioWindow::openFilterDialog);
    refreshEngineHints();
}

QWidget* StudioWindow::buildTopBar() {
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("TopBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    auto* h = new QHBoxLayout(bar);
    h->setContentsMargins(14, 8, 14, 8);
    h->setSpacing(8);

    auto* icon = new QLabel(bar);
    icon->setPixmap(QApplication::windowIcon().pixmap(26, 26));
    h->addWidget(icon);
    auto* titles = new QVBoxLayout();
    titles->setSpacing(0);
    auto* title = new QLabel(tr("AMD Video Enhancer"), bar);
    title->setObjectName(QStringLiteral("AppTitle"));
    auto* subtitle = new QLabel(tr("AI upscaling, restoration and frame interpolation"), bar);
    subtitle->setObjectName(QStringLiteral("AppSubtitle"));
    titles->addWidget(title);
    titles->addWidget(subtitle);
    h->addLayout(titles);
    h->addSpacing(18);

    auto* importBtn = new QPushButton(tr("＋ Import"), bar);
    importBtn->setToolTip(tr("Add videos (Ctrl+I)"));
    connect(importBtn, &QPushButton::clicked, this, &StudioWindow::openImportDialog);
    h->addWidget(importBtn);
    h->addStretch(1);

    // View mode segmented control
    const QStringList labels = {tr("Split"), tr("Side by side"), tr("Original"), tr("Enhanced")};
    const QStringList tips = {tr("Before/after with a draggable divider (1)"),
                              tr("Original and enhanced next to each other (2)"),
                              tr("Source only (3)"), tr("Enhanced only (4)")};
    auto* seg = new QHBoxLayout();
    seg->setSpacing(0);
    for (int i = 0; i < labels.size(); ++i) {
        auto* b = modeButton(labels[i], tips[i], bar);
        if (i == 0) b->setObjectName(QStringLiteral("SegmentLeft"));
        if (i == labels.size() - 1) b->setObjectName(QStringLiteral("SegmentRight"));
        connect(b, &QToolButton::clicked, this, [this, i]() { setViewMode(i); });
        modeButtons_.push_back(b);
        seg->addWidget(b);
    }
    modeButtons_[0]->setChecked(true);
    h->addLayout(seg);

    zoomCombo_ = new QComboBox(bar);
    zoomCombo_->setToolTip(tr("Zoom (wheel over the viewer, double-click toggles 100 %)"));
    zoomCombo_->addItem(tr("Fit"), 0.0);
    for (int z : {25, 50, 100, 200, 400, 800}) {
        zoomCombo_->addItem(QStringLiteral("%1 %").arg(z), z / 100.0);
    }
    zoomCombo_->setMinimumWidth(96);
    h->addWidget(zoomCombo_);
    h->addStretch(1);

    auto* engineLabel = new QLabel(tr("Engine"), bar);
    engineLabel->setObjectName(QStringLiteral("Muted"));
    h->addWidget(engineLabel);
    engineCombo_ = new QComboBox(bar);
    engineCombo_->addItem(tr("Auto (best available)"), static_cast<int>(ave::BackendType::Auto));
    engineCombo_->addItem(tr("MiGraphX (ROCm)"), static_cast<int>(ave::BackendType::MiGraphX));
    engineCombo_->addItem(tr("ROCm / HIP"), static_cast<int>(ave::BackendType::RocmHip));
    engineCombo_->addItem(tr("Vulkan Compute"), static_cast<int>(ave::BackendType::VulkanCompute));
    engineCombo_->addItem(tr("NCNN (Vulkan)"), static_cast<int>(ave::BackendType::NcnnVulkan));
    engineCombo_->addItem(tr("GLSL Shader"), static_cast<int>(ave::BackendType::GlslShader));
    engineCombo_->addItem(tr("VapourSynth"), static_cast<int>(ave::BackendType::VapourSynth));
    engineCombo_->setToolTip(tr("Which accelerator runs the AI stages"));
    if (const int i = engineCombo_->findData(static_cast<int>(appSettings_.defaultBackend)); i >= 0) {
        engineCombo_->setCurrentIndex(i);
    }
    h->addWidget(engineCombo_);
    connect(engineCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        appSettings_.defaultBackend = currentEngine();
        appSettings_.save();
        refreshEngineHints();
        if (runner_ != nullptr) runner_->releaseEngine();  // the old engine's models are no longer needed
    });

    auto* modelsBtn = new QPushButton(tr("Models"), bar);
    modelsBtn->setToolTip(tr("Download and compile AI models"));
    connect(modelsBtn, &QPushButton::clicked, this, &StudioWindow::openModelManager);
    h->addWidget(modelsBtn);

    auto* more = new QToolButton(bar);
    more->setText(QStringLiteral("⋯"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(more);
    menu->addAction(tr("Preferences…"), this, &StudioWindow::openSettingsDialog);
    menu->addAction(tr("Check GPU backends…"), this, &StudioWindow::showBackendProbe);
    menu->addSeparator();
    menu->addAction(tr("Advanced pipeline editor…"), this, &StudioWindow::openClassicWindow);
    menu->addAction(tr("Open export folder"), this, &StudioWindow::openOutputFolder);
    menu->addSeparator();
    menu->addAction(tr("Keyboard shortcuts"), this, [this]() {
        QMessageBox::information(
            this, tr("Keyboard shortcuts"),
            tr("Space\tPlay / pause\n"
               "← / →\tPrevious / next frame\n"
               "Shift+← / →\tBack / forward 1 second\n"
               "Home / End\tJump to trim in / out\n"
               "I / O\tSet trim in / out at the playhead\n"
               "P\tPreview from the playhead\n"
               "Ctrl+E\tExport current video\n"
               "Ctrl+I\tImport videos\n"
               "1 – 4\tSplit / side by side / original / enhanced\n"
               "Z\tZoom to fit\n"
               "Delete\tRemove selected videos"));
    });
    more->setMenu(menu);
    h->addWidget(more);
    return bar;
}

QWidget* StudioWindow::buildMediaPanel() {
    auto* panel = new QWidget(this);
    panel->setObjectName(QStringLiteral("SidePanel"));
    panel->setAttribute(Qt::WA_StyledBackground, true);
    panel->setMinimumWidth(230);
    auto* v = new QVBoxLayout(panel);
    v->setContentsMargins(0, 12, 0, 8);
    v->setSpacing(6);
    auto* head = new QHBoxLayout();
    head->setContentsMargins(14, 0, 10, 0);
    auto* title = new QLabel(tr("VIDEOS"), panel);
    title->setObjectName(QStringLiteral("PanelHeader"));
    mediaCount_ = new QLabel(panel);
    mediaCount_->setObjectName(QStringLiteral("Muted"));
    auto* add = new QToolButton(panel);
    add->setObjectName(QStringLiteral("Flat"));
    add->setText(QStringLiteral("＋"));
    add->setToolTip(tr("Import videos (Ctrl+I)"));
    connect(add, &QToolButton::clicked, this, &StudioWindow::openImportDialog);
    head->addWidget(title);
    head->addWidget(mediaCount_);
    head->addStretch(1);
    head->addWidget(add);
    v->addLayout(head);

    mediaList_ = new QListWidget(panel);
    mediaList_->setItemDelegate(new MediaItemDelegate(mediaList_));
    mediaList_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    mediaList_->setMouseTracking(true);
    mediaList_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    mediaList_->setContextMenuPolicy(Qt::CustomContextMenu);
    mediaList_->setStyleSheet(QStringLiteral("QListWidget { background: #1b1c20; }"));
    v->addWidget(mediaList_, 1);
    connect(mediaList_, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem* item, QListWidgetItem*) {
                if (item != nullptr) {
                    selectClip(item->data(RoleClipId).toString());
                }
            });
    connect(mediaList_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* item = mediaList_->itemAt(pos);
        if (item == nullptr) return;
        const QString id = item->data(RoleClipId).toString();
        QMenu menu(this);
        menu.addAction(tr("Export"), this, [this, id]() { exportClip(id); });
        menu.addAction(tr("Show in folder"), this, [this, id]() {
            if (Clip* c = clipById(id)) {
                QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(c->path).absolutePath()));
            }
        });
        if (Clip* c = clipById(id); c != nullptr && !c->lastExportPath.isEmpty()) {
            menu.addAction(tr("Open exported file"), this, [this, id]() {
                if (Clip* cc = clipById(id)) {
                    QDesktopServices::openUrl(QUrl::fromLocalFile(cc->lastExportPath));
                }
            });
        }
        menu.addSeparator();
        menu.addAction(tr("Remove from list"), this, &StudioWindow::removeSelectedClips);
        menu.exec(mediaList_->viewport()->mapToGlobal(pos));
    });

    auto* hintLabel = new QLabel(tr("Drop videos anywhere in the window."), panel);
    hintLabel->setObjectName(QStringLiteral("Hint"));
    hintLabel->setContentsMargins(14, 0, 14, 0);
    v->addWidget(hintLabel);
    refreshMediaHeader();
    return panel;
}

QWidget* StudioWindow::buildCenter() {
    auto* center = new QWidget(this);
    auto* v = new QVBoxLayout(center);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    viewer_ = new CompareViewer(center);
    v->addWidget(viewer_, 1);
    connect(viewer_, &CompareViewer::filesDropped, this, &StudioWindow::importFiles);
    connect(viewer_, &CompareViewer::zoomChanged, this, [this](double zoom, bool fit) {
        QSignalBlocker block(zoomCombo_);
        zoomCombo_->setItemText(0, fit ? tr("Fit (%1 %)").arg(std::lround(zoom * 100)) : tr("Fit"));
        if (fit) {
            zoomCombo_->setCurrentIndex(0);
        } else {
            const int i = zoomCombo_->findData(zoom);
            if (i >= 0) {
                zoomCombo_->setCurrentIndex(i);
            } else {
                zoomCombo_->setEditText(QString());
                zoomCombo_->setItemText(0, tr("Fit"));
                zoomCombo_->setCurrentIndex(-1);
                zoomCombo_->setPlaceholderText(QStringLiteral("%1 %").arg(std::lround(zoom * 100)));
            }
        }
        // Higher zoom needs sharper source frames.
        if (!playing_ && !fit && zoom > 0.6) {
            requestFrames(true);
        }
    });
    connect(zoomCombo_, &QComboBox::activated, this, [this](int i) {
        const double z = zoomCombo_->itemData(i).toDouble();
        if (z <= 0.0) {
            viewer_->zoomToFit();
        } else {
            viewer_->setZoom(z);
        }
    });

    // Transport row
    auto* transport = new QWidget(center);
    transport->setObjectName(QStringLiteral("Transport"));
    transport->setAttribute(Qt::WA_StyledBackground, true);
    auto* th = new QHBoxLayout(transport);
    th->setContentsMargins(12, 6, 12, 2);
    th->setSpacing(4);
    auto flat = [transport](const QString& text, const QString& tip) {
        auto* b = new QToolButton(transport);
        b->setObjectName(QStringLiteral("Flat"));
        b->setText(text);
        b->setToolTip(tip);
        b->setMinimumWidth(30);
        return b;
    };
    auto* toIn = flat(QStringLiteral("⇤"), tr("Jump to trim in (Home)"));
    auto* back = flat(QStringLiteral("◂"), tr("Previous frame (←)"));
    playButton_ = flat(QStringLiteral("▶"), tr("Play / pause (Space)"));
    QFont pf = playButton_->font();
    pf.setPointSizeF(pf.pointSizeF() * 1.3);
    playButton_->setFont(pf);
    auto* fwd = flat(QStringLiteral("▸"), tr("Next frame (→)"));
    auto* toOut = flat(QStringLiteral("⇥"), tr("Jump to trim out (End)"));
    for (auto* b : {toIn, back, playButton_, fwd, toOut}) th->addWidget(b);
    timecode_ = new QLabel(transport);
    timecode_->setObjectName(QStringLiteral("Timecode"));
    th->addSpacing(8);
    th->addWidget(timecode_);
    th->addStretch(1);
    trimLabel_ = new QLabel(transport);
    trimLabel_->setObjectName(QStringLiteral("Muted"));
    th->addWidget(trimLabel_);
    auto* setIn = new QPushButton(tr("Set in"), transport);
    setIn->setToolTip(tr("Start the export here (I)"));
    auto* setOut = new QPushButton(tr("Set out"), transport);
    setOut->setToolTip(tr("End the export here (O)"));
    auto* reset = flat(QStringLiteral("↺"), tr("Reset trim to the whole video"));
    th->addWidget(setIn);
    th->addWidget(setOut);
    th->addWidget(reset);
    v->addWidget(transport);

    connect(toIn, &QToolButton::clicked, this, [this]() {
        if (Clip* c = currentClip()) seekTo(c->trimIn, true);
    });
    connect(toOut, &QToolButton::clicked, this, [this]() {
        if (Clip* c = currentClip()) {
            seekTo(c->trimOut > 0 ? c->trimOut : c->info.durationSec, true);
        }
    });
    connect(back, &QToolButton::clicked, this, [this]() { stepFrames(-1); });
    connect(fwd, &QToolButton::clicked, this, [this]() { stepFrames(1); });
    connect(playButton_, &QToolButton::clicked, this, &StudioWindow::togglePlay);
    connect(setIn, &QPushButton::clicked, this, &StudioWindow::setTrimIn);
    connect(setOut, &QPushButton::clicked, this, &StudioWindow::setTrimOut);
    connect(reset, &QToolButton::clicked, this, &StudioWindow::resetTrim);

    timeline_ = new TimelineWidget(center);
    v->addWidget(timeline_);
    connect(timeline_, &TimelineWidget::seekRequested, this, [this](double t) {
        seekTo(t, !scrubbing_);
    });
    connect(timeline_, &TimelineWidget::scrubbing, this, [this](bool on) {
        scrubbing_ = on;
        if (on && playing_) {
            stopPlayback();
        }
        if (!on) {
            requestFrames(true);
        }
    });
    connect(timeline_, &TimelineWidget::trimChanged, this, &StudioWindow::applyTrimToClip);
    updateTransportLabels();
    return center;
}

QWidget* StudioWindow::buildBottomTabs() {
    tabs_ = new QTabWidget(this);
    tabs_->setDocumentMode(true);

    // Previews
    auto* previews = new QWidget(tabs_);
    auto* pv = new QVBoxLayout(previews);
    pv->setContentsMargins(8, 6, 8, 6);
    pv->setSpacing(6);
    auto* pbar = new QHBoxLayout();
    auto* compare = new QPushButton(tr("Compare"), previews);
    compare->setToolTip(tr("Jump to this preview and compare it (double-click)"));
    auto* restore = new QPushButton(tr("Restore settings"), previews);
    restore->setToolTip(tr("Put the settings this preview was rendered with back on its video"));
    auto* open = new QPushButton(tr("Open file"), previews);
    auto* remove = new QPushButton(tr("Remove"), previews);
    auto* clear = new QPushButton(tr("Clear all"), previews);
    for (auto* b : {compare, restore, open, remove}) pbar->addWidget(b);
    pbar->addStretch(1);
    pbar->addWidget(clear);
    pv->addLayout(pbar);
    previewTable_ = new QTableWidget(0, 6, previews);
    previewTable_->setHorizontalHeaderLabels(
        {tr("#"), tr("Video"), tr("Range"), tr("Settings"), tr("Status"), tr("Render time")});
    previewTable_->verticalHeader()->setVisible(false);
    previewTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    previewTable_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    previewTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    previewTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    previewTable_->setColumnWidth(1, 200);
    previewTable_->setColumnWidth(2, 120);
    previewTable_->setColumnWidth(4, 110);
    previewTable_->setShowGrid(false);
    pv->addWidget(previewTable_, 1);
    tabs_->addTab(previews, tr("Previews"));
    connect(previewTable_, &QTableWidget::cellDoubleClicked, this, [this](int, int) {
        comparePreview(selectedPreviewId());
    });
    connect(compare, &QPushButton::clicked, this, [this]() { comparePreview(selectedPreviewId()); });
    connect(restore, &QPushButton::clicked, this,
            [this]() { restorePreviewSettings(selectedPreviewId()); });
    connect(open, &QPushButton::clicked, this, [this]() {
        if (const PreviewItem* p = previewById(selectedPreviewId());
            p != nullptr && p->status == ItemStatus::Done) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(p->outputPath));
        }
    });
    connect(remove, &QPushButton::clicked, this, &StudioWindow::removeSelectedPreviews);
    connect(clear, &QPushButton::clicked, this, &StudioWindow::clearPreviews);

    // Export queue
    auto* queue = new QWidget(tabs_);
    auto* qv = new QVBoxLayout(queue);
    qv->setContentsMargins(8, 6, 8, 6);
    qv->setSpacing(6);
    auto* qbar = new QHBoxLayout();
    pauseButton_ = new QPushButton(tr("Pause"), queue);
    pauseButton_->setToolTip(tr("Pause the running render; nothing new starts while paused"));
    cancelExportButton_ = new QPushButton(tr("Cancel current"), queue);
    auto* qremove = new QPushButton(tr("Remove"), queue);
    auto* qclear = new QPushButton(tr("Clear finished"), queue);
    auto* qopen = new QPushButton(tr("Open folder"), queue);
    for (auto* b : {pauseButton_, cancelExportButton_, qremove}) qbar->addWidget(b);
    qbar->addStretch(1);
    qbar->addWidget(qclear);
    qbar->addWidget(qopen);
    qv->addLayout(qbar);
    exportTable_ = new QTableWidget(0, 5, queue);
    exportTable_->setHorizontalHeaderLabels(
        {tr("Video"), tr("Output"), tr("Status"), tr("Progress"), tr("Time")});
    exportTable_->verticalHeader()->setVisible(false);
    exportTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    exportTable_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    exportTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    exportTable_->setColumnWidth(0, 200);
    exportTable_->setColumnWidth(2, 220);
    exportTable_->setColumnWidth(3, 160);
    exportTable_->setColumnWidth(4, 130);
    exportTable_->setShowGrid(false);
    qv->addWidget(exportTable_, 1);
    tabs_->addTab(queue, tr("Export queue"));
    connect(pauseButton_, &QPushButton::clicked, this, &StudioWindow::togglePause);
    connect(cancelExportButton_, &QPushButton::clicked, this, &StudioWindow::cancelCurrentExport);
    connect(qremove, &QPushButton::clicked, this, &StudioWindow::removeSelectedExports);
    connect(qclear, &QPushButton::clicked, this, &StudioWindow::clearFinishedExports);
    connect(qopen, &QPushButton::clicked, this, &StudioWindow::openOutputFolder);
    connect(exportTable_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        const QString id = exportTable_->item(row, 0)->data(Qt::UserRole).toString();
        if (const ExportItem* e = exportById(id); e != nullptr && e->status == ItemStatus::Done) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(e->outputPath));
        }
    });

    // Log
    logView_ = new QPlainTextEdit(tabs_);
    logView_->setReadOnly(true);
    logView_->setMaximumBlockCount(5000);
    QFont mono(QStringLiteral("monospace"));
    mono.setPointSizeF(9);
    logView_->setFont(mono);
    tabs_->addTab(logView_, tr("Log"));
    tabs_->setMinimumHeight(140);
    refreshExportTable();
    return tabs_;
}

void StudioWindow::buildShortcuts() {
    auto add = [this](const QKeySequence& seq, auto fn) {
        auto* sc = new QShortcut(seq, this);
        sc->setContext(Qt::WindowShortcut);
        connect(sc, &QShortcut::activated, this, fn);
    };
    add(QKeySequence(Qt::Key_Space), [this]() { togglePlay(); });
    add(QKeySequence(Qt::Key_Left), [this]() { stepFrames(-1); });
    add(QKeySequence(Qt::Key_Right), [this]() { stepFrames(1); });
    add(QKeySequence(Qt::SHIFT | Qt::Key_Left), [this]() {
        if (Clip* c = currentClip()) seekTo(c->position - 1.0, true);
    });
    add(QKeySequence(Qt::SHIFT | Qt::Key_Right), [this]() {
        if (Clip* c = currentClip()) seekTo(c->position + 1.0, true);
    });
    add(QKeySequence(Qt::Key_Home), [this]() {
        if (Clip* c = currentClip()) seekTo(c->trimIn, true);
    });
    add(QKeySequence(Qt::Key_End), [this]() {
        if (Clip* c = currentClip()) seekTo(c->trimOut > 0 ? c->trimOut : c->info.durationSec, true);
    });
    add(QKeySequence(Qt::Key_I), [this]() { setTrimIn(); });
    add(QKeySequence(Qt::Key_O), [this]() { setTrimOut(); });
    add(QKeySequence(Qt::Key_P), [this]() { requestPreview(2.0); });
    add(QKeySequence(Qt::CTRL | Qt::Key_E), [this]() { exportCurrent(); });
    add(QKeySequence(Qt::CTRL | Qt::Key_I), [this]() { openImportDialog(); });
    add(QKeySequence(Qt::Key_1), [this]() { setViewMode(0); });
    add(QKeySequence(Qt::Key_2), [this]() { setViewMode(1); });
    add(QKeySequence(Qt::Key_3), [this]() { setViewMode(2); });
    add(QKeySequence(Qt::Key_4), [this]() { setViewMode(3); });
    add(QKeySequence(Qt::Key_Z), [this]() { viewer_->zoomToFit(); });
    add(QKeySequence(Qt::Key_Delete), [this]() {
        if (mediaList_->hasFocus()) removeSelectedClips();
    });
}

void StudioWindow::buildStatusBar() {
    statusEngine_ = new QLabel(this);
    statusQueue_ = new QLabel(this);
    statusTelemetry_ = new QLabel(this);
    statusBar()->addWidget(statusEngine_, 0);
    statusBar()->addWidget(statusQueue_, 1);
    statusBar()->addPermanentWidget(statusTelemetry_);
    telemetryTimer_ = new QTimer(this);
    telemetryTimer_->setInterval(2000);
    connect(telemetryTimer_, &QTimer::timeout, this, &StudioWindow::requestTelemetry);
    // The engine and its models stay loaded between renders so the next
    // preview starts at once; give the GPU memory back after a quiet spell.
    engineIdleTimer_ = new QTimer(this);
    engineIdleTimer_->setSingleShot(true);
    engineIdleTimer_->setInterval(10 * 60 * 1000);
    connect(engineIdleTimer_, &QTimer::timeout, this, [this]() {
        if (rendering() || !runner_->engineLoaded()) return;
        runner_->releaseEngine();
        log(tr("Unloaded the AI engine after 10 idle minutes to free GPU memory."));
    });
    refreshEngineHints();
    statusQueue_->setText(tr("Idle"));
    statusTelemetry_->setText(tr("GPU telemetry appears while rendering"));
}

// ─────────────────────────────────────────────────────────────────
// Clips
// ─────────────────────────────────────────────────────────────────

void StudioWindow::openImportDialog() {
    QStringList patterns;
    for (const auto& e : videoExtensions()) patterns << QStringLiteral("*.") + e;
    const QString startDir = appSettings_.lastInputPath.empty()
        ? QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)
        : QFileInfo(QString::fromStdString(appSettings_.lastInputPath)).absolutePath();
    const QStringList files = QFileDialog::getOpenFileNames(
        this, tr("Import videos"), startDir,
        tr("Videos (%1);;All files (*)").arg(patterns.join(QLatin1Char(' '))));
    importFiles(files);
}

void StudioWindow::importFiles(const QStringList& paths) {
    if (!sessionLoaded_) {
        // Files from the command line arrive before the saved session is
        // read. Adding them now would save a session holding only them and
        // lose the rest; they are added right after the session instead.
        pendingImports_ += paths;
        return;
    }
    QString firstNew;
    QString firstExisting;  // path of the first file that was already listed
    bool addedFromFolders = false;  // a folder's new files are already selected
    int skipped = 0;
    for (const QString& raw : paths) {
        QFileInfo fi(raw);
        if (fi.isDir()) {
            QStringList inner;
            for (const auto& entry : QDir(fi.absoluteFilePath()).entryInfoList(QDir::Files, QDir::Name)) {
                if (videoExtensions().contains(entry.suffix().toLower())) {
                    inner << entry.absoluteFilePath();
                }
            }
            const std::size_t before = clips_.size();
            importFiles(inner);
            addedFromFolders = addedFromFolders || clips_.size() > before;
            continue;
        }
        if (!fi.isFile()) {
            ++skipped;
            continue;
        }
        const QString path = fi.absoluteFilePath();
        const bool exists = std::any_of(clips_.begin(), clips_.end(),
                                        [&](const Clip& c) { return c.path == path; });
        if (exists) {
            if (firstExisting.isEmpty()) {
                firstExisting = path;
            }
            continue;
        }
        const QString id = addClip(path);
        if (firstNew.isEmpty()) firstNew = id;
        appSettings_.lastInputPath = path.toStdString();
    }
    if (skipped > 0) {
        log(tr("Skipped %1 item(s) that are not files.").arg(skipped));
    }
    if (!firstNew.isEmpty()) {
        appSettings_.save();
        for (int i = 0; i < mediaList_->count(); ++i) {
            if (mediaList_->item(i)->data(RoleClipId).toString() == firstNew) {
                mediaList_->setCurrentRow(i);
                break;
            }
        }
        saveSession();
    } else if (!firstExisting.isEmpty() && !addedFromFolders) {
        // Nothing new, but the file asked for is in the list: show it.
        for (int i = 0; i < mediaList_->count(); ++i) {
            const Clip* c = clipById(mediaList_->item(i)->data(RoleClipId).toString());
            if (c != nullptr && c->path == firstExisting) {
                mediaList_->setCurrentRow(i);
                break;
            }
        }
    }
}

QString StudioWindow::addClip(const QString& path, const ClipSettings* settings, double trimIn,
                              double trimOut) {
    Clip clip;
    clip.id = newId();
    clip.path = path;
    clip.trimIn = trimIn;
    clip.trimOut = trimOut;
    if (settings != nullptr) {
        clip.settings = *settings;
    } else if (Clip* cur = currentClip()) {
        // New videos start from the settings of the one being edited.
        clip.settings = cur->settings;
    } else {
        clip.settings.codec = appSettings_.defaultCodec;
        clip.settings.crf = appSettings_.defaultCrf;
        clip.settings.preset = appSettings_.defaultPreset;
        clip.settings.profile = appSettings_.defaultProfile;
        clip.settings.suffix = appSettings_.outputSuffix;
        if (findEncoder(QString::fromStdString(clip.settings.codec)) == nullptr) {
            clip.settings.codec = "libx264";
            clip.settings.preset = "medium";
            clip.settings.profile.clear();
        }
    }
    // Defaults from Preferences or an older session may not fit the encoder
    // (a preset or container it does not have).
    normalizeEncoderSettings(clip.settings);
    clips_.push_back(clip);

    auto* item = new QListWidgetItem(QFileInfo(path).fileName());
    item->setData(RoleClipId, clip.id);
    item->setToolTip(path);
    mediaList_->addItem(item);
    refreshClipItem(clip.id);
    refreshMediaHeader();
    probeClip(clip.id);
    log(tr("Imported %1").arg(path));
    return clip.id;
}

void StudioWindow::probeClip(const QString& id) {
    Clip* clip = clipById(id);
    if (clip == nullptr) return;
    const std::string path = clip->path.toStdString();
    QPointer<StudioWindow> self(this);
    std::thread([self, id, path]() {
        std::string error;
        const auto probe = ave::probeVideoStream(path, error);
        SourceInfo info;
        if (probe.has_value()) {
            info.width = static_cast<int>(probe->width);
            info.height = static_cast<int>(probe->height);
            info.fps = probe->effectiveFrameRate(0.0);
            info.durationSec = probe->durationSec.value_or(0.0);
            if (info.durationSec <= 0.0 && info.fps > 0.0) {
                info.durationSec = static_cast<double>(probe->estimatedFrameCount()) / info.fps;
            }
        }
        const QString qerr = QString::fromStdString(error);
        QMetaObject::invokeMethod(self, [self, id, info, qerr]() {
            if (!self) return;
            Clip* c = self->clipById(id);
            if (c == nullptr) return;
            c->probed = true;
            if (!info.valid()) {
                c->probeError = qerr.isEmpty() ? tr("Not a readable video") : qerr;
                self->log(tr("Cannot read %1: %2").arg(c->path, c->probeError));
                self->refreshClipItem(id);
                if (id == self->currentClipId_) self->selectClip(id);
                return;
            }
            c->info = info;
            if (c->trimOut > info.durationSec) c->trimOut = 0.0;
            self->refreshClipItem(id);
            const QString clipPath = c->path;
            grabFrameAsync(self, clipPath, std::min(1.0, info.durationSec * 0.1), 120,
                           [self, id](const QImage& img, const QString&) {
                               if (!self) return;
                               if (Clip* cc = self->clipById(id)) {
                                   cc->thumb = img;
                                   self->refreshClipItem(id);
                               }
                           });
            if (id == self->currentClipId_) {
                self->selectClip(id);
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void StudioWindow::removeSelectedClips() {
    QStringList ids;
    for (auto* item : mediaList_->selectedItems()) {
        ids << item->data(RoleClipId).toString();
    }
    if (ids.isEmpty()) return;
    for (const auto& id : ids) {
        const bool busy = std::any_of(exports_.begin(), exports_.end(), [&](const ExportItem& e) {
            return e.clipId == id && (e.status == ItemStatus::Running || e.status == ItemStatus::Queued);
        });
        if (busy) {
            QMessageBox::information(this, tr("Remove video"),
                                     tr("A video with queued or running exports can't be removed. "
                                        "Cancel or remove its exports first."));
            return;
        }
    }
    if (playing_) stopPlayback();
    for (const auto& id : ids) {
        for (int i = mediaList_->count() - 1; i >= 0; --i) {
            if (mediaList_->item(i)->data(RoleClipId).toString() == id) {
                delete mediaList_->takeItem(i);
            }
        }
        clips_.erase(std::remove_if(clips_.begin(), clips_.end(),
                                    [&](const Clip& c) { return c.id == id; }),
                     clips_.end());
        // Previews of a removed video go too (files included), unless rendering.
        for (auto it = previews_.begin(); it != previews_.end();) {
            if (it->clipId == id && it->status != ItemStatus::Running) {
                QFile::remove(it->outputPath);
                it = previews_.erase(it);
            } else {
                ++it;
            }
        }
    }
    refreshPreviewTable();
    refreshMediaHeader();
    if (clipById(currentClipId_) == nullptr) {
        currentClipId_.clear();
        if (mediaList_->count() > 0) {
            mediaList_->setCurrentRow(0);
        } else {
            selectClip(QString());
        }
    }
    saveSession();
}

StudioWindow::Clip* StudioWindow::clipById(const QString& id) {
    for (auto& c : clips_) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

StudioWindow::Clip* StudioWindow::currentClip() {
    return clipById(currentClipId_);
}

void StudioWindow::selectClip(const QString& id) {
    if (playing_) stopPlayback();
    currentClipId_ = id;
    activePreviewId_.clear();
    Clip* clip = currentClip();
    if (clip == nullptr) {
        viewer_->clearAll(tr("Drop videos here or click Import"));
        timeline_->clear();
        panel_->setHasClip(false, static_cast<int>(clips_.size()));
        updateTransportLabels();
        return;
    }
    panel_->setSettings(clip->settings, clip->info);
    panel_->setHasClip(clip->probed && clip->probeError.isEmpty(), static_cast<int>(clips_.size()));
    if (!clip->probed) {
        viewer_->clearAll(tr("Reading %1…").arg(QFileInfo(clip->path).fileName()));
        timeline_->clear();
        updateTransportLabels();
        return;
    }
    if (!clip->probeError.isEmpty()) {
        viewer_->clearAll(tr("Can't read this file:\n%1").arg(clip->probeError));
        timeline_->clear();
        updateTransportLabels();
        return;
    }
    viewer_->clearAll(QString());
    timeline_->setDuration(clip->info.durationSec, clip->info.fps);
    timeline_->setTrim(clip->trimIn, clip->trimOut);
    timeline_->setFilmstrip(clip->filmstrip);
    timeline_->setPosition(clip->position);
    ensureFilmstrip(*clip);
    refreshTimelineRanges();
    // Prefer the newest finished preview of this video for comparison.
    for (auto it = previews_.rbegin(); it != previews_.rend(); ++it) {
        if (it->clipId == id && it->status == ItemStatus::Done) {
            activePreviewId_ = it->id;
            break;
        }
    }
    updateTransportLabels();
    requestFrames(true);
}

void StudioWindow::ensureFilmstrip(Clip& clip) {
    if (clip.filmstripRequested || clip.info.durationSec <= 0.0) return;
    clip.filmstripRequested = true;
    const QString id = clip.id;
    auto* builder = new FilmstripBuilder(clip.path, clip.info.durationSec, 14, 60, this);
    connect(builder, &FilmstripBuilder::finished, this, [this, id, builder](const QImage& strip) {
        builder->deleteLater();
        if (Clip* c = clipById(id)) {
            c->filmstrip = strip;
            if (id == currentClipId_) timeline_->setFilmstrip(strip);
        }
    });
    builder->start();
}

void StudioWindow::refreshClipItem(const QString& id) {
    Clip* clip = clipById(id);
    if (clip == nullptr) return;
    QListWidgetItem* item = nullptr;
    for (int i = 0; i < mediaList_->count(); ++i) {
        if (mediaList_->item(i)->data(RoleClipId).toString() == id) {
            item = mediaList_->item(i);
            break;
        }
    }
    if (item == nullptr) return;

    QString meta;
    if (!clip->probed) {
        meta = tr("Reading…");
    } else if (!clip->probeError.isEmpty()) {
        meta = tr("Unreadable");
    } else {
        meta = QStringLiteral("%1×%2 · %3 fps · %4")
                   .arg(clip->info.width)
                   .arg(clip->info.height)
                   .arg(clip->info.fps, 0, 'g', 4)
                   .arg(formatTimecode(clip->info.durationSec));
        const double out = clip->trimOut > 0 ? clip->trimOut : clip->info.durationSec;
        if (clip->trimIn > 0.0 || (clip->trimOut > 0.0 && clip->trimOut < clip->info.durationSec)) {
            meta += tr(" · ✂ %1").arg(formatTimecode(out - clip->trimIn));
        }
    }
    item->setData(RoleMeta, meta);
    item->setData(RoleThumb, clip->thumb);

    QString status;
    StatusKind kind = StatusKind::None;
    double progress = -1.0;
    if (!clip->probeError.isEmpty()) {
        status = tr("Can't read");
        kind = StatusKind::Error;
    } else {
        const ExportItem* running = nullptr;
        const ExportItem* queued = nullptr;
        const ExportItem* last = nullptr;
        for (const auto& e : exports_) {
            if (e.clipId != id) continue;
            if (e.status == ItemStatus::Running) running = &e;
            else if (e.status == ItemStatus::Queued && queued == nullptr) queued = &e;
            last = &e;
        }
        const PreviewItem* previewRunning = nullptr;
        bool hasPreview = false;
        for (const auto& p : previews_) {
            if (p.clipId != id) continue;
            if (p.status == ItemStatus::Running) previewRunning = &p;
            if (p.status == ItemStatus::Done) hasPreview = true;
        }
        if (running != nullptr) {
            status = tr("Exporting %1%").arg(std::lround(running->progress * 100));
            kind = StatusKind::Busy;
            progress = running->progress;
        } else if (previewRunning != nullptr) {
            status = tr("Previewing %1%").arg(std::lround(previewRunning->progress * 100));
            kind = StatusKind::Busy;
            progress = previewRunning->progress;
        } else if (queued != nullptr) {
            status = tr("Queued");
            kind = StatusKind::Busy;
        } else if (last != nullptr && last->status == ItemStatus::Done) {
            status = tr("Exported");
            kind = StatusKind::Success;
        } else if (last != nullptr && last->status == ItemStatus::Failed) {
            status = tr("Export failed");
            kind = StatusKind::Error;
        } else if (hasPreview) {
            status = tr("Previewed");
            kind = StatusKind::Info;
        } else if (clip->probed) {
            status = tr("Ready");
        }
    }
    item->setData(RoleStatus, status);
    item->setData(RoleStatusKind, static_cast<int>(kind));
    item->setData(RoleProgress, progress);
}

void StudioWindow::refreshMediaHeader() {
    if (mediaCount_ != nullptr) {
        mediaCount_->setText(clips_.empty() ? QString() : QStringLiteral("  %1").arg(clips_.size()));
    }
}

// ─────────────────────────────────────────────────────────────────
// Viewer / transport
// ─────────────────────────────────────────────────────────────────

void StudioWindow::setViewMode(int mode) {
    if (mode < 0 || mode >= static_cast<int>(modeButtons_.size())) return;
    modeButtons_[static_cast<std::size_t>(mode)]->setChecked(true);
    viewer_->setMode(static_cast<CompareViewer::Mode>(mode));
}

const StudioWindow::PreviewItem* StudioWindow::previewCovering(const QString& clipId,
                                                               double t) const {
    auto covers = [&](const PreviewItem& p) {
        return p.clipId == clipId && p.status == ItemStatus::Done && t >= p.start - 1e-3 &&
               t < p.start + p.duration;
    };
    for (const auto& p : previews_) {
        if (p.id == activePreviewId_ && covers(p)) return &p;
    }
    for (auto it = previews_.rbegin(); it != previews_.rend(); ++it) {
        if (covers(*it)) return &*it;
    }
    return nullptr;
}

QString StudioWindow::enhancedLabelFor(const PreviewItem& preview) const {
    QString label = tr("Preview %1").arg(preview.number);
    for (const auto& c : clips_) {
        if (c.id == preview.clipId &&
            QJsonDocument(toJson(c.settings)) != QJsonDocument(toJson(preview.settings))) {
            label += tr(" · older settings");
        }
    }
    return label;
}

void StudioWindow::seekTo(double seconds, bool precise) {
    Clip* clip = currentClip();
    if (clip == nullptr || !clip->info.valid()) return;
    if (playing_) stopPlayback();
    const double maxT = std::max(0.0, clip->info.durationSec - (clip->info.fps > 0 ? 1.0 / clip->info.fps : 0.04));
    clip->position = std::clamp(seconds, 0.0, maxT);
    timeline_->setPosition(clip->position);
    updateTransportLabels();
    requestFrames(precise);
}

void StudioWindow::stepFrames(int frames) {
    Clip* clip = currentClip();
    if (clip == nullptr || clip->info.fps <= 0.0) return;
    // Land on frame boundaries so stepping is exact.
    const double frame = std::floor(clip->position * clip->info.fps + 0.5) + frames;
    seekTo(frame / clip->info.fps, true);
}

void StudioWindow::requestFrames(bool precise) {
    Clip* clip = currentClip();
    if (clip == nullptr || !clip->info.valid() || playing_) return;
    const quint64 serial = ++frameSerial_;
    const double t = clip->position;
    const QString clipId = clip->id;
    const QSize sourceSize(clip->info.width, clip->info.height);
    // While scrubbing use small frames so the viewer keeps up.
    const int maxH = precise ? 2160 : 360;
    QPointer<StudioWindow> self(this);
    grabFrameAsync(this, clip->path, t, maxH,
                   [self, serial, clipId, sourceSize](const QImage& img, const QString& err) {
                       if (!self || serial != self->frameSerial_ || clipId != self->currentClipId_) return;
                       if (img.isNull()) {
                           self->log(tr("Frame decode failed: %1").arg(err));
                           return;
                       }
                       self->viewer_->setOriginal(img, sourceSize);
                   });

    if (active_ && active_->isPreview) {
        // Live frames from the running preview fill the enhanced side.
        if (const PreviewItem* p = previewById(active_->itemId); p != nullptr && p->clipId == clipId) {
            return;
        }
    }
    const PreviewItem* p = previewCovering(clipId, t);
    if (p == nullptr) {
        bool any = std::any_of(previews_.begin(), previews_.end(), [&](const PreviewItem& pi) {
            return pi.clipId == clipId && pi.status == ItemStatus::Done;
        });
        viewer_->clearEnhanced(any ? tr("No preview at this point.\nPress P to render one here, "
                                        "or pick a blue range on the timeline.")
                                   : tr("Press Preview (P) to render a few seconds\nfrom the "
                                        "playhead and compare."));
        return;
    }
    const QString previewPath = p->outputPath;
    const QString label = enhancedLabelFor(*p);
    const double offset = t - p->start;
    // Enhanced frames can be up to 4× the source; keep them at most 2× the
    // source-frame request so huge upscales stay responsive.
    const int enhancedMaxH = precise ? 4320 : 720;
    grabFrameAsync(this, previewPath, offset, enhancedMaxH,
                   [self, serial, label](const QImage& img, const QString& err) {
                       if (!self || serial != self->frameSerial_) return;
                       if (img.isNull()) {
                           self->viewer_->clearEnhanced(tr("Could not read preview: %1").arg(err));
                           return;
                       }
                       self->viewer_->setEnhanced(img, label);
                   });
}

void StudioWindow::togglePlay() {
    if (playing_) {
        stopPlayback();
    } else {
        startPlayback();
    }
}

void StudioWindow::startPlayback() {
    Clip* clip = currentClip();
    if (clip == nullptr || !clip->info.valid()) return;
    if (clip->position >= clip->info.durationSec - 0.05) {
        clip->position = clip->trimIn;
    }
    // Decode at roughly the on-screen size; capped for smooth playback.
    const double dpr = viewer_->devicePixelRatioF();
    QSize target = QSize(clip->info.width, clip->info.height)
                       .scaled(QSize(static_cast<int>(viewer_->width() * dpr),
                                     static_cast<int>(viewer_->height() * dpr)),
                               Qt::KeepAspectRatio);
    target = target.boundedTo(QSize(1920, 1080).scaled(target, Qt::KeepAspectRatio));
    if (target.width() > clip->info.width) target = QSize(clip->info.width, clip->info.height);
    playing_ = true;
    playButton_->setText(QStringLiteral("❚❚"));
    ++frameSerial_;
    playEnhancedPreviewId_.clear();
    originalStream_->start(clip->path, clip->position, target, clip->info.fps);
    if (const PreviewItem* p = previewCovering(clip->id, clip->position)) {
        playEnhancedPreviewId_ = p->id;
        playEnhancedOffset_ = p->start;
        enhancedStream_->start(p->outputPath, clip->position - p->start, target, clip->info.fps);
    }
}

void StudioWindow::stopPlayback() {
    if (!playing_) return;
    playing_ = false;
    playButton_->setText(QStringLiteral("▶"));
    originalStream_->stop();
    enhancedStream_->stop();
    playEnhancedPreviewId_.clear();
    requestFrames(true);
}

void StudioWindow::setTrimIn() {
    Clip* clip = currentClip();
    if (clip == nullptr || !clip->info.valid()) return;
    const double out = clip->trimOut > 0 ? clip->trimOut : clip->info.durationSec;
    applyTrimToClip(std::min(clip->position, out - 0.05), out);
}

void StudioWindow::setTrimOut() {
    Clip* clip = currentClip();
    if (clip == nullptr || !clip->info.valid()) return;
    applyTrimToClip(clip->trimIn, std::max(clip->position, clip->trimIn + 0.05));
}

void StudioWindow::resetTrim() {
    Clip* clip = currentClip();
    if (clip == nullptr) return;
    applyTrimToClip(0.0, clip->info.durationSec);
}

void StudioWindow::applyTrimToClip(double in, double out) {
    Clip* clip = currentClip();
    if (clip == nullptr || !clip->info.valid()) return;
    clip->trimIn = std::max(0.0, in);
    // Store "to the end" as 0 so a re-probed file keeps its full length.
    clip->trimOut = out >= clip->info.durationSec - 1e-3 ? 0.0 : out;
    timeline_->setTrim(clip->trimIn, clip->trimOut);
    updateTransportLabels();
    refreshClipItem(clip->id);
}

void StudioWindow::updateTransportLabels() {
    Clip* clip = currentClip();
    if (clip == nullptr || !clip->info.valid()) {
        timecode_->setText(QStringLiteral("--:-- / --:--"));
        trimLabel_->clear();
        return;
    }
    timecode_->setText(QStringLiteral("%1 / %2")
                           .arg(formatTimecode(clip->position, clip->info.fps),
                                formatTimecode(clip->info.durationSec)));
    const double out = clip->trimOut > 0 ? clip->trimOut : clip->info.durationSec;
    trimLabel_->setText(tr("Export range  %1 – %2  (%3)")
                            .arg(formatTimecode(clip->trimIn), formatTimecode(out),
                                 formatDuration(out - clip->trimIn)));
}

void StudioWindow::refreshTimelineRanges() {
    std::vector<TimelineWidget::Range> ranges;
    for (const auto& p : previews_) {
        if (p.clipId != currentClipId_ || p.status == ItemStatus::Failed ||
            p.status == ItemStatus::Cancelled) {
            continue;
        }
        TimelineWidget::Range r;
        r.start = p.start;
        r.end = p.start + p.duration;
        r.active = p.id == activePreviewId_;
        r.progress = p.status == ItemStatus::Done ? 1.0 : p.progress;
        ranges.push_back(r);
    }
    timeline_->setRanges(ranges);
}

// ─────────────────────────────────────────────────────────────────
// Settings and dialogs
// ─────────────────────────────────────────────────────────────────

void StudioWindow::onPanelSettingsChanged() {
    Clip* clip = currentClip();
    if (clip == nullptr) return;
    clip->settings = panel_->settings();
    refreshClipItem(clip->id);
    // The comparison label notes when the preview used older settings.
    if (!playing_) {
        if (const PreviewItem* p = previewCovering(clip->id, clip->position)) {
            viewer_->setEnhanced(QImage(), QString());
            requestFrames(true);
            (void)p;
        }
    }
}

void StudioWindow::applySettingsToAll() {
    Clip* clip = currentClip();
    if (clip == nullptr) return;
    for (auto& c : clips_) {
        c.settings = clip->settings;
        refreshClipItem(c.id);
    }
    log(tr("Applied the current settings to all %1 videos.").arg(clips_.size()));
    statusBar()->showMessage(tr("Settings applied to all videos"), 3000);
}

void StudioWindow::openFilterDialog() {
    Clip* clip = currentClip();
    if (clip == nullptr) return;
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Shader & VapourSynth filters"));
    dlg.resize(620, 680);
    auto* v = new QVBoxLayout(&dlg);
    auto* note = new QLabel(
        tr("These catalog filters run inside the GLSL Shader or VapourSynth engine and attach to "
           "the matching enhancement stage. With other engines they are skipped."),
        &dlg);
    note->setObjectName(QStringLiteral("Hint"));
    note->setWordWrap(true);
    v->addWidget(note);
    auto* browser = new FilterBrowser(&dlg);
    browser->setActiveFilters(clip->settings.extraFilters);
    v->addWidget(browser, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    v->addWidget(buttons);
    if (dlg.exec() == QDialog::Accepted) {
        clip->settings.extraFilters = browser->activeFilters();
        panel_->setSettings(clip->settings, clip->info);
        refreshClipItem(clip->id);
    }
}

void StudioWindow::openModelManager() {
    ModelManagerDialog dlg(modelManager_, appSettings_, QString(), this);
    dlg.exec();
    modelManager_.refresh();
    panel_->refreshModels();
    // Models may have been recompiled or removed: load them fresh next time.
    runner_->releaseEngine();
}

void StudioWindow::openSettingsDialog() {
    const ave::BackendType engineBefore = appSettings_.defaultBackend;
    SettingsDialog dlg(appSettings_, this);
    dlg.exec();
    runner_->releaseEngine();  // compile/precision options may have changed
    if (appSettings_.defaultBackend == engineBefore) {
        return;  // the engine list already shows what applies
    }
    if (const int i = engineCombo_->findData(static_cast<int>(appSettings_.defaultBackend)); i >= 0) {
        // An engine that is grayed out as not available here is not selected.
        const auto* model = qobject_cast<QStandardItemModel*>(engineCombo_->model());
        const bool usable = model == nullptr || model->item(i) == nullptr || model->item(i)->isEnabled();
        if (usable) {
            engineCombo_->setCurrentIndex(i);
        } else if (i != engineCombo_->currentIndex()) {
            log(tr("The %1 engine is not available on this system; the engine was left as it is.")
                    .arg(engineCombo_->itemText(i)));
        }
    }
}

void StudioWindow::openClassicWindow() {
    auto* w = new MainWindow();
    w->setAttribute(Qt::WA_DeleteOnClose);
    w->setWindowIcon(windowIcon());
    w->show();
}

void StudioWindow::showBackendProbe() {
    ave::BackendManager manager;
    const auto infos = manager.probeBackends();
    const auto diagnostics = manager.runtimeDiagnostics();
    QStringList lines;
    for (const auto& info : infos) {
        lines << QStringLiteral("%1: %2 (%3)")
                     .arg(QString::fromStdString(info.name),
                          info.available ? tr("available") : tr("unavailable"),
                          QString::fromStdString(info.detail));
    }
    lines << QString() << QString::fromStdString(diagnostics.summary());
    for (const auto& check : diagnostics.checks) {
        lines << QStringLiteral("%1: %2").arg(QString::fromStdString(check.title),
                                              QString::fromStdString(check.detail));
    }
    if (!encoderFailures_.empty()) {
        lines << QString() << tr("Encoders that failed a test encode:");
        for (const auto& [id, err] : encoderFailures_) {
            lines << QStringLiteral("%1: %2").arg(id, err);
        }
    }
    const QString text = lines.join(QLatin1Char('\n'));
    log(text);
    QMessageBox box(this);
    box.setWindowTitle(tr("GPU backends"));
    box.setText(tr("Backend check"));
    box.setDetailedText(text);
    box.setInformativeText(lines.mid(0, static_cast<int>(infos.size())).join(QLatin1Char('\n')));
    box.exec();
}

ave::BackendType StudioWindow::currentEngine() const {
    return static_cast<ave::BackendType>(engineCombo_->currentData().toInt());
}

bool StudioWindow::scriptEngineSelected() const {
    const auto e = currentEngine();
    return e == ave::BackendType::GlslShader || e == ave::BackendType::VapourSynth;
}

void StudioWindow::refreshEngineHints() {
    if (statusEngine_ != nullptr && engineCombo_ != nullptr) {
        statusEngine_->setText(tr("Engine: %1").arg(engineCombo_->currentText()));
    }
    if (panel_ != nullptr && engineCombo_ != nullptr) {
        const auto e = currentEngine();
        panel_->setFiltersRunnable(e == ave::BackendType::GlslShader ||
                                   e == ave::BackendType::VapourSynth);
        panel_->setEngine(e);
    }
}

// ─────────────────────────────────────────────────────────────────
// Rendering
// ─────────────────────────────────────────────────────────────────

QString StudioWindow::cacheDir() const {
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
           QStringLiteral("/ave/studio");
}

bool StudioWindow::rendering() const {
    return active_.has_value();
}

bool StudioWindow::buildTask(const Clip& clip, bool preview, double start, double end,
                             const QString& outputPath, RenderTask& task, QString& error) const {
    if (!clip.info.valid()) {
        error = tr("The video hasn't been read yet.");
        return false;
    }
    const ClipSettings& s = clip.settings;
    task = {};
    task.id = newId();
    task.label = QFileInfo(clip.path).fileName() + (preview ? tr(" (preview)") : QString());
    task.inputPath = clip.path;
    task.outputPath = outputPath;
    task.workDir = cacheDir() + QStringLiteral("/work-") + task.id;
    const double fullEnd = clip.info.durationSec;
    const double kept = (end > start ? end : fullEnd) - start;
    task.expectedDurationSec = std::max(0.04, kept);
    // A trim that covers the whole file is no trim at all.
    const bool wholeFile = start <= 1e-3 && (end <= 0.0 || end >= fullEnd - 1e-3);
    task.prep = buildPrepOptions(s, wholeFile ? 0.0 : start, wholeFile ? 0.0 : end);
    task.finishingFilter = finishingFilter(s);

    ave::VideoJob& job = task.job;
    job.requestedBackend = currentEngine();
    job.requestedStages = buildStages(s, clip.info, scriptEngineSelected());
    job.catalogFilters = buildFilters(s);
    job.previewFrameInterval = std::max(1, appSettings_.previewFrameInterval);
    job.encode.threads = appSettings_.ffmpegThreads;
    if (preview) {
        // Previews favour speed with near-lossless quality: the GPU encoder
        // when it works here, else x264's fastest presets.
        job.encode.profile.clear();
        // The GPU's H.264 encoder stops at 4096x2304 (H.264 level 5.2);
        // larger previews, e.g. full side-by-side 3D of a 4K frame, go to x264.
        QSize frame = outputSizeFor(s, clip.info);
        if (!frame.isValid()) {
            frame = QSize(clip.info.width, clip.info.height);
        }
        if (s.stereo) {
            if (s.stereoFormat == "full_sbs" || s.stereoFormat == "cross_eyed") {
                frame.setWidth(frame.width() * 2);
            } else if (s.stereoFormat == "full_tb") {
                frame.setHeight(frame.height() * 2);
            }
        }
        const bool fitsGpuH264 = frame.width() <= 4096 && frame.height() <= 2304;
        if (fitsGpuH264 && encodersOk_.contains(QStringLiteral("h264_vaapi"))) {
            job.encode.codec = "h264_vaapi";
            job.encode.crf = 14;
            job.encode.preset.clear();
        } else {
            job.encode.codec = "libx264";
            job.encode.crf = 12;
            job.encode.preset = "veryfast";
        }
        job.previewFrameInterval = std::max(1, std::min(job.previewFrameInterval, 4));
    } else {
        if (const auto it = encoderFailures_.find(QString::fromStdString(s.codec));
            it != encoderFailures_.end()) {
            error = tr("The %1 encoder doesn't work on this system (%2). Choose another encoder "
                       "under Export.").arg(QString::fromStdString(s.codec), it->second);
            return false;
        }
        job.encode.codec = s.codec;
        job.encode.crf = s.crf;
        job.encode.preset = s.preset;
        job.encode.profile = s.profile;
    }
    return true;
}

QString StudioWindow::defaultOutputPath(const Clip& clip) const {
    const QFileInfo fi(clip.path);
    const QString dir = clip.settings.outputDir.empty()
        ? fi.absolutePath()
        : QString::fromStdString(clip.settings.outputDir);
    const QString base = fi.completeBaseName() + QString::fromStdString(clip.settings.suffix);
    const QString ext = QString::fromStdString(clip.settings.container);
    QString candidate = QStringLiteral("%1/%2.%3").arg(dir, base, ext);
    for (int n = 2; outputPathTaken(candidate) || candidate == clip.path; ++n) {
        candidate = QStringLiteral("%1/%2_%3.%4").arg(dir, base).arg(n).arg(ext);
    }
    return candidate;
}

bool StudioWindow::outputPathTaken(const QString& path) const {
    if (QFileInfo::exists(path)) return true;
    return std::any_of(exports_.begin(), exports_.end(), [&](const ExportItem& e) {
        return e.outputPath == path &&
               (e.status == ItemStatus::Queued || e.status == ItemStatus::Running);
    });
}

void StudioWindow::requestPreview(double durationSec) {
    Clip* clip = currentClip();
    if (clip == nullptr || !clip->info.valid()) return;
    if (playing_) stopPlayback();
    if (isPassthrough(clip->settings, clip->info, scriptEngineSelected())) {
        QMessageBox::information(this, tr("Preview"),
                                 tr("Nothing to preview yet: turn on at least one enhancement, "
                                    "an output size, a frame rate or another effect."));
        return;
    }
    double start = clip->position;
    double end = 0.0;
    const double trimOut = clip->trimOut > 0 ? clip->trimOut : clip->info.durationSec;
    if (durationSec < 0.0) {
        start = clip->trimIn;
        end = trimOut;
    } else {
        end = std::min(clip->info.durationSec, start + durationSec);
        if (end - start < 0.2) {
            start = std::max(0.0, end - durationSec);
        }
    }
    QDir().mkpath(cacheDir() + QStringLiteral("/previews"));
    PreviewItem p;
    p.id = newId();
    p.number = ++previewCounter_;
    p.clipId = clip->id;
    p.start = start;
    p.duration = end - start;
    p.settings = clip->settings;
    p.summary = summarize(clip->settings, clip->info, scriptEngineSelected());
    p.outputPath = cacheDir() + QStringLiteral("/previews/preview-%1.mp4").arg(p.id);
    QString error;
    if (!buildTask(*clip, true, start, end, p.outputPath, p.task, error)) {
        QMessageBox::warning(this, tr("Preview"), error);
        return;
    }
    p.task.label = tr("Preview %1").arg(p.number);
    previews_.push_back(p);
    activePreviewId_ = p.id;
    log(tr("Preview %1 queued: %2 – %3 of %4")
            .arg(p.number)
            .arg(formatTimecode(start), formatTimecode(end), QFileInfo(clip->path).fileName()));
    refreshPreviewTable();
    refreshTimelineRanges();
    refreshClipItem(clip->id);
    tabs_->setCurrentIndex(0);
    if (rendering() && !(active_->isPreview)) {
        statusBar()->showMessage(tr("Preview will start when the current export finishes. "
                                    "Pause the queue to wait."),
                                 5000);
    }
    scheduleNext();
}

void StudioWindow::cancelPreview() {
    if (active_ && active_->isPreview) {
        runner_->cancel();
    }
    // Drop queued previews too.
    for (auto& p : previews_) {
        if (p.status == ItemStatus::Queued) p.status = ItemStatus::Cancelled;
    }
    refreshPreviewTable();
    refreshTimelineRanges();
}

void StudioWindow::exportClip(const QString& clipId, const QString& explicitOutput) {
    Clip* clip = clipById(clipId);
    if (clip == nullptr) return;
    if (!clip->info.valid()) {
        log(tr("Skipping %1: not readable yet.").arg(clip->path));
        return;
    }
    if (!containerSupportsCodec(clip->settings.container, clip->settings.codec)) {
        QMessageBox::warning(this, tr("Export"),
                             tr("%1 can't hold %2 video. Pick another container under Export.")
                                 .arg(QString::fromStdString(clip->settings.container),
                                      QString::fromStdString(clip->settings.codec)));
        return;
    }
    ExportItem e;
    e.id = newId();
    e.clipId = clip->id;
    e.name = QFileInfo(clip->path).fileName();
    e.outputPath = explicitOutput.isEmpty() ? defaultOutputPath(*clip) : explicitOutput;
    e.settings = clip->settings;
    QString error;
    if (!buildTask(*clip, false, clip->trimIn, clip->trimOut, e.outputPath, e.task, error)) {
        QMessageBox::warning(this, tr("Export"), error);
        return;
    }
    exports_.push_back(e);
    log(tr("Queued export: %1 → %2").arg(e.name, e.outputPath));
    refreshExportTable();
    refreshClipItem(clip->id);
    tabs_->setCurrentIndex(1);
    scheduleNext();
}

void StudioWindow::exportCurrent() {
    if (Clip* clip = currentClip()) exportClip(clip->id);
}

void StudioWindow::exportCurrentAs() {
    Clip* clip = currentClip();
    if (clip == nullptr) return;
    const QString suggested = defaultOutputPath(*clip);
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Export as"), suggested,
        tr("Video (*.%1)").arg(QString::fromStdString(clip->settings.container)));
    if (path.isEmpty()) return;
    if (path == clip->path) {
        QMessageBox::warning(this, tr("Export"), tr("Choose a different file than the source."));
        return;
    }
    exportClip(clip->id, path);
}

void StudioWindow::exportAll() {
    int added = 0;
    for (const auto& c : clips_) {
        const bool alreadyQueued = std::any_of(exports_.begin(), exports_.end(), [&](const ExportItem& e) {
            return e.clipId == c.id && (e.status == ItemStatus::Queued || e.status == ItemStatus::Running);
        });
        if (!alreadyQueued && c.info.valid()) {
            exportClip(c.id);
            ++added;
        }
    }
    statusBar()->showMessage(tr("Queued %1 export(s)").arg(added), 4000);
}

StudioWindow::PreviewItem* StudioWindow::previewById(const QString& id) {
    for (auto& p : previews_) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

StudioWindow::ExportItem* StudioWindow::exportById(const QString& id) {
    for (auto& e : exports_) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

void StudioWindow::scheduleNext() {
    if (rendering() || paused_ || closing_ || engineProbeRunning_) {
        return;
    }
    // Previews first: they are short and the user is waiting to look.
    for (auto& p : previews_) {
        if (p.status != ItemStatus::Queued) continue;
        QString error;
        if (!runner_->start(p.task, error)) {
            p.status = ItemStatus::Failed;
            p.error = error;
            log(tr("Preview %1 failed to start: %2").arg(p.number).arg(error));
            continue;
        }
        p.status = ItemStatus::Running;
        active_.emplace();
        active_->isPreview = true;
        active_->itemId = p.id;
        active_->timer.start();
        panel_->setBusy(true);
        if (p.clipId == currentClipId_) {
            viewer_->clearEnhanced(tr("Rendering preview…"));
        }
        break;
    }
    if (!rendering()) {
        for (auto& e : exports_) {
            if (e.status != ItemStatus::Queued) continue;
            QString error;
            if (!runner_->start(e.task, error)) {
                e.status = ItemStatus::Failed;
                e.error = error;
                log(tr("Export of %1 failed to start: %2").arg(e.name, error));
                refreshClipItem(e.clipId);
                continue;
            }
            e.status = ItemStatus::Running;
            active_.emplace();
            active_->isPreview = false;
            active_->itemId = e.id;
            active_->timer.start();
            break;
        }
    }
    if (rendering()) {
        telemetryTimer_->start();
        requestTelemetry();
        engineIdleTimer_->stop();
    } else if (runner_->engineLoaded()) {
        engineIdleTimer_->start();
    }
    refreshPreviewTable();
    refreshExportTable();
    for (const auto& c : clips_) refreshClipItem(c.id);
}

void StudioWindow::onRunnerProgress(double fraction, const QString& phase, const QString& message) {
    if (!active_ || active_->compiling) return;
    // Time spent compiling a model is not part of the per-frame pace.
    const double elapsed = static_cast<double>(active_->timer.elapsed() - active_->compileMs) / 1000.0;
    QString eta;
    if (fraction > 0.03) {
        eta = tr("%1 left").arg(formatDuration(elapsed * (1.0 - fraction) / fraction));
    }
    if (active_->isPreview) {
        PreviewItem* p = previewById(active_->itemId);
        if (p == nullptr) return;
        p->progress = fraction;
        if (p->clipId == currentClipId_) {
            viewer_->setOverlayText(tr("%1 preview %2 — %3%  %4")
                                        .arg(phase)
                                        .arg(p->number)
                                        .arg(std::lround(fraction * 100))
                                        .arg(eta));
        }
        refreshTimelineRanges();
        refreshClipItem(p->clipId);
        if (auto items = previewTable_->findItems(QString::number(p->number), Qt::MatchExactly);
            !items.isEmpty()) {
            previewTable_->item(items.first()->row(), 4)
                ->setText(tr("%1 %2%").arg(phase).arg(std::lround(fraction * 100)));
        }
        statusQueue_->setText(tr("Preview %1 · %2 · %3%").arg(p->number).arg(message).arg(std::lround(fraction * 100)));
    } else {
        ExportItem* e = exportById(active_->itemId);
        if (e == nullptr) return;
        e->progress = fraction;
        e->phase = phase;
        e->message = message;
        e->elapsedSec = elapsed;
        updateExportRow(*e);
        refreshClipItem(e->clipId);
        if (e->clipId == currentClipId_) {
            viewer_->setOverlayText(tr("Exporting — %1 %2%  %3")
                                        .arg(phase)
                                        .arg(std::lround(fraction * 100))
                                        .arg(eta));
        }
        statusQueue_->setText(tr("Exporting %1 · %2%  %3").arg(e->name).arg(std::lround(fraction * 100)).arg(eta));
    }
}

void StudioWindow::onLiveFrame(const QImage& frame) {
    if (!active_ || playing_) return;
    QString clipId;
    if (active_->isPreview) {
        if (const PreviewItem* p = previewById(active_->itemId)) clipId = p->clipId;
    } else if (const ExportItem* e = exportById(active_->itemId)) {
        clipId = e->clipId;
    }
    if (clipId == currentClipId_ && viewer_->mode() != CompareViewer::Mode::Original) {
        viewer_->setEnhanced(frame, tr("Live"));
    }
}

void StudioWindow::onRunnerFinished(bool ok, bool cancelled, const QString& error) {
    if (!active_) return;
    const ActiveRender done = *active_;
    active_.reset();
    const double elapsed = static_cast<double>(done.timer.elapsed()) / 1000.0;
    QString failureTitle;
    viewer_->setOverlayText(QString());
    if (done.isPreview) {
        panel_->setBusy(false);
        if (PreviewItem* p = previewById(done.itemId)) {
            p->renderSec = elapsed;
            p->progress = ok ? 1.0 : p->progress;
            p->status = ok ? ItemStatus::Done : (cancelled ? ItemStatus::Cancelled : ItemStatus::Failed);
            p->error = error;
            if (ok) {
                log(tr("Preview %1 rendered in %2").arg(p->number).arg(formatDuration(elapsed)));
                if (p->clipId == currentClipId_) {
                    activePreviewId_ = p->id;
                    if (viewer_->mode() == CompareViewer::Mode::Original) setViewMode(0);
                    Clip* clip = currentClip();
                    if (clip != nullptr &&
                        (clip->position < p->start || clip->position >= p->start + p->duration)) {
                        clip->position = p->start;
                        timeline_->setPosition(p->start);
                        updateTransportLabels();
                    }
                    requestFrames(true);
                }
            } else if (cancelled) {
                log(tr("Preview %1 cancelled").arg(p->number));
                if (p->clipId == currentClipId_) requestFrames(true);
            } else {
                log(tr("Preview %1 failed: %2").arg(p->number).arg(error));
                failureTitle = tr("Preview %1 failed").arg(p->number);
                if (p->clipId == currentClipId_) requestFrames(true);
            }
            refreshClipItem(p->clipId);
        }
    } else if (ExportItem* e = exportById(done.itemId)) {
        e->elapsedSec = elapsed;
        e->status = ok ? ItemStatus::Done : (cancelled ? ItemStatus::Cancelled : ItemStatus::Failed);
        e->error = error;
        if (ok) {
            e->progress = 1.0;
            log(tr("Exported %1 in %2 → %3").arg(e->name, formatDuration(elapsed), e->outputPath));
            if (Clip* c = clipById(e->clipId)) c->lastExportPath = e->outputPath;
            statusBar()->showMessage(tr("Export finished: %1").arg(QFileInfo(e->outputPath).fileName()), 6000);
        } else if (cancelled) {
            log(tr("Export of %1 cancelled").arg(e->name));
        } else {
            log(tr("Export of %1 failed: %2").arg(e->name, error));
            failureTitle = tr("Export of %1 failed").arg(e->name);
        }
        refreshClipItem(e->clipId);
        if (e->clipId == currentClipId_) requestFrames(true);
    }
    refreshPreviewTable();
    refreshTimelineRanges();
    refreshExportTable();
    telemetryTimer_->stop();
    statusTelemetry_->setText(tr("GPU telemetry appears while rendering"));
    statusQueue_->setText(tr("Idle"));
    scheduleNext();
    // Shown last and without blocking, so the tables are already up to date
    // and the rest of the queue keeps running behind the notice.
    if (!failureTitle.isEmpty()) showRenderFailure(failureTitle, error);
}

void StudioWindow::showRenderFailure(const QString& title, const QString& error) {
    const QString hint = renderFailureHint(error, engineCombo_->currentText());
    if (!hint.isEmpty()) log(tr("Hint: %1").arg(QString(hint).replace(QLatin1Char('\n'), QLatin1Char(' '))));
    statusBar()->showMessage(title, 10000);
    if (failureBox_ == nullptr) {
        failureBox_ = new QMessageBox(QMessageBox::Warning, title, QString(), QMessageBox::Close, this);
        failureBox_->setAttribute(Qt::WA_DeleteOnClose);
        failureBox_->setWindowModality(Qt::NonModal);
        auto* logButton = failureBox_->addButton(tr("Show log"), QMessageBox::ActionRole);
        connect(logButton, &QPushButton::clicked, this, [this]() { tabs_->setCurrentWidget(logView_); });
    }
    failureBox_->setWindowTitle(title);
    failureBox_->setText(QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped()));
    failureBox_->setInformativeText(hint.isEmpty() ? tr("See the Log tab for details.") : hint);
    failureBox_->setDetailedText(error);
    failureBox_->show();
    failureBox_->raise();
}

// ─────────────────────────────────────────────────────────────────
// Bottom tabs
// ─────────────────────────────────────────────────────────────────

QString StudioWindow::selectedPreviewId() const {
    const auto rows = previewTable_->selectionModel()->selectedRows();
    if (rows.isEmpty()) {
        return previewTable_->rowCount() > 0
            ? previewTable_->item(previewTable_->rowCount() - 1, 0)->data(Qt::UserRole).toString()
            : QString();
    }
    return previewTable_->item(rows.first().row(), 0)->data(Qt::UserRole).toString();
}

void StudioWindow::refreshPreviewTable() {
    const QString selected = previewTable_->selectionModel()->hasSelection() ? selectedPreviewId() : QString();
    previewTable_->setRowCount(0);
    for (const auto& p : previews_) {
        const int row = previewTable_->rowCount();
        previewTable_->insertRow(row);
        QString video;
        for (const auto& c : clips_) {
            if (c.id == p.clipId) video = QFileInfo(c.path).fileName();
        }
        previewTable_->setItem(row, 0, cell(QString::number(p.number), p.id));
        previewTable_->setItem(row, 1, cell(video));
        previewTable_->setItem(row, 2, cell(QStringLiteral("%1 – %2")
                                                .arg(formatTimecode(p.start),
                                                     formatTimecode(p.start + p.duration))));
        previewTable_->setItem(row, 3, cell(p.summary));
        QString status = statusText(p.status);
        if (p.status == ItemStatus::Running) {
            status = tr("Rendering %1%").arg(std::lround(p.progress * 100));
        } else if (p.status == ItemStatus::Failed) {
            status = tr("Failed");
        }
        auto* st = cell(status);
        if (!p.error.isEmpty()) st->setToolTip(p.error);
        if (p.status == ItemStatus::Failed) st->setForeground(theme::color(theme::Role::Danger));
        if (p.status == ItemStatus::Done) st->setForeground(theme::color(theme::Role::PreviewRange));
        previewTable_->setItem(row, 4, st);
        previewTable_->setItem(row, 5, cell(p.renderSec > 0 ? formatDuration(p.renderSec) : QString()));
        if (p.id == selected) previewTable_->selectRow(row);
    }
    tabs_->setTabText(0, previews_.empty() ? tr("Previews") : tr("Previews (%1)").arg(previews_.size()));
}

void StudioWindow::comparePreview(const QString& id) {
    PreviewItem* p = previewById(id);
    if (p == nullptr || p->status != ItemStatus::Done) return;
    if (p->clipId != currentClipId_) {
        for (int i = 0; i < mediaList_->count(); ++i) {
            if (mediaList_->item(i)->data(RoleClipId).toString() == p->clipId) {
                mediaList_->setCurrentRow(i);
            }
        }
    }
    activePreviewId_ = p->id;
    if (viewer_->mode() == CompareViewer::Mode::Original) setViewMode(0);
    refreshTimelineRanges();
    seekTo(p->start + std::min(0.5, p->duration / 2.0), true);
}

void StudioWindow::restorePreviewSettings(const QString& id) {
    PreviewItem* p = previewById(id);
    if (p == nullptr) return;
    Clip* clip = clipById(p->clipId);
    if (clip == nullptr) return;
    // Keep where the export goes; restore how it is processed.
    ClipSettings restored = p->settings;
    restored.outputDir = clip->settings.outputDir;
    restored.suffix = clip->settings.suffix;
    normalizeEncoderSettings(restored);
    clip->settings = restored;
    if (clip->id == currentClipId_) {
        panel_->setSettings(clip->settings, clip->info);
        requestFrames(true);
    }
    statusBar()->showMessage(tr("Restored the settings of preview %1").arg(p->number), 4000);
}

void StudioWindow::removeSelectedPreviews() {
    QStringList ids;
    for (const auto& idx : previewTable_->selectionModel()->selectedRows()) {
        ids << previewTable_->item(idx.row(), 0)->data(Qt::UserRole).toString();
    }
    for (const auto& id : ids) {
        auto it = std::find_if(previews_.begin(), previews_.end(),
                               [&](const PreviewItem& p) { return p.id == id; });
        if (it == previews_.end() || it->status == ItemStatus::Running) continue;
        QFile::remove(it->outputPath);
        const QString clipId = it->clipId;
        previews_.erase(it);
        refreshClipItem(clipId);
    }
    refreshPreviewTable();
    refreshTimelineRanges();
    requestFrames(true);
}

void StudioWindow::clearPreviews() {
    for (auto it = previews_.begin(); it != previews_.end();) {
        if (it->status == ItemStatus::Running) {
            ++it;
            continue;
        }
        QFile::remove(it->outputPath);
        it = previews_.erase(it);
    }
    activePreviewId_.clear();
    refreshPreviewTable();
    refreshTimelineRanges();
    for (const auto& c : clips_) refreshClipItem(c.id);
    requestFrames(true);
}

void StudioWindow::refreshExportTable() {
    exportTable_->setRowCount(0);
    int queued = 0;
    for (const auto& e : exports_) {
        const int row = exportTable_->rowCount();
        exportTable_->insertRow(row);
        exportTable_->setItem(row, 0, cell(e.name, e.id));
        exportTable_->setItem(row, 1, cell(e.outputPath));
        exportTable_->setItem(row, 2, cell(QString()));
        auto* bar = new QProgressBar(exportTable_);
        bar->setRange(0, 1000);
        bar->setTextVisible(false);
        bar->setFixedHeight(8);
        auto* holder = new QWidget(exportTable_);
        auto* hl = new QHBoxLayout(holder);
        hl->setContentsMargins(6, 0, 6, 0);
        hl->addWidget(bar);
        exportTable_->setCellWidget(row, 3, holder);
        exportTable_->setItem(row, 4, cell(QString()));
        updateExportRow(e);
        if (e.status == ItemStatus::Queued) ++queued;
    }
    const bool exportRunning = active_ && !active_->isPreview;
    cancelExportButton_->setEnabled(exportRunning);
    pauseButton_->setText(paused_ ? tr("Resume") : tr("Pause"));
    tabs_->setTabText(1, queued > 0 || exportRunning
                             ? tr("Export queue (%1)").arg(queued + (exportRunning ? 1 : 0))
                             : tr("Export queue"));
}

void StudioWindow::updateExportRow(const ExportItem& e) {
    for (int row = 0; row < exportTable_->rowCount(); ++row) {
        if (exportTable_->item(row, 0)->data(Qt::UserRole).toString() != e.id) continue;
        QString status = statusText(e.status);
        QColor color = theme::color(theme::Role::TextMuted);
        if (e.status == ItemStatus::Running) {
            status = paused_ ? tr("Paused · %1").arg(e.phase)
                             : QStringLiteral("%1 · %2%").arg(e.phase).arg(std::lround(e.progress * 100));
            color = theme::color(theme::Role::Accent);
        } else if (e.status == ItemStatus::Done) {
            color = theme::color(theme::Role::Success);
        } else if (e.status == ItemStatus::Failed) {
            color = theme::color(theme::Role::Danger);
        }
        auto* st = exportTable_->item(row, 2);
        st->setText(status);
        st->setForeground(color);
        st->setToolTip(e.error.isEmpty() ? e.message : e.error);
        if (auto* holder = exportTable_->cellWidget(row, 3)) {
            if (auto* bar = holder->findChild<QProgressBar*>()) {
                bar->setValue(static_cast<int>(std::lround(e.progress * 1000)));
            }
        }
        QString time;
        if (e.status == ItemStatus::Running && e.progress > 0.03) {
            time = tr("%1 left").arg(formatDuration(e.elapsedSec * (1.0 - e.progress) / e.progress));
        } else if (e.status == ItemStatus::Done || e.status == ItemStatus::Failed) {
            time = formatDuration(e.elapsedSec);
        }
        exportTable_->item(row, 4)->setText(time);
        return;
    }
}

void StudioWindow::togglePause() {
    paused_ = !paused_;
    if (rendering()) {
        runner_->setPaused(paused_);
    }
    if (!paused_) {
        scheduleNext();
    }
    if (active_ && !active_->isPreview) {
        if (ExportItem* e = exportById(active_->itemId)) updateExportRow(*e);
    }
    pauseButton_->setText(paused_ ? tr("Resume") : tr("Pause"));
    statusQueue_->setText(paused_ ? tr("Paused") : statusQueue_->text());
}

void StudioWindow::cancelCurrentExport() {
    if (active_ && !active_->isPreview) {
        runner_->cancel();
    }
}

void StudioWindow::removeSelectedExports() {
    QStringList ids;
    for (const auto& idx : exportTable_->selectionModel()->selectedRows()) {
        ids << exportTable_->item(idx.row(), 0)->data(Qt::UserRole).toString();
    }
    for (const auto& id : ids) {
        auto it = std::find_if(exports_.begin(), exports_.end(),
                               [&](const ExportItem& e) { return e.id == id; });
        if (it == exports_.end() || it->status == ItemStatus::Running) continue;
        const QString clipId = it->clipId;
        exports_.erase(it);
        refreshClipItem(clipId);
    }
    refreshExportTable();
}

void StudioWindow::clearFinishedExports() {
    exports_.erase(std::remove_if(exports_.begin(), exports_.end(),
                                  [](const ExportItem& e) {
                                      return e.status == ItemStatus::Done ||
                                             e.status == ItemStatus::Failed ||
                                             e.status == ItemStatus::Cancelled;
                                  }),
                   exports_.end());
    refreshExportTable();
    for (const auto& c : clips_) refreshClipItem(c.id);
}

void StudioWindow::openOutputFolder() {
    QString dir;
    const auto rows = exportTable_->selectionModel()->selectedRows();
    if (!rows.isEmpty()) {
        dir = QFileInfo(exportTable_->item(rows.first().row(), 1)->text()).absolutePath();
    } else if (Clip* c = currentClip()) {
        dir = c->settings.outputDir.empty() ? QFileInfo(c->path).absolutePath()
                                            : QString::fromStdString(c->settings.outputDir);
    }
    if (!dir.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    }
}

// ─────────────────────────────────────────────────────────────────
// Misc
// ─────────────────────────────────────────────────────────────────

void StudioWindow::log(const QString& line) {
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"));
    logView_->appendPlainText(QStringLiteral("[%1] %2").arg(ts, line));
    noteCompileLine(line);
}

// A model is compiled the first time it meets a new frame size, which can
// take minutes and reports no frame progress. Show that on the running task
// instead of a progress bar that looks stuck.
void StudioWindow::noteCompileLine(const QString& line) {
    if (!active_ || !line.contains(QLatin1String("[auto-compile]"))) return;
    static const QRegularExpression startRe(
        QStringLiteral("Compiling '[^']+' to \\S+ at (\\d+x\\d+)"));
    if (const auto m = startRe.match(line); m.hasMatch()) {
        active_->compiling = true;
        active_->compileSize = m.captured(1);
        active_->compileTimer.start();
    } else if (active_->compiling && (line.contains(QLatin1String("Successfully compiled")) ||
                                      line.contains(QLatin1String("Compilation complete")))) {
        active_->compiling = false;
        active_->compileMs += active_->compileTimer.elapsed();
        return;  // the next progress update restores the normal status
    }
    if (!active_->compiling) return;

    const QString text = tr("Compiling AI model for %1 (first time at this size) · %2")
                             .arg(active_->compileSize)
                             .arg(formatDuration(static_cast<double>(active_->compileTimer.elapsed()) / 1000.0));
    if (active_->isPreview) {
        const PreviewItem* p = previewById(active_->itemId);
        if (p == nullptr) return;
        if (p->clipId == currentClipId_) viewer_->setOverlayText(text);
        if (auto items = previewTable_->findItems(QString::number(p->number), Qt::MatchExactly);
            !items.isEmpty()) {
            previewTable_->item(items.first()->row(), 4)->setText(tr("Compiling"));
        }
        statusQueue_->setText(tr("Preview %1 · %2").arg(p->number).arg(text));
    } else {
        ExportItem* e = exportById(active_->itemId);
        if (e == nullptr) return;
        e->phase = tr("Compiling");
        e->message = text;
        updateExportRow(*e);
        if (e->clipId == currentClipId_) viewer_->setOverlayText(text);
        statusQueue_->setText(tr("Exporting %1 · %2").arg(e->name).arg(text));
    }
}

void StudioWindow::probeEncoders() {
    // One tiny test encode per offered encoder, with the same arguments
    // the pipeline passes, so broken ones (e.g. AMF without its runtime)
    // are greyed out instead of failing an export later.
    const QStringList available = availableFfmpegEncoders();
    auto pending = std::make_shared<int>(0);
    for (const auto& spec : encoderSpecs()) {
        if (!available.contains(spec.id)) {
            encoderFailures_[spec.id] = tr("not built into this ffmpeg");
            continue;
        }
        ++*pending;
        auto* proc = new QProcess(this);
        const QString id = spec.id;
        connect(proc, &QProcess::finished, this, [this, proc, id, pending](int code, QProcess::ExitStatus st) {
            if (st == QProcess::NormalExit && code == 0) {
                encodersOk_.insert(id);
            } else {
                QString err = QString::fromLocal8Bit(proc->readAllStandardError()).trimmed();
                err = err.section(QLatin1Char('\n'), -1).left(160);
                encoderFailures_[id] = err.isEmpty() ? tr("test encode failed") : err;
                log(tr("Encoder %1 is not usable here: %2").arg(id, encoderFailures_[id]));
            }
            proc->deleteLater();
            if (--*pending == 0) {
                panel_->setEncoderAvailability(encoderFailures_);
            }
        });
        ave::EncoderRequest request;
        request.codec = id.toStdString();
        request.crf = spec.defaultCrf;
        request.preset = spec.defaultPreset.toStdString();
        const ave::EncoderArgs args = ave::buildEncoderArgs(request);
        QStringList argv = {QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"),
                            QStringLiteral("error")};
        for (const auto& a : args.global) argv << QString::fromStdString(a);
        argv << QStringLiteral("-f") << QStringLiteral("lavfi") << QStringLiteral("-i")
             << QStringLiteral("color=s=256x256:d=0.1") << QStringLiteral("-frames:v") << QStringLiteral("2")
             << QStringLiteral("-vf")
             << (args.pixelFilters.empty() ? QStringLiteral("format=yuv420p")
                                           : QString::fromStdString(args.pixelFilters));
        for (const auto& a : args.codec) argv << QString::fromStdString(a);
        argv << QStringLiteral("-f") << QStringLiteral("null") << QStringLiteral("-");
        proc->start(QStringLiteral("ffmpeg"), argv);
    }
    if (*pending == 0) {
        panel_->setEncoderAvailability(encoderFailures_);
    }
}

void StudioWindow::probeEngines() {
    // Engines that cannot run on this system are grayed out in the list
    // instead of failing a render later. Probing starts external tools, so
    // it runs off the UI thread.
    // Renders wait until it is done (a few seconds after start): the probe
    // and a render's engine start-up both set up the GPU runtime.
    engineProbeRunning_ = true;
    engineProbeThreadRunning_ = true;
    // The probe starts external tools; if one of them hangs, renders start
    // without its answer instead of staying queued.
    QTimer::singleShot(20000, this, [this]() {
        if (!engineProbeRunning_) return;
        engineProbeRunning_ = false;
        log(tr("Checking the engines is taking long; renders start without waiting for it."));
        scheduleNext();
    });
    QPointer<StudioWindow> self(this);
    std::thread([self]() {
        ave::BackendManager manager;
        const auto infos = manager.probeBackends();
        QMetaObject::invokeMethod(qApp, [self, infos]() {
            if (!self) return;
            self->engineProbeThreadRunning_ = false;
            self->engineProbeRunning_ = false;
            // Whatever happens below, queued renders may start afterwards.
            struct StartQueued {
                StudioWindow* w;
                ~StartQueued() { w->scheduleNext(); }
            } startQueued{self.data()};
            auto* model = qobject_cast<QStandardItemModel*>(self->engineCombo_->model());
            if (model == nullptr) return;
            bool currentUnavailable = false;
            std::vector<ave::BackendType> unavailableEngines;
            for (const auto& info : infos) {
                if (!info.available) unavailableEngines.push_back(info.type);
                if (info.type == ave::BackendType::MiGraphX) {
                    self->panel_->setMigraphxAvailable(info.available);
                }
                const int i = self->engineCombo_->findData(static_cast<int>(info.type));
                if (i < 0) continue;
                if (auto* item = model->item(i)) {
                    item->setEnabled(info.available);
                }
                self->engineCombo_->setItemData(
                    i,
                    info.available ? QString()
                                   : tr("Not available on this system: %1")
                                         .arg(QString::fromStdString(info.detail)),
                    Qt::ToolTipRole);
                if (!info.available && i == self->engineCombo_->currentIndex()) {
                    currentUnavailable = true;
                }
            }
            if (currentUnavailable) {
                self->log(tr("The %1 engine is not available on this system; using Auto.")
                              .arg(self->engineCombo_->currentText()));
                // Not saved as the preference: the engine may be back later.
                const QSignalBlocker block(self->engineCombo_);
                self->engineCombo_->setCurrentIndex(0);
                self->refreshEngineHints();
            }
            // Renders queued in the meantime may have asked for any engine
            // that turned out unavailable, not only the one now selected.
            self->retargetQueuedToAuto(unavailableEngines);
        }, Qt::QueuedConnection);
    }).detach();
}

void StudioWindow::retargetQueuedToAuto(const std::vector<ave::BackendType>& from) {
    const auto asked = [&from](ave::BackendType type) {
        return std::find(from.begin(), from.end(), type) != from.end();
    };
    // Returns whether the task was changed.
    const auto retarget = [this, &asked](RenderTask& task, const ClipSettings& s,
                                         const QString& clipId) {
        if (!asked(task.job.requestedBackend)) return false;
        task.job.requestedBackend = ave::BackendType::Auto;
        // Which stages are built depends on the engine (see buildStages).
        if (const Clip* clip = clipById(clipId)) {
            task.job.requestedStages = buildStages(s, clip->info, false);
        }
        return true;
    };
    int changed = 0;
    bool previewChanged = false;
    for (auto& p : previews_) {
        if (p.status != ItemStatus::Queued || !retarget(p.task, p.settings, p.clipId)) continue;
        if (const Clip* clip = clipById(p.clipId)) {
            p.summary = summarize(p.settings, clip->info, false);
        }
        previewChanged = true;
        ++changed;
    }
    for (auto& e : exports_) {
        if (e.status == ItemStatus::Queued && retarget(e.task, e.settings, e.clipId)) ++changed;
    }
    if (previewChanged) refreshPreviewTable();
    if (changed > 0) {
        log(tr("%1 queued render(s) asked for an engine that is not available on this system; "
               "they use Auto instead.").arg(changed));
    }
}

void StudioWindow::removeStaleWorkDirs() {
    // A render's scratch folder is removed when the render ends. One left by
    // a Studio that crashed or was killed holds lossless intermediates and
    // would stay forever. Each folder names its owner (TaskRunner writes
    // owner.pid); it is removed when that process is gone.
    const QDir cache(cacheDir());
    const auto entries = cache.entryInfoList({QStringLiteral("work-*")},
                                             QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& entry : entries) {
        bool ownerAlive = false;
        QFile pidFile(entry.absoluteFilePath() + QStringLiteral("/owner.pid"));
        const qint64 pid = pidFile.open(QIODevice::ReadOnly)
                               ? pidFile.readAll().trimmed().toLongLong() : 0;
        if (pid > 0) {
            ownerAlive = TaskRunner::processExists(pid);
        } else {
            // No owner recorded: only clear it once it is clearly abandoned.
            ownerAlive = entry.lastModified().secsTo(QDateTime::currentDateTime()) < 24 * 3600;
        }
        if (!ownerAlive) {
            QDir(entry.absoluteFilePath()).removeRecursively();
        }
    }
}

void StudioWindow::requestTelemetry() {
    if (telemetryInFlight_ || !rendering()) return;
    telemetryInFlight_ = true;
    QPointer<StudioWindow> self(this);
    std::thread([self]() {
        std::string error;
        const auto snap = ave::collectAmdTelemetry(error);
        const QString text = snap.has_value() ? QString::fromStdString(snap->summary())
                                              : tr("GPU telemetry unavailable");
        QMetaObject::invokeMethod(self, [self, text]() {
            if (!self) return;
            self->telemetryInFlight_ = false;
            if (self->rendering()) self->statusTelemetry_->setText(text);
        }, Qt::QueuedConnection);
    }).detach();
}

void StudioWindow::saveSession() const {
    if (!sessionLoaded_) {
        return;  // nothing read yet: writing now would wipe the saved session
    }
    QJsonArray clips;
    for (const auto& c : clips_) {
        QJsonObject o;
        o["path"] = c.path;
        o["trim_in"] = c.trimIn;
        o["trim_out"] = c.trimOut;
        o["position"] = c.position;
        QJsonObject settings = toJson(c.settings);
        settings["output_dir"] = QString::fromStdString(c.settings.outputDir);
        settings["suffix"] = QString::fromStdString(c.settings.suffix);
        o["settings"] = settings;
        clips.append(o);
    }
    QJsonObject root;
    root["clips"] = clips;
    root["current"] = [&]() {
        for (std::size_t i = 0; i < clips_.size(); ++i) {
            if (clips_[i].id == currentClipId_) return static_cast<int>(i);
        }
        return -1;
    }();
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
                        QStringLiteral("/ave");
    QDir().mkpath(dir);
    QFile f(dir + QStringLiteral("/studio_session.json"));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    }
}

void StudioWindow::loadSession() {
    QFile f(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
            QStringLiteral("/ave/studio_session.json"));
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    const QJsonArray clips = root.value(QLatin1String("clips")).toArray();
    int restored = 0;
    for (const auto& v : clips) {
        const QJsonObject o = v.toObject();
        const QString path = o.value(QLatin1String("path")).toString();
        if (!QFileInfo::exists(path)) continue;
        // Files passed on the command line may already be in the list.
        if (std::any_of(clips_.begin(), clips_.end(), [&](const Clip& c) { return c.path == path; })) {
            continue;
        }
        const QJsonObject so = o.value(QLatin1String("settings")).toObject();
        ClipSettings s = fromJson(so);
        s.outputDir = so.value(QLatin1String("output_dir")).toString().toStdString();
        s.suffix = so.value(QLatin1String("suffix")).toString(QStringLiteral("_enhanced")).toStdString();
        const QString id = addClip(path, &s, o.value(QLatin1String("trim_in")).toDouble(),
                                   o.value(QLatin1String("trim_out")).toDouble());
        if (Clip* c = clipById(id)) c->position = o.value(QLatin1String("position")).toDouble();
        ++restored;
    }
    if (restored > 0) {
        const int current = std::clamp(root.value(QLatin1String("current")).toInt(0), 0,
                                       mediaList_->count() - 1);
        mediaList_->setCurrentRow(current);
        log(tr("Restored %1 video(s) from the last session.").arg(restored));
    }
}

void StudioWindow::closeEvent(QCloseEvent* event) {
    if (closeWaiting_) {
        // A second close request while the first one waits for the engine
        // probe or the render to stop: the first one finishes the job.
        event->ignore();
        return;
    }
    const bool busy = rendering() ||
                      std::any_of(exports_.begin(), exports_.end(),
                                  [](const ExportItem& e) { return e.status == ItemStatus::Queued; });
    if (busy &&
        QMessageBox::question(this, tr("Quit"),
                              tr("Renders are still running or queued. Quit and cancel them?")) !=
            QMessageBox::Yes) {
        event->ignore();
        return;
    }
    if (playing_) stopPlayback();
    // Nothing queued may start once the running render stops, also when
    // another window keeps the application alive.
    closing_ = true;
    saveSession();
    appSettings_.save();
    closeWaiting_ = true;
    if (engineProbeThreadRunning_) {
        // Right after start: let the engine probe finish instead of ending
        // the process while it is inside the GPU runtime.
        QEventLoop loop;
        QTimer poll;
        QElapsedTimer waited;
        waited.start();
        connect(&poll, &QTimer::timeout, &loop, [this, &loop, &waited]() {
            if (!engineProbeThreadRunning_ || waited.elapsed() > 15000) loop.quit();
        });
        poll.start(100);
        setEnabled(false);
        loop.exec();
        setEnabled(true);
    }
    if (runner_->isRunning()) {
        // Let the render stop on its own, so it removes its unfinished
        // output and scratch files. If it does not react in time (a model
        // compile cannot be interrupted), remove them here.
        statusQueue_->setText(tr("Stopping the render…"));
        setEnabled(false);
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        connect(runner_, &TaskRunner::finished, &loop, &QEventLoop::quit, Qt::QueuedConnection);
        runner_->cancel();
        timeout.start(10000);
        loop.exec();
        if (runner_->isRunning()) {
            runner_->abandon();
        }
        setEnabled(true);
    }
    closeWaiting_ = false;
    // Previews live in the cache and are only meaningful for this session.
    for (const auto& p : previews_) {
        QFile::remove(p.outputPath);
    }
    event->accept();
}

void StudioWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void StudioWindow::dropEvent(QDropEvent* event) {
    QStringList paths;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) paths << url.toLocalFile();
    }
    importFiles(paths);
}

}  // namespace studio
