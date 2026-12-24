#pragma once

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cutpro::ai::test {

// Minimal dependency-free Protobuf wire encoder generating a valid ~140-byte ONNX (`ir_version = 7`,
// `opset = 11`) `1x1 Conv` portrait-luma matting graph (`input: float[1, 3, "H", "W"]` ->
// `output: float[1, 1, "H", "W"]`, weights = `[1/3, 1/3, 1/3]`).
// Executes natively on both `DmlExecutionProvider` (DirectML GPU) and `CPUExecutionProvider` with
// zero external model downloads!
class TinyProtoWriter {
public:
    void writeVarint(std::uint64_t v) {
        while (v >= 0x80U) {
            bytes_.push_back(static_cast<std::uint8_t>((v & 0x7FU) | 0x80U));
            v >>= 7U;
        }
        bytes_.push_back(static_cast<std::uint8_t>(v));
    }

    void writeTag(std::uint32_t fieldNumber, std::uint32_t wireType) {
        writeVarint((static_cast<std::uint64_t>(fieldNumber) << 3U) | wireType);
    }

    void writeVarintField(std::uint32_t fieldNumber, std::uint64_t v) {
        writeTag(fieldNumber, 0U);
        writeVarint(v);
    }

    void writeBytesField(std::uint32_t fieldNumber, const void* data, std::size_t len) {
        writeTag(fieldNumber, 2U);
        writeVarint(len);
        const auto* p = static_cast<const std::uint8_t*>(data);
        bytes_.insert(bytes_.end(), p, p + len);
    }

    void writeRawByte(std::uint8_t b) { bytes_.push_back(b); }

    void writeStringField(std::uint32_t fieldNumber, std::string_view s) {
        writeBytesField(fieldNumber, s.data(), s.size());
    }

    void writeSubMessage(std::uint32_t fieldNumber, const TinyProtoWriter& sub) {
        writeBytesField(fieldNumber, sub.bytes_.data(), sub.bytes_.size());
    }

    [[nodiscard]] const std::vector<std::uint8_t>& bytes() const noexcept { return bytes_; }

private:
    std::vector<std::uint8_t> bytes_;
};

[[nodiscard]] inline TinyProtoWriter makeDimValue(std::uint64_t dimVal) {
    TinyProtoWriter w;
    w.writeVarintField(1, dimVal); // TensorShapeProto.Dimension.dim_value = 1
    return w;
}

[[nodiscard]] inline TinyProtoWriter makeDimParam(std::string_view sym) {
    TinyProtoWriter w;
    w.writeStringField(2, sym); // TensorShapeProto.Dimension.dim_param = 2
    return w;
}

[[nodiscard]] inline TinyProtoWriter makeNchwFloatValueInfo(std::string_view name,
                                                            std::uint64_t channels) {
    TinyProtoWriter shape;
    shape.writeSubMessage(1, makeDimValue(1));
    shape.writeSubMessage(1, makeDimValue(channels));
    shape.writeSubMessage(1, makeDimParam("H"));
    shape.writeSubMessage(1, makeDimParam("W"));

    TinyProtoWriter tensorType;
    tensorType.writeVarintField(1, 1); // TensorProto.DataType.FLOAT = 1
    tensorType.writeSubMessage(2, shape);

    TinyProtoWriter typeProto;
    typeProto.writeSubMessage(1, tensorType); // TypeProto.tensor_type = 1

    TinyProtoWriter vi;
    vi.writeStringField(1, name);
    vi.writeSubMessage(2, typeProto);
    return vi;
}

// A graph of a few nodes, for models with several inputs.
struct TinyTensorInfo {
    std::string name;
    int type = 1; // 1 = float, 6 = int32, 7 = int64
    std::vector<int> dims; // -1: any size
};

struct TinyConstant {
    std::string name;
    std::vector<int> dims;
    std::vector<float> values;
};

struct TinyNode {
    std::string op;
    std::vector<std::string> inputs;
    std::string output;
    std::vector<std::pair<std::string, std::vector<int>>> attributes; // One value: an integer; more: a list
    bool listAttributes = false; // Write single values as lists, too
};

[[nodiscard]] inline bool writeTinyGraph(const std::filesystem::path& path,
                                         const std::vector<TinyTensorInfo>& inputs,
                                         const TinyTensorInfo& output,
                                         const std::vector<TinyConstant>& constants,
                                         const std::vector<TinyNode>& nodes) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    const auto info = [](const TinyTensorInfo& t) {
        TinyProtoWriter shape;
        for (std::size_t i = 0; i < t.dims.size(); ++i) {
            shape.writeSubMessage(1, t.dims[i] < 0 ? makeDimParam(t.name + std::to_string(i))
                                                   : makeDimValue(static_cast<std::uint64_t>(t.dims[i])));
        }
        TinyProtoWriter tensorType;
        tensorType.writeVarintField(1, static_cast<std::uint64_t>(t.type));
        tensorType.writeSubMessage(2, shape);
        TinyProtoWriter type;
        type.writeSubMessage(1, tensorType);
        TinyProtoWriter out;
        out.writeStringField(1, t.name);
        out.writeSubMessage(2, type);
        return out;
    };
    TinyProtoWriter graph;
    for (const TinyNode& n : nodes) {
        TinyProtoWriter node;
        for (const std::string& in : n.inputs) node.writeStringField(1, in);
        node.writeStringField(2, n.output);
        node.writeStringField(4, n.op);
        for (const auto& [name, values] : n.attributes) {
            TinyProtoWriter a;
            a.writeStringField(1, name);
            const bool list = values.size() != 1 || n.listAttributes;
            for (const int v : values) a.writeVarintField(list ? 8 : 3, static_cast<std::uint64_t>(v));
            a.writeVarintField(20, list ? 7 : 2);
            node.writeSubMessage(5, a);
        }
        graph.writeSubMessage(1, node);
    }
    graph.writeStringField(2, "cutpro_tiny_graph");
    for (const TinyConstant& c : constants) {
        TinyProtoWriter t;
        for (const int d : c.dims) t.writeVarintField(1, static_cast<std::uint64_t>(d));
        t.writeVarintField(2, 1);
        t.writeStringField(8, c.name);
        t.writeBytesField(9, c.values.data(), c.values.size() * sizeof(float));
        graph.writeSubMessage(5, t);
    }
    for (const TinyTensorInfo& t : inputs) graph.writeSubMessage(11, info(t));
    graph.writeSubMessage(12, info(output));
    TinyProtoWriter opset;
    opset.writeStringField(1, "");
    opset.writeVarintField(2, 11);
    TinyProtoWriter model;
    model.writeVarintField(1, 7);
    model.writeStringField(2, "cutpro_test");
    model.writeSubMessage(7, graph);
    model.writeSubMessage(8, opset);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(model.bytes().data()), static_cast<std::streamsize>(model.bytes().size()));
    return out.good();
}

