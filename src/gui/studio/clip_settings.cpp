#include "clip_settings.hpp"

#include <algorithm>
#include <cmath>
#include <variant>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>

#include "ave/model_catalog.hpp"

namespace studio {

namespace {

int evenRound(double v) {
    const int i = static_cast<int>(std::lround(v));
    return std::max(2, i - (i % 2));
}

double pct(int v) {
    return std::clamp(v, 0, 100) / 100.0;
}

QString toQ(const std::string& s) {
    return QString::fromStdString(s);
}

std::string toS(const QString& s) {
    return s.toStdString();
}

const char* outputSizeKey(OutputSize s) {
    switch (s) {
        case OutputSize::Original: return "original";
        case OutputSize::Scale2x:  return "2x";
        case OutputSize::Scale4x:  return "4x";
        case OutputSize::HD720:    return "720p";
        case OutputSize::FHD1080:  return "1080p";
        case OutputSize::QHD1440:  return "1440p";
        case OutputSize::UHD4K:    return "2160p";
        case OutputSize::Custom:   return "custom";
    }
    return "original";
}

OutputSize outputSizeFromKey(const QString& key) {
    for (OutputSize s : {OutputSize::Original, OutputSize::Scale2x, OutputSize::Scale4x,
                         OutputSize::HD720, OutputSize::FHD1080, OutputSize::QHD1440,
                         OutputSize::UHD4K, OutputSize::Custom}) {
        if (key == QLatin1String(outputSizeKey(s))) {
            return s;
        }
    }
    return OutputSize::Original;
}

const std::vector<std::pair<ave::StageKind, const char*>>& enhanceKinds() {
    static const std::vector<std::pair<ave::StageKind, const char*>> kinds = {
        {ave::StageKind::RestoreCompression, "fix_compression"},
        {ave::StageKind::RemoveArtifacts, "remove_artifacts"},
        {ave::StageKind::Denoise, "reduce_noise"},
        {ave::StageKind::Deblur, "recover_detail"},
        {ave::StageKind::Dehalo, "dehalo"},
        {ave::StageKind::Sharpen, "sharpen"},
    };
    return kinds;
}

int enhanceValue(const ClipSettings& s, ave::StageKind kind) {
    switch (kind) {
        case ave::StageKind::RestoreCompression: return s.fixCompression;
        case ave::StageKind::RemoveArtifacts:    return s.removeArtifacts;
        case ave::StageKind::Denoise:            return s.reduceNoise;
        case ave::StageKind::Deblur:             return s.recoverDetail;
        case ave::StageKind::Dehalo:             return s.dehalo;
        case ave::StageKind::Sharpen:            return s.sharpen;
        default: return 0;
    }
}

void setEnhanceValue(ClipSettings& s, ave::StageKind kind, int v) {
    switch (kind) {
        case ave::StageKind::RestoreCompression: s.fixCompression = v; break;
        case ave::StageKind::RemoveArtifacts:    s.removeArtifacts = v; break;
        case ave::StageKind::Denoise:            s.reduceNoise = v; break;
        case ave::StageKind::Deblur:             s.recoverDetail = v; break;
        case ave::StageKind::Dehalo:             s.dehalo = v; break;
        case ave::StageKind::Sharpen:            s.sharpen = v; break;
        default: break;
    }
}

bool isRestorationKind(ave::StageKind kind) {
    return kind == ave::StageKind::RestoreCompression || kind == ave::StageKind::RemoveArtifacts ||
           kind == ave::StageKind::Denoise || kind == ave::StageKind::Deblur ||
           kind == ave::StageKind::Dehalo;
}

// Scale of the model a stage will use: the chosen one, or the stage's
// default model for "Auto".
int stageModelScale(const ave::EnhancementStage& stage) {
    const ave::ModelEntry* entry = nullptr;
    if (const auto it = stage.params.find("model"); it != stage.params.end()) {
        if (const auto* id = std::get_if<std::string>(&it->second)) {
            entry = ave::catalogEntryById(*id);
        }
    }
    if (entry == nullptr) {
        for (const ave::ModelEntry* e : ave::catalogEntriesForStage(stage.kind)) {
            if (e->isDefault) {
                entry = e;
                break;
            }
        }
    }
    return entry != nullptr ? std::max(1, entry->scale) : 1;
}

// Most restoration models (Fix compression, Remove artifacts, …) are 2x/4x
// upscalers. Left alone, a 540p clip leaves that stage at 2160p and every
// later stage, including a second AI upscaler, works on 4K frames. Instead:
//  * when the last restoration stage scales and the output is enlarged, that
//    stage delivers the target size itself and the Upscale stage is skipped
//    at run time (one AI pass instead of two);
//  * every other scaling restoration stage returns to the source size.
void planRestorationScale(std::vector<ave::EnhancementStage>& stages, const QSize& upscaleTarget,
                          const SourceInfo& src) {
    ave::EnhancementStage* lastRestoration = nullptr;
    for (auto& stage : stages) {
        if (isRestorationKind(stage.kind)) lastRestoration = &stage;
    }
    for (auto& stage : stages) {
        if (!isRestorationKind(stage.kind)) continue;
        const int scale = stageModelScale(stage);
        if (scale <= 1) continue;
        const bool deliversTarget =
            &stage == lastRestoration && upscaleTarget.isValid() && src.valid() &&
            upscaleTarget.width() <= src.width * scale && upscaleTarget.height() <= src.height * scale;
        if (deliversTarget) {
            stage.params["output_width"] = static_cast<std::int64_t>(upscaleTarget.width());
            stage.params["output_height"] = static_cast<std::int64_t>(upscaleTarget.height());
        } else {
            stage.params["preserve_source_resolution"] = true;
        }
    }
}

void setModel(ave::EnhancementStage& stage, const std::string& model) {
    if (!model.empty()) {
        stage.params["model"] = model;
    }
}

bool interpolates(const ClipSettings& s, const SourceInfo& src) {
    if (!s.interpolate || s.targetFps <= 0) {
        return false;
    }
    return src.fps <= 0.0 || static_cast<double>(s.targetFps) > src.fps + 0.01;
}

bool colorChanged(const ClipSettings& s) {
    auto off = [](double v) { return std::abs(v - 1.0) > 1e-3; };
    return s.color && (off(s.contrast) || off(s.brightness) || off(s.saturation) ||
                       off(s.gamma) || off(s.vibrance));
}

Preset makePreset(const char* name, const char* description, ClipSettings s) {
    Preset p;
    p.name = QString::fromUtf8(name);
    p.description = QString::fromUtf8(description);
    p.settings = std::move(s);
    p.builtin = true;
    return p;
}

QString safePresetFileName(const QString& name) {
    QString base = name.trimmed();
    base.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9 _.-]")), QStringLiteral("_"));
    if (base.isEmpty()) {
        base = QStringLiteral("preset");
    }
    return base + QStringLiteral(".json");
}

}  // namespace

