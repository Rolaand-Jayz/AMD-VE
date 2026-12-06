#include "control_panel.hpp"

#include <algorithm>
#include <cmath>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QToolButton>
#include <QVBoxLayout>

#include "ave/encoder_args.hpp"
#include "ave/model_manager.hpp"
#include "toggle_switch.hpp"

namespace studio {

namespace {

QStringList x264Presets() {
    return {QStringLiteral("ultrafast"), QStringLiteral("superfast"), QStringLiteral("veryfast"),
            QStringLiteral("faster"), QStringLiteral("fast"), QStringLiteral("medium"),
            QStringLiteral("slow"), QStringLiteral("slower"), QStringLiteral("veryslow")};
}

QLabel* hint(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setObjectName(QStringLiteral("Hint"));
    l->setWordWrap(true);
    return l;
}

QWidget* labeledRow(const QString& label, QWidget* field, QWidget* parent) {
    auto* row = new QWidget(parent);
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(10);
    auto* l = new QLabel(label, row);
    l->setMinimumWidth(92);
    h->addWidget(l);
    h->addWidget(field, 1);
    return row;
}

// GPU encoders take a constant QP on the same scale; software encoders a CRF.
QString rateControlName(const EncoderSpec& spec) {
    return ave::isHardwareEncoder(spec.id.toStdString()) ? QStringLiteral("QP") : QStringLiteral("CRF");
}

QString qualityName(int crf, int crfMax) {
    const double rel = static_cast<double>(crf) / crfMax;
    if (crf == 0) return QStringLiteral("Lossless");
    if (rel <= 0.25) return QStringLiteral("Very high");
    if (rel <= 0.40) return QStringLiteral("High");
    if (rel <= 0.55) return QStringLiteral("Medium");
    return QStringLiteral("Low");
}

}  // namespace

// ── Encoder table ────────────────────────────────────────────────

const std::vector<EncoderSpec>& encoderSpecs() {
    static const std::vector<EncoderSpec> specs = [] {
        std::vector<EncoderSpec> v;
        const QStringList mp4mkvmov = {QStringLiteral("mp4"), QStringLiteral("mkv"),
                                       QStringLiteral("mov")};
        const QStringList amfPresets = {QStringLiteral("high_quality"), QStringLiteral("quality"),
                                        QStringLiteral("balanced"), QStringLiteral("speed")};
        v.push_back({QStringLiteral("libx264"), QStringLiteral("H.264 (CPU, x264)"),
                     {QString(), QStringLiteral("high"), QStringLiteral("high10"),
                      QStringLiteral("high422"), QStringLiteral("high444")},
                     {QStringLiteral("Auto"), QStringLiteral("High"), QStringLiteral("High 10-bit"),
                      QStringLiteral("High 4:2:2"), QStringLiteral("High 4:4:4")},
                     x264Presets(), QStringLiteral("medium"), true, 51, 18, mp4mkvmov});
        v.push_back({QStringLiteral("libx265"), QStringLiteral("H.265 / HEVC (CPU, x265)"),
                     {QString(), QStringLiteral("main"), QStringLiteral("main10"),
                      QStringLiteral("main12")},
                     {QStringLiteral("Auto"), QStringLiteral("Main"), QStringLiteral("Main 10-bit"),
                      QStringLiteral("Main 12-bit")},
                     x264Presets(), QStringLiteral("medium"), true, 51, 20, mp4mkvmov});
        QStringList svtPresets;
        for (int i = 0; i <= 13; ++i) svtPresets << QString::number(i);
        v.push_back({QStringLiteral("libsvtav1"), QStringLiteral("AV1 (CPU, SVT-AV1)"),
                     {QString()}, {QStringLiteral("Auto")}, svtPresets, QStringLiteral("8"), true,
                     63, 28, {QStringLiteral("mp4"), QStringLiteral("mkv")}});
        // AMD GPU encoders through VAAPI (Mesa): no extra runtime needed on Linux.
        const QStringList gpuPresets = {QStringLiteral("default")};
        v.push_back({QStringLiteral("h264_vaapi"), QStringLiteral("H.264 (AMD GPU, fast)"),
                     {QString(), QStringLiteral("main"), QStringLiteral("high")},
                     {QStringLiteral("Auto"), QStringLiteral("Main"), QStringLiteral("High")},
                     gpuPresets, QStringLiteral("default"), true, 51, 20, mp4mkvmov});
        v.push_back({QStringLiteral("hevc_vaapi"), QStringLiteral("H.265 / HEVC (AMD GPU, fast)"),
                     {QString(), QStringLiteral("main"), QStringLiteral("main10")},
                     {QStringLiteral("Auto"), QStringLiteral("Main"), QStringLiteral("Main 10-bit")},
                     gpuPresets, QStringLiteral("default"), true, 51, 24, mp4mkvmov});
        v.push_back({QStringLiteral("av1_vaapi"), QStringLiteral("AV1 (AMD GPU, fast)"),
                     {QString()}, {QStringLiteral("Auto")}, gpuPresets, QStringLiteral("default"),
                     true, 63, 28, {QStringLiteral("mp4"), QStringLiteral("mkv")}});
        v.push_back({QStringLiteral("h264_amf"), QStringLiteral("H.264 (AMD GPU, AMF)"),
                     {QString(), QStringLiteral("main"), QStringLiteral("high")},
                     {QStringLiteral("Auto"), QStringLiteral("Main"), QStringLiteral("High")},
                     amfPresets, QStringLiteral("quality"), true, 51, 18, mp4mkvmov});
        v.push_back({QStringLiteral("hevc_amf"), QStringLiteral("H.265 / HEVC (AMD GPU, AMF)"),
                     {QString(), QStringLiteral("main"), QStringLiteral("main10")},
                     {QStringLiteral("Auto"), QStringLiteral("Main"), QStringLiteral("Main 10-bit")},
                     amfPresets, QStringLiteral("quality"), true, 51, 18, mp4mkvmov});
        v.push_back({QStringLiteral("av1_amf"), QStringLiteral("AV1 (AMD GPU, AMF)"),
                     {QString()}, {QStringLiteral("Auto")}, amfPresets, QStringLiteral("quality"),
                     true, 63, 28, {QStringLiteral("mp4"), QStringLiteral("mkv")}});
        v.push_back({QStringLiteral("prores_ks"), QStringLiteral("ProRes (intermediate)"),
                     {QStringLiteral("3"), QStringLiteral("2"), QStringLiteral("1"),
                      QStringLiteral("0"), QStringLiteral("4")},
                     {QStringLiteral("422 HQ"), QStringLiteral("422"), QStringLiteral("422 LT"),
                      QStringLiteral("422 Proxy"), QStringLiteral("4444")},
                     {QStringLiteral("medium")}, QStringLiteral("medium"), false, 51, 18,
                     {QStringLiteral("mov"), QStringLiteral("mkv")}});
        v.push_back({QStringLiteral("ffv1"), QStringLiteral("FFV1 (lossless archive)"),
                     {QString()}, {QStringLiteral("Auto")}, {QStringLiteral("medium")},
                     QStringLiteral("medium"), false, 51, 18, {QStringLiteral("mkv")}});
        return v;
    }();
    return specs;
}

const EncoderSpec* findEncoder(const QString& id) {
    for (const auto& e : encoderSpecs()) {
        if (e.id == id) {
            return &e;
        }
    }
    return nullptr;
}

bool normalizeEncoderSettings(ClipSettings& s) {
    const EncoderSpec* spec = findEncoder(QString::fromStdString(s.codec));
    if (spec == nullptr) {
        return false;
    }
    const ClipSettings before = s;
    if (!spec->profileValues.contains(QString::fromStdString(s.profile))) {
        s.profile = spec->profileValues.value(0).toStdString();
    }
    if (!spec->presets.contains(QString::fromStdString(s.preset))) {
        s.preset = (spec->presets.contains(spec->defaultPreset) ? spec->defaultPreset
                                                                 : spec->presets.value(0))
                       .toStdString();
    }
    s.crf = std::clamp(s.crf, 0, spec->crfMax);
    if (!spec->containers.contains(QString::fromStdString(s.container))) {
        s.container = spec->containers.value(0).toStdString();
    }
    return s.profile != before.profile || s.preset != before.preset || s.crf != before.crf
        || s.container != before.container;
}

// ── CollapsibleSection ───────────────────────────────────────────

CollapsibleSection::CollapsibleSection(const QString& title, bool hasSwitch, QWidget* parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("Section"));
    setAttribute(Qt::WA_StyledBackground, true);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    header_ = new QWidget(this);
    header_->setObjectName(QStringLiteral("SectionHeader"));
    header_->setAttribute(Qt::WA_StyledBackground, true);
    header_->setCursor(Qt::PointingHandCursor);
    header_->installEventFilter(this);
    auto* h = new QHBoxLayout(header_);
    h->setContentsMargins(14, 10, 14, 10);
    h->setSpacing(8);
    chevron_ = new QLabel(QStringLiteral("▸"), header_);
    chevron_->setFixedWidth(12);
    chevron_->setObjectName(QStringLiteral("Muted"));
    auto* titleLabel = new QLabel(title, header_);
    titleLabel->setObjectName(QStringLiteral("SectionTitle"));
    summary_ = new QLabel(header_);
    summary_->setObjectName(QStringLiteral("SectionSummary"));
    summary_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    summary_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    summary_->installEventFilter(this);
    h->addWidget(chevron_);
    h->addWidget(titleLabel);
    h->addWidget(summary_, 1);
    if (hasSwitch) {
        switch_ = new ToggleSwitch(header_);
        h->addWidget(switch_);
        connect(switch_, &ToggleSwitch::toggled, this, [this](bool on) {
            applyOffered();
            if (on && !expanded_) {
                setExpanded(true);
            }
            emit switchToggled(on);
        });
    }
    v->addWidget(header_);

