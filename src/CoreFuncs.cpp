#include "CoreFuncs.hpp"
#include "Generator.hpp"
#include <cstdint>
#include <limits>
#include <utility>

UTTE::Variable UTTE::CoreFuncs::evaluateBranch(UTTE::Generator* generator, const UTTE::Variable& branch) noexcept
{
    if (branch.type != UTTE_VARIABLE_TYPE_HINT_FUNCTION)
        return { .value = branch.value, .type = branch.type };
    return renderBranchBody(generator, branch.value);
}

UTTE::Variable UTTE::CoreFuncs::evaluateBranch(UTTE::Generator* generator, UTTE::Variable&& branch) noexcept
{
    if (branch.type != UTTE_VARIABLE_TYPE_HINT_FUNCTION)
        return { .value = std::move(branch.value), .type = branch.type };
    return renderBranchBody(generator, branch.value);
}

UTTE::Variable UTTE::CoreFuncs::renderBranchBody(UTTE::Generator* generator, const utte_string& body) noexcept
{
    // A child scope resolves names through the caller's chain instead of copying the registry, and allocates any
    // list/dict in the root, so a typed value returned from the body stays valid after `gen` is destroyed
    UTTE::Generator gen(generator);
    gen.loadFromString(body);

    auto result = gen.parse();
    if (result.status != UTTE_PARSE_STATUS_SUCCESS)
        return UTTE_ERROR(result.status);

    // A body that is exactly one array/map/function expression: pass the typed value through. Its rendered text would
    // carry the body's whitespace padding, which corrupts an encoded handle and drops the type hint
    if (result._internalBuffer.type != UTTE_VARIABLE_TYPE_HINT_NORMAL)
        return std::move(result._internalBuffer);

    // The output is the generator's own buffer, which dies with `gen`, so it can be moved out
    return { .value = std::move(gen.output), .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };
}

// Boolean operands (if/cond tests and the arguments of !, && and ||) must be already-evaluated plain strings. A
// deferred {{ func ... }} body is never evaluated as a condition, and an array/map is an encoded address whose bytes
// would make its truthiness depend on where it happens to be allocated
static bool isBooleanOperand(const UTTE::Variable& variable) noexcept
{
    return variable.type == UTTE_VARIABLE_TYPE_HINT_NORMAL;
}

UTTE::Variable UTTE::CoreFuncs::funcIf(std::vector<Variable>& args, UTTE::Generator* generator) noexcept
{
    // The function name and boolean expression are mandatory, followed by the true branch. The false branch is an
    // optional fallback: 3 args = no fallback (empty value on false), 4 args = explicit false branch.
    if (args.size() != 3 && args.size() != 4)
        return UTTE_ERROR(UTTE_PARSE_STATUS_OUT_OF_BOUNDS);

    // Write the condition as a normal expression (e.g. {{ == a b }}) so the parser evaluates it while cutting the
    // arguments
    if (!isBooleanOperand(args[1]))
        return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_TYPE);

    const size_t index = getBooleanV(args[1].value) ? 2 : 3;

    // The branch we selected is the missing fallback: return an empty value instead of erroring out.
    if (index >= args.size())
        return { .value = "", .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };

    return evaluateBranch(generator, std::move(args[index]));
}

// Parses a non-negative decimal index. Returns false (so callers can raise an error) for an empty string or any
// non-digit character. A value too large for size_t saturates to SIZE_MAX, which no collection can hold, so it is
// reported as out of bounds instead of wrapping around to an index that happens to be in range.
static bool parseIndex(const utte_string& str, size_t& out) noexcept
{
    if (str.empty())
        return false;

    constexpr size_t max = std::numeric_limits<size_t>::max();
    size_t value = 0;
    for (const char c : str)
    {
        if (c < '0' || c > '9')
            return false;

        const auto digit = static_cast<size_t>(c - '0');
        value = value > (max - digit) / 10 ? max : value * 10 + digit;
    }
    out = value;
    return true;
}

