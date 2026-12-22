#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>

#include <memory>
#include <string>
#include <vector>

namespace cutpro::core {

class ICommand {
public:
    virtual ~ICommand() = default;

    [[nodiscard]] virtual Result<void> execute(Project& project) = 0;
    [[nodiscard]] virtual Result<void> undo(Project& project) = 0;
    [[nodiscard]] virtual std::string description() const = 0;

    // Optional command coalescing for continuous slider/drag/typing edits.
    // Called on the existing top-of-stack command AFTER `incoming.execute(project)` has succeeded.
    [[nodiscard]] virtual bool tryMergeWith(const ICommand& incoming) {
        (void)incoming;
        return false;
    }
};

class MacroCommand final : public ICommand {
public:
    explicit MacroCommand(std::string macroDescription,
                          std::vector<std::unique_ptr<ICommand>> commands = {});

    void addCommand(std::unique_ptr<ICommand> cmd);
    [[nodiscard]] bool empty() const noexcept { return commands_.empty(); }

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override { return description_; }

private:
    std::string description_;
    std::vector<std::unique_ptr<ICommand>> commands_;
};

} // namespace cutpro::core