    bodyWidget_ = new QWidget(this);
    bodyLayout_ = new QVBoxLayout(bodyWidget_);
    bodyLayout_->setContentsMargins(16, 2, 16, 14);
    bodyLayout_->setSpacing(10);
    v->addWidget(bodyWidget_);
    bodyWidget_->setVisible(false);
    if (switch_ != nullptr) {
        bodyWidget_->setEnabled(false);
    }
}

void CollapsibleSection::setExpanded(bool expanded) {
    expanded_ = expanded;
    bodyWidget_->setVisible(expanded);
    chevron_->setText(expanded ? QStringLiteral("▾") : QStringLiteral("▸"));
}

void CollapsibleSection::setSummary(const QString& text) {
    summaryText_ = text;
    summary_->setToolTip(text);
    elideSummary();
}

void CollapsibleSection::elideSummary() {
    summary_->setText(summary_->fontMetrics().elidedText(summaryText_, Qt::ElideRight,
                                                         std::max(0, summary_->width())));
}

void CollapsibleSection::setSwitchChecked(bool on) {
    if (switch_ == nullptr) {
        return;
    }
    QSignalBlocker block(switch_);
    switch_->setChecked(on);
    applyOffered();
}

bool CollapsibleSection::switchChecked() const {
    return switch_ == nullptr || switch_->isChecked();
}

void CollapsibleSection::setOffered(bool offered, bool switchToo) {
    offered_ = offered;
    offeredCoversSwitch_ = switchToo;
    applyOffered();
}

void CollapsibleSection::applyOffered() {
    const bool on = switch_ == nullptr || switch_->isChecked();
    bodyWidget_->setEnabled(offered_ && on);
    if (switch_ != nullptr) {
        // A section that is on can always be switched off.
        switch_->setEnabled(offered_ || !offeredCoversSwitch_ || on);
    }
}

bool CollapsibleSection::eventFilter(QObject* watched, QEvent* event) {
    if (watched == summary_ && event->type() == QEvent::Resize) {
        elideSummary();
        return false;
    }
    if (watched == header_ && event->type() == QEvent::MouseButtonRelease) {
        auto* me = static_cast<QMouseEvent*>(event);
        if (me->button() == Qt::LeftButton) {
            if (switch_ != nullptr && switch_->geometry().contains(me->position().toPoint())) {
                return false;
            }
            setExpanded(!expanded_);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

// ── ControlPanel ─────────────────────────────────────────────────

ControlPanel::ControlPanel(ave::ModelManager& models, QWidget* parent)
    : QWidget(parent), models_(models) {
    setObjectName(QStringLiteral("ControlPanel"));
    setAttribute(Qt::WA_StyledBackground, true);
    build();
    reloadPresets();
    loadIntoWidgets();
    setHasClip(false, 0);
}

void ControlPanel::build() {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    v->addWidget(buildPresetBar());

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("ControlPanel"));
    content->setAttribute(Qt::WA_StyledBackground, true);
    auto* sections = new QVBoxLayout(content);
    sections->setContentsMargins(0, 0, 0, 0);
    sections->setSpacing(0);
    buildOutputSection(sections);
    buildFrameRateSection(sections);
    buildEnhanceSection(sections);
    buildFixesSection(sections);
    buildColorSection(sections);
    buildGrainSection(sections);
    buildStereoSection(sections);
    buildFiltersSection(sections);
    buildExportSection(sections);
    sections->addStretch(1);
    // Combos would otherwise size to their longest entry (model names can be
    // long) and push the panel wider than its scroll viewport.
    for (auto* combo : content->findChildren<QComboBox*>()) {
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(6);
    }
    scroll->setWidget(content);
    v->addWidget(scroll, 1);
    v->addWidget(buildFooter());

    outputSection_->setExpanded(true);
    fpsSection_->setExpanded(true);
    enhanceSection_->setExpanded(true);
}

QWidget* ControlPanel::buildPresetBar() {
    auto* bar = new QWidget(this);
    auto* v = new QVBoxLayout(bar);
    v->setContentsMargins(14, 12, 14, 10);
    v->setSpacing(6);
    auto* title = new QLabel(tr("PRESET"), bar);
    title->setObjectName(QStringLiteral("PanelHeader"));
    v->addWidget(title);
    auto* h = new QHBoxLayout();
    h->setSpacing(6);
    presetCombo_ = new QComboBox(bar);
    presetCombo_->setToolTip(tr("Apply a starting point. Changing any setting afterwards "
                                "keeps your edits."));
    h->addWidget(presetCombo_, 1);
    presetMenuButton_ = new QToolButton(bar);
    presetMenuButton_->setText(QStringLiteral("⋯"));
    presetMenuButton_->setToolTip(tr("Preset actions"));
    presetMenuButton_->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(presetMenuButton_);
    menu->addAction(tr("Save current settings as preset…"), this,
                    &ControlPanel::saveCurrentAsPreset);
    menu->addAction(tr("Delete selected preset"), this, &ControlPanel::deleteCurrentPreset);
    menu->addSeparator();
    menu->addAction(tr("Apply these settings to all videos"), this,
                    &ControlPanel::applyToAllRequested);
    presetMenuButton_->setMenu(menu);
    h->addWidget(presetMenuButton_);
    v->addLayout(h);
    connect(presetCombo_, &QComboBox::activated, this, &ControlPanel::applyPreset);
    return bar;
}

QSlider* ControlPanel::addSliderRow(QVBoxLayout* into, const QString& label, int min, int max,
                                    const QString& tip, std::function<QString(int)> fmt,
                                    std::function<void(int)> onChange, QLabel** valueOut) {
    auto* row = new QWidget(into->parentWidget());
    auto* g = new QVBoxLayout(row);
    g->setContentsMargins(0, 0, 0, 0);
    g->setSpacing(4);
    auto* top = new QHBoxLayout();
    auto* name = new QLabel(label, row);
    auto* value = new QLabel(row);
    value->setObjectName(QStringLiteral("Muted"));
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    top->addWidget(name);
    top->addStretch(1);
    top->addWidget(value);
    g->addLayout(top);
    auto* slider = new QSlider(Qt::Horizontal, row);
    slider->setRange(min, max);
    slider->setToolTip(tip);
    name->setToolTip(tip);
    g->addWidget(slider);
    into->addWidget(row);
    auto update = [value, fmt](int v) { value->setText(fmt(v)); };
    connect(slider, &QSlider::valueChanged, this, [this, update, onChange](int v) {
        update(v);
        if (!loading_) {
            onChange(v);
            changed();
        }
    });
    update(slider->value());
    if (valueOut != nullptr) {
        *valueOut = value;
    }
    return slider;
}

QComboBox* ControlPanel::makeModelCombo(ave::StageKind kind) {
    auto* combo = new QComboBox(this);
    combo->setProperty("stageKind", static_cast<int>(kind));
    fillModelCombo(combo, kind, {});
    return combo;
}

void ControlPanel::fillModelCombo(QComboBox* combo, ave::StageKind kind,
                                  const std::string& selected) {
    QSignalBlocker block(combo);
    combo->clear();
    combo->addItem(tr("Auto (recommended)"), QString());
    combo->setItemData(0, tr("Picks the best installed model for the active GPU backend."),
                       Qt::ToolTipRole);
    for (const auto& entry : models_.dropdownEntriesForStage(kind)) {
        QString label = QString::fromStdString(entry.label);
        const auto m = models_.findModel(entry.modelId);
        const bool downloadable = m.has_value() && !m->entry.downloadUrl.empty();
        if (!entry.inferenceReady) {
            label += downloadable ? tr("  — not downloaded") : tr("  — not installed");
        }
        combo->addItem(label, QString::fromStdString(entry.modelId));
        const int row = combo->count() - 1;
        QString tip = m.has_value() ? QString::fromStdString(m->entry.description) : QString();
        if (!entry.inferenceReady) {
            // A model that is not on disk cannot run: show it, grayed out.
            if (auto* items = qobject_cast<QStandardItemModel*>(combo->model())) {
                if (auto* item = items->item(row)) {
                    item->setEnabled(false);
                }
            }
            tip = (downloadable ? tr("Not downloaded yet. Get it in Manage models, then pick it here.")
                                : tr("Not installed, and there is no download for it: it is "
                                     "exported from the authors' weights."))
                  + (tip.isEmpty() ? QString() : QStringLiteral("\n\n") + tip);
        }
        combo->setItemData(row, tip, Qt::ToolTipRole);
    }
    const int idx = combo->findData(QString::fromStdString(selected));
    combo->setCurrentIndex(idx >= 0 ? idx : 0);
}

void ControlPanel::buildOutputSection(QVBoxLayout* into) {
    outputSection_ = new CollapsibleSection(tr("Output size"), false, this);
    auto* b = outputSection_->body();
    sizeCombo_ = new QComboBox(this);
    sizeCombo_->addItem(tr("Original size"), static_cast<int>(OutputSize::Original));
    sizeCombo_->addItem(tr("2× upscale"), static_cast<int>(OutputSize::Scale2x));
    sizeCombo_->addItem(tr("4× upscale"), static_cast<int>(OutputSize::Scale4x));
    sizeCombo_->addItem(tr("HD — 720p"), static_cast<int>(OutputSize::HD720));
    sizeCombo_->addItem(tr("Full HD — 1080p"), static_cast<int>(OutputSize::FHD1080));
    sizeCombo_->addItem(tr("QHD — 1440p"), static_cast<int>(OutputSize::QHD1440));
    sizeCombo_->addItem(tr("4K UHD — 2160p"), static_cast<int>(OutputSize::UHD4K));
    sizeCombo_->addItem(tr("Custom…"), static_cast<int>(OutputSize::Custom));
    b->addWidget(sizeCombo_);

    customSizeRow_ = new QWidget(this);
    auto* ch = new QHBoxLayout(customSizeRow_);
    ch->setContentsMargins(0, 0, 0, 0);
    customW_ = new QSpinBox(customSizeRow_);
    customH_ = new QSpinBox(customSizeRow_);
    for (auto* sp : {customW_, customH_}) {
        sp->setRange(16, 16384);
        sp->setSingleStep(2);
    }
    customW_->setSuffix(QStringLiteral(" w"));
    customH_->setSuffix(QStringLiteral(" h"));
    ch->addWidget(customW_);
    ch->addWidget(new QLabel(QStringLiteral("×"), customSizeRow_));
    ch->addWidget(customH_);
    b->addWidget(customSizeRow_);

    upscaleModelCombo_ = makeModelCombo(ave::StageKind::Upscale);
    b->addWidget(labeledRow(tr("AI model"), upscaleModelCombo_, this));
    buildUpscaleDials(b);
    sizeNote_ = hint(QString(), this);
    b->addWidget(sizeNote_);
    into->addWidget(outputSection_);

    connect(sizeCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_) return;
        s_.outputSize = static_cast<OutputSize>(sizeCombo_->currentData().toInt());
        customSizeRow_->setVisible(s_.outputSize == OutputSize::Custom);
        changed();
    });
    connect(customW_, &QSpinBox::valueChanged, this, [this](int v) {
        if (loading_) return;
        s_.customWidth = v;
        changed();
    });
    connect(customH_, &QSpinBox::valueChanged, this, [this](int v) {
        if (loading_) return;
        s_.customHeight = v;
        changed();
    });
    connect(upscaleModelCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_) return;
        s_.upscaleModel = upscaleModelCombo_->currentData().toString().toStdString();
        changed();
    });
}