// The byte length of the UTF-8 sequence starting at str[pos]. A malformed or truncated sequence counts as a single
// byte, so indexing always makes progress and never splits a valid character
static size_t utf8SequenceLength(const utte_string& str, const size_t pos) noexcept
{
    const auto lead = static_cast<unsigned char>(str[pos]);
    size_t length = 1;
    if ((lead & 0xE0) == 0xC0)
        length = 2;
    else if ((lead & 0xF0) == 0xE0)
        length = 3;
    else if ((lead & 0xF8) == 0xF0)
        length = 4;

    if (pos + length > str.size())
        return 1;
    for (size_t i = 1; i < length; i++)
        if ((static_cast<unsigned char>(str[pos + i]) & 0xC0) != 0x80)
            return 1;
    return length;
}

UTTE::Variable UTTE::CoreFuncs::funcAt(std::vector<Variable>& args, UTTE::Generator*) noexcept
{
    if (args.size() != 3)
        return UTTE_ERROR(UTTE_PARSE_STATUS_OUT_OF_BOUNDS);

    // Error convention: a key/index the collection does not contain is OUT_OF_BOUNDS, whatever the collection is. An
    // unusable handle or a malformed index is INVALID_VALUE, and a deferred body is not indexable at all.
    if (args[1].type == UTTE_VARIABLE_TYPE_HINT_FUNCTION)
        return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_TYPE);

    if (args[1].type == UTTE_VARIABLE_TYPE_HINT_MAP)
    {
        const auto map = getMap(args[1]);
        if (map == nullptr)
            return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_VALUE);

        // Use the map's own lookup instead of a linear scan — with a hash map (e.g. the UTTE_CUSTOM_MAP override)
        // this is O(1)
        const auto it = map->find(args[2].value);
        if (it != map->end())
            return { .value = it->second, .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };

        return UTTE_ERROR(UTTE_PARSE_STATUS_OUT_OF_BOUNDS);
    }

    size_t index = 0;
    if (!parseIndex(args[2].value, index))
        return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_VALUE);

    if (args[1].type == UTTE_VARIABLE_TYPE_HINT_ARRAY)
    {
        const auto array = getArray(args[1]);
        if (array == nullptr)
            return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_VALUE);

        return (array->size() <= index) ? UTTE_ERROR(UTTE_PARSE_STATUS_OUT_OF_BOUNDS)
                                        : Variable{ .value = (*array)[index], .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };
    }

    // A plain string is indexed by UTF-8 character, not by byte, so a multibyte character is never split in half
    const auto& str = args[1].value;
    size_t pos = 0;
    for (size_t i = 0; i < index && pos < str.size(); i++)
        pos += utf8SequenceLength(str, pos);

    if (pos >= str.size())
        return UTTE_ERROR(UTTE_PARSE_STATUS_OUT_OF_BOUNDS);
    return { .value = str.substr(pos, utf8SequenceLength(str, pos)), .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };
}

// Shared by switch and cond. Arguments from `start` on are positional (test, branch) pairs, optionally followed by a
// single fallback branch — an odd argument out at the end. switch compares each test against the subject; cond reads
// each test as a boolean. A branch, like an `if` branch, is either a deferred {{ func ... }} body or an eagerly
// evaluated value; see CoreFuncs::evaluateBranch.
static UTTE::Variable evaluateBranchChain(std::vector<UTTE::Variable>& args, const size_t start, const UTTE::Variable* subject, UTTE::Generator* generator) noexcept
{
    size_t i = start;
    for (; (i + 1) < args.size(); i += 2)
    {
        const auto& test = args[i];
        // A test must be an already-evaluated value. A deferred {{ func ... }} in a test position is never evaluated
        // as a condition, and silently comparing its raw text would hide the mistake. cond additionally reads its
        // tests as booleans, which an array/map cannot be
        if (test.type == UTTE_VARIABLE_TYPE_HINT_FUNCTION || (subject == nullptr && !isBooleanOperand(test)))
            return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_TYPE);

        const bool bMatched = subject != nullptr ? (*subject == test) : UTTE::CoreFuncs::getBooleanV(test.value);
        if (bMatched)
            return UTTE::CoreFuncs::evaluateBranch(generator, std::move(args[i + 1]));
    }

    // An odd argument out is the fallback branch
    if (i < args.size())
        return UTTE::CoreFuncs::evaluateBranch(generator, std::move(args[i]));

    // No case matched and no fallback branch was supplied: return an empty value.
    return { .value = "", .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };
}

