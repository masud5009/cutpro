#include <cutpro/core/serialization/project_collector.h>

#include <cutpro/core/serialization/project_serializer.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <set>
#include <system_error>
#include <utility>

namespace cutpro::core {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kPart = 1024 * 1024;
constexpr std::uint64_t kSpareBytes = 32ULL * 1024 * 1024; // For the project file and the folders

[[nodiscard]] fs::path fromUtf8(const std::string& text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

[[nodiscard]] std::string toUtf8(const fs::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

[[nodiscard]] const char* folderFor(ProjectFileKind kind) {
    switch (kind) {
        case ProjectFileKind::Lut: return "LUTs";
        case ProjectFileKind::Sticker:
        case ProjectFileKind::TransitionShape:
        case ProjectFileKind::Picture: return "Graphics";
        case ProjectFileKind::Cutout: return "Cutouts";
        case ProjectFileKind::Model: return "Models";
        case ProjectFileKind::Media: break;
    }
    return "Media";
}

struct Copy {
    fs::path from;
    fs::path to; // Below the new folder
    std::uint64_t bytes = 0;
    std::vector<AssetId> assets;
    bool ofProject = true; // Named in the project, unlike fonts and the picture of an animated sticker
};

struct Plan {
    std::vector<Copy> copies;
    std::uint64_t bytes = 0;
    std::vector<fs::path> missing;
};

// The picture that an animated sticker is cut from, which has to stay next to it
[[nodiscard]] fs::path sheetOf(const fs::path& sticker) {
    if (sticker.extension() != ".json") return {};
    std::ifstream in(sticker, std::ios::binary);
    const auto json = nlohmann::json::parse(in, nullptr, false);
    if (!json.is_object()) return {};
    const auto image = json.find("image");
    if (image == json.end() || !image->is_string()) return {};
    const fs::path name = fromUtf8(image->get<std::string>());
    return name == name.filename() ? sticker.parent_path() / name : fs::path{};
}

class Planner {
public:
    Plan plan;

    void add(const fs::path& from, const char* folder, std::vector<AssetId> assets, bool ofProject) {
        std::error_code ec;
        const std::uint64_t bytes = fs::is_regular_file(from, ec) ? fs::file_size(from, ec) : 0;
        if (ec || !fs::is_regular_file(from, ec)) {
            if (ofProject) plan.missing.push_back(from);
            return;
        }
        plan.copies.push_back({from, freeName(fs::path(folder), from.filename()), bytes, std::move(assets), ofProject});
        plan.bytes += bytes;
    }

    // Keeps the name, because the sticker looks for it
    void addNextTo(const fs::path& from, const fs::path& sticker) {
        std::error_code ec;
        if (!fs::is_regular_file(from, ec)) return;
        const fs::path to = sticker.parent_path() / from.filename();
        if (!taken_.insert(lower(to)).second) return;
        const std::uint64_t bytes = fs::file_size(from, ec);
        plan.copies.push_back({from, to, bytes, {}, false});
        plan.bytes += bytes;
    }

private:
    [[nodiscard]] static std::string lower(const fs::path& path) {
        std::string text = toUtf8(path.lexically_normal());
        std::transform(text.begin(), text.end(), text.begin(),
                       [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
        return text;
    }

    [[nodiscard]] fs::path freeName(const fs::path& folder, const fs::path& name) {
        fs::path to = folder / name;
        for (int n = 2; !taken_.insert(lower(to)).second; ++n) {
            fs::path other = name.stem();
            other += " (" + std::to_string(n) + ")";
            other += name.extension();
            to = folder / other;
        }
        return to;
    }

    std::set<std::string> taken_;
};

[[nodiscard]] Plan makePlan(const Project& project, const CollectChoices& choices) {
    Planner planner;
    for (const ProjectFile& file : projectFiles(project)) {
        // An animated sticker gets a folder of its own, so that its picture keeps its name
        const fs::path sheet = file.kind == ProjectFileKind::Sticker ? sheetOf(file.path) : fs::path{};
        if (sheet.empty()) {
            planner.add(file.path, folderFor(file.kind), file.assets, true);
        } else {
            const std::string own = "Graphics/Sticker " + std::to_string(planner.plan.copies.size() + 1);
            planner.add(file.path, own.c_str(), {}, true);
            planner.addNextTo(sheet, planner.plan.copies.back().to);
        }
    }
    for (const fs::path& font : choices.fonts) planner.add(font, "Fonts", {}, false);
    return std::move(planner.plan);
}

void keepOnlyUsed(Project& project) {
    for (const AssetId& id : unusedAssets(project)) project.assets.erase(id);
}

// Remembers what was written, to take exactly that away again
class Written {
public:
    ~Written() {
        if (kept_) return;
        std::error_code ec;
        for (const fs::path& file : files_) fs::remove(file, ec);
        for (auto it = folders_.rbegin(); it != folders_.rend(); ++it) fs::remove(*it, ec); // Only when empty
    }
    void keep() { kept_ = true; }
    void file(fs::path path) { files_.push_back(std::move(path)); }
    [[nodiscard]] bool folder(const fs::path& path) {
        std::error_code ec;
        if (path.empty() || fs::is_directory(path, ec)) return true;
        if (path.has_parent_path() && path.parent_path() != path && !folder(path.parent_path())) return false;
        if (!fs::create_directory(path, ec)) return false;
        folders_.push_back(path);
        return true;
    }

private:
    std::vector<fs::path> files_;
    std::vector<fs::path> folders_;
    bool kept_ = false;
};

[[nodiscard]] std::string sizeText(std::uint64_t bytes) {
    const std::uint64_t tenths = bytes / (1024 * 1024 * 1024 / 10);
    return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " GB";
}

} // namespace

std::string safeFileName(std::string name) {
    for (char& c : name) {
        if (static_cast<unsigned char>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) c = '_';
    }
    if (name.size() > 80) {
        std::size_t end = 80;
        while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0U) == 0x80U) --end;
        name.resize(end);
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
    while (!name.empty() && name.front() == ' ') name.erase(name.begin());
    if (name.empty()) return "Project";
    std::string base = name.substr(0, name.find('.'));
    std::transform(base.begin(), base.end(), base.begin(), [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; });
    const bool device = base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" ||
                        (base.size() == 4 && (base.starts_with("COM") || base.starts_with("LPT")) && base[3] >= '0' && base[3] <= '9');
    return device ? "_" + name : name;
}

fs::path freeFolder(const fs::path& parent, const std::string& name) {
    const std::string safe = safeFileName(name);
    std::error_code ec;
    for (int n = 1;; ++n) {
        fs::path folder = parent / fromUtf8(n == 1 ? safe : safe + " " + std::to_string(n));
        if (!fs::exists(folder, ec) || n == 10000) return folder;
    }
}

CollectSize measureCollection(const Project& project, const CollectChoices& choices) {
    Project copy = project;
    if (choices.onlyUsed) keepOnlyUsed(copy);
    Plan plan = makePlan(copy, choices);
    return {plan.copies.size(), plan.bytes, std::move(plan.missing)};
}

Result<CollectResult> collectProject(Project project, const CollectChoices& choices, const CollectReport& report, std::stop_token stop) {
    std::error_code ec;
    if (choices.folder.empty()) return Err(ErrorCode::InvalidArgument, "No folder was chosen");
    if (fs::exists(choices.folder, ec) && (!fs::is_directory(choices.folder, ec) || !fs::is_empty(choices.folder, ec))) {
        return Err(ErrorCode::AlreadyExists, "The folder is not empty");
    }
    if (choices.onlyUsed) keepOnlyUsed(project);
    Plan plan = makePlan(project, choices);

    Written written;
    if (!written.folder(choices.folder)) {
        return Err(ErrorCode::IoError, "The folder could not be made. Choose a place where you can save files.");
    }
    const fs::space_info space = fs::space(choices.folder, ec);
    if (!ec && space.available < plan.bytes + kSpareBytes) {
        return Err(ErrorCode::IoError, "There is not enough space: " + sizeText(plan.bytes) + " needed, " +
                                           sizeText(space.available) + " free");
    }

    CollectProgress progress;
    progress.totalBytes = plan.bytes;
    progress.files = plan.copies.size();
    std::vector<char> part(kPart);
    FileMap files;
    for (const Copy& copy : plan.copies) {
        ++progress.file;
        if (report) report(progress);
        const fs::path to = choices.folder / copy.to;
        const std::string name = toUtf8(copy.from.filename());
        const auto [sizeBefore, ticksBefore] = captureMediaFileSignature(copy.from);
        if (!written.folder(to.parent_path())) return Err(ErrorCode::IoError, "A folder could not be made");
        std::uint64_t copied = 0;
        {
            std::ifstream in(copy.from, std::ios::binary);
            if (!in.is_open()) return Err(ErrorCode::IoError, "\"" + name + "\" could not be read");
            written.file(to);
            std::ofstream out(to, std::ios::binary | std::ios::trunc);
            while (out && in) {
                if (stop.stop_requested()) return Err(ErrorCode::Cancelled, "Stopped");
                in.read(part.data(), static_cast<std::streamsize>(part.size()));
                const std::streamsize got = in.gcount();
                if (got <= 0) break;
                out.write(part.data(), got);
                copied += static_cast<std::uint64_t>(got);
                progress.doneBytes += static_cast<std::uint64_t>(got);
                if (report) report(progress);
            }
            out.close();
            if (!out) {
                return Err(ErrorCode::IoError, "\"" + name + "\" could not be written. The disk may be full, or it cannot hold files of this size.");
            }
        }
        if (copied != copy.bytes) return Err(ErrorCode::IoError, "\"" + name + "\" changed or could not be read to its end");
        fs::last_write_time(to, fs::last_write_time(copy.from, ec), ec);
        const std::int64_t ticks = captureMediaFileSignature(to).second; // Some disks store the time less exactly
        for (const AssetId& id : copy.assets) adoptFileTime(project, id, sizeBefore, ticks, &ticksBefore);
        if (copy.ofProject) files.emplace(copy.from, fs::absolute(to, ec).lexically_normal());
    }
    replaceProjectFiles(project, files);
    for (auto& [_, asset] : project.assets) asset.proxy = ProxyInfo{}; // They stay on this computer

    CollectResult result;
    result.projectFile = choices.folder / fromUtf8(safeFileName(choices.name) + ".cutpro");
    written.file(result.projectFile);
    if (auto saved = saveProjectToFile(project, result.projectFile); !saved) {
        return Err(saved.error().code, saved.error().message);
    }
    if (stop.stop_requested()) return Err(ErrorCode::Cancelled, "Stopped");
    written.keep();
    result.files = plan.copies.size();
    result.bytes = plan.bytes;
    result.missing = std::move(plan.missing);
    return result;
}

} // namespace cutpro::core