// One slider for every strength dial an upscale model in the catalog has.
// The sliders are always listed; refreshUpscaleDials grays out the ones the
// chosen model does not have.
void ControlPanel::buildUpscaleDials(QVBoxLayout* into) {
    upscaleDialsBox_ = new QWidget(this);
    auto* layout = new QVBoxLayout(upscaleDialsBox_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    for (const auto* entry : ave::catalogEntriesForStage(ave::StageKind::Upscale)) {
        for (const auto& dial : entry->dials) {
            const bool known = std::any_of(
                upscaleDialRows_.begin(), upscaleDialRows_.end(),
                [&](const UpscaleDialRow& r) { return r.dial.inputName == dial.inputName; });
            if (known) {
                continue;
            }
            UpscaleDialRow row;
            row.dial = dial;
            const std::string name = dial.inputName;
            row.slider = addSliderRow(
                layout, QString::fromStdString(dial.label), 0, 100, QString(),
                [](int v) { return QString::number(v); },
                [this, name](int v) { s_.upscaleDials[name] = v; }, &row.value);
            row.row = row.slider->parentWidget();
            upscaleDialRows_.push_back(row);
        }
    }
    into->addWidget(upscaleDialsBox_);
}

void ControlPanel::refreshUpscaleDials() {
    const auto* entry = ave::catalogEntryById(s_.upscaleModel);
    const bool wasLoading = loading_;
    loading_ = true;
    for (auto& row : upscaleDialRows_) {
        const ave::ModelDial* dial = nullptr;
        if (entry != nullptr) {
            for (const auto& d : entry->dials) {
                if (d.inputName == row.dial.inputName) {
                    dial = &d;
                }
            }
        }
        const bool offered = dial != nullptr;
        row.slider->setValue(upscaleDialValue(s_, offered ? *dial : row.dial));
        row.row->setEnabled(offered);
        row.value->setText(offered ? QString::number(row.slider->value()) : QStringLiteral("—"));
        const QString what = QString::fromStdString(row.dial.label).toLower();
        const QString tip =
            offered ? QString::fromStdString(dial->description)
                    : (entry == nullptr
                           ? tr("Pick an AI model marked \"adjustable\" to set its %1 strength.").arg(what)
                           : tr("This AI model has no built-in %1 control. Models marked "
                                "\"adjustable %1\" do.").arg(what));
        row.row->setToolTip(tip);
        row.slider->setToolTip(tip);
    }
    loading_ = wasLoading;
}

void ControlPanel::buildFrameRateSection(QVBoxLayout* into) {
    fpsSection_ = new CollapsibleSection(tr("Frame rate"), false, this);
    auto* b = fpsSection_->body();
    fpsCombo_ = new QComboBox(this);
    fpsCombo_->addItem(tr("Original frame rate"), 0);
    for (int f : {24, 25, 30, 48, 50, 60, 90, 120}) {
        fpsCombo_->addItem(tr("%1 fps (interpolate)").arg(f), f);
    }
    fpsCombo_->addItem(tr("Custom…"), -1);
    b->addWidget(fpsCombo_);
    customFps_ = new QSpinBox(this);
    customFps_->setRange(1, 240);
    customFps_->setSuffix(QStringLiteral(" fps"));
    b->addWidget(customFps_);
    interpModelCombo_ = makeModelCombo(ave::StageKind::Interpolate);
    b->addWidget(labeledRow(tr("AI model"), interpModelCombo_, this));
    sceneDetect_ = new ToggleSwitch(this);
    auto* sceneRow = labeledRow(tr("Scene-cut aware"), new QWidget(this), this);
    static_cast<QHBoxLayout*>(sceneRow->layout())->addWidget(sceneDetect_);
    sceneRow->setToolTip(tr("Don't blend frames across hard cuts."));
    b->addWidget(sceneRow);
    interpModelCombo_->parentWidget()->setToolTip(
        tr("Not available yet: frame-rate conversion uses FFmpeg's motion interpolation. No "
           "engine runs the interpolation models in the catalog."));
    fpsNote_ = hint(QString(), this);
    b->addWidget(fpsNote_);
    into->addWidget(fpsSection_);

    auto apply = [this]() {
        const int data = fpsCombo_->currentData().toInt();
        customFps_->setVisible(data < 0);
        s_.interpolate = data != 0;
        if (data > 0) {
            s_.targetFps = data;
        } else if (data < 0) {
            s_.targetFps = customFps_->value();
        }
    };
    connect(fpsCombo_, &QComboBox::currentIndexChanged, this, [this, apply](int) {
        if (loading_) return;
        apply();
        changed();
    });
    connect(customFps_, &QSpinBox::valueChanged, this, [this, apply](int) {
        if (loading_) return;
        apply();
        changed();
    });
    connect(sceneDetect_, &ToggleSwitch::toggled, this, [this](bool on) {
        if (loading_) return;
        s_.sceneDetect = on;
        changed();
    });
    connect(interpModelCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_) return;
        s_.interpolateModel = interpModelCombo_->currentData().toString().toStdString();
        changed();
    });
}