QString stageDisplayName(ave::StageKind kind) {
    switch (kind) {
        case ave::StageKind::RestoreCompression: return QStringLiteral("Fix compression");
        case ave::StageKind::RemoveArtifacts:    return QStringLiteral("Remove artifacts");
        case ave::StageKind::Denoise:            return QStringLiteral("Reduce noise");
        case ave::StageKind::Deblur:             return QStringLiteral("Recover detail");
        case ave::StageKind::Dehalo:             return QStringLiteral("Dehalo");
        case ave::StageKind::ColorFix:           return QStringLiteral("Color");
        case ave::StageKind::Upscale:            return QStringLiteral("Upscale");
        case ave::StageKind::Sharpen:            return QStringLiteral("Sharpen");
        case ave::StageKind::Stereo3D:           return QStringLiteral("Stereo 3D");
        case ave::StageKind::Interpolate:        return QStringLiteral("Frame interpolation");
    }
    return QStringLiteral("Stage");
}

QString formatTimecode(double seconds, double fps) {
    if (!std::isfinite(seconds) || seconds < 0.0) {
        seconds = 0.0;
    }
    const auto total = static_cast<long long>(seconds);
    const long long h = total / 3600;
    const long long m = (total / 60) % 60;
    const long long sec = total % 60;
    QString out = h > 0 ? QStringLiteral("%1:%2:%3")
                              .arg(h)
                              .arg(m, 2, 10, QLatin1Char('0'))
                              .arg(sec, 2, 10, QLatin1Char('0'))
                        : QStringLiteral("%1:%2").arg(m).arg(sec, 2, 10, QLatin1Char('0'));
    if (fps > 0.0) {
        const auto frame = static_cast<long long>((seconds - static_cast<double>(total)) * fps);
        out += QStringLiteral(":%1").arg(frame, 2, 10, QLatin1Char('0'));
    }
    return out;
}

