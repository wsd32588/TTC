#include "lib/result.hpp"
#include <cstdint>
#include <cassert>
#include <memory>
#include <string>
#include <system_error>

namespace {
enum class Error : std::int8_t { MissingOperand, MissingSemicolon };
using PointerResult = Result<Error, int*>;
using NumberResult = Result<Error, int>;
using VoidResult = Result<Error, void>;

struct Input {
    int* operand;
    int reads = 0;

    int* read() {
        ++reads;
        return operand;
    }
};

constexpr int* identity(int* ptr) {
    return ptr;
}

static_assert(!PointerResult::from_ptr(nullptr, Error::MissingOperand));
static_assert(NumberResult::Ok(0).value() == 0);
static_assert(NumberResult::Err(Error::MissingSemicolon).error() == Error::MissingSemicolon);
static_assert(VoidResult::Ok().is_ok());
constexpr auto failed_status = VoidResult::Err(Error::MissingOperand);
static_assert(failed_status.error() == Error::MissingOperand);

class ParseCategory final : public std::error_category {
public:
    const char* name() const noexcept override { return "parser"; }

    std::string message(int code) const override {
        return code == 1 ? "missing operand" : "unknown parser error";
    }
};

const ParseCategory parse_category;
const std::error_code missing_operand{1, parse_category};

#if defined(__GNUC__) || defined(__clang__)
NumberResult read_number(Input& input, int* semicolon) {
    int* value = TRY(PointerResult::try_call(Error::MissingOperand, &Input::read, input));
    TRY_PTR(semicolon, Error::MissingSemicolon);
    return NumberResult::Ok(*value);
}

NumberResult read_owned_number() {
    auto owned = TRY(Result<Error, std::unique_ptr<int>>::Ok(std::make_unique<int>(42)));
    return NumberResult::Ok(*owned);
}

CodeResult<int> read_operand(CodeResult<int*> input) {
    int* operand = TRY(input);
    return CodeResult<int>::Ok(*operand);
}
#endif
}

int main() {
    int value = 7;
    const auto result = NumberResult::try_call(Error::MissingOperand, identity, &value);
    assert(result && result.value() == &value);
    assert(!NumberResult::try_call(Error::MissingOperand, identity, nullptr));

    const std::error_code generic_error{missing_operand.value(), std::generic_category()};
    assert(generic_error != missing_operand);
    const auto missing = CodeResult<int*>::from_ptr(nullptr, missing_operand);
    assert(!missing && missing.error().message() == "missing operand");

#if defined(__GNUC__) || defined(__clang__)
    assert(read_operand(missing).error() == missing_operand);
    assert(read_operand(generic_error).error() == generic_error);
    assert(read_operand(CodeResult<int*>::Ok(&value)).value() == value);

    Input input{&value};
    int semicolon = 0;
    assert(read_number(input, &semicolon).value() == 7);
    assert(read_number(input, nullptr).error() == Error::MissingSemicolon);
    input.operand = nullptr;
    assert(read_number(input, nullptr).error() == Error::MissingOperand);
    assert(input.reads == 3);
    assert(read_owned_number().value() == 42);
#endif
}