void ControlPanel::buildEnhanceSection(QVBoxLayout* into) {
    enhanceSection_ = new CollapsibleSection(tr("Enhancement"), true, this);
    auto* b = enhanceSection_->body();
    enhanceHint_ = hint(tr("AI restoration. A slider sets how strong a stage is (0 turns it "
                           "off). A switch means the stage's AI model is simply on or off."),
                        this);
    b->addWidget(enhanceHint_);
    struct Row {
        ave::StageKind kind;
        QString tip;
    };
    const std::vector<Row> rows = {
        {ave::StageKind::RestoreCompression,
         tr("Undo heavy codec damage: smearing, mosquito noise, lost texture.")},
        {ave::StageKind::RemoveArtifacts, tr("Remove blocking and banding from low-bitrate files.")},
        {ave::StageKind::Denoise, tr("Remove sensor noise and grain.")},
        {ave::StageKind::Deblur, tr("Recover detail from soft or slightly blurry footage.")},
        {ave::StageKind::Dehalo, tr("Remove bright outlines left by over-sharpening.")},
        {ave::StageKind::Sharpen, tr("Add crispness after restoration.")},
    };
    for (const auto& row : rows) {
        const auto kind = row.kind;
        enhanceSliders_[kind] = addSliderRow(
            b, stageDisplayName(kind), 0, 100, row.tip,
            [](int v) { return v == 0 ? QStringLiteral("Off") : QString::number(v); },
            [this, kind](int v) {
                switch (kind) {
                    case ave::StageKind::RestoreCompression: s_.fixCompression = v; break;
                    case ave::StageKind::RemoveArtifacts: s_.removeArtifacts = v; break;
                    case ave::StageKind::Denoise: s_.reduceNoise = v; break;
                    case ave::StageKind::Deblur: s_.recoverDetail = v; break;
                    case ave::StageKind::Dehalo: s_.dehalo = v; break;
                    case ave::StageKind::Sharpen: s_.sharpen = v; break;
                    default: break;
                }
            },
            &enhanceValues_[kind]);
        // The same row as a plain switch, for stages that are only on or off.
        auto* toggle = new ToggleSwitch(this);
        toggle->setVisible(false);
        toggle->setToolTip(tr("This stage's AI model is either on or off. To set how strong it "
                              "is, pick a model marked \"adjustable strength\" under AI models "
                              "per stage."));
        auto* rowWidget = enhanceSliders_[kind]->parentWidget();
        static_cast<QHBoxLayout*>(rowWidget->layout()->itemAt(0)->layout())->addWidget(toggle);
        enhanceToggles_[kind] = toggle;
        connect(toggle, &ToggleSwitch::toggled, this, [this, kind](bool on) {
            if (loading_) return;
            QSlider* slider = enhanceSliders_[kind];
            // The slider keeps the value; its handler stores it and refreshes.
            if (on && slider->value() == 0) {
                slider->setValue(50);
            } else if (!on && slider->value() != 0) {
                slider->setValue(0);
            }
        });
    }

    auto* modelsToggle = new QToolButton(this);
    modelsToggle->setObjectName(QStringLiteral("Flat"));
    modelsToggle->setText(tr("▸ AI models per stage"));
    modelsToggle->setCheckable(true);
    b->addWidget(modelsToggle);
    enhanceModelsBox_ = new QWidget(this);
    auto* mv = new QVBoxLayout(enhanceModelsBox_);
    mv->setContentsMargins(0, 0, 0, 0);
    mv->setSpacing(6);
    for (const auto& row : rows) {
        auto* combo = makeModelCombo(row.kind);
        enhanceModelCombos_[row.kind] = combo;
        mv->addWidget(labeledRow(stageDisplayName(row.kind), combo, enhanceModelsBox_));
        const auto kind = row.kind;
        connect(combo, &QComboBox::currentIndexChanged, this, [this, kind, combo](int) {
            if (loading_) return;
            s_.enhanceModels[kind] = combo->currentData().toString().toStdString();
            changed();
        });
    }
    auto* manage = new QPushButton(tr("Manage models…"), enhanceModelsBox_);
    connect(manage, &QPushButton::clicked, this, &ControlPanel::manageModelsRequested);
    mv->addWidget(manage, 0, Qt::AlignLeft);
    enhanceModelsBox_->setVisible(false);
    b->addWidget(enhanceModelsBox_);
    connect(modelsToggle, &QToolButton::toggled, this, [this, modelsToggle](bool on) {
        enhanceModelsBox_->setVisible(on);
        modelsToggle->setText(on ? tr("▾ AI models per stage") : tr("▸ AI models per stage"));
    });

    into->addWidget(enhanceSection_);
    connect(enhanceSection_, &CollapsibleSection::switchToggled, this, [this](bool on) {
        if (loading_) return;
        s_.enhance = on;
        if (on && s_.fixCompression + s_.removeArtifacts + s_.reduceNoise + s_.recoverDetail +
                          s_.dehalo + s_.sharpen == 0) {
            // A sensible starting point rather than an enabled-but-empty section.
            s_.reduceNoise = 20;
            s_.sharpen = 20;
            loadIntoWidgets();
        }
        changed();
    });
}

void ControlPanel::buildFixesSection(QVBoxLayout* into) {
    fixesSection_ = new CollapsibleSection(tr("Stabilize & deinterlace"), false, this);
    auto* b = fixesSection_->body();
    deinterlace_ = new ToggleSwitch(this);
    auto* dRow = labeledRow(tr("Deinterlace"), new QWidget(this), this);
    static_cast<QHBoxLayout*>(dRow->layout())->addWidget(deinterlace_);
    dRow->setToolTip(tr("For interlaced TV, DV and VHS captures (bwdif)."));
    b->addWidget(dRow);

    stabilize_ = new ToggleSwitch(this);
    auto* sRow = labeledRow(tr("Stabilize"), new QWidget(this), this);
    static_cast<QHBoxLayout*>(sRow->layout())->addWidget(stabilize_);
    sRow->setToolTip(tr("Two-pass motion analysis (vid.stab) that smooths camera shake."));
    b->addWidget(sRow);

    stabOptions_ = new QWidget(this);
    auto* so = new QVBoxLayout(stabOptions_);
    so->setContentsMargins(0, 0, 0, 0);
    so->setSpacing(8);
    stabSmoothing_ = addSliderRow(
        so, tr("Smoothness"), 1, 60, tr("How many frames each side are averaged."),
        [](int v) { return QString::number(v); }, [this](int v) { s_.stabilizeSmoothing = v; });
    stabZoom_ = new ToggleSwitch(stabOptions_);
    auto* zRow = labeledRow(tr("Auto-crop"), new QWidget(stabOptions_), stabOptions_);
    static_cast<QHBoxLayout*>(zRow->layout())->addWidget(stabZoom_);
    zRow->setToolTip(tr("Zoom in just enough to hide the moving black borders."));
    so->addWidget(zRow);
    b->addWidget(stabOptions_);
    b->addWidget(hint(tr("Runs as an FFmpeg pass before the AI stages."), this));
    into->addWidget(fixesSection_);

    connect(deinterlace_, &ToggleSwitch::toggled, this, [this](bool on) {
        if (loading_) return;
        s_.deinterlace = on;
        changed();
    });
    connect(stabilize_, &ToggleSwitch::toggled, this, [this](bool on) {
        stabOptions_->setEnabled(on);
        if (loading_) return;
        s_.stabilize = on;
        changed();
    });
    connect(stabZoom_, &ToggleSwitch::toggled, this, [this](bool on) {
        if (loading_) return;
        s_.stabilizeZoomToFill = on;
        changed();
    });
}

