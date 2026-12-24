#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

// Names of the tracks that library music, sound effects, recordings and extracted audio go to
inline constexpr std::string_view kMusicTrackName = "Music";
inline constexpr std::string_view kSoundEffectsTrackName = "Sound Effects";
inline constexpr std::string_view kVoiceoverTrackName = "Voiceover";
inline constexpr std::string_view kExtractedAudioTrackName = "Extracted Audio";

// Returns `prefix + n` with the first n >= 1 that no clip in the project uses.
[[nodiscard]] ClipId makeUniqueClipId(const Project& project, std::string_view prefix);

// Puts an audio clip on the first unlocked audio track called `trackName` with room for it, or on
// a new track of that name. An empty track whose name contains `trackName` ("Music / SFX" for
// "Music") is renamed and used instead of adding one. Returns the track used. Never overwrites
// other clips.
[[nodiscard]] Result<TrackId> placeAudioClip(Project& project,
                                             const SequenceId& sequenceId,
                                             Clip clip,
                                             std::string_view trackName);

struct BackgroundMusicOptions {
    double fadeInSeconds = 0.5;
    double fadeOutSeconds = 2.0;
    double gainDb = -8.0;
    bool duckUnderVoice = true;
};

// Lays an audio asset from the start of the sequence to the end of its picture, repeating it when
// it is shorter, with a fade at both ends. Returns the new clips.
[[nodiscard]] Result<std::vector<ClipId>> addBackgroundMusic(Project& project,
                                                             const SequenceId& sequenceId,
                                                             const AssetId& assetId,
                                                             const BackgroundMusicOptions& options);

// Gives a video clip's sound its own independent clip and silences the video clip. A linked audio
// clip is unlinked; sound that only exists inside the video clip gets a new clip on an audio
// track. Returns the audio clip.
[[nodiscard]] Result<ClipId> detachAudio(Project& project,
                                         const SequenceId& sequenceId,
                                         const ClipId& clipId);

// Leaves the clip playing only the vocals and adds a twin on a new track with only the music.
// Returns the twin.
[[nodiscard]] Result<ClipId> splitVocalsAndMusic(Project& project,
                                                 const SequenceId& sequenceId,
                                                 const ClipId& clipId);

// Swaps audio clips for one clip that holds their finished mix. Video clips that were linked to
// them stay silent.
[[nodiscard]] Result<void> replaceWithMergedAudio(Project& project,
                                                  const SequenceId& sequenceId,
                                                  const std::vector<ClipId>& clipIds,
                                                  Clip mergedClip);

// Timeline times of the asset's beats that this clip plays.
[[nodiscard]] std::vector<RationalTime> clipBeatTimes(const Clip& clip, const MediaAsset& asset);

// Beats of all enabled, unmuted clips on audio and video tracks, on the sequence's frame grid.
[[nodiscard]] std::vector<RationalTime> sequenceBeatTimes(const Project& project,
                                                          const SequenceId& sequenceId);

// Every `beatsPerCut`-th beat, counted from the first one.
[[nodiscard]] std::vector<RationalTime> everyNthBeat(const std::vector<RationalTime>& beats,
                                                     int beatsPerCut);

// Cuts the clip (and its linked clips) at each time strictly inside it. Returns the cuts made.
[[nodiscard]] Result<std::size_t> splitClipAtTimes(Project& project,
                                                   const SequenceId& sequenceId,
                                                   const ClipId& clipId,
                                                   const std::vector<RationalTime>& times);

// Lines up clips of one track back to back, each trimmed or extended to end on the next time in
// `cutTimes`. A clip whose media ends before that plays all it has, and the clip after it gets back
// on the beat. Speed ramps keep their length. Returns how many clips end on a cut time.
[[nodiscard]] Result<std::size_t> fitClipsToTimes(Project& project,
                                                  const SequenceId& sequenceId,
                                                  const std::vector<ClipId>& clipIds,
                                                  const std::vector<RationalTime>& cutTimes);

// An even beat from `firstBeatSeconds` to the end of the media.
[[nodiscard]] BeatGrid makeSteadyBeatGrid(double bpm, double firstBeatSeconds, double durationSeconds);

// The even beat that best fits taps made along with the music, as media times in seconds. Missed
// taps are bridged. Fails with fewer than four usable taps or a tempo outside 30-300.
[[nodiscard]] Result<BeatGrid> beatGridFromTaps(std::vector<double> tapSeconds, double durationSeconds);

enum class IsolatedClipUse {
    Mixdown, // Positions, volume, pan and fades as on the timeline
    Measure, // Each clip at time 0 with its processing, but without volume, pan and fades
};

// A copy of the project whose sequence holds only these clips, each on an audio track of its own
// without track or master processing. Rendering it gives the clips' own sound.
[[nodiscard]] Result<Project> isolateAudioClips(const Project& project,
                                                const SequenceId& sequenceId,
                                                const std::vector<ClipId>& clipIds,
                                                IsolatedClipUse use);

// Runs an edit on one sequence as a single undo step by keeping its tracks before and after. The
// edit may also change the project's multi-camera groups and template slots.
class EditTracksCommand final : public ICommand {
public:
    using Edit = std::function<Result<void>(Project&)>;

    EditTracksCommand(SequenceId sequenceId, std::string description, Edit edit);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override { return description_; }

private:
    SequenceId sequenceId_;
    std::string description_;
    Edit edit_;
    struct State {
        std::vector<Track> tracks;
        std::vector<MulticamGroup> multicams;
        TemplateManifest manifest;
    };
    [[nodiscard]] Result<State> capture(const Project& project) const;
    [[nodiscard]] Result<void> restore(Project& project, const State& state) const;

    std::optional<State> before_;
    std::optional<State> after_;
};

class SetAssetBeatsCommand final : public ICommand {
public:
    SetAssetBeatsCommand(AssetId assetId, std::optional<BeatGrid> beats, std::string description);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override { return description_; }

private:
    AssetId assetId_;
    std::optional<BeatGrid> beats_; // Swapped with the asset's on every execute and undo
    std::string description_;
};

class SetAssetLicenseNoteCommand final : public ICommand {
public:
    SetAssetLicenseNoteCommand(AssetId assetId, std::string note);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override { return "Edit Media Credit"; }

private:
    AssetId assetId_;
    std::string note_; // Swapped like the beats above
};

} // namespace cutpro::core
