#include <cassert>
#include <cmath>
#include <set>
#include <string>
#include <cstdlib>
#include <iostream>
#include <vector>

#include "ave/model_catalog.hpp"
#include "ave/planner.hpp"
#include "ave/types.hpp"

namespace {

using ave::EnhancementStage;
using ave::PipelinePlanner;
using ave::StageKind;

void check(bool condition, const char* message) {
    if (condition) {
        return;
    }
    std::cerr << "planner_tests failed: " << message << '\n';
    std::abort();
}

void check(bool condition, const std::string& message) {
    check(condition, message.c_str());
}

EnhancementStage stage(StageKind kind) {
    EnhancementStage s;
    s.kind = kind;
    return s;
}

int indexOf(const std::vector<EnhancementStage>& v, StageKind kind) {
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i].kind == kind) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void testInterpolationLast() {
    PipelinePlanner planner;
    const auto ordered = planner.plan({
        stage(StageKind::Interpolate),
        stage(StageKind::Stereo3D),
        stage(StageKind::Sharpen),
        stage(StageKind::Upscale)});

    check(!ordered.empty(), "planned pipeline should not be empty");
    check(ordered.back().kind == StageKind::Interpolate, "interpolate must execute last");
    check(ordered[ordered.size() - 2].kind == StageKind::Stereo3D,
          "stereo_3d must execute immediately before interpolate");
}

void testRestoreBeforeUpscaleAndSharpen() {
    PipelinePlanner planner;
    const auto ordered = planner.plan(
        {stage(StageKind::Sharpen), stage(StageKind::RestoreCompression), stage(StageKind::RemoveArtifacts), stage(StageKind::Upscale)});

    const int restoreIdx = indexOf(ordered, StageKind::RestoreCompression);
    const int removeIdx = indexOf(ordered, StageKind::RemoveArtifacts);
    const int upscaleIdx = indexOf(ordered, StageKind::Upscale);
    const int sharpenIdx = indexOf(ordered, StageKind::Sharpen);

    check(restoreIdx != -1, "restore stage missing");
    check(removeIdx != -1, "remove-artifacts stage missing");
    check(upscaleIdx != -1, "upscale stage missing");
    check(sharpenIdx != -1, "sharpen stage missing");

    check(restoreIdx < upscaleIdx, "restore must come before upscale");
    check(removeIdx < upscaleIdx, "remove-artifacts must come before upscale");
    check(restoreIdx < sharpenIdx, "restore must come before sharpen");
    check(removeIdx < sharpenIdx, "remove-artifacts must come before sharpen");
}

void testStableWithinCategory() {
    PipelinePlanner planner;
    const auto ordered = planner.plan(
        {stage(StageKind::RemoveArtifacts), stage(StageKind::Denoise), stage(StageKind::Deblur), stage(StageKind::Sharpen)});

    check(ordered.size() == 4, "planner should preserve all stages");
    check(ordered[0].kind == StageKind::RemoveArtifacts, "remove-artifacts order changed");
    check(ordered[1].kind == StageKind::Denoise, "denoise order changed");
    check(ordered[2].kind == StageKind::Deblur, "deblur order changed");
}

void testCatalogIncludesRequestedUpscaleModels() {
    bool sawOpenProteus = false;
    bool sawNcnnGeneral = false;
    int ncnnUpscalerCount = 0;

    for (const auto& entry : ave::builtinModelCatalog()) {
        if (entry.id == "openproteus-compact-x2" &&
            entry.stage == StageKind::Upscale &&
            entry.sourceFormat == ave::ModelFormat::Onnx) {
            sawOpenProteus = true;
        }
        if (entry.id == "realesrgan-x4plus-ncnn" &&
            entry.stage == StageKind::Upscale &&
            entry.sourceFormat == ave::ModelFormat::NcnnBin) {
            sawNcnnGeneral = true;
        }
        if (entry.stage == StageKind::Upscale &&
            entry.sourceFormat == ave::ModelFormat::NcnnBin) {
            ++ncnnUpscalerCount;
            check(!entry.filenameAux.empty(), "NCNN catalog entries must define a .bin filename");
            check(!entry.archiveSubPath.empty(), "NCNN catalog entries must define a zip archive param path");
            check(!entry.archiveSubPathAux.empty(), "NCNN catalog entries must define a zip archive bin path");
        }
    }

    check(sawOpenProteus, "OpenProteus upscale model missing from catalog");
    check(sawNcnnGeneral, "Real-ESRGAN NCNN upscale model missing from catalog");
    check(ncnnUpscalerCount >= 5, "expected multiple NCNN upscale models in catalog");
}

