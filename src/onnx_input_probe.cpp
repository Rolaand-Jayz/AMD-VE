#include "ave/onnx_input_probe.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <tuple>

namespace ave {

namespace {

// Minimal protobuf wire-format reader: enough to walk ModelProto → graph →
// input / initializer without generated code.
class Reader {
  public:
    Reader(const char* data, std::size_t size) : p_(data), end_(data + size) {}

    bool atEnd() const { return p_ >= end_; }

    bool varint(std::uint64_t& out) {
        out = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (p_ >= end_) return false;
            const auto byte = static_cast<std::uint8_t>(*p_++);
            out |= static_cast<std::uint64_t>(byte & 0x7Fu) << shift;
            if ((byte & 0x80u) == 0) return true;
        }
        return false;
    }

    // Reads a field key; wire type in `wire`.
    bool key(std::uint32_t& field, std::uint32_t& wire) {
        std::uint64_t k = 0;
        if (!varint(k)) return false;
        field = static_cast<std::uint32_t>(k >> 3);
        wire = static_cast<std::uint32_t>(k & 7u);
        return field != 0;
    }

    bool bytes(std::string_view& out) {
        std::uint64_t len = 0;
        if (!varint(len)) return false;
        if (len > static_cast<std::uint64_t>(end_ - p_)) return false;
        out = std::string_view(p_, static_cast<std::size_t>(len));
        p_ += len;
        return true;
    }

    bool skip(std::uint32_t wire) {
        std::uint64_t v = 0;
        std::string_view sv;
        switch (wire) {
            case 0: return varint(v);
            case 1: if (end_ - p_ < 8) return false; p_ += 8; return true;
            case 2: return bytes(sv);
            case 5: if (end_ - p_ < 4) return false; p_ += 4; return true;
            default: return false;  // groups (3/4) are not used by ONNX
        }
    }

