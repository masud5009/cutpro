#include <cutpro/ai/imaging/picture.h>

#include <array>
#include <cmath>
#include <numbers>
#include <thread>

namespace cutpro::ai {

namespace {

[[nodiscard]] std::uint8_t toByte(float v) noexcept {
    return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 255.0f) + 0.5f);
}

[[nodiscard]] std::size_t idx(int v) noexcept {
    return static_cast<std::size_t>(v);
}

// Weights of the source pixels that make up one destination pixel
struct Kernel {
    int first = 0;
    std::vector<float> weights;
};

[[nodiscard]] std::vector<Kernel> lanczosKernels(int from, int to) {
    const double ratio = static_cast<double>(from) / to;
    const double spread = std::max(1.0, ratio);
    const double reach = 3.0 * spread;
    const auto lanczos = [](double x) {
        x = std::abs(x);
        if (x < 1e-9) return 1.0;
        if (x >= 3.0) return 0.0;
        const double a = std::numbers::pi * x;
        return 3.0 * std::sin(a) * std::sin(a / 3.0) / (a * a);
    };
    std::vector<Kernel> out(idx(to));
    for (int i = 0; i < to; ++i) {
        const double center = (i + 0.5) * ratio - 0.5;
        const int first = std::max(0, static_cast<int>(std::ceil(center - reach)));
        const int last = std::min(from - 1, static_cast<int>(std::floor(center + reach)));
        Kernel k;
        k.first = first;
        double sum = 0.0;
        for (int s = first; s <= last; ++s) {
            const double w = lanczos((s - center) / spread);
            k.weights.push_back(static_cast<float>(w));
            sum += w;
        }
        for (float& w : k.weights) {
            w = static_cast<float>(w / sum);
        }
        out[idx(i)] = std::move(k);
    }
    return out;
}

} // namespace

bool Picture::hasTransparency() const noexcept {
    for (std::size_t i = 3; i < rgba.size(); i += 4) {
        if (rgba[i] != 255) return true;
    }
    return false;
}

float Plane::sample(float x, float y) const noexcept {
    const float fx = std::floor(x);
    const float fy = std::floor(y);
    const int x0 = static_cast<int>(fx);
    const int y0 = static_cast<int>(fy);
    const float tx = x - fx;
    const float ty = y - fy;
    const float top = clamped(x0, y0) * (1.0f - tx) + clamped(x0 + 1, y0) * tx;
    const float bottom = clamped(x0, y0 + 1) * (1.0f - tx) + clamped(x0 + 1, y0 + 1) * tx;
    return top * (1.0f - ty) + bottom * ty;
}

void parallelFor(int count, const std::function<void(int, int)>& work) {
    const int threads = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) / 2, 1, 6);
    if (threads == 1 || count < 2 * threads) {
        if (count > 0) work(0, count);
        return;
    }
    std::vector<std::jthread> pool;
    for (int t = 1; t < threads; ++t) {
        pool.emplace_back([&work, count, threads, t] { work(count * t / threads, count * (t + 1) / threads); });
    }
    work(0, count / threads);
}

void boxBlur(Plane& plane, int radius) {
    if (radius <= 0 || plane.v.empty()) {
        return;
    }
    const int w = plane.width;
    const int h = plane.height;
    parallelFor(h, [&](int y0, int y1) {
        std::vector<float> line(idx(w));
        for (int y = y0; y < y1; ++y) {
            float* row = &plane.at(0, y);
            double sum = 0.0;
            int n = 0;
            for (int x = 0; x <= std::min(radius, w - 1); ++x, ++n) sum += row[x];
            for (int x = 0; x < w; ++x) {
                line[idx(x)] = static_cast<float>(sum / n);
                if (x + radius + 1 < w) { sum += row[x + radius + 1]; ++n; }
                if (x - radius >= 0) { sum -= row[x - radius]; --n; }
            }
            std::copy(line.begin(), line.end(), row);
        }
    });
    // Columns side by side, so the memory is read in order
    parallelFor(w, [&](int x0, int x1) {
        const std::size_t span = idx(x1 - x0);
        std::vector<double> sum(span, 0.0);
        std::vector<float> ring(span * idx(radius + 1)); // Original values that are still needed above
        int n = 0;
        for (int y = 0; y <= std::min(radius, h - 1); ++y, ++n) {
            const float* row = &plane.at(x0, y);
            for (std::size_t i = 0; i < span; ++i) sum[i] += row[i];
        }
        for (int y = 0; y < h; ++y) {
            float* row = &plane.at(x0, y);
            float* keep = ring.data() + span * idx(y % (radius + 1));
            const float* in = y + radius + 1 < h ? &plane.at(x0, y + radius + 1) : nullptr;
            const float* gone = y - radius >= 0 ? ring.data() + span * idx((y - radius) % (radius + 1)) : nullptr;
            std::copy(row, row + span, keep);
            const double scale = 1.0 / n;
            for (std::size_t i = 0; i < span; ++i) row[i] = static_cast<float>(sum[i] * scale);
            if (in != nullptr) {
                for (std::size_t i = 0; i < span; ++i) sum[i] += in[i];
                ++n;
            }
            if (gone != nullptr) {
                for (std::size_t i = 0; i < span; ++i) sum[i] -= gone[i];
                --n;
            }
        }
    });
}

