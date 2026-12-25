#include <cutpro/ai/imaging/image_generator.h>

#include <nlohmann/json.hpp>
#include <onnxruntime_cxx_api.h>

#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <numbers>
#include <optional>

namespace cutpro::ai {

namespace fs = std::filesystem;

namespace {

// CLIP writes every byte of UTF-8 as a printable character
[[nodiscard]] std::string byteSymbol(std::uint8_t byte) {
    const auto printable = [](int b) { return (b >= 33 && b <= 126) || (b >= 161 && b <= 172) || (b >= 174 && b <= 255); };
    int code = byte;
    if (!printable(code)) {
        int n = 0;
        for (int b = 0; b < code; ++b) n += printable(b) ? 0 : 1;
        code = 256 + n;
    }
    if (code < 0x80) return std::string(1, static_cast<char>(code));
    return {static_cast<char>(0xC0 | (code >> 6)), static_cast<char>(0x80 | (code & 0x3F))};
}

// Lower case, single spaces, split into letters, single digits and runs of other signs
[[nodiscard]] std::vector<std::string> clipWords(const std::string& text) {
    std::string clean;
    for (const char c : text) {
        const bool space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
        if (space) {
            if (!clean.empty() && clean.back() != ' ') clean.push_back(' ');
        } else {
            clean.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
        }
    }
    enum class Kind { Space, Letter, Digit, Other };
    const auto kind = [](char c) {
        const auto u = static_cast<unsigned char>(c);
        if (c == ' ') return Kind::Space;
        if ((c >= 'a' && c <= 'z') || u >= 0x80U) return Kind::Letter;
        return c >= '0' && c <= '9' ? Kind::Digit : Kind::Other;
    };
    std::vector<std::string> out;
    for (std::size_t i = 0; i < clean.size();) {
        const Kind k = kind(clean[i]);
        std::size_t end = i + 1;
        if (k == Kind::Space) {
            i = end;
            continue;
        }
        if (clean[i] == '\'') { // 's, 't, 're, 've, 'm, 'll, 'd stay together
            for (const std::string_view tail : {"'s", "'t", "'re", "'ve", "'m", "'ll", "'d"}) {
                if (std::string_view(clean).substr(i).starts_with(tail)) end = i + tail.size();
            }
        }
        if (end == i + 1 && k != Kind::Digit) {
            while (end < clean.size() && kind(clean[end]) == k) ++end;
        }
        out.push_back(clean.substr(i, end - i));
        i = end;
    }
    return out;
}

// Normally distributed numbers that are the same with every compiler
class Noise {
public:
    explicit Noise(std::uint64_t seed) : state_(seed) {}
    [[nodiscard]] float next() {
        if (spare_.has_value()) {
            const float v = *spare_;
            spare_.reset();
            return v;
        }
        const double r = std::sqrt(-2.0 * std::log(1.0 - uniform()));
        const double a = 2.0 * std::numbers::pi * uniform();
        spare_ = static_cast<float>(r * std::sin(a));
        return static_cast<float>(r * std::cos(a));
    }

private:
    [[nodiscard]] double uniform() { // SplitMix64
        std::uint64_t z = (state_ += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        return static_cast<double>((z ^ (z >> 31U)) >> 11U) * 0x1.0p-53;
    }
    std::uint64_t state_;
    std::optional<float> spare_;
};

// One part of the model with its inputs by name
class Network {
public:
    [[nodiscard]] static core::Result<Network> open(const fs::path& file, ExecutionProviderPreference provider, EphemeralModelManager& manager) {
        auto lease = OnnxSessionFactory::acquireSession(file, provider, manager);
        if (!lease) return core::Err(lease.error().code, lease.error().message);
        Network n;
        n.lease_ = std::move(*lease);
        Ort::Session& s = *n.lease_.get()->session;
        Ort::AllocatorWithDefaultOptions allocator;
        for (std::size_t i = 0; i < s.GetInputCount(); ++i) {
            const Ort::TypeInfo typeInfo = s.GetInputTypeInfo(i);
            const auto info = typeInfo.GetTensorTypeAndShapeInfo();
            n.inputs_.push_back(Input{s.GetInputNameAllocated(i, allocator).get(), info.GetElementType(), info.GetShape()});
        }
        n.output_ = s.GetOutputNameAllocated(0, allocator).get();
        return n;
    }

    struct Input {
        std::string name;
        ONNXTensorElementDataType type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        std::vector<std::int64_t> shape;
    };
    [[nodiscard]] const Input* find(std::string_view name) const {
        for (const Input& i : inputs_) {
            if (i.name == name) return &i;
        }
        return nullptr;
    }