void ControlPanel::buildColorSection(QVBoxLayout* into) {
    colorSection_ = new CollapsibleSection(tr("Color"), true, this);
    auto* b = colorSection_->body();
    auto fmt = [](int v) { return QString::number(v / 100.0, 'f', 2); };
    contrast_ = addSliderRow(b, tr("Contrast"), 50, 150, {}, fmt,
                             [this](int v) { s_.contrast = v / 100.0; });
    brightness_ = addSliderRow(b, tr("Brightness"), 50, 150, {}, fmt,
                               [this](int v) { s_.brightness = v / 100.0; });
    saturation_ = addSliderRow(b, tr("Saturation"), 0, 200, {}, fmt,
                               [this](int v) { s_.saturation = v / 100.0; });
    gamma_ = addSliderRow(b, tr("Gamma"), 50, 200, tr("Above 1.00 lifts shadows."), fmt,
                          [this](int v) { s_.gamma = v / 100.0; });
    vibrance_ = addSliderRow(b, tr("Vibrance"), 0, 200, tr("Boosts muted colors more than "
                                                          "already-saturated ones."),
                             fmt, [this](int v) { s_.vibrance = v / 100.0; });
    auto* reset = new QPushButton(tr("Reset color"), this);
    connect(reset, &QPushButton::clicked, this, [this]() {
        s_.contrast = s_.brightness = s_.saturation = s_.gamma = s_.vibrance = 1.0;
        loadIntoWidgets();
        changed();
    });
    b->addWidget(reset, 0, Qt::AlignLeft);
    into->addWidget(colorSection_);
    connect(colorSection_, &CollapsibleSection::switchToggled, this, [this](bool on) {
        if (loading_) return;
        s_.color = on;
        changed();
    });
}

void ControlPanel::buildGrainSection(QVBoxLayout* into) {
    grainSection_ = new CollapsibleSection(tr("Grain"), true, this);
    auto* b = grainSection_->body();
    b->addWidget(hint(tr("Adds film-like grain back after denoising so faces don't look waxy. "
                         "Applied last, as an FFmpeg finishing pass."),
                      this));
    grainAmount_ = addSliderRow(b, tr("Amount"), 1, 50, {},
                                [](int v) { return QString::number(v); },
                                [this](int v) { s_.grainAmount = v; });
    grainColor_ = new ToggleSwitch(this);
    auto* cRow = labeledRow(tr("Color grain"), new QWidget(this), this);
    static_cast<QHBoxLayout*>(cRow->layout())->addWidget(grainColor_);
    cRow->setToolTip(tr("Off: grain in brightness only (more natural)."));
    b->addWidget(cRow);
    connect(grainColor_, &ToggleSwitch::toggled, this, [this](bool on) {
        if (loading_) return;
        s_.grainColor = on;
        changed();
    });
    into->addWidget(grainSection_);
    connect(grainSection_, &CollapsibleSection::switchToggled, this, [this](bool on) {
        if (loading_) return;
        s_.grain = on;
        changed();
    });
}

void ControlPanel::buildStereoSection(QVBoxLayout* into) {
    stereoSection_ = new CollapsibleSection(tr("Stereo 3D"), true, this);
    auto* b = stereoSection_->body();
    stereoFormat_ = new QComboBox(this);
    stereoFormat_->addItem(tr("Full side-by-side"), QStringLiteral("full_sbs"));
    stereoFormat_->addItem(tr("Half side-by-side"), QStringLiteral("half_sbs"));
    stereoFormat_->addItem(tr("Full top/bottom"), QStringLiteral("full_tb"));
    stereoFormat_->addItem(tr("Half top/bottom"), QStringLiteral("half_tb"));
    stereoFormat_->addItem(tr("Cross-eyed"), QStringLiteral("cross_eyed"));
    stereoFormat_->addItem(tr("Anaglyph (red/cyan)"), QStringLiteral("anaglyph"));
    b->addWidget(labeledRow(tr("Format"), stereoFormat_, this));
    stereoDivergence_ = addSliderRow(b, tr("Depth strength"), 0, 100,
                                     tr("Stereo divergence (percent of width)."),
                                     [](int v) { return QString::number(v / 10.0, 'f', 1); },
                                     [this](int v) { s_.stereoDivergence = v / 10.0; });
    stereoConvergence_ = addSliderRow(b, tr("Convergence"), 0, 100,
                                      tr("Which depth sits at the screen plane."),
                                      [](int v) { return QString::number(v / 100.0, 'f', 2); },
                                      [this](int v) { s_.stereoConvergence = v / 100.0; });
    stereoModelCombo_ = makeModelCombo(ave::StageKind::Stereo3D);
    b->addWidget(labeledRow(tr("Depth model"), stereoModelCombo_, this));
    into->addWidget(stereoSection_);
    connect(stereoModelCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_) return;
        s_.stereoModel = stereoModelCombo_->currentData().toString().toStdString();
        changed();
    });
    connect(stereoFormat_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_) return;
        s_.stereoFormat = stereoFormat_->currentData().toString().toStdString();
        changed();
    });
    connect(stereoSection_, &CollapsibleSection::switchToggled, this, [this](bool on) {
        if (loading_) return;
        s_.stereo = on;
        changed();
    });
}

void ControlPanel::buildFiltersSection(QVBoxLayout* into) {
    filtersSection_ = new CollapsibleSection(tr("Shader & VapourSynth filters"), false, this);
    auto* b = filtersSection_->body();
    filtersSummary_ = hint(QString(), this);
    b->addWidget(filtersSummary_);
    auto* edit = new QPushButton(tr("Browse filters…"), this);
    connect(edit, &QPushButton::clicked, this, &ControlPanel::editFiltersRequested);
    b->addWidget(edit, 0, Qt::AlignLeft);
    into->addWidget(filtersSection_);
}

void ControlPanel::buildExportSection(QVBoxLayout* into) {
    exportSection_ = new CollapsibleSection(tr("Export"), false, this);
    auto* b = exportSection_->body();
    encoderCombo_ = new QComboBox(this);
    for (const auto& e : encoderSpecs()) {
        encoderCombo_->addItem(e.label, e.id);
    }
    b->addWidget(labeledRow(tr("Encoder"), encoderCombo_, this));
    profileCombo_ = new QComboBox(this);
    b->addWidget(labeledRow(tr("Profile"), profileCombo_, this));

    qualityRow_ = new QWidget(this);
    auto* qv = new QVBoxLayout(qualityRow_);
    qv->setContentsMargins(0, 0, 0, 0);
    quality_ = addSliderRow(qv, tr("Quality"), 0, 51,
                            tr("Constant quality (CRF). Lower numbers are higher quality and "
                               "bigger files."),
                            [](int v) { return QStringLiteral("CRF %1").arg(v); },
                            [this](int v) { s_.crf = v; }, &qualityValue_);
    quality_->setInvertedAppearance(true);
    b->addWidget(qualityRow_);

    speedCombo_ = new QComboBox(this);
    speedRow_ = labeledRow(tr("Speed"), speedCombo_, this);
    b->addWidget(speedRow_);
    containerCombo_ = new QComboBox(this);
    b->addWidget(labeledRow(tr("Container"), containerCombo_, this));

    auto* dirRow = new QWidget(this);
    auto* dh = new QHBoxLayout(dirRow);
    dh->setContentsMargins(0, 0, 0, 0);
    outputDir_ = new QLineEdit(dirRow);
    outputDir_->setPlaceholderText(tr("Same folder as source"));
    auto* browse = new QToolButton(dirRow);
    browse->setText(QStringLiteral("…"));
    dh->addWidget(outputDir_, 1);
    dh->addWidget(browse);
    b->addWidget(labeledRow(tr("Folder"), dirRow, this));
    suffix_ = new QLineEdit(this);
    b->addWidget(labeledRow(tr("Name suffix"), suffix_, this));
    b->addWidget(hint(tr("Audio is copied from the source unchanged."), this));
    into->addWidget(exportSection_);

    connect(encoderCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_) return;
        s_.codec = encoderCombo_->currentData().toString().toStdString();
        if (const auto* spec = findEncoder(QString::fromStdString(s_.codec))) {
            s_.preset = spec->defaultPreset.toStdString();
            s_.profile = spec->profileValues.value(0).toStdString();
            s_.crf = spec->defaultCrf;
            if (!spec->containers.contains(QString::fromStdString(s_.container))) {
                s_.container = spec->containers.front().toStdString();
            }
        }
        loadIntoWidgets();
        changed();
    });
    connect(profileCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_) return;
        s_.profile = profileCombo_->currentData().toString().toStdString();
        changed();
    });
    connect(speedCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_) return;
        s_.preset = speedCombo_->currentData().toString().toStdString();
        changed();
    });
    connect(containerCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (loading_) return;
        s_.container = containerCombo_->currentData().toString().toStdString();
        changed();
    });
    connect(outputDir_, &QLineEdit::textEdited, this, [this](const QString& t) {
        s_.outputDir = t.trimmed().toStdString();
        changed();
    });
    connect(suffix_, &QLineEdit::textEdited, this, [this](const QString& t) {
        s_.suffix = t.toStdString();
        changed();
    });
    connect(browse, &QToolButton::clicked, this, [this]() {
        const QString dir = QFileDialog::getExistingDirectory(
            this, tr("Export folder"), QString::fromStdString(s_.outputDir));
        if (!dir.isEmpty()) {
            outputDir_->setText(dir);
            s_.outputDir = dir.toStdString();
            changed();
        }
    });
}