[[nodiscard]] inline bool writeTinyLumaConvOnnxModel(const std::filesystem::path& path) {
    std::error_code ec;
    if (const auto parent = path.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }

    // 1x1 Conv weight tensor `conv_w`: shape [1, 3, 1, 1], float32 [1/3, 1/3, 1/3]
    TinyProtoWriter weightTensor;
    weightTensor.writeVarintField(1, 1); // dims: [1, 3, 1, 1]
    weightTensor.writeVarintField(1, 3);
    weightTensor.writeVarintField(1, 1);
    weightTensor.writeVarintField(1, 1);
    weightTensor.writeVarintField(2, 1); // data_type = FLOAT (1)
    weightTensor.writeStringField(8, "conv_w");
    const float wVals[3] = {1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f};
    weightTensor.writeBytesField(9, wVals, sizeof(wVals)); // raw_data = 9

    // NodeProto: Conv(rgb_in, conv_w) -> alpha_out (zero attributes needed for 1x1 Conv!)
    TinyProtoWriter convNode;
    convNode.writeStringField(1, "rgb_in");
    convNode.writeStringField(1, "conv_w");
    convNode.writeStringField(2, "alpha_out");
    convNode.writeStringField(3, "luma_conv_1x1");
    convNode.writeStringField(4, "Conv");

    // GraphProto
    TinyProtoWriter graph;
    graph.writeSubMessage(1, convNode);
    graph.writeStringField(2, "cutpro_tiny_matting");
    graph.writeSubMessage(5, weightTensor); // initializer = 5
    graph.writeSubMessage(11, makeNchwFloatValueInfo("rgb_in", 3));
    graph.writeSubMessage(12, makeNchwFloatValueInfo("alpha_out", 1));

    // OperatorSetIdProto (default ONNX domain "", version 11)
    TinyProtoWriter opset;
    opset.writeStringField(1, "");
    opset.writeVarintField(2, 11);

    // ModelProto (`ir_version = 7`)
    TinyProtoWriter model;
    model.writeVarintField(1, 7);
    model.writeStringField(2, "cutpro_test");
    model.writeSubMessage(7, graph);
    model.writeSubMessage(8, opset);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out.write(reinterpret_cast<const char*>(model.bytes().data()),
              static_cast<std::streamsize>(model.bytes().size()));
    return out.good();
}

} // namespace cutpro::ai::test