void testBackendPreferredModelSelection() {
    const auto* ncnnPreferred =
        ave::preferredBackendModelForStage(StageKind::Upscale, ave::BackendType::NcnnVulkan);
    check(ncnnPreferred != nullptr, "NCNN should expose a preferred upscale model");
    check(ncnnPreferred->id == "realesrgan-x4plus-ncnn",
          "NCNN should prefer the general non-animation upscale model");
    check(ncnnPreferred->sourceFormat == ave::ModelFormat::NcnnBin,
          "NCNN preferred model must be an NCNN model");
    check(!ave::modelLooksAnimationFocused(*ncnnPreferred),
          "NCNN preferred general model should not be animation-focused");

    const auto* migraphxPreferred =
        ave::preferredBackendModelForStage(StageKind::Upscale, ave::BackendType::MiGraphX);
    check(migraphxPreferred != nullptr, "MiGraphX should expose a preferred upscale model");
    check(migraphxPreferred->id == "realesrgan-x4-general",
          "MiGraphX should retain the general ONNX upscale default");

    const auto* rocmHipPreferred =
        ave::preferredBackendModelForStage(StageKind::Upscale, ave::BackendType::RocmHip);
    check(rocmHipPreferred != nullptr, "ROCm/HIP should expose a preferred upscale model");
    check(rocmHipPreferred->id == "realesrgan-x4-general",
          "ROCm/HIP should prefer the general ONNX upscale default");
    check(rocmHipPreferred->sourceFormat == ave::ModelFormat::Onnx,
          "ROCm/HIP preferred model must be an ONNX model");

    const auto* ncnnDenoise =
        ave::preferredBackendModelForStage(StageKind::Denoise, ave::BackendType::NcnnVulkan);
    check(ncnnDenoise == nullptr,
          "NCNN should not advertise a default denoise model when the catalog has no NCNN entry");
}

void testAutomaticUpscalerMatchesTheJob() {
    using ave::BackendType;
    const auto ids = [](const std::vector<const ave::ModelEntry*>& entries) {
        std::vector<std::string> out;
        for (const auto* entry : entries) {
            out.push_back(entry->id);
        }
        return out;
    };
    const auto* stageDefault =
        ave::preferredBackendModelForStage(StageKind::Upscale, BackendType::MiGraphX);

    // Unknown enlargement: only the stage default.
    const auto unknown = ave::automaticModelCandidates(StageKind::Upscale, BackendType::MiGraphX);
    check(unknown.size() == 1 && unknown.front() == stageDefault,
          "automatic upscaler without a known enlargement should be the stage default");

    // A 2x job gets a 2x model first, and still ends on the stage default.
    for (const double factor : {1.5, 2.0, 2.03}) {
        const auto twoX =
            ave::automaticModelCandidates(StageKind::Upscale, BackendType::MiGraphX, factor);
        check(!twoX.empty() && twoX.front()->id == "openproteus-compact-x2",
              "a " + std::to_string(factor) + "x job should try the 2x general model first");
        check(twoX.back() == stageDefault,
              "automatic upscaler candidates should end on the stage default");
        for (const auto* entry : twoX) {
            check(entry == stageDefault || entry->scale == 2,
                  "2x candidates should be 2x models: " + entry->id);
            check(entry->dials.empty(), "automatic should not pick a dial model: " + entry->id);
            check(!ave::modelLooksAnimationFocused(*entry),
                  "automatic should not pick an animation model: " + entry->id);
        }
        const auto list = ids(twoX);
        check(std::set<std::string>(list.begin(), list.end()).size() == list.size(),
              "automatic upscaler candidates should not repeat");
    }

    // Larger jobs keep the 4x default in front.
    for (const double factor : {2.5, 3.0, 4.0, 6.0}) {
        const auto fourX =
            ave::automaticModelCandidates(StageKind::Upscale, BackendType::MiGraphX, factor);
        check(!fourX.empty() && fourX.front() == stageDefault,
              "a " + std::to_string(factor) + "x job should keep the 4x default first");
    }

    // NCNN has no general-purpose 2x model: the 4x general one stays first.
    const auto ncnn =
        ave::automaticModelCandidates(StageKind::Upscale, BackendType::NcnnVulkan, 2.0);
    check(!ncnn.empty() && ncnn.front()->id == "realesrgan-x4plus-ncnn",
          "NCNN 2x job should fall back to the general 4x model");

    // Other stages are unaffected by the enlargement.
    const auto denoise =
        ave::automaticModelCandidates(StageKind::Denoise, BackendType::MiGraphX, 2.0);
    const auto* denoiseDefault =
        ave::preferredBackendModelForStage(StageKind::Denoise, BackendType::MiGraphX);
    check(denoise.size() == (denoiseDefault != nullptr ? 1u : 0u)
              && (denoise.empty() || denoise.front() == denoiseDefault),
          "automatic choice for a non-upscale stage should be its default");
}