UTTE::Variable UTTE::CoreFuncs::funcSwitch(std::vector<Variable>& args, UTTE::Generator* generator) noexcept
{
    if (args.size() < 2)
        return UTTE_ERROR(UTTE_PARSE_STATUS_OUT_OF_BOUNDS);

    // The subject is compared against already-evaluated tests, so a deferred body cannot be one: it would only ever
    // fall through to the fallback
    if (args[1].type == UTTE_VARIABLE_TYPE_HINT_FUNCTION)
        return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_TYPE);

    // Cases start at index 2; each is compared against the subject at args[1]. The subject is copied because the
    // matched branch is moved out of the same vector
    const Variable subject = args[1];
    return evaluateBranchChain(args, 2, &subject, generator);
}

UTTE::Variable UTTE::CoreFuncs::funcCond(std::vector<Variable>& args, UTTE::Generator* generator) noexcept
{
    if (args.size() < 2)
        return UTTE_ERROR(UTTE_PARSE_STATUS_OUT_OF_BOUNDS);

    // Tests start at index 1 and are evaluated as booleans (no subject value).
    return evaluateBranchChain(args, 1, nullptr, generator);
}

UTTE::Variable UTTE::CoreFuncs::funcFor(std::vector<Variable>& args, UTTE::Generator* generator) noexcept
{
    // 4 arguments iterate an array with one iterator, 5 iterate a map with a key and a value iterator
    if (args.size() != 4 && args.size() != 5)
        return UTTE_ERROR(UTTE_PARSE_STATUS_OUT_OF_BOUNDS);

    const bool bMap = args.size() == 5;
    const Variable& body = args.back();
    const Variable& collection = args[args.size() - 2];

    if (body.type != UTTE_VARIABLE_TYPE_HINT_FUNCTION)
        return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_TYPE);
    if (collection.type != (bMap ? UTTE_VARIABLE_TYPE_HINT_MAP : UTTE_VARIABLE_TYPE_HINT_ARRAY))
        return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_TYPE);

    // The iterator variables read the current element through these slots. They are declared before `gen` so they
    // outlive it, and the iterator callbacks only ever run while the loop body is being rendered in `gen`. Each
    // callback captures one reference, which fits std::function's inline storage, so an iteration only repoints a
    // slot: no std::function is rebuilt and no element string is copied until a body actually reads the iterator.
    const utte_string* currentKey = nullptr;
    const utte_string* currentValue = nullptr;

    // Renders the body. It resolves names through the parent chain, so its own registry only ever holds the loop's
    // iterator variable(s) as an overlay. Parsing leaves the template intact, so the body is loaded once and rendered
    // once per element
    Generator gen(generator);
    gen.loadFromString(body.value);
    gen.pushFunction({ .name = args[1].value, .function = [&currentKey](std::vector<Variable>&, Generator*) -> Variable
    {
        return { .value = *currentKey, .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };
    } });
    if (bMap)
    {
        gen.pushFunction({ .name = args[2].value, .function = [&currentValue](std::vector<Variable>&, Generator*) -> Variable
        {
            return { .value = *currentValue, .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };
        } });
    }

    Variable result{};
    size_t remaining = 0;
    const auto renderBody = [&]() -> ParseResultStatus
    {
        const auto r = gen.parse();
        if (r.status != UTTE_PARSE_STATUS_SUCCESS)
            return r.status;

        // Size the result from the first iteration, so the remaining ones append without reallocating
        if (result.value.empty())
            result.value.reserve(r.result->size() * remaining);
        result.value += *r.result;
        --remaining;
        return r.status;
    };

    if (bMap)
    {
        const auto* map = getMap(collection);
        if (map == nullptr)
            return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_VALUE);

        remaining = map->size();
        for (const auto& a : *map)
        {
            currentKey = &a.first;
            currentValue = &a.second;
            if (const auto status = renderBody(); status != UTTE_PARSE_STATUS_SUCCESS)
                return UTTE_ERROR(status);
        }
    }
    else
    {
        const auto* array = getArray(collection);
        if (array == nullptr)
            return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_VALUE);

        remaining = array->size();
        for (const auto& a : *array)
        {
            currentKey = &a;
            if (const auto status = renderBody(); status != UTTE_PARSE_STATUS_SUCCESS)
                return UTTE_ERROR(status);
        }
    }
    return result;
}