QWidget* ControlPanel::buildFooter() {
    auto* footer = new QWidget(this);
    footer->setObjectName(QStringLiteral("ActionBar"));
    footer->setAttribute(Qt::WA_StyledBackground, true);
    auto* v = new QVBoxLayout(footer);
    v->setContentsMargins(14, 10, 14, 14);
    v->setSpacing(8);
    outputInfo_ = new QLabel(footer);
    outputInfo_->setObjectName(QStringLiteral("OutputInfo"));
    outputInfo_->setWordWrap(true);
    v->addWidget(outputInfo_);
    warning_ = new QLabel(footer);
    warning_->setObjectName(QStringLiteral("Warn"));
    warning_->setWordWrap(true);
    warning_->setVisible(false);
    v->addWidget(warning_);

    auto* previewRow = new QHBoxLayout();
    previewRow->setSpacing(6);
    previewLength_ = new QComboBox(footer);
    previewLength_->addItem(tr("1 s"), 1.0);
    previewLength_->addItem(tr("2 s"), 2.0);
    previewLength_->addItem(tr("3 s"), 3.0);
    previewLength_->addItem(tr("5 s"), 5.0);
    previewLength_->addItem(tr("10 s"), 10.0);
    previewLength_->addItem(tr("In → Out"), -1.0);
    previewLength_->setCurrentIndex(1);
    previewLength_->setToolTip(tr("Preview length, starting at the playhead"));
    previewButton_ = new QPushButton(tr("Preview"), footer);
    previewButton_->setObjectName(QStringLiteral("Secondary"));
    previewButton_->setToolTip(tr("Render a short clip from the playhead and compare it (P)"));
    previewRow->addWidget(previewLength_);
    previewRow->addWidget(previewButton_, 1);
    v->addLayout(previewRow);

    auto* exportRow = new QHBoxLayout();
    exportRow->setSpacing(0);
    exportButton_ = new QPushButton(tr("Export"), footer);
    exportButton_->setObjectName(QStringLiteral("Primary"));
    exportButton_->setToolTip(tr("Add this video to the export queue and start (Ctrl+E)"));
    exportMenuButton_ = new QToolButton(footer);
    exportMenuButton_->setObjectName(QStringLiteral("SegmentRight"));
    exportMenuButton_->setText(QStringLiteral("▾"));
    exportMenuButton_->setPopupMode(QToolButton::InstantPopup);
    exportMenuButton_->setMinimumHeight(36);
    auto* menu = new QMenu(exportMenuButton_);
    menu->addAction(tr("Export as…"), this, &ControlPanel::exportAsRequested);
    menu->addAction(tr("Export all videos"), this, &ControlPanel::exportAllRequested);
    exportMenuButton_->setMenu(menu);
    exportRow->addWidget(exportButton_, 1);
    exportRow->addSpacing(4);
    exportRow->addWidget(exportMenuButton_);
    v->addLayout(exportRow);

    connect(previewButton_, &QPushButton::clicked, this, [this]() {
        if (previewBusy_) {
            emit cancelPreviewRequested();
        } else {
            emit previewRequested(previewLength_->currentData().toDouble());
        }
    });
    connect(exportButton_, &QPushButton::clicked, this, &ControlPanel::exportRequested);
    return footer;
}

void ControlPanel::setSettings(const ClipSettings& settings, const SourceInfo& source) {
    s_ = settings;
    src_ = source;
    // What the Export rows show is what gets exported: settings that do not
    // fit the encoder (a preset or container it does not have) are brought
    // in line here and handed back, not just shown differently.
    const bool normalized = normalizeEncoderSettings(s_);
    loadIntoWidgets();
    if (normalized) {
        emit settingsChanged();
    }
}

void ControlPanel::setHasClip(bool hasClip, int clipCount) {
    hasClip_ = hasClip;
    previewButton_->setEnabled(hasClip);
    exportButton_->setEnabled(hasClip);
    exportMenuButton_->setEnabled(hasClip);
    if (auto* menu = exportMenuButton_->menu(); menu != nullptr) {
        const auto actions = menu->actions();
        if (actions.size() > 1) {
            actions[1]->setText(tr("Export all videos (%1)").arg(clipCount));
        }
    }
    refreshSummaries();
}

void ControlPanel::setBusy(bool previewRunning) {
    previewBusy_ = previewRunning;
    previewButton_->setText(previewRunning ? tr("Cancel preview") : tr("Preview"));
    previewLength_->setEnabled(!previewRunning);
}

void ControlPanel::refreshModels() {
    fillModelCombo(upscaleModelCombo_, ave::StageKind::Upscale, s_.upscaleModel);
    refreshUpscaleDials();
    fillModelCombo(interpModelCombo_, ave::StageKind::Interpolate, s_.interpolateModel);
    fillModelCombo(stereoModelCombo_, ave::StageKind::Stereo3D, s_.stereoModel);
    for (auto& [kind, combo] : enhanceModelCombos_) {
        const auto it = s_.enhanceModels.find(kind);
        fillModelCombo(combo, kind, it != s_.enhanceModels.end() ? it->second : std::string());
    }
}

void ControlPanel::reloadPresets() {
    presets_ = builtinPresets();
    for (auto& p : loadUserPresets()) {
        presets_.push_back(std::move(p));
    }
    QSignalBlocker block(presetCombo_);
    presetCombo_->clear();
    bool separated = false;
    for (std::size_t i = 0; i < presets_.size(); ++i) {
        if (!presets_[i].builtin && !separated) {
            presetCombo_->insertSeparator(presetCombo_->count());
            separated = true;
        }
        presetCombo_->addItem(presets_[i].name, static_cast<int>(i));
        presetCombo_->setItemData(presetCombo_->count() - 1, presets_[i].description,
                                  Qt::ToolTipRole);
    }
}

void ControlPanel::setEncoderAvailability(const std::map<QString, QString>& failures) {
    encoderFailures_ = failures;
    auto* model = qobject_cast<QStandardItemModel*>(encoderCombo_->model());
    for (int i = 0; i < encoderCombo_->count(); ++i) {
        const QString id = encoderCombo_->itemData(i).toString();
        const auto it = failures.find(id);
        if (model != nullptr) {
            if (auto* item = model->item(i)) {
                item->setEnabled(it == failures.end());
            }
        }
        encoderCombo_->setItemData(
            i, it == failures.end() ? QString() : tr("Not working on this system: %1").arg(it->second),
            Qt::ToolTipRole);
    }
    refreshSummaries();
}

void ControlPanel::setFiltersRunnable(bool runnable) {
    filtersRunnable_ = runnable;
    refreshSummaries();
}

void ControlPanel::setEngine(ave::BackendType engine) {
    engine_ = engine;
    refreshSummaries();
}

void ControlPanel::setMigraphxAvailable(bool available) {
    migraphxAvailable_ = available;
    refreshSummaries();
}

bool ControlPanel::stereoRunnable() const {
#ifdef AVE_HAVE_MIGRAPHX
    return migraphxAvailable_ &&
           (engine_ == ave::BackendType::Auto || engine_ == ave::BackendType::MiGraphX);
#else
    return false;
#endif
}