void testCatalogIncludesStereoDepthModels() {
    bool sawDaV2Small = false;
    bool sawDaV2Base = false;
    bool sawDaV2Large = false;
    bool sawDistillSmall = false;
    bool sawDa3MonoLarge = false;
    bool sawDa3Small = false;
    bool sawDepthAnythingFp32Variant = false;

    int stereoModelCount = 0;
    for (const auto& entry : ave::builtinModelCatalog()) {
        if (entry.stage != StageKind::Stereo3D) {
            continue;
        }
        ++stereoModelCount;
        check(entry.sourceFormat == ave::ModelFormat::Onnx,
              "stereo_3d catalog entries should be ONNX");
        // Locally exported models have no public download but must name the
        // file the export tool writes and the tool that writes it.
        const bool locallyExported = entry.id == "depth-anything-3-small";
        if (locallyExported) {
            check(entry.downloadUrl.empty() && !entry.filename.empty() &&
                      entry.description.find("tools/da3_export/export_da3_small_onnx.py") !=
                          std::string::npos,
                  "locally exported stereo models must name their file and export tool");
        } else {
            check(!entry.downloadUrl.empty(),
                  "stereo_3d catalog entries must provide a download URL");
        }
        if (entry.id == "depth-anything-v2-small-fp16") {
            sawDaV2Small = true;
        } else if (entry.id == "depth-anything-v2-base-fp16") {
            sawDaV2Base = true;
        } else if (entry.id == "depth-anything-v2-large-fp16") {
            sawDaV2Large = true;
        } else if (entry.id == "distill-any-depth-small") {
            sawDistillSmall = true;
        } else if (entry.id == "depth-anything-3-mono-large") {
            sawDa3MonoLarge = true;
            // The community export only runs at fixed square sizes, and
            // MiGraphX can only parse its single-resolution 1036 graph.
            check(entry.migraphxCompileWidth == 1036 && entry.migraphxCompileHeight == 1036,
                  "Depth Anything 3 Mono Large must compile at a fixed 1036x1036");
            check(!entry.isDefault, "Depth Anything 3 Mono Large must not be the default");
        } else if (entry.id == "depth-anything-3-small") {
            sawDa3Small = true;
            // The export is a static 700x392 graph (multiples of 14, ~16:9).
            check(entry.migraphxCompileWidth == 700 && entry.migraphxCompileHeight == 392,
                  "Depth Anything 3 Small must compile at its exported 700x392");
            check(entry.filename == "depth-anything-3-small-392x700.onnx",
                  "Depth Anything 3 Small filename must match the export tool's output");
            check(!entry.isDefault, "Depth Anything 3 Small must not be the default");
        } else if (entry.id.find("depth-anything-v2-") == 0 &&
                   entry.id.find("-fp32") != std::string::npos) {
            sawDepthAnythingFp32Variant = true;
        }
    }

    check(sawDaV2Small, "Depth Anything V2 Small fp16 stereo model missing");
    check(sawDaV2Base, "Depth Anything V2 Base fp16 stereo model missing");
    check(sawDaV2Large, "Depth Anything V2 Large fp16 stereo model missing");
    check(sawDistillSmall, "Distill Any Depth Small stereo model missing");
    check(sawDa3MonoLarge, "Depth Anything 3 Mono Large stereo model missing");
    check(sawDa3Small, "Depth Anything 3 Small stereo model missing");
    check(!sawDepthAnythingFp32Variant,
          "Depth Anything fp32 stereo variants should not be exposed in the catalog");
    check(stereoModelCount >= 6, "expected multiple stereo depth models in catalog");
}