QSize outputSizeFor(const ClipSettings& s, const SourceInfo& src) {
    if (!src.valid()) {
        return {};
    }
    const QSize source(src.width, src.height);
    QSize target = source;
    const double aspect = static_cast<double>(src.width) / static_cast<double>(src.height);
    auto byHeight = [&](int h) { return QSize(evenRound(h * aspect), h); };
    switch (s.outputSize) {
        case OutputSize::Original: target = source; break;
        case OutputSize::Scale2x:  target = QSize(src.width * 2, src.height * 2); break;
        case OutputSize::Scale4x:  target = QSize(src.width * 4, src.height * 4); break;
        case OutputSize::HD720:    target = byHeight(720); break;
        case OutputSize::FHD1080:  target = byHeight(1080); break;
        case OutputSize::QHD1440:  target = byHeight(1440); break;
        case OutputSize::UHD4K:    target = byHeight(2160); break;
        case OutputSize::Custom:
            target = QSize(evenRound(std::max(2, s.customWidth)),
                           evenRound(std::max(2, s.customHeight)));
            break;
    }
    // Upscaling only: a target that does not enlarge the source keeps it.
    if (target.width() <= source.width() && target.height() <= source.height()) {
        return source;
    }
    return target;
}

int upscaleDialValue(const ClipSettings& s, const ave::ModelDial& dial) {
    if (const auto it = s.upscaleDials.find(dial.inputName); it != s.upscaleDials.end()) {
        return std::clamp(it->second, 0, 100);
    }
    return std::clamp(static_cast<int>(std::lround(dial.defaultValue * 100.0)), 0, 100);
}

bool upscales(const ClipSettings& s, const SourceInfo& src) {
    if (!src.valid()) {
        return s.outputSize != OutputSize::Original;
    }
    return outputSizeFor(s, src) != QSize(src.width, src.height);
}

std::vector<ave::EnhancementStage> buildStages(const ClipSettings& s, const SourceInfo& src,
                                               bool scriptEngine) {
    std::vector<ave::EnhancementStage> stages;

    if (s.enhance) {
        for (const auto& [kind, key] : enhanceKinds()) {
            (void)key;
            const int value = enhanceValue(s, kind);
            if (value <= 0) {
                continue;
            }
            ave::EnhancementStage stage;
            stage.kind = kind;
            if (kind == ave::StageKind::Sharpen) {
                stage.params["amount"] = pct(value);
            } else {
                stage.params["strength"] = pct(value);
            }
            if (const auto it = s.enhanceModels.find(kind); it != s.enhanceModels.end()) {
                setModel(stage, it->second);
            }
            stages.push_back(std::move(stage));
        }
    }

    if (colorChanged(s) || (scriptEngine && s.color)) {
        ave::EnhancementStage stage;
        stage.kind = ave::StageKind::ColorFix;
        // Every slider reads 1.00 at neutral. Contrast, saturation and gamma
        // are factors and go through as they are; the engine takes brightness
        // as an offset around 0 (-1..1) and vibrance as an intensity around 0.
        stage.params["contrast"] = s.contrast;
        stage.params["brightness"] = s.brightness - 1.0;
        stage.params["saturation"] = s.saturation;
        stage.params["gamma"] = s.gamma;
        stage.params["vibrance"] = s.vibrance - 1.0;
        stages.push_back(std::move(stage));
    }

    QSize upscaleTarget;
    if (upscales(s, src)) {
        QSize target = outputSizeFor(s, src);
        if (!target.isValid()) {
            // Source not probed yet: only absolute targets can be expressed.
            target = s.outputSize == OutputSize::Custom ? QSize(s.customWidth, s.customHeight)
                                                        : QSize();
        }
        if (target.isValid()) {
            ave::EnhancementStage stage;
            stage.kind = ave::StageKind::Upscale;
            stage.params["width"] = static_cast<std::int64_t>(target.width());
            stage.params["height"] = static_cast<std::int64_t>(target.height());
            setModel(stage, s.upscaleModel);
            if (const auto* entry = ave::catalogEntryById(s.upscaleModel); entry != nullptr) {
                for (const auto& dial : entry->dials) {
                    stage.params[ave::modelDialParamKey(dial)] = pct(upscaleDialValue(s, dial));
                }
            }
            stages.push_back(std::move(stage));
            upscaleTarget = target;
        }
    }
    planRestorationScale(stages, upscaleTarget, src);

    if (s.stereo) {
        ave::EnhancementStage stage;
        stage.kind = ave::StageKind::Stereo3D;
        stage.params["format"] = s.stereoFormat;
        stage.params["synthetic_view"] = std::string("both");
        stage.params["divergence"] = s.stereoDivergence;
        stage.params["convergence"] = s.stereoConvergence;
        stage.params["foreground_scale"] = 0.0;
        stage.params["mapper_type"] = std::string("auto");
        stage.params["metric_depth"] = false;
        stage.params["depth_aa"] = true;
        stage.params["ipd_offset"] = 0.0;
        stage.params["pad"] = 0.0;
        stage.params["pad_mode"] = std::string("tblr");
        stage.params["edge_dilation_x"] = std::int64_t{2};
        stage.params["edge_dilation_y"] = std::int64_t{1};
        stage.params["ema_normalize"] = false;
        stage.params["ema_decay"] = 0.75;
        setModel(stage, s.stereoModel);
        stages.push_back(std::move(stage));
    }

    if (interpolates(s, src)) {
        ave::EnhancementStage stage;
        stage.kind = ave::StageKind::Interpolate;
        stage.params["fps"] = static_cast<std::int64_t>(s.targetFps);
        stage.params["scene_detect"] = s.sceneDetect;
        // No model is attached: no engine runs the interpolation models yet,
        // and a stage that names one is sent to an engine that cannot run it.
        stages.push_back(std::move(stage));
    }
    return stages;
}