// True when the stage's strength is a real setting with the current engine
// and model. False when an AI model without a strength dial runs the stage,
// so it can only be on or off.
bool ControlPanel::enhanceStrengthAdjustable(ave::StageKind kind) const {
    if (kind == ave::StageKind::Sharpen) {
        return true;  // sharpening takes an amount on every engine
    }
    ave::BackendType engine = engine_;
    if (engine == ave::BackendType::Auto) {
#ifdef AVE_HAVE_MIGRAPHX
        engine = ave::BackendType::MiGraphX;  // first choice of "Auto"
#else
        engine = ave::BackendType::VulkanCompute;
#endif
    }
    const bool runsAiModels = engine == ave::BackendType::MiGraphX ||
                              engine == ave::BackendType::RocmHip ||
                              engine == ave::BackendType::NcnnVulkan;
    if (!runsAiModels) {
        return true;  // filter engines read the strength
    }
    std::string id;
    if (const auto it = s_.enhanceModels.find(kind); it != s_.enhanceModels.end()) {
        id = it->second;
    }
    if (id.empty()) {
        if (const auto* preferred = ave::preferredBackendModelForStage(kind, engine)) {
            id = preferred->id;
        }
    }
    const auto model = id.empty() ? std::nullopt : models_.findModel(id);
    const bool onDisk = model.has_value() &&
                        (!model->downloadedPath.empty() || !model->convertedPath.empty());
    if (!onDisk || !ave::modelSupportsBackend(model->entry, engine)) {
        return true;  // no AI model runs: the FFmpeg filter is used, and it reads the strength
    }
    return ave::modelDialFor(model->entry, kind, "strength") != nullptr;
}

void ControlPanel::refreshEnhanceRows() {
    for (const auto& [kind, slider] : enhanceSliders_) {
        const bool adjustable = enhanceStrengthAdjustable(kind);
        ToggleSwitch* toggle = enhanceToggles_[kind];
        slider->setVisible(adjustable);
        enhanceValues_[kind]->setVisible(adjustable);
        toggle->setVisible(!adjustable);
        QSignalBlocker block(toggle);
        toggle->setChecked(slider->value() > 0);
    }
}

void ControlPanel::applyPreset(int comboIndex) {
    const int idx = presetCombo_->itemData(comboIndex).toInt();
    if (idx < 0 || idx >= static_cast<int>(presets_.size())) {
        return;
    }
    // Presets change processing; keep where/how the user exports.
    ClipSettings next = presets_[static_cast<std::size_t>(idx)].settings;
    next.outputDir = s_.outputDir;
    next.suffix = s_.suffix;
    if (presets_[static_cast<std::size_t>(idx)].builtin) {
        next.container = s_.container;
        next.codec = s_.codec;
        next.profile = s_.profile;
        next.crf = s_.crf;
        next.preset = s_.preset;
    }
    s_ = next;
    loadIntoWidgets();
    changed();
}

void ControlPanel::saveCurrentAsPreset() {
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save preset"), tr("Preset name:"),
                                               QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty()) {
        return;
    }
    QString error;
    if (!saveUserPreset(name, s_, error)) {
        QMessageBox::warning(this, tr("Save preset"), error);
        return;
    }
    reloadPresets();
    const int idx = presetCombo_->findText(name.trimmed());
    if (idx >= 0) {
        presetCombo_->setCurrentIndex(idx);
    }
}

void ControlPanel::deleteCurrentPreset() {
    const int idx = presetCombo_->currentData().toInt();
    if (idx < 0 || idx >= static_cast<int>(presets_.size())) {
        return;
    }
    const Preset& p = presets_[static_cast<std::size_t>(idx)];
    if (p.builtin) {
        QMessageBox::information(this, tr("Delete preset"),
                                 tr("Built-in presets can't be deleted."));
        return;
    }
    if (QMessageBox::question(this, tr("Delete preset"),
                              tr("Delete the preset \"%1\"?").arg(p.name)) != QMessageBox::Yes) {
        return;
    }
    QString error;
    if (!deleteUserPreset(p.name, error)) {
        QMessageBox::warning(this, tr("Delete preset"), error);
    }
    reloadPresets();
}

void ControlPanel::loadIntoWidgets() {
    loading_ = true;
    auto setCombo = [](QComboBox* c, const QVariant& data) {
        const int i = c->findData(data);
        c->setCurrentIndex(i >= 0 ? i : 0);
    };

    setCombo(sizeCombo_, static_cast<int>(s_.outputSize));
    customSizeRow_->setVisible(s_.outputSize == OutputSize::Custom);
    customW_->setValue(s_.customWidth);
    customH_->setValue(s_.customHeight);

    if (!s_.interpolate) {
        fpsCombo_->setCurrentIndex(0);
    } else {
        const int i = fpsCombo_->findData(s_.targetFps);
        fpsCombo_->setCurrentIndex(i >= 0 ? i : fpsCombo_->count() - 1);
    }
    customFps_->setValue(s_.targetFps);
    customFps_->setVisible(fpsCombo_->currentData().toInt() < 0);
    sceneDetect_->setChecked(s_.sceneDetect);

    enhanceSection_->setSwitchChecked(s_.enhance);
    enhanceSliders_[ave::StageKind::RestoreCompression]->setValue(s_.fixCompression);
    enhanceSliders_[ave::StageKind::RemoveArtifacts]->setValue(s_.removeArtifacts);
    enhanceSliders_[ave::StageKind::Denoise]->setValue(s_.reduceNoise);
    enhanceSliders_[ave::StageKind::Deblur]->setValue(s_.recoverDetail);
    enhanceSliders_[ave::StageKind::Dehalo]->setValue(s_.dehalo);
    enhanceSliders_[ave::StageKind::Sharpen]->setValue(s_.sharpen);
    refreshModels();

    deinterlace_->setChecked(s_.deinterlace);
    stabilize_->setChecked(s_.stabilize);
    stabOptions_->setEnabled(s_.stabilize);
    stabSmoothing_->setValue(s_.stabilizeSmoothing);
    stabZoom_->setChecked(s_.stabilizeZoomToFill);

    colorSection_->setSwitchChecked(s_.color);
    contrast_->setValue(static_cast<int>(std::lround(s_.contrast * 100)));
    brightness_->setValue(static_cast<int>(std::lround(s_.brightness * 100)));
    saturation_->setValue(static_cast<int>(std::lround(s_.saturation * 100)));
    gamma_->setValue(static_cast<int>(std::lround(s_.gamma * 100)));
    vibrance_->setValue(static_cast<int>(std::lround(s_.vibrance * 100)));

    grainSection_->setSwitchChecked(s_.grain);
    grainAmount_->setValue(s_.grainAmount);
    grainColor_->setChecked(s_.grainColor);

    stereoSection_->setSwitchChecked(s_.stereo);
    setCombo(stereoFormat_, QString::fromStdString(s_.stereoFormat));
    stereoDivergence_->setValue(static_cast<int>(std::lround(s_.stereoDivergence * 10)));
    stereoConvergence_->setValue(static_cast<int>(std::lround(s_.stereoConvergence * 100)));

    setCombo(encoderCombo_, QString::fromStdString(s_.codec));
    refreshEncoderDependentWidgets();
    outputDir_->setText(QString::fromStdString(s_.outputDir));
    suffix_->setText(QString::fromStdString(s_.suffix));

    loading_ = false;
    refreshSummaries();
}

void ControlPanel::refreshEncoderDependentWidgets() {
    const auto* spec = findEncoder(encoderCombo_->currentData().toString());
    if (spec == nullptr) {
        return;
    }
    const bool wasLoading = loading_;
    loading_ = true;
    profileCombo_->clear();
    for (int i = 0; i < spec->profileValues.size(); ++i) {
        profileCombo_->addItem(spec->profileLabels.value(i), spec->profileValues[i]);
    }
    int pi = profileCombo_->findData(QString::fromStdString(s_.profile));
    profileCombo_->setCurrentIndex(pi >= 0 ? pi : 0);
    s_.profile = profileCombo_->currentData().toString().toStdString();
    // A row with nothing to choose stays in place, grayed out.
    profileCombo_->parentWidget()->setEnabled(spec->profileValues.size() > 1);

    speedCombo_->clear();
    for (const auto& p : spec->presets) {
        QString label = p;
        if (spec->id == QLatin1String("libsvtav1")) {
            label = p + (p == QLatin1String("0") ? tr(" (slowest)")
                         : p == QLatin1String("13") ? tr(" (fastest)") : QString());
        } else {
            label.replace(QLatin1Char('_'), QLatin1Char(' '));
        }
        speedCombo_->addItem(label, p);
    }
    int si = speedCombo_->findData(QString::fromStdString(s_.preset));
    if (si < 0) {
        si = speedCombo_->findData(spec->defaultPreset);
    }
    speedCombo_->setCurrentIndex(std::max(0, si));
    s_.preset = speedCombo_->currentData().toString().toStdString();
    speedRow_->setEnabled(spec->presets.size() > 1);

    quality_->setRange(0, spec->crfMax);
    quality_->setValue(std::clamp(s_.crf, 0, spec->crfMax));
    s_.crf = quality_->value();
    qualityValue_->setText(QStringLiteral("%1 · %2 %3")
                               .arg(qualityName(s_.crf, spec->crfMax), rateControlName(*spec))
                               .arg(s_.crf));
    qualityRow_->setEnabled(spec->usesCrf);
    if (!spec->usesCrf) {
        qualityValue_->setText(tr("Not used by this encoder"));
    }

    containerCombo_->clear();
    for (const auto& c : spec->containers) {
        containerCombo_->addItem(QStringLiteral(".") + c, c);
    }
    int ci = containerCombo_->findData(QString::fromStdString(s_.container));
    containerCombo_->setCurrentIndex(std::max(0, ci));
    s_.container = containerCombo_->currentData().toString().toStdString();
    loading_ = wasLoading;
}