void testModelDials() {
    struct Expect {
        const char* id;
        StageKind stage;
        int scale;
        std::vector<std::pair<const char*, StageKind>> dials;
    };
    const std::vector<Expect> expected = {
        {"fbcnn-color-dial", StageKind::RestoreCompression, 1,
         {{"restore_compression_strength", StageKind::RestoreCompression}}},
        {"ffdnet-color-dial", StageKind::Denoise, 1, {{"denoise_strength", StageKind::Denoise}}},
        {"drunet-color-dial", StageKind::Denoise, 1, {{"denoise_strength", StageKind::Denoise}}},
        {"realesr-general-x4v3-dial", StageKind::Upscale, 4,
         {{"denoise_strength", StageKind::Denoise}}},
        {"mm-realsr-x4-dial", StageKind::Upscale, 4,
         {{"denoise_strength", StageKind::Denoise}, {"deblur_strength", StageKind::Deblur}}},
    };
    for (const auto& e : expected) {
        const auto* entry = ave::catalogEntryById(e.id);
        check(entry != nullptr, std::string("dial model missing from catalog: ") + e.id);
        check(entry->stage == e.stage && entry->scale == e.scale,
              std::string("dial model has the wrong stage or scale: ") + e.id);
        check(!entry->isDefault, "locally exported dial models must not be stage defaults");
        check(entry->dials.size() == e.dials.size(),
              std::string("unexpected dial count for ") + e.id);
        for (std::size_t i = 0; i < e.dials.size(); ++i) {
            const auto& dial = entry->dials[i];
            check(dial.inputName == e.dials[i].first && dial.scope == e.dials[i].second,
                  std::string("unexpected dial on ") + e.id);
            check(dial.defaultValue >= 0.0 && dial.defaultValue <= 1.0 && !dial.label.empty(),
                  "dial needs a label and a default inside 0..1");
            // The backend finds the value through this binding.
            const auto binding = entry->controlInputBindings.find(dial.inputName);
            check(binding != entry->controlInputBindings.end() &&
                      binding->second == ave::toString(dial.scope) + ".strength",
                  std::string("dial input is not bound to its stage parameter: ") + e.id);
            check(ave::modelDialParamKey(dial) ==
                      "fused." + ave::toString(dial.scope) + ".strength",
                  "dial parameter key should be scoped to the dial's stage");
            check(ave::modelDialFor(*entry, dial.scope, "strength") == &dial,
                  "modelDialFor should find the dial by scope");
            check(ave::modelSupportsCapability(*entry, dial.scope),
                  "a dial's scope must be one of the model's capabilities");
        }
    }
    // Values reach the model through the stage: a stage's own strength wins,
    // an unset dial runs at its default, and everything is clamped to 0..1.
    const auto* ffdnet = ave::catalogEntryById("ffdnet-color-dial");
    EnhancementStage denoise = stage(StageKind::Denoise);
    denoise.params["strength"] = 0.4;
    auto applied = ave::applyModelDials(*ffdnet, denoise);
    check(applied.size() == 1 && applied[0].first == "denoise_strength" &&
              std::abs(applied[0].second - 0.4) < 1e-9,
          "the Denoise stage's strength should drive FFDNet's dial");
    double value = 0.0;
    check(ave::tryGetDouble(denoise, StageKind::Denoise, "strength", value) &&
              std::abs(value - 0.4) < 1e-9 &&
              denoise.params.count("fused.denoise.strength") == 1,
          "the dial value should be stored under the scoped key the backend reads");
    denoise.params["strength"] = 7.0;
    denoise.params.erase("fused.denoise.strength");
    applied = ave::applyModelDials(*ffdnet, denoise);
    check(std::abs(applied[0].second - 1.0) < 1e-9, "dial values should be clamped to 1");

    const auto* mm = ave::catalogEntryById("mm-realsr-x4-dial");
    EnhancementStage upscale = stage(StageKind::Upscale);
    applied = ave::applyModelDials(*mm, upscale);
    check(applied.size() == 2 && std::abs(applied[0].second - mm->dials[0].defaultValue) < 1e-9 &&
              std::abs(applied[1].second - mm->dials[1].defaultValue) < 1e-9,
          "unset dials should run at the model's defaults");
    upscale.params["fused.denoise.strength"] = 0.9;
    upscale.params["fused.deblur.strength"] = 0.1;
    applied = ave::applyModelDials(*mm, upscale);
    check(std::abs(applied[0].second - 0.9) < 1e-9 && std::abs(applied[1].second - 0.1) < 1e-9,
          "each dial of a two-dial model should keep its own value");

    // Models without dials stay as they were.
    const auto* plain = ave::catalogEntryById("nafnet-denoise");
    check(plain != nullptr && plain->dials.empty(), "nafnet should have no dials");
    check(ave::modelDialFor(*plain, StageKind::Denoise, "strength") == nullptr,
          "modelDialFor should return nullptr without dials");
}

