#include <cutpro/ai/imaging/image_pipeline.h>

#include <cutpro/ai/imaging/cutout.h>
#include <cutpro/ai/imaging/inpaint.h>
#include <cutpro/ai/imaging/retouch.h>
#include <cutpro/core/serialization/project_serializer.h>

#include <cmath>

namespace cutpro::ai {

namespace {

[[nodiscard]] core::Unexpected cancelled() {
    return core::Err(core::ErrorCode::Cancelled, "Cancelled");
}

} // namespace

void ImageEditCache::clear() {
    *this = ImageEditCache{};
}

std::size_t ImageEditCache::bytes() const noexcept {
    return removed_.rgba.size() + matte_.size();
}

core::Result<ImageEditResult> applyImageEdit(const Picture& original, const core::ImageEdit& requested, const ImageEditTools& tools,
                                             ImageEditCache* cache, std::stop_token stop, const PictureProgress& onProgress) {
    if (const auto ok = checkPicture(original); !ok) return core::Err(ok.error().code, ok.error().message);
    core::ImageEdit edit = requested;
    core::clampImageEdit(edit);
    ImageEditResult out;
    Picture& picture = out.picture;
    const auto report = [&onProgress](double v) {
        if (onProgress) onProgress(v);
    };

    // 1. Objects and text
    core::ImageEdit removal;
    removal.removeStrokes = edit.removeStrokes;
    removal.removeText = edit.removeText;
    const bool removes = removal.removeText || !removal.removeStrokes.empty();
    const std::string removalKey = core::imageEditToJson(removal);
    if (removes && cache != nullptr && cache->removedKey_ == removalKey) {
        picture = cache->removed_;
    } else {
        picture = original;
        if (removes) {
            Plane mask = strokeMask(edit.removeStrokes, static_cast<int>(picture.width), static_cast<int>(picture.height));
            bool complete = true;
            if (edit.removeText) {
                const auto words = tools.texts != nullptr
                                       ? tools.texts->find(picture)
                                       : core::Result<std::vector<PictureRect>>(core::Err(core::ErrorCode::InvalidState, "Text cannot be found on this system. Paint over it with the brush instead."));
                if (!words) {
                    out.notes.push_back(words.error().message);
                    complete = false;
                } else if (words->empty()) {
                    out.notes.emplace_back("No text was found.");
                }
                for (const PictureRect& r : words ? *words : std::vector<PictureRect>{}) {
                    // Outlines, shadows and the parts of letters that go below the line
                    const int margin = std::max(3, r.height * 22 / 100);
                    addRectToMask(mask, PictureRect{r.x - margin, r.y - margin, r.width + 2 * margin, r.height + 2 * margin});
                }
            }
            if (stop.stop_requested()) return cancelled();
            const auto step = [&report](double v) { report(0.7 * v); };
            const auto done = tools.remove ? tools.remove(picture, mask, stop) : removeArea(picture, mask, stop, step);
            if (!done) return core::Err(done.error().code, done.error().message);
            if (cache != nullptr && complete && out.notes.empty() && picture.rgba.size() <= ImageEditCache::kMaxBytes) {
                cache->removedKey_ = removalKey;
                cache->removed_ = picture;
            }
        }
    }
    if (stop.stop_requested()) return cancelled();
    report(0.7);

    // 2. Light, noise and detail
    enhancePicture(picture, edit.enhance, stop);
    if (stop.stop_requested()) return cancelled();
    report(0.76);

    // 3. Faces, 4. body
    const bool cuts = edit.background.mode != core::ImageBackgroundMode::Keep;
    const bool wantsFace = edit.face != core::FaceRetouch{};
    const bool wantsBody = edit.body != core::BodyRetouch{};
    std::vector<PictureRect> faces;
    if (wantsFace || wantsBody || cuts) {
        if (tools.faces != nullptr) {
            if (auto found = tools.faces->find(picture)) {
                faces = std::move(*found);
            } else if (wantsFace || wantsBody || edit.background.subject == core::CutoutSubject::Face) {
                out.notes.push_back(found.error().message);
            }
        }
        std::sort(faces.begin(), faces.end(), [](const PictureRect& a, const PictureRect& b) { return a.width * a.height > b.width * b.height; });
        if (faces.empty() && out.notes.empty()) {
            if (wantsFace) out.notes.emplace_back("No face was found, so the face was not retouched.");
            if (wantsBody) out.notes.emplace_back("No face was found, so the body could not be located.");
        }
        if (wantsFace) {
            for (const PictureRect& f : faces) {
                retouchFace(picture, locateFaceParts(picture, f), edit.face, stop);
            }
        }
        if (wantsBody && !faces.empty()) {
            retouchBody(picture, locateFaceParts(picture, faces.front()), edit.body, stop);
        }
    }
    if (stop.stop_requested()) return cancelled();
    report(0.82);

    // 5. Size
    const core::ImageSize size = core::editedImageSize(edit, picture.width, picture.height);
    if (size.width != picture.width || size.height != picture.height) {
        if (static_cast<std::uint64_t>(size.width) * size.height > Picture::kMaxPixels) {
            return core::Err(core::ErrorCode::OutOfRange, "The result would be larger than 64 megapixels");
        }
        const double sx = static_cast<double>(size.width) / picture.width;
        const double sy = static_cast<double>(size.height) / picture.height;
        if (sx > 1.0 && sy > 1.0) {
            if (tools.enlarge) {
                auto large = tools.enlarge(picture, stop);
                if (!large) return core::Err(large.error().code, large.error().message);
                picture = resizePicture(*large, size.width, size.height);
            } else {
                picture = enlargePicture(picture, size.width, size.height, stop);
            }
        } else {
            picture = resizePicture(picture, size.width, size.height);
        }
        for (PictureRect& f : faces) {
            f = PictureRect{static_cast<int>(std::lround(f.x * sx)), static_cast<int>(std::lround(f.y * sy)),
                            static_cast<int>(std::lround(f.width * sx)), static_cast<int>(std::lround(f.height * sy))};
        }
    }
    if (stop.stop_requested()) return cancelled();
    report(0.88);

    // 6. Background
    if (cuts) {
        const int w = static_cast<int>(picture.width);
        const int h = static_cast<int>(picture.height);
        const bool onlyFace = edit.background.subject == core::CutoutSubject::Face;
        core::ImageEdit shape = edit; // Everything the outline depends on
        shape.background = core::ImageBackground{};
        shape.background.subject = edit.background.subject;
        shape.background.keepStrokes = edit.background.keepStrokes;
        shape.background.dropStrokes = edit.background.dropStrokes;
        const std::string matteKey = core::imageEditToJson(shape);
        Plane matte;
        if (cache != nullptr && cache->matteKey_ == matteKey && cache->matteWidth_ == picture.width && cache->matte_.size() == picture.rgba.size() / 4) {
            matte = Plane(w, h);
            for (std::size_t i = 0; i < matte.v.size(); ++i) matte.v[i] = static_cast<float>(cache->matte_[i]) / 255.0f;
        } else {
            if (onlyFace && faces.empty()) {
                return core::Err(core::ErrorCode::NotFound, "No face was found to cut out");
            }
            auto found = tools.subject ? tools.subject(picture, stop)
                                       : findSubject(picture, faces, edit.background.keepStrokes, edit.background.dropStrokes, stop);
            if (found && tools.subject) {
                matte = refineMatte(picture, *found);
                applyStrokes(matte, edit.background.keepStrokes, edit.background.dropStrokes);
            } else if (found) {
                matte = std::move(*found);
            } else if (!onlyFace || found.error().code == core::ErrorCode::Cancelled) {
                return core::Err(found.error().code, found.error().message);
            }
            if (onlyFace) {
                Plane oval = faceOval(faces.front(), w, h);
                // The outline of the hair is used when the whole face was recognized
                double inside = 0.0;
                double all = 0.0;
                if (!matte.v.empty()) {
                    const PictureRect& f = faces.front();
                    for (int y = std::max(0, f.y); y < std::min(h, f.y + f.height); ++y) {
                        for (int x = std::max(0, f.x); x < std::min(w, f.x + f.width); ++x) {
                            inside += static_cast<double>(matte.at(x, y) * oval.at(x, y));
                            all += static_cast<double>(oval.at(x, y));
                        }
                    }
                }
                if (all > 0.0 && inside / all > 0.93) {
                    for (std::size_t i = 0; i < oval.v.size(); ++i) oval.v[i] = std::min(oval.v[i], matte.v[i]);
                }
                matte = std::move(oval);
                applyStrokes(matte, edit.background.keepStrokes, edit.background.dropStrokes);
            }
            if (cache != nullptr && matte.v.size() + cache->removed_.rgba.size() <= ImageEditCache::kMaxBytes) {
                cache->matteKey_ = matteKey;
                cache->matteWidth_ = picture.width;
                cache->matte_.resize(matte.v.size());
                for (std::size_t i = 0; i < matte.v.size(); ++i) cache->matte_[i] = static_cast<std::uint8_t>(std::clamp(matte.v[i], 0.0f, 1.0f) * 255.0f + 0.5f);
            }
        }
        if (stop.stop_requested()) return cancelled();
        report(0.95);
        auto replaced = replaceBackground(picture, matte, edit.background, tools.backdrop);
        if (!replaced) return core::Err(replaced.error().code, replaced.error().message);
        picture = onlyFace && !faces.empty() ? cropPicture(*replaced, faceFrame(faces.front(), w, h)) : std::move(*replaced);
    }
    report(1.0);
    return out;
}

} // namespace cutpro::ai
