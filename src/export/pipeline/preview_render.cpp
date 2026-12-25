#include <cutpro/export/pipeline/preview_render.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <system_error>
#include <utility>

namespace cutpro::export_engine {

namespace {

constexpr std::string_view kPrefix = "render_";
constexpr double kLongSide = 1920.0;
constexpr double kShortSide = 1088.0;

// `render_<first>_<count>_<fingerprint>.mp4`
[[nodiscard]] std::string nameOf(const core::FrameSpan& span, const std::string& fingerprint) {
    return std::string(kPrefix) + std::to_string(span.first) + "_" + std::to_string(span.count) + "_" + fingerprint +
           ".mp4";
}

[[nodiscard]] std::string plainName(const std::filesystem::path& file) {
    const std::u8string u8 = file.filename().u8string();
    return std::string(u8.begin(), u8.end());
}

[[nodiscard]] std::optional<PreviewRender> parseName(const std::string& name) {
    PreviewRender out;
    if (!name.starts_with(kPrefix)) {
        return std::nullopt;
    }
    const char* at = name.data() + kPrefix.size();
    const char* end = name.data() + name.size();
    const auto first = std::from_chars(at, end, out.span.first);
    if (first.ec != std::errc{} || first.ptr == end || *first.ptr != '_') {
        return std::nullopt;
    }
    const auto count = std::from_chars(first.ptr + 1, end, out.span.count);
    if (count.ec != std::errc{} || count.ptr == end || *count.ptr != '_' || out.span.first < 0 || out.span.count <= 0) {
        return std::nullopt;
    }
    const std::string_view rest(count.ptr + 1, static_cast<std::size_t>(end - count.ptr - 1));
    if (rest.size() != 20 || !rest.ends_with(".mp4")) {
        return std::nullopt;
    }
    out.fingerprint = rest.substr(0, 16);
    return out;
}

} // namespace

PreviewRenderStore::PreviewRenderStore(std::filesystem::path folder, std::uint64_t maxBytes)
    : folder_(std::move(folder)), maxBytes_(maxBytes) {}

void PreviewRenderStore::scan() {
    struct Found {
        PreviewRender render;
        std::filesystem::file_time_type written;
    };
    std::vector<Found> found;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder_, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileError;
        const std::string name = plainName(it->path());
        if (!name.starts_with(kPrefix) || !it->is_regular_file(fileError)) {
            continue; // Not one of ours
        }
        auto render = parseName(name);
        const std::uint64_t bytes = it->file_size(fileError);
        if (!render.has_value() || fileError || bytes == 0) {
            std::filesystem::remove(it->path(), fileError);
            continue;
        }
        render->file = it->path();
        render->bytes = bytes;
        found.push_back({std::move(*render), it->last_write_time(fileError)});
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.written < b.written; });
    const std::scoped_lock lock(mutex_);
    renders_.clear();
    for (Found& f : found) {
        renders_.push_back(std::move(f.render));
    }
    makeRoomLocked();
}

std::vector<PreviewRender> PreviewRenderStore::all() const {
    const std::scoped_lock lock(mutex_);
    return renders_;
}

std::filesystem::path PreviewRenderStore::fileFor(const core::FrameSpan& span, const std::string& fingerprint) const {
    return folder_ / nameOf(span, fingerprint);
}

bool PreviewRenderStore::has(const core::FrameSpan& span, const std::string& fingerprint) const {
    const std::scoped_lock lock(mutex_);
    return std::any_of(renders_.begin(), renders_.end(), [&](const PreviewRender& r) {
        return r.span == span && r.fingerprint == fingerprint;
    });
}

void PreviewRenderStore::add(PreviewRender render) {
    const std::scoped_lock lock(mutex_);
    std::erase_if(renders_, [&](const PreviewRender& r) { return r.file == render.file; });
    renders_.push_back(std::move(render));
    makeRoomLocked();
}

void PreviewRenderStore::makeRoomLocked() {
    std::uint64_t used = 0;
    for (const PreviewRender& r : renders_) {
        used += r.bytes;
    }
    for (auto it = renders_.begin(); used > maxBytes_ && it != renders_.end();) {
        std::error_code ec;
        std::filesystem::remove(it->file, ec);
        if (ec) {
            ++it; // Being read right now
            continue;
        }
        used -= it->bytes;
        it = renders_.erase(it);
    }
}

void PreviewRenderStore::clear() {
    const std::scoped_lock lock(mutex_);
    std::erase_if(renders_, [](const PreviewRender& r) {
        std::error_code ec;
        std::filesystem::remove(r.file, ec);
        return !ec;
    });
}

std::uint64_t PreviewRenderStore::usedBytes() const {
    const std::scoped_lock lock(mutex_);
    std::uint64_t used = 0;
    for (const PreviewRender& r : renders_) {
        used += r.bytes;
    }
    return used;
}

core::Result<PreviewRender> renderPreview(const core::SequenceSnapshot& sequence, const core::FrameSpan& span,
                                          const std::string& fingerprint, const std::filesystem::path& file,
                                          const ExportProgressCallback& onProgress, std::stop_token stop, bool fromProxies) {
    const core::Rational fps = sequence.frameRate();
    if (span.count <= 0 || fps.num <= 0 || sequence.width() == 0 || sequence.height() == 0) {
        return core::Err(core::ErrorCode::InvalidArgument, "There is nothing to render");
    }
    const auto w = static_cast<double>(sequence.width());
    const auto h = static_cast<double>(sequence.height());
    const double scale = std::min({1.0, kLongSide / std::max(w, h), kShortSide / std::min(w, h)});
    const auto even = [](double v) { return std::max<std::uint32_t>(2U, static_cast<std::uint32_t>(std::llround(v / 2.0)) * 2U); };

    ExportSettings settings;
    settings.outputPath = file;
    settings.exportRange = core::TimeRange{core::RationalTime{span.first, fps}, core::RationalTime{span.count, fps}};
    settings.width = even(w * scale);
    settings.height = even(h * scale);
    settings.frameRate = fps;
    settings.forPreview = true;
    settings.previewFromProxies = fromProxies;
    if (file.parent_path().filename() == "renders") {
        settings.appDataRoot = file.parent_path().parent_path();
    }
    settings.includeAudio = false;
    settings.audioCodec = AudioCodecPreference::None;
    settings.gopSize = 15; // Quick to jump into
    settings.fastStart = false;
    settings.colorSpace = core::ColorSpace::bt709Limited();
    settings.videoBitrateBps = static_cast<std::uint64_t>(
        std::clamp(0.25 * settings.width * settings.height * fps.toDouble(), 2'000'000.0, 40'000'000.0));

    auto result = ExportSession::run(sequence, settings, onProgress, stop);
    if (!result) {
        return core::Err(result.error().code, result.error().message);
    }
    return PreviewRender{span, fingerprint, file, result->fileBytes};
}

std::vector<core::FrameSpan> piecesToRender(const std::vector<core::FrameSpan>& spans, std::vector<core::FrameSpan> done,
                                            std::int64_t maxCount) {
    std::sort(done.begin(), done.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<core::FrameSpan> out;
    const auto add = [&](std::int64_t from, std::int64_t to) {
        for (; from < to; from += maxCount) {
            out.push_back({from, std::min(maxCount, to - from)});
        }
    };
    for (const core::FrameSpan& span : spans) {
        std::int64_t at = span.first;
        for (const core::FrameSpan& d : done) {
            if (d.end() <= at || d.first >= span.end()) {
                continue;
            }
            add(at, d.first);
            at = std::max(at, d.end());
        }
        add(at, span.end());
    }
    return out;
}

} // namespace cutpro::export_engine