  private:
    const char* p_;
    const char* end_;
};

Reader sub(std::string_view sv) { return Reader(sv.data(), sv.size()); }

struct ValueInfo {
    std::string name;
    std::vector<std::string> dimNames;
    std::vector<std::int64_t> dimValues;
    bool hasShape = false;
};

bool parseDimension(std::string_view sv, std::string& name, std::int64_t& value) {
    Reader r = sub(sv);
    while (!r.atEnd()) {
        std::uint32_t f = 0, w = 0;
        if (!r.key(f, w)) return false;
        if (f == 1 && w == 0) {
            std::uint64_t v = 0;
            if (!r.varint(v)) return false;
            value = static_cast<std::int64_t>(v);
        } else if (f == 2 && w == 2) {
            std::string_view s;
            if (!r.bytes(s)) return false;
            name.assign(s);
        } else if (!r.skip(w)) {
            return false;
        }
    }
    return true;
}

bool parseShape(std::string_view sv, ValueInfo& vi) {
    Reader r = sub(sv);
    while (!r.atEnd()) {
        std::uint32_t f = 0, w = 0;
        if (!r.key(f, w)) return false;
        if (f == 1 && w == 2) {
            std::string_view d;
            if (!r.bytes(d)) return false;
            std::string name;
            std::int64_t value = 0;
            if (!parseDimension(d, name, value)) return false;
            vi.dimNames.push_back(std::move(name));
            vi.dimValues.push_back(value);
        } else if (!r.skip(w)) {
            return false;
        }
    }
    vi.hasShape = true;
    return true;
}

// TypeProto → tensor_type(1) → shape(2)
bool parseType(std::string_view sv, ValueInfo& vi) {
    Reader r = sub(sv);
    while (!r.atEnd()) {
        std::uint32_t f = 0, w = 0;
        if (!r.key(f, w)) return false;
        if (f == 1 && w == 2) {
            std::string_view tensor;
            if (!r.bytes(tensor)) return false;
            Reader t = sub(tensor);
            while (!t.atEnd()) {
                std::uint32_t tf = 0, tw = 0;
                if (!t.key(tf, tw)) return false;
                if (tf == 2 && tw == 2) {
                    std::string_view shape;
                    if (!t.bytes(shape) || !parseShape(shape, vi)) return false;
                } else if (!t.skip(tw)) {
                    return false;
                }
            }
        } else if (!r.skip(w)) {
            return false;
        }
    }
    return true;
}

bool parseValueInfo(std::string_view sv, ValueInfo& vi) {
    Reader r = sub(sv);
    while (!r.atEnd()) {
        std::uint32_t f = 0, w = 0;
        if (!r.key(f, w)) return false;
        std::string_view s;
        if (f == 1 && w == 2) {
            if (!r.bytes(s)) return false;
            vi.name.assign(s);
        } else if (f == 2 && w == 2) {
            if (!r.bytes(s) || !parseType(s, vi)) return false;
        } else if (!r.skip(w)) {
            return false;
        }
    }
    return true;
}

// TensorProto.name is field 8.
bool parseInitializerName(std::string_view sv, std::string& name) {
    Reader r = sub(sv);
    while (!r.atEnd()) {
        std::uint32_t f = 0, w = 0;
        if (!r.key(f, w)) return false;
        if (f == 8 && w == 2) {
            std::string_view s;
            if (!r.bytes(s)) return false;
            name.assign(s);
            return true;
        }
        if (!r.skip(w)) return false;
    }
    return true;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool isWidthName(const std::string& n) {
    static const std::set<std::string> names = {"width", "w", "x", "cols", "in_width", "image_width"};
    return names.count(lower(n)) > 0;
}

bool isHeightName(const std::string& n) {
    static const std::set<std::string> names = {"height", "h", "y", "rows", "in_height", "image_height"};
    return names.count(lower(n)) > 0;
}

}  // namespace

bool OnnxImageInput::spatialAxisNamesSwapped() const {
    if (dimNames.size() != 4) return false;
    const std::size_t hAxis = nchw ? 2 : 1;
    const std::size_t wAxis = nchw ? 3 : 2;
    return isWidthName(dimNames[hAxis]) || isHeightName(dimNames[wAxis]);
}

bool OnnxImageInput::spatialAxesDynamic() const {
    if (dimValues.size() != 4) return false;
    const std::size_t hAxis = nchw ? 2 : 1;
    const std::size_t wAxis = nchw ? 3 : 2;
    return dimValues[hAxis] <= 0 && dimValues[wAxis] <= 0;
}

std::vector<std::string> OnnxImageInput::driverInputDim(int width, int height, int batch) const {
    // A fixed batch axis keeps its own size.
    if (!dimValues.empty() && dimValues[0] > 0) batch = static_cast<int>(dimValues[0]);
    std::vector<std::string> out = {"@" + name, std::to_string(batch)};
    if (nchw) {
        out.insert(out.end(), {"3", std::to_string(height), std::to_string(width)});
    } else {
        out.insert(out.end(), {std::to_string(height), std::to_string(width), "3"});
    }
    return out;
}

std::optional<OnnxImageInput> parseOnnxImageInput(const std::string& bytes, std::string& error) {
    Reader model(bytes.data(), bytes.size());
    std::string_view graph;
    bool haveGraph = false;
    while (!model.atEnd()) {
        std::uint32_t f = 0, w = 0;
        if (!model.key(f, w)) {
            error = "Malformed ONNX model header.";
            return std::nullopt;
        }
        if (f == 7 && w == 2) {
            if (!model.bytes(graph)) {
                error = "Malformed ONNX graph.";
                return std::nullopt;
            }
            haveGraph = true;
        } else if (!model.skip(w)) {
            error = "Malformed ONNX model field.";
            return std::nullopt;
        }
    }
    if (!haveGraph) {
        error = "ONNX model has no graph.";
        return std::nullopt;
    }

    std::vector<ValueInfo> inputs;
    std::set<std::string> initializers;
    Reader g = sub(graph);
    while (!g.atEnd()) {
        std::uint32_t f = 0, w = 0;
        if (!g.key(f, w)) {
            error = "Malformed ONNX graph field.";
            return std::nullopt;
        }
        std::string_view s;
        if (f == 11 && w == 2) {
            ValueInfo vi;
            if (!g.bytes(s) || !parseValueInfo(s, vi)) {
                error = "Malformed ONNX graph input.";
                return std::nullopt;
            }
            inputs.push_back(std::move(vi));
        } else if (f == 5 && w == 2) {
            std::string name;
            if (!g.bytes(s) || !parseInitializerName(s, name)) {
                error = "Malformed ONNX initializer.";
                return std::nullopt;
            }
            initializers.insert(std::move(name));
        } else if (!g.skip(w)) {
            error = "Malformed ONNX graph field.";
            return std::nullopt;
        }
    }

    std::vector<const ValueInfo*> real;
    for (const auto& vi : inputs) {
        if (initializers.count(vi.name) == 0) real.push_back(&vi);
    }
    // One rank-4 image input, plus any number of small fixed-shape control
    // inputs (strength dials such as a [1] "denoise_strength" tensor).
    const ValueInfo* image = nullptr;
    std::size_t imageCount = 0;
    for (const ValueInfo* vi : real) {
        if (vi->hasShape && vi->dimValues.size() == 4) {
            image = vi;
            ++imageCount;
            continue;
        }
        const bool fixedShape = vi->hasShape &&
            std::all_of(vi->dimValues.begin(), vi->dimValues.end(),
                        [](std::int64_t d) { return d > 0; });
        if (!fixedShape) {
            error = "Model input '" + vi->name + "' is neither a rank-4 image nor a fixed-shape control input.";
            return std::nullopt;
        }
    }
    if (imageCount != 1) {
        error = "Model has " + std::to_string(imageCount) + " rank-4 graph inputs; expected one image input.";
        return std::nullopt;
    }
    const ValueInfo& in = *image;
    OnnxImageInput out;
    out.name = in.name;
    out.dimNames = in.dimNames;
    out.dimValues = in.dimValues;
    if (in.dimValues[1] == 3) {
        out.nchw = true;
    } else if (in.dimValues[3] == 3) {
        out.nchw = false;
    } else {
        error = "Image input '" + in.name + "' has no fixed 3-channel axis.";
        return std::nullopt;
    }
    return out;
}

std::optional<OnnxImageInput> probeOnnxImageInput(const std::string& path, std::string& error) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) {
        error = "Cannot read '" + path + "': " + ec.message();
        return std::nullopt;
    }
    const auto mtime = fs::last_write_time(path, ec).time_since_epoch().count();

    using Key = std::tuple<std::string, std::uintmax_t, long long>;
    struct Entry {
        std::optional<OnnxImageInput> value;
        std::string error;
    };
    static std::mutex mutex;
    static std::map<Key, Entry> cache;
    const Key key{path, size, static_cast<long long>(mtime)};
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (const auto it = cache.find(key); it != cache.end()) {
            error = it->second.error;
            return it->second.value;
        }
    }

    std::ifstream in(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) {
        error = "Cannot read '" + path + "'.";
        return std::nullopt;
    }
    Entry entry;
    entry.value = parseOnnxImageInput(bytes, entry.error);
    std::lock_guard<std::mutex> lock(mutex);
    cache[key] = entry;
    error = entry.error;
    return entry.value;
}

}  // namespace ave