template<bool equal>
static inline UTTE::Variable funcBooleanCompare(std::vector<UTTE::Variable>& args) noexcept
{
    // Need the name plus at least two operands to compare; "{{ == a }}" is meaningless, so treat it as an error
    // (matching the arity requirement of the other n-ary boolean ops).
    if (args.size() < 3)
        return UTTE_ERROR(UTTE_PARSE_STATUS_OUT_OF_BOUNDS);

    UTTE::Variable result = { .value = "1", .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };
    const UTTE::Variable& variable = args[1];
    for (size_t i = 2; i < args.size(); i++)
    {
        bool cond;
        if constexpr (equal)
            cond = variable != args[i];
        else
            cond = variable == args[i];

        if (cond)
        {
            result.value[0] = '0';
            break;
        }
    }

    return result;
}

UTTE::Variable UTTE::CoreFuncs::funcBoolEqual(std::vector<Variable>& args, UTTE::Generator*) noexcept
{
    return funcBooleanCompare<true>(args);
}

UTTE::Variable UTTE::CoreFuncs::funcBoolNotEqual(std::vector<Variable>& args, UTTE::Generator*) noexcept
{
    return funcBooleanCompare<false>(args);
}

UTTE::Variable UTTE::CoreFuncs::funcBoolNot(std::vector<Variable>& args, UTTE::Generator*) noexcept
{
    // Exactly one operand: extra ones used to be silently ignored
    if (args.size() != 2)
        return UTTE_ERROR(UTTE_PARSE_STATUS_OUT_OF_BOUNDS);
    if (!isBooleanOperand(args[1]))
        return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_TYPE);

    return { .value = getBooleanV(args[1].value) ? "0" : "1", .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };
}

// && and ||: the result is `shortCircuit` as soon as an operand reads as `shortCircuit`, otherwise the opposite. Every
// operand is type-checked, even past the deciding one, so a malformed expression is reported regardless of the values
template<bool shortCircuit>
static UTTE::Variable funcBooleanFold(std::vector<UTTE::Variable>& args) noexcept
{
    if (args.size() < 3)
        return UTTE_ERROR(UTTE_PARSE_STATUS_OUT_OF_BOUNDS);

    bool bResult = !shortCircuit;
    for (size_t i = 1; i < args.size(); i++)
    {
        if (!isBooleanOperand(args[i]))
            return UTTE_ERROR(UTTE_PARSE_STATUS_INVALID_TYPE);
        if (UTTE::CoreFuncs::getBooleanV(args[i].value) == shortCircuit)
            bResult = shortCircuit;
    }
    return { .value = bResult ? "1" : "0", .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };
}

UTTE::Variable UTTE::CoreFuncs::funcBoolAnd(std::vector<Variable>& args, UTTE::Generator*) noexcept
{
    return funcBooleanFold<false>(args);
}

UTTE::Variable UTTE::CoreFuncs::funcBoolOr(std::vector<Variable>& args, UTTE::Generator*) noexcept
{
    return funcBooleanFold<true>(args);
}

