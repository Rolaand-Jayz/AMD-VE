// Tests for the activation rewrite (ave/onnx_fusable_activations.hpp).
// With two arguments it instead writes the rewritten form of a real model:
//   onnx_fusable_activations_tests <source.onnx> <rewritten.onnx>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "ave/onnx_fusable_activations.hpp"

namespace {

void check(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << std::endl;
        std::exit(1);
    }
}

void putVarint(std::string& out, std::uint64_t value) {
    while (value >= 0x80u) {
        out.push_back(static_cast<char>((value & 0x7Fu) | 0x80u));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}
void putInt(std::string& out, std::uint32_t field, std::uint64_t value) {
    putVarint(out, static_cast<std::uint64_t>(field) << 3);
    putVarint(out, value);
}
void putBytes(std::string& out, std::uint32_t field, const std::string& bytes) {
    putVarint(out, (static_cast<std::uint64_t>(field) << 3) | 2u);
    putVarint(out, bytes.size());
    out.append(bytes);
}

struct Node {
    std::string opType;
    std::vector<std::string> inputs;
    std::string output;
    std::string domain;
};

std::string model(std::uint64_t opset, const std::vector<Node>& nodes) {
    std::string graph;
    for (const auto& n : nodes) {
        std::string node;
        for (const auto& input : n.inputs) {
            putBytes(node, 1, input);
        }
        putBytes(node, 2, n.output);
        putBytes(node, 4, n.opType);
        if (!n.domain.empty()) {
            putBytes(node, 7, n.domain);
        }
        putBytes(graph, 1, node);
    }
    putBytes(graph, 2, "g");
    std::string opsetImport;
    putInt(opsetImport, 2, opset);
    std::string bytes;
    putInt(bytes, 1, 8);  // ir_version
    putBytes(bytes, 8, opsetImport);
    putBytes(bytes, 7, graph);
    return bytes;
}

std::size_t count(const std::string& haystack, const std::string& needle) {
    std::size_t found = 0;
    for (std::size_t pos = haystack.find(needle); pos != std::string::npos;
         pos = haystack.find(needle, pos + needle.size())) {
        ++found;
    }
    return found;
}

void testRewritesEveryPRelu() {
    const std::vector<Node> nodes = {
        {"Conv", {"input", "w0"}, "c0", ""},
        {"PRelu", {"c0", "slope0"}, "a0", ""},
        {"Conv", {"a0", "w1"}, "c1", ""},
        {"PRelu", {"c1", "slope1"}, "a1", "ai.onnx"},
        {"Conv", {"a1", "w2"}, "output", ""},
    };
    const std::string source = model(17, nodes);
    std::string reason;
    std::size_t rewritten = 0;
    const auto result = ave::rewriteOnnxActivationsForFusion(source, rewritten, reason);
    check(result.has_value(), "a model with PRelu should be rewritten: " + reason);
    check(rewritten == 2u, "both PRelu nodes should be rewritten");
    check(count(*result, "PRelu") == 0u, "no PRelu should be left");
    check(count(*result, "Conv") == 3u, "the convolutions should be untouched");
    // Each PRelu becomes Relu, Neg, Relu, Mul, Sub, and still reads its slope
    // and writes its old output name.
    for (const char* expected : {"Neg", "Mul", "Sub", "slope0", "slope1", "ave_fuse_0_pos",
                                 "ave_fuse_1_scaled"}) {
        check(result->find(expected) != std::string::npos,
              std::string("the rewritten model should mention ") + expected);
    }
    check(count(*result, "\x22\x04Relu") == 4u, "two Relu nodes per rewritten activation");

    std::string again;
    std::size_t againCount = 7;
    check(!ave::rewriteOnnxActivationsForFusion(*result, againCount, again).has_value()
              && againCount == 0u,
          "a rewritten model has nothing left to rewrite");
}

void testLeavesOtherModelsAlone() {
    std::string reason;
    std::size_t rewritten = 0;

    const std::vector<Node> plainNodes = {{"Conv", {"input", "w"}, "c", ""},
                                          {"Relu", {"c"}, "output", ""}};
    const std::string plain = model(17, plainNodes);
    check(!ave::rewriteOnnxActivationsForFusion(plain, rewritten, reason).has_value()
              && reason.find("no activations") != std::string::npos,
          "a model without PRelu should be left alone: " + reason);

    const std::vector<Node> foreignNodes = {{"PRelu", {"input", "slope"}, "output", "com.example"}};
    const std::string foreign = model(17, foreignNodes);
    check(!ave::rewriteOnnxActivationsForFusion(foreign, rewritten, reason).has_value(),
          "a PRelu from another operator set should be left alone");

    const std::vector<Node> preluNodes = {{"PRelu", {"input", "slope"}, "output", ""}};
    const std::string oldOpset = model(6, preluNodes);
    check(!ave::rewriteOnnxActivationsForFusion(oldOpset, rewritten, reason).has_value()
              && reason.find("opset") != std::string::npos,
          "opset 6 should be refused: " + reason);

    const std::string garbage = "\xff\xff\xff not a model";
    check(!ave::rewriteOnnxActivationsForFusion(garbage, rewritten, reason).has_value(),
          "garbage should be refused");
    const std::string empty;
    check(!ave::rewriteOnnxActivationsForFusion(empty, rewritten, reason).has_value(),
          "an empty file should be refused");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3) {
        std::ifstream in(argv[1], std::ios::binary);
        if (!in) {
            std::cerr << "Cannot read " << argv[1] << std::endl;
            return 2;
        }
        const std::string bytes((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
        std::string reason;
        std::size_t rewritten = 0;
        const auto result = ave::rewriteOnnxActivationsForFusion(bytes, rewritten, reason);
        if (!result.has_value()) {
            std::cerr << reason << std::endl;
            return 2;
        }
        std::ofstream out(argv[2], std::ios::binary | std::ios::trunc);
        out.write(result->data(), static_cast<std::streamsize>(result->size()));
        std::cout << "wrote " << argv[2] << " (" << rewritten << " activations rewritten)"
                  << std::endl;
        return out ? 0 : 2;
    }
    testRewritesEveryPRelu();
    testLeavesOtherModelsAlone();
    std::cout << "onnx_fusable_activations_tests passed" << std::endl;
    return 0;
}