void testModelFamilyCapabilities() {
    const auto* clearReality = ave::catalogEntryById("clearreality-x4-denoise");
    check(clearReality != nullptr, "clearreality catalog entry missing");
    const auto clearRealityCaps = ave::modelCapabilities(*clearReality);
    check(clearRealityCaps.size() >= 3, "clearreality family should expose multiple capabilities");
    check(ave::modelCanFuseRequestedCapabilities(
              *clearReality,
              {StageKind::Denoise, StageKind::Deblur, StageKind::Upscale}),
          "clearreality family should be fusible for its full declared capability set");
    check(!ave::modelCanFuseRequestedCapabilities(
               *clearReality,
               {StageKind::Denoise, StageKind::Upscale}),
          "non-selective families should not fuse partial capability subsets");

    ave::ModelEntry customSelective = *clearReality;
    customSelective.supportsSelectiveCapabilities = true;
    check(ave::modelCanFuseRequestedCapabilities(
              customSelective,
              {StageKind::Denoise, StageKind::Upscale}),
          "selective families should fuse partial capability subsets");
}

void testScopedStageParamHelpers() {
    EnhancementStage fused;
    fused.kind = StageKind::Upscale;
    fused.params["width"] = std::int64_t{3840};
    fused.params[ave::scopedStageParamKey(StageKind::Denoise, "strength")] = 0.85;
    fused.params[ave::scopedStageParamKey(StageKind::ColorFix, "gamma")] = 1.1;
    fused.params[ave::scopedStageParamKey(StageKind::Stereo3D, "depth_aa")] = std::string("true");
    fused.params[ave::scopedStageParamKey(StageKind::Stereo3D, "format")] = std::string("full_sbs");

    double strength = 0.0;
    check(ave::tryGetDouble(fused, StageKind::Denoise, "strength", strength),
          "scoped fused strength should be readable");
    check(strength > 0.84 && strength < 0.86, "scoped fused strength value mismatch");

    double width = 0.0;
    check(ave::tryGetDouble(fused, StageKind::Upscale, "width", width),
          "plain primary width should still be readable through scoped accessor");
    check(width == 3840.0, "plain primary width mismatch");

    bool depthAa = false;
    check(ave::tryGetBool(fused, StageKind::Stereo3D, "depth_aa", depthAa),
          "scoped fused bool should be readable");
    check(depthAa, "scoped fused bool mismatch");

    std::string format;
    check(ave::tryGetString(fused, StageKind::Stereo3D, "format", format),
          "scoped fused string should be readable");
    check(format == "full_sbs", "scoped fused string mismatch");

    std::string widthString;
    check(ave::tryGetString(fused, StageKind::Upscale, "width", widthString),
          "numeric values should stringify through scoped accessor");
    check(widthString == "3840", "scoped fused numeric string mismatch");
}

}  // namespace

int main() {
    testInterpolationLast();
    testRestoreBeforeUpscaleAndSharpen();
    testStableWithinCategory();
    testCatalogIncludesRequestedUpscaleModels();
    testBackendPreferredModelSelection();
    testAutomaticUpscalerMatchesTheJob();
    testCatalogIncludesStereoDepthModels();
    testModelFamilyCapabilities();
    testModelDials();
    testScopedStageParamHelpers();
    return 0;
}