std::vector<ave::ActiveFilter> buildFilters(const ClipSettings& s) {
    std::vector<ave::ActiveFilter> filters;
    for (const auto& f : s.extraFilters) {
        if (f.enabled) {
            filters.push_back(f);
        }
    }
    return filters;
}

std::string finishingFilter(const ClipSettings& s) {
    if (!s.grain || s.grainAmount <= 0) {
        return {};
    }
    const int amount = std::clamp(s.grainAmount, 1, 50);
    // Temporal + uniform noise reads as film grain rather than static.
    if (s.grainColor) {
        return "noise=alls=" + std::to_string(amount) + ":allf=t+u";
    }
    return "noise=c0s=" + std::to_string(amount) + ":c0f=t+u";
}

ave::SourcePrepOptions buildPrepOptions(const ClipSettings& s,
                                        double trimStartSec,
                                        double trimEndSec) {
    ave::SourcePrepOptions o;
    o.trimStartSec = std::max(0.0, trimStartSec);
    o.trimEndSec = trimEndSec > o.trimStartSec ? trimEndSec : 0.0;
    o.deinterlace = s.deinterlace;
    o.stabilize = s.stabilize;
    o.stabilizeSmoothing = s.stabilizeSmoothing;
    o.stabilizeZoomToFill = s.stabilizeZoomToFill;
    return o;
}

bool isPassthrough(const ClipSettings& s, const SourceInfo& src, bool scriptEngine) {
    return buildStages(s, src, scriptEngine).empty() && buildFilters(s).empty() &&
           finishingFilter(s).empty() && !s.deinterlace && !s.stabilize;
}