void ControlPanel::refreshSummaries() {
    // Section header summaries
    const QSize out = outputSizeFor(s_, src_);
    if (!upscales(s_, src_)) {
        outputSection_->setSummary(out.isValid() ? tr("%1×%2").arg(out.width()).arg(out.height())
                                                 : tr("Original"));
    } else {
        outputSection_->setSummary(out.isValid() ? tr("→ %1×%2").arg(out.width()).arg(out.height())
                                                 : sizeCombo_->currentText());
    }
    sizeNote_->clear();
    if (src_.valid() && s_.outputSize != OutputSize::Original && !upscales(s_, src_)) {
        sizeNote_->setText(tr("The source is already this size or larger, so it is kept at "
                              "%1×%2.").arg(src_.width).arg(src_.height));
    } else if (src_.valid() && upscales(s_, src_)) {
        const double factor = static_cast<double>(out.height()) / src_.height;
        sizeNote_->setText(tr("%1×%2 → %3×%4 (%5×)")
                               .arg(src_.width).arg(src_.height)
                               .arg(out.width()).arg(out.height())
                               .arg(factor, 0, 'f', 2));
    }
    const bool showUpscaleModel = upscales(s_, src_) || s_.outputSize != OutputSize::Original;
    upscaleModelCombo_->parentWidget()->setEnabled(showUpscaleModel);
    upscaleDialsBox_->setVisible(!upscaleDialRows_.empty());
    upscaleDialsBox_->setEnabled(showUpscaleModel);
    refreshUpscaleDials();

    fpsNote_->clear();
    if (s_.interpolate) {
        fpsSection_->setSummary(tr("→ %1 fps").arg(s_.targetFps));
        if (src_.fps > 0.0 && s_.targetFps <= src_.fps + 0.01) {
            fpsNote_->setText(tr("The source is already %1 fps; interpolation will be skipped.")
                                  .arg(src_.fps, 0, 'g', 4));
        } else if (src_.fps > 0.0) {
            fpsNote_->setText(tr("%1 fps → %2 fps").arg(src_.fps, 0, 'g', 4).arg(s_.targetFps));
        }
    } else {
        fpsSection_->setSummary(src_.fps > 0.0 ? tr("%1 fps").arg(src_.fps, 0, 'g', 4)
                                               : tr("Original"));
    }
    // No engine runs the interpolation models yet: frame-rate conversion is
    // FFmpeg's motion interpolation, so the model choice is shown grayed out.
    interpModelCombo_->parentWidget()->setEnabled(false);
    sceneDetect_->parentWidget()->setEnabled(s_.interpolate);
    // Empty word-wrapped labels still reserve a line; hide them instead.
    sizeNote_->setVisible(!sizeNote_->text().isEmpty());
    fpsNote_->setVisible(!fpsNote_->text().isEmpty());

    refreshEnhanceRows();
    QStringList enh;
    if (s_.enhance) {
        for (const auto& [kind, slider] : enhanceSliders_) {
            if (slider->value() <= 0) {
                continue;
            }
            const QString name = stageDisplayName(kind).section(QLatin1Char(' '), -1);
            // On/off stages have no number to show.
            enh << (enhanceStrengthAdjustable(kind)
                        ? QStringLiteral("%1 %2").arg(name).arg(slider->value())
                        : name);
        }
    }
    enhanceSection_->setSummary(s_.enhance ? (enh.isEmpty() ? tr("Nothing set") : enh.join(QStringLiteral(" · ")))
                                           : tr("Off"));
    QStringList fixes;
    if (s_.deinterlace) fixes << tr("Deinterlace");
    if (s_.stabilize) fixes << tr("Stabilize");
    fixesSection_->setSummary(fixes.isEmpty() ? tr("Off") : fixes.join(QStringLiteral(" · ")));
    // The two script engines replace the color stage with a fixed automatic
    // levels pass, so the sliders have nothing to set there.
    const bool colorAdjustable = !filtersRunnable_;
    colorSection_->setOffered(colorAdjustable, false);
    colorSection_->body()->parentWidget()->setToolTip(
        colorAdjustable ? QString()
                        : tr("The GLSL Shader and VapourSynth engines apply automatic levels "
                             "instead of these settings."));
    colorSection_->setSummary(!s_.color ? tr("Off")
                              : colorAdjustable ? tr("On") : tr("Automatic levels"));
    grainSection_->setSummary(s_.grain ? QString::number(s_.grainAmount) : tr("Off"));
    // 2D-to-3D needs the depth models, which only the MiGraphX engine runs.
    const bool stereoOffered = stereoRunnable();
    stereoSection_->setOffered(stereoOffered);
    stereoSection_->setToolTip(stereoOffered ? QString()
                                             : tr("Stereo 3D needs the MiGraphX engine (top bar)."));
    stereoSection_->setSummary(!stereoOffered ? tr("Not with this engine")
                               : s_.stereo ? stereoFormat_->currentText() : tr("Off"));

    QStringList filterNames;
    for (const auto& f : s_.extraFilters) {
        if (f.enabled) {
            filterNames << QString::fromStdString(ave::displayNameForFilter(f));
        }
    }
    // Filters only run on the two script engines: grayed out on the others.
    filtersSection_->body()->parentWidget()->setEnabled(filtersRunnable_);
    filtersSection_->setSummary(!filtersRunnable_ ? tr("Not with this engine")
                                : filterNames.isEmpty() ? tr("None")
                                : tr("%1 active").arg(filterNames.size()));
    filtersSummary_->setText(!filtersRunnable_
                                 ? tr("Shader and VapourSynth filters need the GLSL Shader or "
                                      "VapourSynth engine (top bar).")
                                 : filterNames.isEmpty()
                                 ? tr("GLSL shaders and VapourSynth scripts from the filter "
                                      "catalog, applied after the AI stages.")
                                 : filterNames.join(QStringLiteral("\n")));

    const auto* spec = findEncoder(QString::fromStdString(s_.codec));
    exportSection_->setSummary(
        QStringLiteral("%1 · .%2").arg(spec ? spec->label.section(QLatin1Char(' '), 0, 0)
                                            : QString::fromStdString(s_.codec),
                                       QString::fromStdString(s_.container)));
    if (spec != nullptr && spec->usesCrf) {
        qualityValue_->setText(QStringLiteral("%1 · %2 %3")
                                   .arg(qualityName(s_.crf, spec->crfMax), rateControlName(*spec))
                                   .arg(s_.crf));
    }

    // Footer
    if (!hasClip_) {
        outputInfo_->setText(tr("Import a video to start."));
    } else {
        outputInfo_->setText(summarize(s_, src_, filtersRunnable_));
    }
    QString warn;
    if (const auto it = encoderFailures_.find(QString::fromStdString(s_.codec));
        it != encoderFailures_.end()) {
        warn = tr("The %1 encoder failed a test encode on this system. Pick another encoder.")
                   .arg(spec ? spec->label : QString::fromStdString(s_.codec));
    } else if (s_.stereo && !stereoRunnable()) {
        warn = tr("Stereo 3D is on but only runs with the MiGraphX engine. Switch the engine "
                  "(top bar) or turn Stereo 3D off before exporting.");
    } else if (!filtersRunnable_ && !filterNames.isEmpty()) {
        warn = tr("Shader / VapourSynth filters only run with the GLSL Shader or VapourSynth "
                  "engine. With the current engine they will be skipped.");
    } else if (hasClip_ && src_.valid() && isPassthrough(s_, src_, filtersRunnable_)) {
        warn = tr("No enhancements are on; export will only re-encode the video.");
    }
    warning_->setText(warn);
    warning_->setVisible(!warn.isEmpty());
}

void ControlPanel::changed() {
    refreshSummaries();
    emit settingsChanged();
}

}  // namespace studio
