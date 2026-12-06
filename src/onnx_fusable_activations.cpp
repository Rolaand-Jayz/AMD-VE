#include "ave/onnx_fusable_activations.hpp"

#include "onnx_wire.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace ave {

namespace {

using namespace onnx_wire;

constexpr std::string_view kPrefix = "ave_fuse_";

struct NodeInfo {
    std::vector<std::string_view> inputs;
    std::vector<std::string_view> outputs;
    std::string_view name;
    std::string_view opType;
    std::string_view domain;
};

bool parseNode(std::string_view proto, NodeInfo& info) {
    std::vector<Field> fields;
    if (!readFields(proto, fields)) {
        return false;
    }
    for (const auto& field : fields) {
        if (field.wireType != kLengthDelimited) {
            continue;
        }
        switch (field.number) {
            case 1: info.inputs.push_back(field.payload); break;
            case 2: info.outputs.push_back(field.payload); break;
            case 3: info.name = field.payload; break;
            case 4: info.opType = field.payload; break;
            case 7: info.domain = field.payload; break;
            default: break;
        }
    }
    return true;
}

// Appends one NodeProto, as a GraphProto.node field, to `graph`.
void addNode(std::string& graph,
             std::string_view opType,
             const std::vector<std::string_view>& inputs,
             std::string_view output) {
    std::string proto;
    for (const auto input : inputs) {
        putBytesField(proto, 1, input);
    }
    putBytesField(proto, 2, output);
    putBytesField(proto, 3, std::string(output) + "_node");
    putBytesField(proto, 4, opType);
    putBytesField(graph, 1, proto);
}

}  // namespace

std::optional<std::string> rewriteOnnxActivationsForFusion(const std::string& modelBytes,
                                                           std::size_t& rewritten,
                                                           std::string& reason) {
    rewritten = 0;
    std::vector<Field> modelFields;
    if (!readFields(modelBytes, modelFields)) {
        reason = "The file is not a readable ONNX model.";
        return std::nullopt;
    }
    const Field* graph = nullptr;
    for (const auto& field : modelFields) {
        if (field.number == 7 && field.wireType == kLengthDelimited) {
            graph = &field;
        }
    }
    std::int64_t opset = -1;
    if (!readDefaultOpset(modelFields, opset)) {
        reason = "The ONNX opset list is malformed.";
        return std::nullopt;
    }
    if (graph == nullptr) {
        reason = "The ONNX model has no graph.";
        return std::nullopt;
    }
    // From opset 7 on, Mul and Sub broadcast the way PRelu's slope does.
    if (opset < 7) {
        reason = "The model uses ONNX opset " + std::to_string(opset)
               + "; the activation rewrite needs opset 7 or newer.";
        return std::nullopt;
    }

    std::vector<Field> graphFields;
    if (!readFields(graph->payload, graphFields)) {
        reason = "The ONNX graph is malformed.";
        return std::nullopt;
    }

    std::string newGraph;
    newGraph.reserve(graph->payload.size() + 4096u);
    for (const auto& field : graphFields) {
        if (field.number != 1 || field.wireType != kLengthDelimited) {
            newGraph.append(field.raw);
            continue;
        }
        NodeInfo info;
        if (!parseNode(field.payload, info)) {
            reason = "An ONNX node is malformed.";
            return std::nullopt;
        }
        for (const auto output : info.outputs) {
            if (output.substr(0, kPrefix.size()) == kPrefix) {
                reason = "The model's activations have already been rewritten.";
                return std::nullopt;
            }
        }
        const bool standardDomain = info.domain.empty() || info.domain == "ai.onnx";
        if (!standardDomain || info.opType != "PRelu" || info.inputs.size() != 2u
            || info.outputs.size() != 1u) {
            newGraph.append(field.raw);
            continue;
        }

        // PRelu(x, slope) = Relu(x) - slope * Relu(-x)
        const std::string p = std::string(kPrefix) + std::to_string(rewritten) + '_';
        const std::string_view x = info.inputs[0];
        const std::string_view slope = info.inputs[1];
        addNode(newGraph, "Relu", {x}, p + "pos");
        addNode(newGraph, "Neg", {x}, p + "neg");
        addNode(newGraph, "Relu", {p + "neg"}, p + "negpos");
        addNode(newGraph, "Mul", {p + "negpos", slope}, p + "scaled");
        addNode(newGraph, "Sub", {p + "pos", p + "scaled"}, info.outputs[0]);
        ++rewritten;
    }
    if (rewritten == 0u) {
        reason = "The model has no activations that need rewriting.";
        return std::nullopt;
    }

    std::string newModel;
    newModel.reserve(modelBytes.size() + newGraph.size() - graph->payload.size() + 16u);
    for (const auto& field : modelFields) {
        if (&field == graph) {
            putBytesField(newModel, 7, newGraph);
        } else {
            newModel.append(field.raw);
        }
    }
    return newModel;
}

}  // namespace ave