QString summarize(const ClipSettings& s, const SourceInfo& src, bool scriptEngine) {
    QStringList parts;
    if (const QSize out = outputSizeFor(s, src); out.isValid()) {
        parts << QStringLiteral("%1×%2").arg(out.width()).arg(out.height());
    }
    if (interpolates(s, src)) {
        parts << QStringLiteral("%1 fps").arg(s.targetFps);
    } else if (src.fps > 0.0) {
        parts << QStringLiteral("%1 fps").arg(src.fps, 0, 'g', 4);
    }
    QStringList fx;
    if (s.deinterlace) fx << QStringLiteral("Deinterlace");
    if (s.stabilize) fx << QStringLiteral("Stabilize");
    if (s.enhance) {
        for (const auto& [kind, key] : enhanceKinds()) {
            (void)key;
            if (enhanceValue(s, kind) > 0) {
                fx << stageDisplayName(kind);
            }
        }
    }
    if (colorChanged(s) || (scriptEngine && s.color)) fx << QStringLiteral("Color");
    if (s.stereo) fx << QStringLiteral("3D");
    if (s.grain) fx << QStringLiteral("Grain");
    const auto extra = std::count_if(s.extraFilters.begin(), s.extraFilters.end(),
                                     [](const ave::ActiveFilter& f) { return f.enabled; });
    if (extra > 0) fx << QStringLiteral("+%1 filters").arg(extra);
    if (!fx.isEmpty()) {
        parts << fx.join(QStringLiteral(", "));
    } else if (!upscales(s, src) && !interpolates(s, src)) {
        parts << QStringLiteral("No changes");
    }
    return parts.join(QStringLiteral(" · "));
}

bool containerSupportsCodec(const std::string& container, const std::string& codec) {
    const bool prores = codec.find("prores") != std::string::npos;
    const bool lossless = codec == "ffv1" || codec == "utvideo";
    if (container == "mp4") {
        return !prores && !lossless;
    }
    if (container == "mov") {
        return codec != "ffv1" && codec.find("vp9") == std::string::npos;
    }
    return true;  // mkv takes everything we offer
}

// ── JSON ─────────────────────────────────────────────────────────

QJsonObject toJson(const ClipSettings& s) {
    QJsonObject o;
    o["version"] = 1;
    o["output_size"] = QString::fromLatin1(outputSizeKey(s.outputSize));
    o["custom_width"] = s.customWidth;
    o["custom_height"] = s.customHeight;
    o["upscale_model"] = toQ(s.upscaleModel);
    QJsonObject upscaleDials;
    for (const auto& [name, value] : s.upscaleDials) {
        upscaleDials[toQ(name)] = value;
    }
    o["upscale_dials"] = upscaleDials;
    o["interpolate"] = s.interpolate;
    o["target_fps"] = s.targetFps;
    o["scene_detect"] = s.sceneDetect;
    o["interpolate_model"] = toQ(s.interpolateModel);
    o["enhance"] = s.enhance;
    QJsonObject models;
    for (const auto& [kind, key] : enhanceKinds()) {
        o[QString::fromLatin1(key)] = enhanceValue(s, kind);
        if (const auto it = s.enhanceModels.find(kind);
            it != s.enhanceModels.end() && !it->second.empty()) {
            models[QString::fromLatin1(key)] = toQ(it->second);
        }
    }
    o["enhance_models"] = models;
    o["deinterlace"] = s.deinterlace;
    o["stabilize"] = s.stabilize;
    o["stabilize_smoothing"] = s.stabilizeSmoothing;
    o["stabilize_zoom"] = s.stabilizeZoomToFill;
    o["color"] = s.color;
    o["contrast"] = s.contrast;
    o["brightness"] = s.brightness;
    o["saturation"] = s.saturation;
    o["gamma"] = s.gamma;
    o["vibrance"] = s.vibrance;
    o["grain"] = s.grain;
    o["grain_amount"] = s.grainAmount;
    o["grain_color"] = s.grainColor;
    o["stereo"] = s.stereo;
    o["stereo_format"] = toQ(s.stereoFormat);
    o["stereo_divergence"] = s.stereoDivergence;
    o["stereo_convergence"] = s.stereoConvergence;
    o["stereo_model"] = toQ(s.stereoModel);
    QJsonArray filters;
    for (const auto& f : s.extraFilters) {
        QJsonObject fo;
        fo["id"] = toQ(f.id);
        fo["enabled"] = f.enabled;
        QJsonObject params;
        for (const auto& [k, v] : f.paramValues) {
            params[toQ(k)] = v;
        }
        fo["params"] = params;
        filters.append(fo);
    }
    o["filters"] = filters;
    o["container"] = toQ(s.container);
    o["codec"] = toQ(s.codec);
    o["profile"] = toQ(s.profile);
    o["crf"] = s.crf;
    o["preset"] = toQ(s.preset);
    return o;
}

