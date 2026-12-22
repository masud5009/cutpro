#pragma once

#include <concepts>
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace cutpro::core {

enum class ErrorCode : std::uint32_t {
    None = 0,
    InvalidArgument,
    OutOfRange,
    Overflow,
    DivideByZero,
    NotFound,
    AlreadyExists,
    CycleDetected,
    InvalidState,
    ParseError,
    SchemaMissingField,
    UnsupportedSchemaVersion,
    IoError,
    Cancelled,
    DecodeError,
    InternalError,
};

struct Error {
    ErrorCode code = ErrorCode::InvalidArgument;
    std::string message;

    [[nodiscard]] friend bool operator==(const Error& lhs, const Error& rhs) noexcept = default;
};

struct Unexpected {
    Error error;

    Unexpected(ErrorCode code, std::string message)
        : error{code, std::move(message)} {}

    explicit Unexpected(Error err)
        : error(std::move(err)) {}
};

[[nodiscard]] inline Unexpected Err(ErrorCode code, std::string message) {
    return Unexpected(code, std::move(message));
}

template <typename T>
class Result {
public:
    Result(const T& val) : storage_(val) {}
    Result(T&& val) noexcept(std::is_nothrow_move_constructible_v<T>)
        : storage_(std::move(val)) {}

    template <typename U>
        requires(std::convertible_to<U, T> &&
                 !std::is_same_v<std::remove_cvref_t<U>, Result> &&
                 !std::is_same_v<std::remove_cvref_t<U>, Unexpected>)
    Result(U&& val) : storage_(T(std::forward<U>(val))) {}

    Result(const Unexpected& unexp) : storage_(unexp.error) {}
    Result(Unexpected&& unexp) noexcept : storage_(std::move(unexp.error)) {}

    [[nodiscard]] static Result ok(T val) {
        return Result(std::move(val));
    }

    [[nodiscard]] bool hasValue() const noexcept {
        return std::holds_alternative<T>(storage_);
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return hasValue();
    }

    [[nodiscard]] T& value() & {
        return std::get<T>(storage_);
    }

    [[nodiscard]] const T& value() const& {
        return std::get<T>(storage_);
    }

    [[nodiscard]] T&& value() && {
        return std::get<T>(std::move(storage_));
    }

    [[nodiscard]] T& operator*() & {
        return value();
    }

    [[nodiscard]] const T& operator*() const& {
        return value();
    }

    [[nodiscard]] T&& operator*() && {
        return std::move(*this).value();
    }

    [[nodiscard]] T* operator->() {
        return &value();
    }

    [[nodiscard]] const T* operator->() const {
        return &value();
    }

    template <typename U>
    [[nodiscard]] T valueOr(U&& fallback) const& {
        return hasValue() ? std::get<T>(storage_) : static_cast<T>(std::forward<U>(fallback));
    }

    [[nodiscard]] const Error& error() const& {
        return std::get<Error>(storage_);
    }

private:
    std::variant<T, Error> storage_;
};

template <>
class Result<void> {
public:
    Result() noexcept = default;

    Result(const Unexpected& unexp) : error_(unexp.error) {}
    Result(Unexpected&& unexp) noexcept : error_(std::move(unexp.error)) {}

    [[nodiscard]] static Result ok() noexcept {
        return Result{};
    }

    [[nodiscard]] bool hasValue() const noexcept {
        return !error_.has_value();
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return hasValue();
    }

    [[nodiscard]] const Error& error() const& {
        return *error_;
    }

private:
    std::optional<Error> error_;
};

} // namespace cutpro::core
