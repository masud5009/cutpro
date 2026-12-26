#include <cutpro/ai/runtime/app_data_path.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace cutpro::ai {

namespace {

[[nodiscard]] std::filesystem::path detectWindowsLocalAppData() {
#if defined(_WIN32)
    wchar_t* rawBuf = nullptr;
    std::size_t len = 0;
    if (_wdupenv_s(&rawBuf, &len, L"LOCALAPPDATA") == 0 && rawBuf != nullptr) {
        std::unique_ptr<wchar_t, decltype(&std::free)> buf(rawBuf, &std::free);
        if (buf.get()[0] != L'\0') {
            return std::filesystem::path(buf.get());
        }
    } else if (rawBuf != nullptr) {
        std::free(rawBuf);
    }
#endif
    return {};
}

[[nodiscard]] std::filesystem::path normalizeForCompare(const std::filesystem::path& p) {
    std::error_code ec;
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(p, ec);
    if (!ec && !canonical.empty()) {
        return canonical;
    }
    return p.lexically_normal();
}

[[nodiscard]] bool isSameOrSubpath(const std::filesystem::path& candidate,
                                   const std::filesystem::path& base) {
    const std::filesystem::path normCandidate = normalizeForCompare(candidate);
    const std::filesystem::path normBase = normalizeForCompare(base);
    if (normBase.empty()) {
        return false;
    }
    auto baseIt = normBase.begin();
    auto candIt = normCandidate.begin();
    for (; baseIt != normBase.end(); ++baseIt, ++candIt) {
        if (candIt == normCandidate.end() || *candIt != *baseIt) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool moveFileWithoutOverwrite(const std::filesystem::path& src,
                                            const std::filesystem::path& dst) {
    std::error_code ec;
    std::filesystem::create_directories(dst.parent_path(), ec);
    if (ec) {
        return false;
    }

    if (std::filesystem::exists(dst, ec) || ec) {
        return false;
    }

    // Fast atomic path when source and destination share a volume (typical on NTFS).
    std::filesystem::rename(src, dst, ec);
    if (!ec) {
        return true;
    }

    // Cross-volume or transient rename fallback: copy to sibling temp file, verify byte size,
    // double-check destination still does not exist, rename temp -> dst, then remove source.
    static std::atomic<std::uint64_t> sTmpSeq{1};
    const std::uint64_t seq = sTmpSeq.fetch_add(1, std::memory_order_relaxed);
    std::filesystem::path tmpDst = dst;
    tmpDst += ".cutpro_migrate_" + std::to_string(seq) + ".tmp";

    std::error_code srcSizeEc;
    const std::uintmax_t srcSize = std::filesystem::file_size(src, srcSizeEc);
    if (srcSizeEc) {
        return false;
    }

    ec.clear();
    const bool copied =
        std::filesystem::copy_file(src, tmpDst, std::filesystem::copy_options::overwrite_existing, ec);
    if (!copied || ec) {
        std::error_code rmEc;
        std::filesystem::remove(tmpDst, rmEc);
        return false;
    }

    std::error_code tmpSizeEc;
    const std::uintmax_t tmpSize = std::filesystem::file_size(tmpDst, tmpSizeEc);
    if (tmpSizeEc || tmpSize != srcSize) {
        std::error_code rmEc;
        std::filesystem::remove(tmpDst, rmEc);
        return false;
    }

    std::error_code existsEc;
    if (std::filesystem::exists(dst, existsEc) || existsEc) {
        std::error_code rmEc;
        std::filesystem::remove(tmpDst, rmEc);
        return false;
    }

    ec.clear();
    std::filesystem::rename(tmpDst, dst, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(tmpDst, rmEc);
        return false;
    }

    std::error_code rmSrcEc;
    std::filesystem::remove(src, rmSrcEc);
    return true;
}

} // namespace

std::filesystem::path defaultAppDataRoot() {
    const std::filesystem::path legacy = legacyAppDataRoot();
    if (!legacy.empty()) {
        return legacy / "CutPro";
    }
    std::error_code ec;
    const std::filesystem::path cwd = std::filesystem::current_path(ec);
    return (ec ? std::filesystem::path(".") : cwd) / "cutpro_data";
}

std::filesystem::path legacyAppDataRoot() {
    const std::filesystem::path localAppData = detectWindowsLocalAppData();
    if (!localAppData.empty()) {
        return localAppData / "CutPro";
    }
    return {};
}

bool isNestedLegacyTarget(const std::filesystem::path& legacyRoot,
                          const std::filesystem::path& targetRoot) {
    if (legacyRoot.empty() || targetRoot.empty()) {
        return false;
    }
    const std::filesystem::path expectedTarget = legacyRoot / "CutPro";
    std::error_code ec;
    if (std::filesystem::exists(targetRoot, ec) && !ec &&
        std::filesystem::exists(expectedTarget, ec) && !ec) {
        const bool eq = std::filesystem::equivalent(targetRoot, expectedTarget, ec);
        if (!ec) {
            return eq;
        }
    }
    return normalizeForCompare(targetRoot) == normalizeForCompare(expectedTarget);
}

LegacyMigrationResult migrateLegacyModels(const std::filesystem::path& legacyRoot,
                                          const std::filesystem::path& targetRoot,
                                          std::stop_token stopToken) {
    LegacyMigrationResult result;
    if (stopToken.stop_requested() || legacyRoot.empty() || targetRoot.empty()) {
        return result;
    }

    const std::filesystem::path legacyModels = legacyRoot / "models";
    const std::filesystem::path targetModels = targetRoot / "models";

    std::error_code ec;
    if (!std::filesystem::is_directory(legacyModels, ec) || ec) {
        return result;
    }

    if (normalizeForCompare(legacyModels) == normalizeForCompare(targetModels)) {
        return result;
    }

    std::vector<std::filesystem::path> filesToMove;
    std::vector<std::filesystem::path> dirsToPrune;
    dirsToPrune.push_back(legacyModels);

    std::filesystem::recursive_directory_iterator it(
        legacyModels, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        if (stopToken.stop_requested()) {
            return result;
        }
        const std::filesystem::path entryPath = it->path();
        if (isSameOrSubpath(entryPath, targetRoot)) {
            if (it->is_directory()) {
                it.disable_recursion_pending();
            }
            continue;
        }

        std::error_code stEc;
        const std::filesystem::file_status st = it->symlink_status(stEc);
        if (stEc || std::filesystem::is_symlink(st)) {
            continue;
        }
        if (std::filesystem::is_directory(st)) {
            dirsToPrune.push_back(entryPath);
        } else if (std::filesystem::is_regular_file(st)) {
            filesToMove.push_back(entryPath);
        }
    }

    for (const std::filesystem::path& src : filesToMove) {
        if (stopToken.stop_requested()) {
            return result;
        }
        const std::filesystem::path rel = src.lexically_relative(legacyModels);
        if (rel.empty() || rel.is_absolute()) {
            ++result.failedFiles;
            continue;
        }
        const std::filesystem::path dst = targetModels / rel;

        std::error_code existsEc;
        const bool dstExists = std::filesystem::exists(dst, existsEc);
        if (existsEc) {
            ++result.failedFiles;
            continue;
        }
        if (dstExists) {
            ++result.skippedExisting;
            continue;
        }

        if (moveFileWithoutOverwrite(src, dst)) {
            ++result.movedFiles;
        } else {
            std::error_code recheckEc;
            if (std::filesystem::exists(dst, recheckEc) && !recheckEc) {
                ++result.skippedExisting;
            } else {
                ++result.failedFiles;
            }
        }
    }

    // Prune strictly-empty subdirectories inside `<legacyRoot>/models` (deepest first).
    std::sort(dirsToPrune.begin(),
              dirsToPrune.end(),
              [](const std::filesystem::path& a, const std::filesystem::path& b) {
                  return a.native().size() > b.native().size();
              });
    for (const std::filesystem::path& dir : dirsToPrune) {
        std::error_code emptyEc;
        if (std::filesystem::is_empty(dir, emptyEc) && !emptyEc) {
            std::error_code rmEc;
            std::filesystem::remove(dir, rmEc);
        }
    }

    return result;
}

} // namespace cutpro::ai
