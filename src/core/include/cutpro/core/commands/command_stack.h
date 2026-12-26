#pragma once

#include <cutpro/core/commands/command.h>

#include <cstddef>
#include <deque>
#include <memory>
#include <optional>
#include <string>

namespace cutpro::core {

class CommandStack {
public:
    explicit CommandStack(std::size_t maxHistoryDepth = 200);

    [[nodiscard]] Result<void> execute(std::unique_ptr<ICommand> cmd,
                                       Project& project,
                                       bool allowMerge = true);

    [[nodiscard]] Result<void> undo(Project& project);
    [[nodiscard]] Result<void> redo(Project& project);

    [[nodiscard]] bool canUndo() const noexcept { return cursor_ > 0; }
    [[nodiscard]] bool canRedo() const noexcept { return cursor_ < history_.size(); }

    [[nodiscard]] std::size_t undoCount() const noexcept { return cursor_; }
    [[nodiscard]] std::size_t redoCount() const noexcept { return history_.size() - cursor_; }
    [[nodiscard]] std::size_t maxHistoryDepth() const noexcept { return maxHistoryDepth_; }

    [[nodiscard]] std::string undoDescription() const;
    [[nodiscard]] std::string redoDescription() const;

    void markSaved() noexcept { savedCursor_ = cursor_; }
    void markUnsaved() noexcept { savedCursor_.reset(); }
    [[nodiscard]] bool isDirty() const noexcept {
        return !savedCursor_.has_value() || *savedCursor_ != cursor_;
    }

    void clear() noexcept;

private:
    std::size_t maxHistoryDepth_ = 200;
    std::deque<std::unique_ptr<ICommand>> history_;
    std::size_t cursor_ = 0;
    std::optional<std::size_t> savedCursor_{0};
};

} // namespace cutpro::core
