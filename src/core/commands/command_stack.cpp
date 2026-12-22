#include <cutpro/core/commands/command_stack.h>

#include <algorithm>

namespace cutpro::core {

MacroCommand::MacroCommand(std::string macroDescription,
                           std::vector<std::unique_ptr<ICommand>> commands)
    : description_(std::move(macroDescription)), commands_(std::move(commands)) {}

void MacroCommand::addCommand(std::unique_ptr<ICommand> cmd) {
    if (cmd != nullptr) {
        commands_.push_back(std::move(cmd));
    }
}

Result<void> MacroCommand::execute(Project& project) {
    for (std::size_t i = 0; i < commands_.size(); ++i) {
        if (commands_[i] == nullptr) {
            return Err(ErrorCode::InvalidArgument, "MacroCommand contains null sub-command");
        }
        const auto res = commands_[i]->execute(project);
        if (!res) {
            // Roll back all previously executed sub-commands in reverse order
            for (std::size_t rev = i; rev > 0; --rev) {
                (void)commands_[rev - 1]->undo(project);
            }
            return res;
        }
    }
    return Result<void>::ok();
}

Result<void> MacroCommand::undo(Project& project) {
    for (std::size_t rev = commands_.size(); rev > 0; --rev) {
        const auto res = commands_[rev - 1]->undo(project);
        if (!res) {
            return res;
        }
    }
    return Result<void>::ok();
}

CommandStack::CommandStack(std::size_t maxHistoryDepth)
    : maxHistoryDepth_(std::max<std::size_t>(1, maxHistoryDepth)) {}

Result<void> CommandStack::execute(std::unique_ptr<ICommand> cmd,
                                   Project& project,
                                   bool allowMerge) {
    if (cmd == nullptr) {
        return Err(ErrorCode::InvalidArgument, "Cannot execute null command");
    }

    const auto execRes = cmd->execute(project);
    if (!execRes) {
        return execRes;
    }

    // Truncate any redo history beyond current cursor
    if (cursor_ < history_.size()) {
        if (savedCursor_.has_value() && *savedCursor_ > cursor_) {
            // Saved state lived on the discarded redo branch and is no longer reachable
            savedCursor_ = std::nullopt;
        }
        history_.erase(history_.begin() + static_cast<std::ptrdiff_t>(cursor_), history_.end());
    }

    if (allowMerge && cursor_ > 0 && history_[cursor_ - 1]->tryMergeWith(*cmd)) {
        if (savedCursor_.has_value() && *savedCursor_ == cursor_) {
            // Mutating the command at the saved cursor moves project state away from saved point
            savedCursor_ = std::nullopt;
        }
        return Result<void>::ok();
    }

    history_.push_back(std::move(cmd));
    ++cursor_;

    while (history_.size() > maxHistoryDepth_) {
        history_.pop_front();
        --cursor_;
        if (savedCursor_.has_value()) {
            if (*savedCursor_ == 0) {
                savedCursor_ = std::nullopt;
            } else {
                --(*savedCursor_);
            }
        }
    }

    return Result<void>::ok();
}

Result<void> CommandStack::undo(Project& project) {
    if (!canUndo()) {
        return Err(ErrorCode::InvalidState, "No command available to undo");
    }
    const auto res = history_[cursor_ - 1]->undo(project);
    if (!res) {
        return res;
    }
    --cursor_;
    return Result<void>::ok();
}

Result<void> CommandStack::redo(Project& project) {
    if (!canRedo()) {
        return Err(ErrorCode::InvalidState, "No command available to redo");
    }
    const auto res = history_[cursor_]->execute(project);
    if (!res) {
        return res;
    }
    ++cursor_;
    return Result<void>::ok();
}

std::string CommandStack::undoDescription() const {
    return canUndo() ? history_[cursor_ - 1]->description() : std::string{};
}

std::string CommandStack::redoDescription() const {
    return canRedo() ? history_[cursor_]->description() : std::string{};
}

void CommandStack::clear() noexcept {
    history_.clear();
    cursor_ = 0;
    savedCursor_ = 0;
}

} // namespace cutpro::core
