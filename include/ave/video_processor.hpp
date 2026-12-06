#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>

#include "ave/backend_manager.hpp"
#include "ave/ffmpeg_runner.hpp"
#include "ave/job.hpp"
#include "ave/model_manager.hpp"
#include "ave/planner.hpp"
#include "ave/scene_detector.hpp"

namespace ave {

class VideoProcessor {
  public:
    bool process(const VideoJob& job, std::string& error) const;

    // Keep the accelerator backend, and the models it has loaded onto the
    // GPU, alive between process() calls so the next job on the same engine
    // skips backend start-up and model loading. Off by default (one-shot CLI
    // runs gain nothing from it). A backend is kept only after a successful
    // job; a failed or cancelled job releases it.
    void setKeepBackendLoaded(bool keep);
    // Frees the kept backend and its GPU memory. Safe to call while a job
    // runs: that job's backend is released when it ends.
    void releaseBackend();
    bool hasLoadedBackend() const;

  private:
    // Resolve the best backend-appropriate on-disk inference path for a
    // stage that has a "model" parameter, then inject "model_path" into
    // a copy of the stage so backends can use it directly.
    //
    // MiGraphX consumes compiled .mxr artifacts, while Vulkan/NCNN need
    // the original downloaded model files. Keeping that split explicit
    // prevents a generic "best path" lookup from handing a MiGraphX
    // artifact to a backend that cannot load it.
    //
    // `requiredScale` is the enlargement an upscale stage needs (0 = unknown);
    // it steers the automatic model choice, see automaticModelCandidates.
    EnhancementStage resolveModelPath(const EnhancementStage& stage,
                                      std::optional<BackendType> activeBackend,
                                      double requiredScale = 0.0) const;

    mutable std::mutex                           keptBackendMutex_;
    mutable std::unique_ptr<IAcceleratorBackend> keptBackend_;
    mutable BackendType                          keptBackendType_ = BackendType::Auto;
    mutable std::uint64_t                        releaseGeneration_ = 0;
    bool                                         keepBackendLoaded_ = false;

    mutable ModelManager  modelManager_;
    PipelinePlanner       planner_;
    BackendManager        backendManager_;
    FfmpegRunner          ffmpeg_;
    SceneDetector         sceneDetector_;
};

}  // namespace ave
