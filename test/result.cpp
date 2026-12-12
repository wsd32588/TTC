#include "result.hpp"

#include <cassert>
#include <memory>

namespace {
enum class Error { MissingOperand, MissingSemicolon };
using PointerResult = Result<Error, int*>;
using NumberResult = Result<Error, int>;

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
#endif
}

int main() {
    int value = 7;
    const auto result = NumberResult::try_call(Error::MissingOperand, identity, &value);
    assert(result && result.value() == &value);
    assert(!NumberResult::try_call(Error::MissingOperand, identity, nullptr));

#if defined(__GNUC__) || defined(__clang__)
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