    struct Tensor {
        std::vector<std::int64_t> shape;
        std::vector<float> values;
    };
    // Values are converted to the type the model wants
    [[nodiscard]] Tensor run(std::vector<std::pair<std::string, Tensor>> given) {
        const Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::AllocatorWithDefaultOptions allocator;
        std::vector<Ort::Value> tensors;
        std::vector<const char*> names;
        for (auto& [name, t] : given) {
            const Input* input = find(name);
            if (input == nullptr) throw Ort::Exception("The input " + name + " is missing", ORT_FAIL);
            names.push_back(input->name.c_str());
            const auto fill = [&]<typename T>(auto convert) {
                Ort::Value v = Ort::Value::CreateTensor<T>(allocator, t.shape.data(), t.shape.size());
                std::transform(t.values.begin(), t.values.end(), v.GetTensorMutableData<T>(), convert);
                tensors.push_back(std::move(v));
            };
            switch (input->type) {
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
                tensors.push_back(Ort::Value::CreateTensor<float>(memory, t.values.data(), t.values.size(), t.shape.data(), t.shape.size()));
                break;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: fill.template operator()<Ort::Float16_t>([](float f) { return Ort::Float16_t(f); }); break;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: fill.template operator()<std::int64_t>([](float f) { return static_cast<std::int64_t>(f); }); break;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: fill.template operator()<std::int32_t>([](float f) { return static_cast<std::int32_t>(f); }); break;
            default: throw Ort::Exception("The input " + name + " has a type that is not supported", ORT_FAIL);
            }
        }
        const char* out = output_.c_str();
        const auto results = lease_.get()->session->Run(Ort::RunOptions{nullptr}, names.data(), tensors.data(), tensors.size(), &out, 1);
        const auto info = results[0].GetTensorTypeAndShapeInfo();
        Tensor t{info.GetShape(), std::vector<float>(info.GetElementCount())};
        if (info.GetElementType() == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
            const Ort::Float16_t* v = results[0].GetTensorData<Ort::Float16_t>();
            std::transform(v, v + t.values.size(), t.values.begin(), [](Ort::Float16_t f) { return f.ToFloat(); });
        } else if (info.GetElementType() == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
            const float* v = results[0].GetTensorData<float>();
            std::copy(v, v + t.values.size(), t.values.begin());
        } else {
            throw Ort::Exception("The output has a type that is not supported", ORT_FAIL);
        }
        return t;
    }

private:
    OnnxSessionLease lease_;
    std::vector<Input> inputs_;
    std::string output_;
};

// Share of the picture that is left after each of the 1000 noise steps
[[nodiscard]] std::vector<double> remainingSignal() {
    std::vector<double> out(1000);
    double product = 1.0;
    for (int i = 0; i < 1000; ++i) {
        const double root = std::sqrt(0.00085) + (std::sqrt(0.012) - std::sqrt(0.00085)) * i / 999.0;
        product *= 1.0 - root * root;
        out[static_cast<std::size_t>(i)] = product;
    }
    return out;
}

} // namespace

fs::path generatorModelsDirectory(const fs::path& appDataRoot) {
    return appDataRoot / "models" / "image-generation";
}

std::vector<GeneratorModel> findGeneratorModels(const fs::path& folder) {
    std::vector<GeneratorModel> out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        if (!entry.is_directory(ec)) continue;
        GeneratorModel m;
        m.folder = entry.path();
        const std::u8string name = entry.path().filename().u8string();
        m.id.assign(name.begin(), name.end());
        for (const char* part : {"tokenizer/vocab.json", "tokenizer/merges.txt", "text_encoder/model.onnx", "unet/model.onnx", "vae_decoder/model.onnx"}) {
            if (m.problem.empty() && !fs::exists(m.folder / part, ec)) m.problem = std::string(part) + " is missing";
        }
        out.push_back(std::move(m));
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    return out;
}

core::Result<ClipTokenizer> ClipTokenizer::load(const fs::path& folder) {
    ClipTokenizer t;
    std::ifstream vocab(folder / "vocab.json", std::ios::binary);
    const nlohmann::json j = nlohmann::json::parse(vocab, nullptr, false);
    if (!j.is_object()) return core::Err(core::ErrorCode::ParseError, "vocab.json is missing or damaged");
    for (const auto& [token, id] : j.items()) {
        if (!id.is_number_integer()) return core::Err(core::ErrorCode::ParseError, "vocab.json is damaged");
        t.ids_.emplace(token, id.get<std::int32_t>());
    }
    const auto start = t.ids_.find("<|startoftext|>");
    const auto end = t.ids_.find("<|endoftext|>");
    if (start == t.ids_.end() || end == t.ids_.end()) return core::Err(core::ErrorCode::ParseError, "vocab.json is not a CLIP vocabulary");
    t.start_ = start->second;
    t.end_ = end->second;
    std::ifstream merges(folder / "merges.txt", std::ios::binary);
    if (!merges) return core::Err(core::ErrorCode::NotFound, "merges.txt is missing");
    int rank = 0;
    for (std::string line; std::getline(merges, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t space = line.find(' ');
        if (line.starts_with("#version") || space == std::string::npos) continue;
        t.ranks_.emplace(std::pair{line.substr(0, space), line.substr(space + 1)}, rank++);
    }
    return t;
}

std::vector<std::int32_t> ClipTokenizer::encode(const std::string& text) const {
    std::vector<std::int32_t> out{start_};
    for (const std::string& word : clipWords(text)) {
        std::vector<std::string> parts;
        for (const char c : word) parts.push_back(byteSymbol(static_cast<std::uint8_t>(c)));
        parts.back() += "</w>";
        while (parts.size() > 1) {
            int best = std::numeric_limits<int>::max();
            std::pair<std::string, std::string> pair;
            for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
                if (const auto it = ranks_.find({parts[i], parts[i + 1]}); it != ranks_.end() && it->second < best) {
                    best = it->second;
                    pair = it->first;
                }
            }
            if (best == std::numeric_limits<int>::max()) break;
            std::vector<std::string> joined;
            for (std::size_t i = 0; i < parts.size(); ++i) {
                if (i + 1 < parts.size() && parts[i] == pair.first && parts[i + 1] == pair.second) {
                    joined.push_back(parts[i] + parts[i + 1]);
                    ++i;
                } else {
                    joined.push_back(parts[i]);
                }
            }
            parts.swap(joined);
        }
        for (const std::string& p : parts) {
            const auto it = ids_.find(p);
            out.push_back(it != ids_.end() ? it->second : end_);
        }
    }
    if (out.size() > kLength - 1) out.resize(kLength - 1);
    out.resize(kLength, end_);
    return out;
}

core::Result<Picture> generatePicture(const GeneratorModel& model, const GenerateRequest& request, EphemeralModelManager& manager,
                                      const PictureProgress& onProgress, std::stop_token stop) {
    if (!model.problem.empty()) return core::Err(core::ErrorCode::InvalidArgument, model.id + ": " + model.problem);
    if (request.prompt.find_first_not_of(" \t\r\n") == std::string::npos) {
        return core::Err(core::ErrorCode::InvalidArgument, "Describe the picture first");
    }
    for (const std::uint32_t side : {request.width, request.height}) {
        if (side < 256 || side > 1024 || side % 64 != 0) return core::Err(core::ErrorCode::InvalidArgument, "Unsupported picture size");
    }
    const auto tokenizer = ClipTokenizer::load(model.folder / "tokenizer");
    if (!tokenizer) return core::Err(tokenizer.error().code, tokenizer.error().message);
    const auto cancelled = [] { return core::Err(core::ErrorCode::Cancelled, "Generation cancelled"); };
    const auto report = [&onProgress](double v) {
        if (onProgress) onProgress(v);
    };
    using Tensor = Network::Tensor;
    try {
        Tensor meaning;
        Tensor avoided;
        {
            auto net = Network::open(model.folder / "text_encoder" / "model.onnx", ExecutionProviderPreference::ForceCpu, manager);
            if (!net) return core::Err(net.error().code, net.error().message);
            const auto encode = [&](const std::string& text) {
                Tensor ids{{1, static_cast<std::int64_t>(ClipTokenizer::kLength)}, {}};
                for (const std::int32_t id : tokenizer->encode(text)) ids.values.push_back(static_cast<float>(id));
                return net->run({{"input_ids", std::move(ids)}});
            };
            meaning = encode(request.prompt);
            avoided = encode(request.avoid);
        }
        if (stop.stop_requested()) return cancelled();
        report(0.05);

        const std::int64_t lw = request.width / 8;
        const std::int64_t lh = request.height / 8;
        Tensor latent{{1, 4, lh, lw}, std::vector<float>(static_cast<std::size_t>(4 * lh * lw))};
        Noise noise(request.seed);
        for (float& v : latent.values) v = noise.next();
        {
            auto net = Network::open(model.folder / "unet" / "model.onnx", request.provider, manager);
            if (!net) return core::Err(net.error().code, net.error().message);
            const Network::Input* condition = net->find("timestep_cond");
            const bool fast = condition != nullptr; // LCM models take the guidance as an input
            const int steps = std::clamp(request.steps > 0 ? request.steps : fast ? 4 : 20, 1, 50);
            const float guidance = request.guidance > 0.0f ? request.guidance : fast ? 8.0f : 7.5f;
            const std::vector<double> signal = remainingSignal();

            Tensor strength;
            if (fast) {
                const std::int64_t size = !condition->shape.empty() && condition->shape.back() > 0 ? condition->shape.back() : 256;
                strength.shape = {1, size};
                const auto half = static_cast<int>(size / 2);
                for (int part = 0; part < 2; ++part) {
                    for (int i = 0; i < half; ++i) {
                        const double a = (guidance - 1.0) * 1000.0 * std::exp(-std::log(10000.0) * i / (half - 1));
                        strength.values.push_back(static_cast<float>(part == 0 ? std::sin(a) : std::cos(a)));
                    }
                }
            }
            std::vector<int> times;
            for (int i = 0; i < steps; ++i) {
                // LCM picks from the 50 steps it was trained with, from the noisiest on
                times.push_back(fast ? (50 - i * 50 / steps) * 20 - 1 : (steps - 1 - i) * (1000 / steps) + 1);
            }
            const Network::Input* clock = net->find("timestep");
            for (std::size_t i = 0; i < times.size(); ++i) {
                if (stop.stop_requested()) return cancelled();
                const int t = times[i];
                const Tensor time{clock != nullptr && clock->shape.empty() ? std::vector<std::int64_t>{} : std::vector<std::int64_t>{1}, {static_cast<float>(t)}};
                const auto predict = [&](const Tensor& text) {
                    std::vector<std::pair<std::string, Tensor>> in{{"sample", latent}, {"timestep", time}, {"encoder_hidden_states", text}};
                    if (fast) in.emplace_back("timestep_cond", strength);
                    Tensor out = net->run(std::move(in));
                    if (out.values.size() != latent.values.size()) throw Ort::Exception("The noise prediction has the wrong size", ORT_FAIL);
                    return out;
                };
                Tensor eps = predict(meaning);
                if (!fast) {
                    const Tensor base = predict(avoided);
                    for (std::size_t k = 0; k < eps.values.size(); ++k) eps.values[k] = base.values[k] + guidance * (eps.values[k] - base.values[k]);
                }
                const double now = signal[static_cast<std::size_t>(t)];
                const bool last = i + 1 == times.size();
                const double next = last ? (fast ? 1.0 : signal[0]) : signal[static_cast<std::size_t>(times[i + 1])];
                const double scaled = t * 10.0;
                const double skip = fast ? 0.25 / (scaled * scaled + 0.25) : 0.0;
                const double use = fast ? scaled / std::sqrt(scaled * scaled + 0.25) : 1.0;
                for (std::size_t k = 0; k < latent.values.size(); ++k) {
                    const double e = eps.values[k];
                    const double x = latent.values[k];
                    const double clean = use * (x - std::sqrt(1.0 - now) * e) / std::sqrt(now) + skip * x;
                    const double fresh = fast ? (last ? 0.0 : static_cast<double>(noise.next())) : e;
                    latent.values[k] = static_cast<float>(std::sqrt(next) * clean + std::sqrt(1.0 - next) * fresh);
                }
                report(0.05 + 0.85 * static_cast<double>(i + 1) / static_cast<double>(times.size()));
            }
        }
        if (stop.stop_requested()) return cancelled();
        auto net = Network::open(model.folder / "vae_decoder" / "model.onnx", request.provider, manager);
        if (!net) return core::Err(net.error().code, net.error().message);
        for (float& v : latent.values) v /= 0.18215f;
        const Tensor image = net->run({{"latent_sample", latent}});
        const std::size_t n = static_cast<std::size_t>(request.width) * request.height;
        if (image.values.size() != 3 * n) return core::Err(core::ErrorCode::DecodeError, model.id + " gave a picture of another size");
        Picture out(request.width, request.height);
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t c = 0; c < 3; ++c) {
                const float v = image.values[c * n + i];
                if (!std::isfinite(v)) return core::Err(core::ErrorCode::DecodeError, model.id + " gave an unusable picture");
                out.rgba[i * 4 + c] = static_cast<std::uint8_t>(std::clamp(v * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
            }
        }
        report(1.0);
        return out;
    } catch (const Ort::Exception& e) {
        return core::Err(core::ErrorCode::DecodeError, model.id + " failed: " + e.what());
    } catch (const std::bad_alloc&) {
        return core::Err(core::ErrorCode::InternalError, "There is not enough memory for " + model.id);
    }
}

} // namespace cutpro::ai
