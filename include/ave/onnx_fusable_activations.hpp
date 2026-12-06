#pragma once

#include <cstddef>
#include <optional>
#include <string>

namespace ave {

// Rewrites the activations MIGraphX runs as a GPU pass of their own into a
// form its compiler folds into the convolution before them:
//
//   PRelu(x, slope)  ->  Relu(x) - slope * Relu(-x)
//
// The two forms give the same numbers (one of the two terms is always zero),
// but the second becomes part of the convolution kernel instead of a separate
// read and write of the whole feature map after every layer.
//
// `modelBytes` is a serialized ONNX ModelProto. Returns the rewritten model
// and sets `rewritten` to the number of activations changed. Returns nullopt
// with `reason` set when the model has none to rewrite, is malformed, uses an
// opset below 7, or has already been rewritten.
std::optional<std::string> rewriteOnnxActivationsForFusion(const std::string& modelBytes,
                                                           std::size_t& rewritten,
                                                           std::string& reason);

}  // namespace ave