void gaussianBlur(Plane& plane, float sigma) {
    if (sigma <= 0.0f) {
        return;
    }
    // Box widths whose three passes have the variance of the gaussian
    const double ideal = std::sqrt(12.0 * sigma * sigma / 3.0 + 1.0);
    int low = static_cast<int>(ideal);
    if (low % 2 == 0) --low;
    const double m = std::round((12.0 * sigma * sigma - 3.0 * low * low - 12.0 * low - 9.0) / (-4.0 * low - 4.0));
    for (int i = 0; i < 3; ++i) {
        boxBlur(plane, ((i < m ? low : low + 2) - 1) / 2);
    }
}

Plane guidedFilter(const Plane& guide, const Plane& input, int radius, float epsilon) {
    Plane meanI = guide;
    Plane meanP = input;
    Plane a(guide.width, guide.height);
    Plane b(guide.width, guide.height);
    for (std::size_t i = 0; i < guide.v.size(); ++i) {
        a.v[i] = guide.v[i] * input.v[i];
        b.v[i] = guide.v[i] * guide.v[i];
    }
    for (Plane* p : {&meanI, &meanP, &a, &b}) boxBlur(*p, radius);
    for (std::size_t i = 0; i < guide.v.size(); ++i) {
        const float cov = a.v[i] - meanI.v[i] * meanP.v[i];
        const float var = std::max(0.0f, b.v[i] - meanI.v[i] * meanI.v[i]);
        a.v[i] = cov / (var + epsilon);
        b.v[i] = meanP.v[i] - a.v[i] * meanI.v[i];
    }
    boxBlur(a, radius);
    boxBlur(b, radius);
    for (std::size_t i = 0; i < guide.v.size(); ++i) {
        a.v[i] = a.v[i] * guide.v[i] + b.v[i];
    }
    return a;
}

Plane resizePlane(const Plane& plane, int width, int height) {
    if (width == plane.width && height == plane.height) {
        return plane;
    }
    const auto axis = [](int from, int to) {
        // Overlap of each destination pixel with the source pixels, at least one pixel wide
        const float ratio = static_cast<float>(from) / static_cast<float>(to);
        std::vector<Kernel> out(idx(to));
        for (int i = 0; i < to; ++i) {
            const float center = (static_cast<float>(i) + 0.5f) * ratio;
            const float half = std::max(ratio, 1.0f) * 0.5f;
            const float lo = std::clamp(center - half, 0.0f, static_cast<float>(from));
            const float hi = std::clamp(center + half, 0.0f, static_cast<float>(from));
            Kernel& k = out[idx(i)];
            k.first = std::min(from - 1, static_cast<int>(lo));
            float sum = 0.0f;
            for (int s = k.first; s < from && static_cast<float>(s) < hi; ++s) {
                const float w = std::min(hi, static_cast<float>(s + 1)) - std::max(lo, static_cast<float>(s));
                k.weights.push_back(std::max(w, 0.0f));
                sum += k.weights.back();
            }
            if (sum <= 0.0f) {
                k.weights.assign(1, 1.0f);
                sum = 1.0f;
            }
            for (float& w : k.weights) w /= sum;
        }
        return out;
    };
    const std::vector<Kernel> kx = axis(plane.width, width);
    const std::vector<Kernel> ky = axis(plane.height, height);
    Plane wide(width, plane.height);
    parallelFor(plane.height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const float* src = plane.v.data() + idx(y) * idx(plane.width);
            for (int x = 0; x < width; ++x) {
                const Kernel& k = kx[idx(x)];
                float sum = 0.0f;
                for (std::size_t i = 0; i < k.weights.size(); ++i) sum += k.weights[i] * src[idx(k.first) + i];
                wide.at(x, y) = sum;
            }
        }
    });
    Plane out(width, height);
    parallelFor(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const Kernel& k = ky[idx(y)];
            float* dst = &out.at(0, y);
            for (std::size_t i = 0; i < k.weights.size(); ++i) {
                const float* src = wide.v.data() + (idx(k.first) + i) * idx(width);
                for (int x = 0; x < width; ++x) dst[x] += k.weights[i] * src[x];
            }
        }
    });
    return out;
}