ClipSettings fromJson(const QJsonObject& o, const ClipSettings& base) {
    ClipSettings s = base;
    auto str = [&](const char* k, std::string& out) {
        if (o.contains(QLatin1String(k))) out = toS(o.value(QLatin1String(k)).toString());
    };
    auto boolean = [&](const char* k, bool& out) {
        if (o.contains(QLatin1String(k))) out = o.value(QLatin1String(k)).toBool(out);
    };
    auto integer = [&](const char* k, int& out) {
        if (o.contains(QLatin1String(k))) out = o.value(QLatin1String(k)).toInt(out);
    };
    auto real = [&](const char* k, double& out) {
        if (o.contains(QLatin1String(k))) out = o.value(QLatin1String(k)).toDouble(out);
    };
    if (o.contains(QLatin1String("output_size"))) {
        s.outputSize = outputSizeFromKey(o.value(QLatin1String("output_size")).toString());
    }
    integer("custom_width", s.customWidth);
    integer("custom_height", s.customHeight);
    str("upscale_model", s.upscaleModel);
    if (o.contains(QLatin1String("upscale_dials"))) {
        s.upscaleDials.clear();
        const QJsonObject dials = o.value(QLatin1String("upscale_dials")).toObject();
        for (auto it = dials.begin(); it != dials.end(); ++it) {
            s.upscaleDials[toS(it.key())] = std::clamp(it.value().toInt(), 0, 100);
        }
    }
    boolean("interpolate", s.interpolate);
    integer("target_fps", s.targetFps);
    boolean("scene_detect", s.sceneDetect);
    str("interpolate_model", s.interpolateModel);
    boolean("enhance", s.enhance);
    const QJsonObject models = o.value(QLatin1String("enhance_models")).toObject();
    for (const auto& [kind, key] : enhanceKinds()) {
        int v = enhanceValue(s, kind);
        integer(key, v);
        setEnhanceValue(s, kind, std::clamp(v, 0, 100));
        if (models.contains(QLatin1String(key))) {
            s.enhanceModels[kind] = toS(models.value(QLatin1String(key)).toString());
        }
    }
    boolean("deinterlace", s.deinterlace);
    boolean("stabilize", s.stabilize);
    integer("stabilize_smoothing", s.stabilizeSmoothing);
    boolean("stabilize_zoom", s.stabilizeZoomToFill);
    boolean("color", s.color);
    real("contrast", s.contrast);
    real("brightness", s.brightness);
    real("saturation", s.saturation);
    real("gamma", s.gamma);
    real("vibrance", s.vibrance);
    boolean("grain", s.grain);
    integer("grain_amount", s.grainAmount);
    boolean("grain_color", s.grainColor);
    boolean("stereo", s.stereo);
    str("stereo_format", s.stereoFormat);
    real("stereo_divergence", s.stereoDivergence);
    real("stereo_convergence", s.stereoConvergence);
    str("stereo_model", s.stereoModel);
    if (o.contains(QLatin1String("filters"))) {
        s.extraFilters.clear();
        for (const auto& v : o.value(QLatin1String("filters")).toArray()) {
            const QJsonObject fo = v.toObject();
            ave::ActiveFilter f;
            f.id = toS(fo.value(QLatin1String("id")).toString());
            if (f.id.empty() || ave::findFilter(f.id) == nullptr) {
                continue;
            }
            f.enabled = fo.value(QLatin1String("enabled")).toBool(true);
            const QJsonObject params = fo.value(QLatin1String("params")).toObject();
            for (auto it = params.begin(); it != params.end(); ++it) {
                f.paramValues[toS(it.key())] = it.value().toDouble();
            }
            s.extraFilters.push_back(std::move(f));
        }
    }
    str("container", s.container);
    str("codec", s.codec);
    str("profile", s.profile);
    integer("crf", s.crf);
    str("preset", s.preset);
    return s;
}

// ── Presets ──────────────────────────────────────────────────────

