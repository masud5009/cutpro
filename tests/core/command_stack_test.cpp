#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/project_commands.h>

#include <gtest/gtest.h>

#include <memory>

namespace {

using cutpro::core::AddAssetCommand;
using cutpro::core::AssetId;
using cutpro::core::CommandStack;
using cutpro::core::ErrorCode;
using cutpro::core::MacroCommand;
using cutpro::core::MediaAsset;
using cutpro::core::Project;
using cutpro::core::RenameSequenceCommand;
using cutpro::core::Sequence;
using cutpro::core::SequenceId;

MediaAsset makeDummyAsset(const char* id, const char* name) {
    MediaAsset a;
    a.id = AssetId{id};
    a.name = name;
    a.filePath = "D:/media/sample.mp4";
    return a;
}

TEST(CommandStackTest, ExecuteUndoRedoTruncationHistoryCapAndDirtyTracking) {
    Project proj;
    Sequence seq;
    seq.id = SequenceId{"seq_1"};
    seq.name = "Initial";
    proj.sequences.emplace(seq.id, seq);

    CommandStack stack(/*maxHistoryDepth=*/3);
    EXPECT_FALSE(stack.isDirty());

    ASSERT_TRUE(stack.execute(std::make_unique<AddAssetCommand>(makeDummyAsset("a1", "Clip 1")), proj));
    EXPECT_TRUE(stack.isDirty());
    stack.markSaved();
    EXPECT_FALSE(stack.isDirty());

    ASSERT_TRUE(stack.execute(std::make_unique<AddAssetCommand>(makeDummyAsset("a2", "Clip 2")), proj));
    EXPECT_TRUE(stack.isDirty());

    // Undo back to saved cursor clears dirty flag
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_FALSE(stack.isDirty());
    EXPECT_EQ(proj.assets.size(), 1u);
    EXPECT_TRUE(stack.canRedo());

    // Redo moves forward and becomes dirty again; markSaved() on redo branch
    ASSERT_TRUE(stack.redo(proj));
    stack.markSaved();
    EXPECT_FALSE(stack.isDirty());

    // Undo and push a divergent command: truncates redo branch AND invalidates unreachable savedCursor!
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_TRUE(stack.isDirty());
    ASSERT_TRUE(stack.execute(std::make_unique<AddAssetCommand>(makeDummyAsset("a3", "Clip 3")), proj));
    EXPECT_FALSE(stack.canRedo());
    EXPECT_TRUE(stack.isDirty()); // Even though cursor == 2 again, old saved state was truncated!

    // History cap (maxHistoryDepth = 3): pushing 2 more commands evicts oldest
    ASSERT_TRUE(stack.execute(std::make_unique<AddAssetCommand>(makeDummyAsset("a4", "Clip 4")), proj));
    ASSERT_TRUE(stack.execute(std::make_unique<AddAssetCommand>(makeDummyAsset("a5", "Clip 5")), proj));
    EXPECT_EQ(stack.undoCount(), 3u);
    EXPECT_EQ(proj.assets.size(), 4u);
}

TEST(CommandStackTest, CommandMergingAndMacroRollbackOnFailure) {
    Project proj;
    Sequence seq;
    seq.id = SequenceId{"seq_main"};
    seq.name = "Original Name";
    proj.sequences.emplace(seq.id, seq);

    CommandStack stack;
    // Coalesce 3 consecutive renames on the same sequence into a single undo entry
    ASSERT_TRUE(stack.execute(std::make_unique<RenameSequenceCommand>(seq.id, "Draft 1"), proj));
    ASSERT_TRUE(stack.execute(std::make_unique<RenameSequenceCommand>(seq.id, "Draft 2"), proj));
    ASSERT_TRUE(stack.execute(std::make_unique<RenameSequenceCommand>(seq.id, "Final Cut"), proj));

    EXPECT_EQ(stack.undoCount(), 1u);
    EXPECT_EQ(proj.sequences.at(seq.id).name, "Final Cut");

    // Single undo restores all the way back to "Original Name"
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(proj.sequences.at(seq.id).name, "Original Name");

    // MacroCommand rollback when second sub-command fails (duplicate AssetId)
    auto macro = std::make_unique<MacroCommand>("Batch Import");
    macro->addCommand(std::make_unique<AddAssetCommand>(makeDummyAsset("dup_id", "First")));
    macro->addCommand(std::make_unique<RenameSequenceCommand>(seq.id, "Changed Inside Macro"));
    macro->addCommand(std::make_unique<AddAssetCommand>(makeDummyAsset("dup_id", "Failing Duplicate")));

    const auto macroRes = stack.execute(std::move(macro), proj);
    ASSERT_FALSE(macroRes.hasValue());
    EXPECT_EQ(macroRes.error().code, ErrorCode::AlreadyExists);

    // Verify full atomic rollback: neither asset nor rename persisted, and undo stack wasn't polluted
    EXPECT_TRUE(proj.assets.empty());
    EXPECT_EQ(proj.sequences.at(seq.id).name, "Original Name");
    EXPECT_EQ(stack.undoCount(), 0u);
}

} // namespace
