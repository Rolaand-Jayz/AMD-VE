#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include <QJsonObject>
#include <QSize>
#include <QString>

#include "ave/filter_catalog.hpp"
#include "ave/model_catalog.hpp"
#include "ave/source_prep.hpp"
#include "ave/stage.hpp"
#include "ave/types.hpp"

namespace studio {

// What the user picked under "Output size".
enum class OutputSize {
    Original,
    Scale2x,
    Scale4x,
    HD720,
    FHD1080,
    QHD1440,
    UHD4K,
    Custom,
};

// Facts about the source video, filled in once it has been probed.
struct SourceInfo {
    int width = 0;
    int height = 0;
    double fps = 0.0;
    double durationSec = 0.0;
    bool valid() const { return width > 0 && height > 0; }
};

// Everything the right-hand control panel edits for one video. Each
// imported video keeps its own copy, like Topaz does.
struct ClipSettings {
    // ── Output size / upscale ───────────────────────────────────
    OutputSize outputSize = OutputSize::Original;
    int customWidth = 1920;
    int customHeight = 1080;
    std::string upscaleModel;  // empty = automatic
    // Strength dials of the upscale model (0..100), by model input name.
    // Only models with built-in dials read them; unset = the model's default.
    std::map<std::string, int> upscaleDials;

    // ── Frame rate / interpolation ──────────────────────────────
    bool interpolate = false;
    int targetFps = 60;
    bool sceneDetect = true;
    std::string interpolateModel;

    // ── Enhancement (0..100, 0 = off) ───────────────────────────
    bool enhance = false;
    int fixCompression = 0;   // RestoreCompression
    int removeArtifacts = 0;  // RemoveArtifacts (deblock)
    int reduceNoise = 0;      // Denoise
    int recoverDetail = 0;    // Deblur
    int dehalo = 0;           // Dehalo
    int sharpen = 0;          // Sharpen
    std::map<ave::StageKind, std::string> enhanceModels;  // empty value = automatic

    // ── Source fixes (FFmpeg pre-pass) ──────────────────────────
    bool deinterlace = false;
    bool stabilize = false;
    int stabilizeSmoothing = 15;
    bool stabilizeZoomToFill = true;

    // ── Color ───────────────────────────────────────────────────
    bool color = false;
    double contrast = 1.0;
    double brightness = 1.0;
    double saturation = 1.0;
    double gamma = 1.0;
    double vibrance = 1.0;

    // ── Grain ───────────────────────────────────────────────────
    bool grain = false;
    int grainAmount = 10;         // FFmpeg noise strength 1..50
    bool grainColor = false;      // false = luma-only grain

    // ── Stereo 3D ───────────────────────────────────────────────
    bool stereo = false;
    std::string stereoFormat = "full_sbs";
    double stereoDivergence = 2.0;
    double stereoConvergence = 0.5;
    std::string stereoModel;  // depth model id; empty = the default depth model

    // ── Extra shader / VapourSynth filters ──────────────────────
    std::vector<ave::ActiveFilter> extraFilters;

    // ── Export ──────────────────────────────────────────────────
    std::string container = "mp4";
    std::string codec = "libx264";
    std::string profile;          // empty = codec default
    int crf = 18;
    std::string preset = "medium";
    std::string outputDir;        // empty = next to the source
    std::string suffix = "_enhanced";
};

// Resolved output size for a source (falls back to the source size when
// the choice would not enlarge it).
QSize outputSizeFor(const ClipSettings& s, const SourceInfo& src);

// True when the settings would actually upscale this source.
bool upscales(const ClipSettings& s, const SourceInfo& src);

// The enhancement stages these settings ask for (planner reorders them).
// `scriptEngine`: the GLSL Shader or VapourSynth engine runs the job. Those
// replace the color stage with a fixed automatic levels pass, so Color being
// on is all it takes there; the sliders are not read.
std::vector<ave::EnhancementStage> buildStages(const ClipSettings& s, const SourceInfo& src,
                                               bool scriptEngine = false);

// Catalog filters (GLSL / VapourSynth) these settings ask for.
std::vector<ave::ActiveFilter> buildFilters(const ClipSettings& s);

// FFmpeg filter for the finishing pass (grain), empty when none is needed.
std::string finishingFilter(const ClipSettings& s);

// FFmpeg pre-pass options for a given range of the source.
ave::SourcePrepOptions buildPrepOptions(const ClipSettings& s,
                                        double trimStartSec,
                                        double trimEndSec);

// True when nothing would change the video at all.
bool isPassthrough(const ClipSettings& s, const SourceInfo& src, bool scriptEngine = false);

// Value (0..100) of one dial of the chosen upscale model.
int upscaleDialValue(const ClipSettings& s, const ave::ModelDial& dial);

// One-line description, e.g. "3840×2160 · 60 fps · Denoise, Sharpen".
QString summarize(const ClipSettings& s, const SourceInfo& src, bool scriptEngine = false);

// File extension → codec compatibility (e.g. ProRes needs .mov/.mkv).
bool containerSupportsCodec(const std::string& container, const std::string& codec);

// Presets ─────────────────────────────────────────────────────────
// The JSON form leaves out export location so a preset can be applied
// to any video.
QJsonObject toJson(const ClipSettings& s);
ClipSettings fromJson(const QJsonObject& o, const ClipSettings& base = {});

struct Preset {
    QString name;
    QString description;
    ClipSettings settings;
    bool builtin = true;
};

const std::vector<Preset>& builtinPresets();
std::vector<Preset> loadUserPresets();
bool saveUserPreset(const QString& name, const ClipSettings& s, QString& error);
bool deleteUserPreset(const QString& name, QString& error);
QString userPresetDirectory();

QString stageDisplayName(ave::StageKind kind);
QString formatTimecode(double seconds, double fps = 0.0);

}  // namespace studio