const std::vector<Preset>& builtinPresets() {
    static const std::vector<Preset> presets = [] {
        std::vector<Preset> out;
        {
            ClipSettings s;
            out.push_back(makePreset("Default", "No changes. Start here and build your own.", s));
        }
        {
            ClipSettings s;
            s.outputSize = OutputSize::UHD4K;
            s.enhance = true;
            s.reduceNoise = 20;
            s.sharpen = 25;
            out.push_back(makePreset("Upscale to 4K",
                                     "AI upscale to 2160p with light cleanup.", s));
        }
        {
            ClipSettings s;
            s.outputSize = OutputSize::FHD1080;
            s.enhance = true;
            s.fixCompression = 40;
            s.sharpen = 25;
            out.push_back(makePreset("Upscale to FHD",
                                     "AI upscale to 1080p, for SD and 720p sources.", s));
        }
        {
            ClipSettings s;
            s.interpolate = true;
            s.targetFps = 60;
            out.push_back(makePreset("Convert to 60 fps",
                                     "Frame interpolation to 60 fps, scene-aware.", s));
        }
        {
            ClipSettings s;
            s.outputSize = OutputSize::UHD4K;
            s.interpolate = true;
            s.targetFps = 60;
            s.enhance = true;
            s.reduceNoise = 20;
            s.sharpen = 25;
            out.push_back(makePreset("4K + 60 fps", "Upscale to 2160p and interpolate to 60 fps.", s));
        }
        {
            ClipSettings s;
            s.enhance = true;
            s.fixCompression = 85;
            s.removeArtifacts = 75;
            s.sharpen = 30;
            out.push_back(makePreset("Fix compression",
                                     "Streaming rips and low-bitrate files: deblock and restore.", s));
        }
        {
            ClipSettings s;
            s.enhance = true;
            s.reduceNoise = 70;
            s.recoverDetail = 30;
            s.color = true;
            s.gamma = 1.1;
            out.push_back(makePreset("Low-light denoise",
                                     "Strong noise reduction with a gentle shadow lift.", s));
        }
        {
            ClipSettings s;
            s.deinterlace = true;
            s.outputSize = OutputSize::FHD1080;
            s.enhance = true;
            s.fixCompression = 70;
            s.reduceNoise = 60;
            s.dehalo = 40;
            s.sharpen = 30;
            out.push_back(makePreset("Restore old video",
                                     "VHS / DV / broadcast: deinterlace, clean up, upscale to 1080p.",
                                     s));
        }
        {
            ClipSettings s;
            s.stabilize = true;
            s.stabilizeSmoothing = 20;
            out.push_back(makePreset("Stabilize", "Smooth out handheld camera shake.", s));
        }
        {
            ClipSettings s;
            s.stereo = true;
            s.stereoFormat = "half_sbs";
            out.push_back(makePreset("Convert to 3D (SBS)",
                                     "Depth-based stereo conversion for VR headsets and 3D TVs.", s));
        }
        return out;
    }();
    return presets;
}

QString userPresetDirectory() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    return base + QStringLiteral("/ave/presets");
}

std::vector<Preset> loadUserPresets() {
    std::vector<Preset> out;
    QDir dir(userPresetDirectory());
    if (!dir.exists()) {
        return out;
    }
    const auto files = dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const auto& fi : files) {
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (!doc.isObject()) {
            continue;
        }
        const QJsonObject root = doc.object();
        Preset p;
        p.name = root.value(QLatin1String("name")).toString(fi.completeBaseName());
        p.description = QStringLiteral("Your preset");
        p.settings = fromJson(root.value(QLatin1String("settings")).toObject());
        p.builtin = false;
        out.push_back(std::move(p));
    }
    return out;
}

bool saveUserPreset(const QString& name, const ClipSettings& s, QString& error) {
    if (name.trimmed().isEmpty()) {
        error = QStringLiteral("Preset name is empty.");
        return false;
    }
    QDir dir;
    if (!dir.mkpath(userPresetDirectory())) {
        error = QStringLiteral("Cannot create %1").arg(userPresetDirectory());
        return false;
    }
    QJsonObject root;
    root["name"] = name.trimmed();
    root["settings"] = toJson(s);
    QFile f(userPresetDirectory() + QLatin1Char('/') + safePresetFileName(name));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        error = f.errorString();
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return true;
}

bool deleteUserPreset(const QString& name, QString& error) {
    QDir dir(userPresetDirectory());
    const auto files = dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files);
    for (const auto& fi : files) {
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        if (root.value(QLatin1String("name")).toString(fi.completeBaseName()) == name) {
            if (!QFile::remove(fi.absoluteFilePath())) {
                error = QStringLiteral("Cannot remove %1").arg(fi.absoluteFilePath());
                return false;
            }
            return true;
        }
    }
    error = QStringLiteral("Preset \"%1\" not found.").arg(name);
    return false;
}

}  // namespace studio