Picture cropPicture(const Picture& picture, const PictureRect& rect) {
    const int x0 = std::clamp(rect.x, 0, static_cast<int>(picture.width));
    const int y0 = std::clamp(rect.y, 0, static_cast<int>(picture.height));
    const int x1 = std::clamp(rect.x + rect.width, x0, static_cast<int>(picture.width));
    const int y1 = std::clamp(rect.y + rect.height, y0, static_cast<int>(picture.height));
    Picture out(static_cast<std::uint32_t>(x1 - x0), static_cast<std::uint32_t>(y1 - y0));
    for (std::uint32_t y = 0; y < out.height; ++y) {
        const std::uint8_t* src = picture.row(static_cast<std::uint32_t>(y0) + y) + idx(x0) * 4U;
        std::copy(src, src + static_cast<std::size_t>(out.width) * 4U, out.row(y));
    }
    return out;
}

Picture resizePicture(const Picture& picture, std::uint32_t width, std::uint32_t height) {
    if (width == picture.width && height == picture.height) {
        return picture;
    }
    const std::vector<Kernel> kx = lanczosKernels(static_cast<int>(picture.width), static_cast<int>(width));
    const std::vector<Kernel> ky = lanczosKernels(static_cast<int>(picture.height), static_cast<int>(height));
    Picture out(width, height);
    // Rows are widened on demand and kept while they are needed, so little memory is used
    parallelFor(static_cast<int>(height), [&](int y0, int y1) {
        const std::size_t span = static_cast<std::size_t>(width) * 4U;
        std::vector<std::vector<float>> rows(picture.height);
        std::vector<float> sum(span);
        int oldest = 0;
        for (int y = y0; y < y1; ++y) {
            const Kernel& k = ky[idx(y)];
            for (; oldest < k.first; ++oldest) {
                rows[idx(oldest)] = {};
            }
            std::fill(sum.begin(), sum.end(), 0.0f);
            for (std::size_t i = 0; i < k.weights.size(); ++i) {
                std::vector<float>& line = rows[idx(k.first) + i];
                if (line.empty()) {
                    line.resize(span);
                    const std::uint8_t* src = picture.row(static_cast<std::uint32_t>(k.first) + static_cast<std::uint32_t>(i));
                    for (std::uint32_t x = 0; x < width; ++x) {
                        const Kernel& c = kx[x];
                        std::array<float, 4> acc{};
                        for (std::size_t s = 0; s < c.weights.size(); ++s) {
                            const std::uint8_t* p = src + (idx(c.first) + s) * 4U;
                            const float a = c.weights[s] * static_cast<float>(p[3]) / 255.0f;
                            acc[0] += a * p[0];
                            acc[1] += a * p[1];
                            acc[2] += a * p[2];
                            acc[3] += a * 255.0f;
                        }
                        std::copy(acc.begin(), acc.end(), line.begin() + static_cast<std::ptrdiff_t>(x) * 4);
                    }
                }
                for (std::size_t j = 0; j < span; ++j) sum[j] += k.weights[i] * line[j];
            }
            std::uint8_t* dst = out.row(static_cast<std::uint32_t>(y));
            for (std::size_t j = 0; j < span; j += 4) {
                const float a = sum[j + 3] / 255.0f;
                const float undo = a > 1e-3f ? 1.0f / a : 0.0f;
                for (std::size_t c = 0; c < 3; ++c) dst[j + c] = toByte(sum[j + c] * undo);
                dst[j + 3] = toByte(sum[j + 3]);
            }
        }
    });
    return out;
}

