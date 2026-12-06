#pragma once

#include <functional>
#include <map>
#include <vector>

#include <QStringList>
#include <QWidget>

#include "clip_settings.hpp"

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QSpinBox;
class QToolButton;
class QVBoxLayout;
class ToggleSwitch;

namespace ave {
class ModelManager;
}

namespace studio {

// ── Encoders offered under Export ────────────────────────────────
struct EncoderSpec {
    QString id;        // ffmpeg -c:v name
    QString label;
    QStringList profileValues;  // "" = codec default
    QStringList profileLabels;
    QStringList presets;
    QString defaultPreset;
    bool usesCrf = true;
    int crfMax = 51;
    int defaultCrf = 18;
    QStringList containers;
};
const std::vector<EncoderSpec>& encoderSpecs();
const EncoderSpec* findEncoder(const QString& id);
// Brings profile, speed preset, quality and container in line with what the
// chosen encoder offers, the way the Export section shows them. True when
// something changed.
bool normalizeEncoderSettings(ClipSettings& s);

// ── Collapsible section with optional enable switch ──────────────
class CollapsibleSection final : public QWidget {
    Q_OBJECT
  public:
    CollapsibleSection(const QString& title, bool hasSwitch, QWidget* parent = nullptr);
    QVBoxLayout* body() const { return bodyLayout_; }
    void setExpanded(bool expanded);
    bool isExpanded() const { return expanded_; }
    void setSummary(const QString& text);
    void setSwitchChecked(bool on);
    bool switchChecked() const;
    /// Grays out the section's contents when it cannot be offered. The on/off
    /// switch stays usable while it is on, so the section can still be turned
    /// off; `switchToo` = false leaves the switch alone altogether.
    void setOffered(bool offered, bool switchToo = true);

  signals:
    void switchToggled(bool on);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    QWidget* header_ = nullptr;
    QWidget* bodyWidget_ = nullptr;
    QVBoxLayout* bodyLayout_ = nullptr;
    QLabel* chevron_ = nullptr;
    QLabel* summary_ = nullptr;
    QString summaryText_;
    void elideSummary();
    ToggleSwitch* switch_ = nullptr;
    bool expanded_ = false;
    bool offered_ = true;
    bool offeredCoversSwitch_ = true;
    void applyOffered();
};

// ─────────────────────────────────────────────────────────────────
// ControlPanel — the right-hand settings column (Topaz-style).
// Edits one ClipSettings at a time; emits settingsChanged on every
// user edit. Preview / Export buttons live in its footer.
// ─────────────────────────────────────────────────────────────────
class ControlPanel final : public QWidget {
    Q_OBJECT
  public:
    explicit ControlPanel(ave::ModelManager& models, QWidget* parent = nullptr);

    void setSettings(const ClipSettings& settings, const SourceInfo& source);
    const ClipSettings& settings() const { return s_; }
    void setHasClip(bool hasClip, int clipCount);
    void setBusy(bool previewRunning);
    void refreshModels();
    void reloadPresets();
    void setEncoderAvailability(const std::map<QString, QString>& failures);
    void setFiltersRunnable(bool runnable);
    // The engine picked in the toolbar; decides which controls apply.
    void setEngine(ave::BackendType engine);
    /// Whether the MiGraphX engine can run here (Stereo 3D depends on it).
    void setMigraphxAvailable(bool available);

  signals:
    void settingsChanged();
    void previewRequested(double durationSec);
    void cancelPreviewRequested();
    void exportRequested();
    void exportAsRequested();
    void exportAllRequested();
    void applyToAllRequested();
    void manageModelsRequested();
    void editFiltersRequested();

  private:
    void build();
    QWidget* buildPresetBar();
    void buildOutputSection(QVBoxLayout* into);
    void buildFrameRateSection(QVBoxLayout* into);
    void buildEnhanceSection(QVBoxLayout* into);
    void buildFixesSection(QVBoxLayout* into);
    void buildColorSection(QVBoxLayout* into);
    void buildGrainSection(QVBoxLayout* into);
    void buildStereoSection(QVBoxLayout* into);
    void buildFiltersSection(QVBoxLayout* into);
    void buildExportSection(QVBoxLayout* into);
    QWidget* buildFooter();

    QSlider* addSliderRow(QVBoxLayout* into, const QString& label, int min, int max,
                          const QString& tip, std::function<QString(int)> fmt,
                          std::function<void(int)> onChange, QLabel** valueOut = nullptr);
    QComboBox* makeModelCombo(ave::StageKind kind);
    void buildUpscaleDials(QVBoxLayout* into);
    void refreshUpscaleDials();
    void refreshEnhanceRows();
    bool enhanceStrengthAdjustable(ave::StageKind kind) const;
    bool stereoRunnable() const;
    void fillModelCombo(QComboBox* combo, ave::StageKind kind, const std::string& selected);
    void loadIntoWidgets();
    void refreshEncoderDependentWidgets();
    void refreshSummaries();
    void changed();
    void applyPreset(int index);
    void saveCurrentAsPreset();
    void deleteCurrentPreset();