UTTE::Variable UTTE::CoreFuncs::funcFunc(std::vector<Variable>& args, UTTE::Generator*) noexcept
{
    if (args.size() > 1)
    {
        args[1].type = UTTE_VARIABLE_TYPE_HINT_FUNCTION;
        return std::move(args[1]);
    }
    return Variable{ .value = "", .type = UTTE_VARIABLE_TYPE_HINT_FUNCTION };
}

UTTE::Variable UTTE::CoreFuncs::funcRaw(std::vector<Variable>& args, UTTE::Generator*) noexcept
{
    // First argument will be the raw string. If no second value exists return empty
    return args.size() > 1 ? std::move(args[1]) : Variable{ .value = "", .type = UTTE_VARIABLE_TYPE_HINT_NORMAL };
}

UTTE::Variable UTTE::CoreFuncs::funcComment(std::vector<Variable>&, UTTE::Generator*) noexcept
{
    return
    {
        .value = "",
        .type = UTTE_VARIABLE_TYPE_HINT_NORMAL,
        .status = UTTE_PARSE_STATUS_SUCCESS,
        ._internalBoolComment = true,
    };
}

UTTE::Variable UTTE::CoreFuncs::funcList(std::vector<Variable>& args, UTTE::Generator* generator) noexcept
{
    // Allocated in the root generator, so a list built inside a branch or loop body outlives that body. It is released
    // when the root starts its next top-level parse
    auto& arr = generator->requestTemporaryArray();
    if (args.size() > 1)
        arr.reserve(args.size() - 1);
    for (size_t i = 1; i < args.size(); i++)
        arr.push_back(std::move(args[i].value));

    return UTTE::Generator::makeArray(arr);
}

bool UTTE::CoreFuncs::getBooleanV(const utte_string& str) noexcept
{
    if (str.empty())
        return false;
    if (str.size() == 1)
        return str[0] != '0';
    if (str.size() != 5)
        return true;

    // Case-insensitive "false"
    constexpr char falseString[] = "false";
    for (size_t i = 0; i < 5; i++)
    {
        char c = str[i];
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
        if (c != falseString[i])
            return true;
    }
    return false;
}

std::vector<utte_string>* UTTE::CoreFuncs::getArray(const UTTE::Variable& variable) noexcept
{
    if (variable.type != UTTE_VARIABLE_TYPE_HINT_ARRAY)
        return nullptr;

    // Arrays encode their pointer as raw bytes (see Generator::encodePointer); decodePointer hands it back as an
    // intptr_t, so reinterpret that integer back into the concrete pointer type.
    return reinterpret_cast<std::vector<utte_string>*>(Generator::decodePointer(variable.value));
}

utte_map<utte_string, utte_string>* UTTE::CoreFuncs::getMap(const UTTE::Variable& variable) noexcept
{
    if (variable.type != UTTE_VARIABLE_TYPE_HINT_MAP)
        return nullptr;

    // Maps encode their pointer as raw bytes (see Generator::encodePointer); decodePointer hands it back as an
    // intptr_t, so reinterpret that integer back into the concrete pointer type.
    return reinterpret_cast<utte_map<utte_string, utte_string>*>(Generator::decodePointer(variable.value));
}

UTTE::Variable UTTE::CoreFuncs::funcDict(std::vector<Variable>& args, Generator* generator) noexcept
{
    // Allocated in the root generator, so a dict built inside a branch or loop body outlives that body. It is released
    // when the root starts its next top-level parse
    auto& map = generator->requestTemporaryMap();
    // Duplicate keys are intentionally ignored: insert() keeps the first occurrence, so {{ dict a 1 a 2 }} yields
    // { a: "1" }
    for (size_t i = 2; i < args.size(); i += 2)
        map.insert({ args[i - 1].value, args[i].value });

    // With an odd number of key/value arguments the last key has no value. The check is for even because the function
    // name adds 1
    if (args.size() % 2 == 0)
        map.insert({ args.back().value, "" });

    return Generator::makeMap(map);
}