Picture enlargePicture(const Picture& picture, std::uint32_t width, std::uint32_t height, std::stop_token stop) {
    Picture out = resizePicture(picture, width, height);
    if (width <= picture.width || height <= picture.height) {
        return out;
    }
    const Picture smooth = out;
    const float scaleX = static_cast<float>(picture.width) / static_cast<float>(width);
    const float scaleY = static_cast<float>(picture.height) / static_cast<float>(height);
    const int reach = std::clamp(static_cast<int>(std::lround(0.5f / std::min(scaleX, scaleY))), 1, 3);
    // Every pixel moves away from the average around it, but never beyond what the original has there
    parallelFor(static_cast<int>(height), [&](int y0, int y1) {
        for (int y = y0; y < y1 && !stop.stop_requested(); ++y) {
            std::uint8_t* dst = out.row(static_cast<std::uint32_t>(y));
            const int sy = std::clamp(static_cast<int>((static_cast<float>(y) + 0.5f) * scaleY - 0.5f), 0, static_cast<int>(picture.height) - 1);
            const int sy1 = std::min(sy + 1, static_cast<int>(picture.height) - 1);
            const std::uint8_t* above = smooth.row(static_cast<std::uint32_t>(std::max(0, y - reach)));
            const std::uint8_t* here = smooth.row(static_cast<std::uint32_t>(y));
            const std::uint8_t* below = smooth.row(static_cast<std::uint32_t>(std::min(static_cast<int>(height) - 1, y + reach)));
            const std::uint8_t* src0 = picture.row(static_cast<std::uint32_t>(sy));
            const std::uint8_t* src1 = picture.row(static_cast<std::uint32_t>(sy1));
            for (int x = 0; x < static_cast<int>(width); ++x) {
                const std::size_t l = idx(std::max(0, x - reach)) * 4U;
                const std::size_t m = idx(x) * 4U;
                const std::size_t r = idx(std::min(static_cast<int>(width) - 1, x + reach)) * 4U;
                const int sx = std::clamp(static_cast<int>((static_cast<float>(x) + 0.5f) * scaleX - 0.5f), 0, static_cast<int>(picture.width) - 1);
                const std::size_t s0 = idx(sx) * 4U;
                const std::size_t s1 = idx(std::min(sx + 1, static_cast<int>(picture.width) - 1)) * 4U;
                for (std::size_t c = 0; c < 3; ++c) {
                    const float value = here[m + c];
                    const float around = (static_cast<float>(above[m + c]) + below[m + c] + here[l + c] + here[r + c]) * 0.25f;
                    const auto [lo, hi] = std::minmax({src0[s0 + c], src0[s1 + c], src1[s0 + c], src1[s1 + c]});
                    dst[m + c] = toByte(std::clamp(value + 1.1f * (value - around), static_cast<float>(std::min<int>(lo, here[m + c])),
                                                   static_cast<float>(std::max<int>(hi, here[m + c]))));
                }
            }
        }
    });
    return out;
}

Plane lumaPlane(const Picture& picture) {
    Plane out(static_cast<int>(picture.width), static_cast<int>(picture.height));
    for (std::size_t i = 0; i < out.v.size(); ++i) {
        const std::uint8_t* p = picture.rgba.data() + i * 4U;
        out.v[i] = (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) / 255.0f;
    }
    return out;
}

core::Result<void> checkPicture(const Picture& picture) {
    if (picture.empty() || picture.rgba.size() != static_cast<std::size_t>(picture.width) * picture.height * 4U) {
        return core::Err(core::ErrorCode::InvalidArgument, "The picture is empty");
    }
    if (static_cast<std::uint64_t>(picture.width) * picture.height > Picture::kMaxPixels) {
        return core::Err(core::ErrorCode::OutOfRange, "The picture is larger than 64 megapixels");
    }
    return core::Result<void>::ok();
}

} // namespace cutpro::ai