    ave::ModelManager& models_;
    ClipSettings s_;
    SourceInfo src_;
    bool loading_ = false;
    std::vector<Preset> presets_;
    std::map<QString, QString> encoderFailures_;

    // Preset bar
    QComboBox* presetCombo_ = nullptr;
    QToolButton* presetMenuButton_ = nullptr;

    // Sections
    CollapsibleSection* outputSection_ = nullptr;
    CollapsibleSection* fpsSection_ = nullptr;
    CollapsibleSection* enhanceSection_ = nullptr;
    CollapsibleSection* fixesSection_ = nullptr;
    CollapsibleSection* colorSection_ = nullptr;
    CollapsibleSection* grainSection_ = nullptr;
    CollapsibleSection* stereoSection_ = nullptr;
    CollapsibleSection* filtersSection_ = nullptr;
    CollapsibleSection* exportSection_ = nullptr;

    // Output size
    QComboBox* sizeCombo_ = nullptr;
    QWidget* customSizeRow_ = nullptr;
    QSpinBox* customW_ = nullptr;
    QSpinBox* customH_ = nullptr;
    QComboBox* upscaleModelCombo_ = nullptr;
    // One slider per strength dial any upscale model has; a slider is
    // grayed out while the chosen model does not have that dial.
    struct UpscaleDialRow {
        ave::ModelDial dial;
        QWidget* row = nullptr;
        QSlider* slider = nullptr;
        QLabel* value = nullptr;
    };
    QWidget* upscaleDialsBox_ = nullptr;
    std::vector<UpscaleDialRow> upscaleDialRows_;
    QLabel* sizeNote_ = nullptr;

    // Frame rate
    QComboBox* fpsCombo_ = nullptr;
    QSpinBox* customFps_ = nullptr;
    ToggleSwitch* sceneDetect_ = nullptr;
    QComboBox* interpModelCombo_ = nullptr;
    QLabel* fpsNote_ = nullptr;

    // Enhancement
    std::map<ave::StageKind, QSlider*> enhanceSliders_;
    // Shown instead of the slider when the stage can only be on or off.
    std::map<ave::StageKind, ToggleSwitch*> enhanceToggles_;
    std::map<ave::StageKind, QLabel*> enhanceValues_;
    QLabel* enhanceHint_ = nullptr;
    ave::BackendType engine_ = ave::BackendType::Auto;
    std::map<ave::StageKind, QComboBox*> enhanceModelCombos_;
    QWidget* enhanceModelsBox_ = nullptr;

    // Fixes
    ToggleSwitch* deinterlace_ = nullptr;
    ToggleSwitch* stabilize_ = nullptr;
    QSlider* stabSmoothing_ = nullptr;
    ToggleSwitch* stabZoom_ = nullptr;
    QWidget* stabOptions_ = nullptr;

    // Color
    QSlider* contrast_ = nullptr;
    QSlider* brightness_ = nullptr;
    QSlider* saturation_ = nullptr;
    QSlider* gamma_ = nullptr;
    QSlider* vibrance_ = nullptr;

    // Grain
    QSlider* grainAmount_ = nullptr;
    ToggleSwitch* grainColor_ = nullptr;

    // Stereo
    QComboBox* stereoFormat_ = nullptr;
    QSlider* stereoDivergence_ = nullptr;
    QSlider* stereoConvergence_ = nullptr;
    QComboBox* stereoModelCombo_ = nullptr;

    // Filters
    QLabel* filtersSummary_ = nullptr;

    // Export
    QComboBox* encoderCombo_ = nullptr;
    QComboBox* profileCombo_ = nullptr;
    QComboBox* containerCombo_ = nullptr;
    QWidget* qualityRow_ = nullptr;
    QSlider* quality_ = nullptr;
    QLabel* qualityValue_ = nullptr;
    QComboBox* speedCombo_ = nullptr;
    QWidget* speedRow_ = nullptr;
    QLineEdit* outputDir_ = nullptr;
    QLineEdit* suffix_ = nullptr;

    // Footer
    QLabel* outputInfo_ = nullptr;
    QLabel* warning_ = nullptr;
    QComboBox* previewLength_ = nullptr;
    QPushButton* previewButton_ = nullptr;
    QPushButton* exportButton_ = nullptr;
    QToolButton* exportMenuButton_ = nullptr;
    bool hasClip_ = false;
    bool previewBusy_ = false;
    bool filtersRunnable_ = true;
    bool migraphxAvailable_ = true;
};

}  // namespace studio
