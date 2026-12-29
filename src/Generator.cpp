#include "Generator.hpp"
#include <cstring>
#include <fstream>
#include <utility>

UTTE::Generator::Generator() noexcept
{
    installStandardLibrary();
}

UTTE::Generator::Generator(Generator* parentGenerator) noexcept
    : parent(parentGenerator)
{
    if (parent == nullptr)
        installStandardLibrary();
}

UTTE::Generator::Generator(Generator&& other) noexcept
    : data(std::move(other.data)),
      output(std::move(other.output)),
      parent(other.parent),
      functions(std::move(other.functions)),
      bStrict(other.bStrict),
      maxDepth(other.maxDepth),
      depth(other.depth),
      pools(std::move(other.pools))
{
    other.functions.clear();
    other.parent = nullptr;
    adoptFunctions(&other);
}

UTTE::Generator& UTTE::Generator::operator=(Generator&& other) noexcept
{
    if (this == &other)
        return *this;

    data = std::move(other.data);
    output = std::move(other.output);
    parent = other.parent;
    functions = std::move(other.functions);
    bStrict = other.bStrict;
    maxDepth = other.maxDepth;
    depth = other.depth;
    pools = std::move(other.pools);

    other.functions.clear();
    other.parent = nullptr;
    adoptFunctions(&other);
    return *this;
}

void UTTE::Generator::installStandardLibrary() noexcept
{
    static constexpr std::pair<const char*, Func*> standardLibrary[]
    {
        { "func",       CoreFuncs::funcFunc         },
        { "raw",        CoreFuncs::funcRaw          },
        { "comment",    CoreFuncs::funcComment      },
        { "if",         CoreFuncs::funcIf           },
        { "switch",     CoreFuncs::funcSwitch       },
        { "at",         CoreFuncs::funcAt           },
        { "cond",       CoreFuncs::funcCond         },
        { "for",        CoreFuncs::funcFor          },
        { "==",         CoreFuncs::funcBoolEqual    },
        { "!=",         CoreFuncs::funcBoolNotEqual },
        { "!",          CoreFuncs::funcBoolNot      },
        { "&&",         CoreFuncs::funcBoolAnd      },
        { "||",         CoreFuncs::funcBoolOr       },
        { "list",       CoreFuncs::funcList         },
        { "dict",       CoreFuncs::funcDict         },
    };

    functions.reserve(std::size(standardLibrary));
    for (const auto& [name, function] : standardLibrary)
        functions.try_emplace(name, Function{ .name = name, .function = function, ._internalOwner = this });
}

void UTTE::Generator::adoptFunctions(const Generator* previous) noexcept
{
    for (auto& [name, f] : functions)
        if (f._internalOwner == previous)
            f._internalOwner = this;
}

UTTE::Generator& UTTE::Generator::root() noexcept
{
    auto g = this;
    while (g->parent != nullptr)
        g = g->parent;
    return *g;
}

const UTTE::Generator& UTTE::Generator::root() const noexcept
{
    auto g = this;
    while (g->parent != nullptr)
        g = g->parent;
    return *g;
}

UTTE::Generator::DepthGuard::DepthGuard(Generator& generator) noexcept
    : depth(generator.root().depth)
{
    bWithinLimit = ++depth <= generator.getMaxDepth();
}

UTTE::Generator::DepthGuard::~DepthGuard() noexcept
{
    --depth;
}

const UTTE::Function* UTTE::Generator::findFunction(const utte_string& name) const noexcept
{
    // Search this generator's own registry first, then fall through to the parent chain. This gives inner scopes
    // (e.g. a for-loop's iterator variable) precedence over outer ones while still resolving the standard library and
    // user-pushed values held by the root. Each registry is hashed by name, so a lookup is O(1) per scope.
    for (auto g = this; g != nullptr; g = g->parent)
    {
        const auto f = g->functions.find(name);
        if (f != g->functions.end())
            return &f->second;
    }
    return nullptr;
}

bool UTTE::Generator::isSpecialFunctionName(const utte_string& name) noexcept
{
    for (const auto special : specialFunctionNames)
        if (name == special)
            return true;
    return false;
}

const UTTE::Function* UTTE::Generator::findSpecialFunction(const utte_string& name) const noexcept
{
    // The name decides whether an expression gets body-preserving parsing; the lookup itself goes through the normal
    // scope chain so an override pushed into any scope is the one that runs
    return isSpecialFunctionName(name) ? findFunction(name) : nullptr;
}

void UTTE::Generator::setStrict(const bool bStrictLookup) noexcept
{
    root().bStrict = bStrictLookup;
}

bool UTTE::Generator::isStrict() const noexcept
{
    return root().bStrict;
}

void UTTE::Generator::setMaxDepth(const size_t newMaxDepth) noexcept
{
    root().maxDepth = newMaxDepth;
}

size_t UTTE::Generator::getMaxDepth() const noexcept
{
    return root().maxDepth;
}

UTTE::InitialisationResult UTTE::Generator::loadFromFile(const utte_string& location) noexcept
{
    // Every failure path leaves the template empty, so a parse after a failed load cannot render the previous one
    data.clear();

    // Binary mode: text mode on Windows collapses CRLF pairs, so read() returns fewer bytes than the tellg()-based
    // size and the tail of `data` would be left as NUL padding. c_str() rather than the string itself, because
    // std::ifstream only accepts std::string and a custom utte_string need not convert to it
    std::ifstream in(location.c_str(), std::ios::binary);
    if (!in)
        return UTTE_INITIALISATION_RESULT_INVALID_FILE;
    in.seekg(0, std::ios::end);

    const std::streamoff size = in.tellg();
    if (size < 0)
        return UTTE_INITIALISATION_RESULT_INVALID_FILE;
    data.resize(static_cast<size_t>(size));

    in.seekg(0);
    if (size > 0 && !in.read(data.data(), static_cast<std::streamsize>(size)))
    {
        data.clear();
        return UTTE_INITIALISATION_RESULT_INVALID_FILE;
    }
    return UTTE_INITIALISATION_RESULT_SUCCESS;
}

UTTE::InitialisationResult UTTE::Generator::loadFromString(const utte_string& str) noexcept
{
    data = str;
    return UTTE_INITIALISATION_RESULT_SUCCESS;
}

UTTE::Function& UTTE::Generator::pushVariable(UTTE::Variable var, const utte_string& name) noexcept
{
    return pushFunction(
        Function
        {
            .name = name,
            .function = [v = std::move(var)](std::vector<Variable>&, Generator*) -> Variable
            {
                return v;
            },
        }
    );
}

bool UTTE::Generator::setVariable(const utte_string& name, UTTE::Variable variable) noexcept
{
    return setFunction(name, [v = std::move(variable)](std::vector<Variable>&, Generator*) -> Variable
    {
        return v;
    });
}

bool UTTE::Generator::setFunction(const utte_string& name, std::function<Func> event) noexcept
{
    if (!event)
        return false;

    for (auto g = this; g != nullptr; g = g->parent)
    {
        const auto f = g->functions.find(name);
        if (f != g->functions.end())
        {
            f->second.function = std::move(event);
            return true;
        }
    }
    return false;
}

UTTE::Function& UTTE::Generator::pushFunction(const UTTE::Function& f) noexcept
{
    return pushFunction(Function(f));
}

UTTE::Function& UTTE::Generator::pushFunction(UTTE::Function&& f) noexcept
{
    const auto [it, bInserted] = functions.try_emplace(f.name);
    auto& stored = it->second;
    if (bInserted)
        stored = std::move(f);
    else
        stored.function = std::move(f.function);

    // The key is authoritative; keep the informational copy in step with it
    stored.name = it->first;
    stored._internalOwner = this;
    return stored;
}

bool UTTE::Generator::renameFunction(UTTE::Function& f, const utte_string& newName) noexcept
{
    // Locate the entry by address rather than by f.name: the name member is informational and may have been
    // overwritten, while the key is what the registry actually uses. Renaming is rare, so the scan is fine
    auto it = functions.begin();
    while (it != functions.end() && &it->second != &f)
        ++it;
    if (it == functions.end())
        return false;

    if (it->first == newName)
        return true;

    if (isSpecialFunctionName(it->first) || isSpecialFunctionName(newName) || functions.find(newName) != functions.end())
        return false;

    // Extracting and re-inserting the node never copies or moves the Function itself, so its address — and therefore
    // every existing reference or C API handle to it — stays valid.
    auto node = functions.extract(it);
    node.key() = newName;
    node.mapped().name = newName;
    functions.insert(std::move(node));
    return true;
}

UTTE::FunctionRegistry& UTTE::Generator::getFunctionsRegistry() noexcept
{
    return root().functions;
}

utte_string UTTE::Generator::encodePointer(const std::intptr_t value) noexcept
{
    utte_string out;
    out.resize(sizeof value);
    std::memcpy(out.data(), &value, sizeof value);
    return out;
}

std::intptr_t UTTE::Generator::decodePointer(const utte_string& value) noexcept
{
    std::intptr_t out = 0;
    if (value.size() == sizeof out)
        std::memcpy(&out, value.data(), sizeof out);
    return out;
}

UTTE::Generator::CollectionPools& UTTE::Generator::rootPools() noexcept
{
    auto& r = root();
    if (r.pools == nullptr)
        r.pools = std::make_unique<CollectionPools>();
    return *r.pools;
}

std::vector<utte_string>& UTTE::Generator::requestArrayWithGC() noexcept
{
    return rootPools().arrays.emplace_back();
}

utte_map<utte_string, utte_string>& UTTE::Generator::requestMapWithGC() noexcept
{
    return rootPools().maps.emplace_back();
}

std::vector<utte_string>& UTTE::Generator::requestTemporaryArray() noexcept
{
    return rootPools().temporaryArrays.emplace_back();
}

utte_map<utte_string, utte_string>& UTTE::Generator::requestTemporaryMap() noexcept
{
    return rootPools().temporaryMaps.emplace_back();
}

// The whitespace set that separates arguments inside an expression. '\r' is included so CRLF-authored templates
// don't glue a carriage return onto the last argument of a line.
static bool isSeparator(const char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\v' || c == '\n' || c == '\r';
}

// True when an expression opens at data[i]: data[i] and data[i + 1] are "{{" and no third '{' follows. In a longer run
// of braces the *last* pair opens and the braces before it are literal text, so "{{{ x }}" renders as "{" followed by
// the value of x. The document scanner, the argument cutter and the special-function body capture all use this, so
// they always agree on where expressions are.
static bool opensAt(const utte_string& data, const size_t i) noexcept
{
    return i + 1 < data.size() && data[i] == '{' && data[i + 1] == '{' && !(i + 2 < data.size() && data[i + 2] == '{');
}

// True when data[i] and data[i + 1] are "}}". Closers match leftmost: in "}}}" the first two braces close and the third
// is literal text, which mirrors the opener rule so "{{{ x }}}" renders as "{" + x + "}".
static bool closesAt(const utte_string& data, const size_t i) noexcept
{
    return i + 1 < data.size() && data[i] == '}' && data[i + 1] == '}';
}

// The index of the first expression opener at or after `from`, or npos
static size_t findOpener(const utte_string& data, size_t from) noexcept
{
    while ((from = data.find("{{", from)) != utte_string::npos)
    {
        if (opensAt(data, from))
            return from;
        ++from;
    }
    return utte_string::npos;
}

static bool isOnlySeparators(const utte_string& data, const size_t begin, const size_t end) noexcept
{
    for (size_t i = begin; i < end; i++)
        if (!isSeparator(data[i]))
            return false;
    return true;
}

UTTE::ParseResult UTTE::Generator::parse() noexcept
{
    // A top-level parse of the root starts a new document: the previous one's {{ list }} / {{ dict }} collections
    // can no longer be referenced by anything the template produced, so release them
    if (parent == nullptr && depth == 0 && pools != nullptr)
    {
        pools->temporaryArrays.clear();
        pools->temporaryMaps.clear();
    }

    output.clear();
    const DepthGuard guard(*this);
    if (!guard)
        return ParseResult{ .status = UTTE_PARSE_STATUS_DEPTH_EXCEEDED, .result = &output };

    output.reserve(data.size());

    // Tracks whether the document is a single expression padded by whitespace, see ParseResult::_internalBuffer
    size_t expressionCount = 0;
    bool bOnlyWhitespaceText = true;
    Variable sole{};

    size_t copyFrom = 0;
    for (size_t begin = findOpener(data, 0); begin != utte_string::npos; begin = findOpener(data, copyFrom))
    {
        // Plain text before the expression is copied verbatim; top-level text is never interpreted, so a stray "}}"
        // in it is literal output
        output.append(data, copyFrom, begin - copyFrom);
        bOnlyWhitespaceText = bOnlyWhitespaceText && isOnlySeparators(data, copyFrom, begin);

        size_t end = begin + 2;
        auto res = parseFunction(*this, end);
        if (res.status != UTTE_PARSE_STATUS_SUCCESS)
            return ParseResult{ .status = res.status, .result = &output };

        auto& value = res._internalBuffer;
        if (!value._internalBoolComment)
        {
            // An array/map is an encoded address with no text form, so it renders as nothing rather than as raw bytes
            if (value.type != UTTE_VARIABLE_TYPE_HINT_ARRAY && value.type != UTTE_VARIABLE_TYPE_HINT_MAP)
                output += value.value;

            if (++expressionCount == 1 && value.type != UTTE_VARIABLE_TYPE_HINT_NORMAL)
                sole = std::move(value);
        }
        // Output is never re-scanned: scanning resumes in the template, right after the expression
        copyFrom = end;
    }
    output.append(data, copyFrom, utte_string::npos);
    bOnlyWhitespaceText = bOnlyWhitespaceText && isOnlySeparators(data, copyFrom, data.size());

    ParseResult result{ .status = UTTE_PARSE_STATUS_SUCCESS, .result = &output };
    if (expressionCount == 1 && sole.type != UTTE_VARIABLE_TYPE_HINT_NORMAL && bOnlyWhitespaceText)
        result._internalBuffer = std::move(sole);
    return result;
}

UTTE::ParseResult UTTE::Generator::invoke(Generator& generator, const Function* f, std::vector<Variable>& args) noexcept
{
    ParseResult result{};
    // An empty callback would throw std::bad_function_call out of this noexcept parser; treat it as unregistered
    if (f == nullptr || !f->function)
    {
        if (generator.isStrict())
            result.status = UTTE_PARSE_STATUS_UNKNOWN_FUNCTION;
        return result;
    }

    result._internalBuffer = f->function(args, &generator);
    result.status = result._internalBuffer.status;
    return result;
}

UTTE::ParseResult UTTE::Generator::captureSpecialBody(Generator& generator, const Function& special, std::vector<Variable>& args, const size_t bodyStart, size_t& i) noexcept
{
    const auto& data = generator.data;

    // The body is everything up to the "}}" that closes this expression, taken verbatim: nested expressions are
    // counted to find that closer but are not evaluated
    size_t nesting = 0;
    for (size_t j = bodyStart; j < data.size(); j++)
    {
        if (opensAt(data, j))
        {
            ++nesting;
            ++j; // Step past the pair
        }
        else if (closesAt(data, j))
        {
            if (nesting == 0)
            {
                args.push_back({ .value = data.substr(bodyStart, j - bodyStart), .type = UTTE_VARIABLE_TYPE_HINT_NORMAL });
                i = j + 2;
                return invoke(generator, &special, args);
            }
            --nesting;
            ++j; // Step past the pair, so "}}}" is not counted as two overlapping closers
        }
    }
    return ParseResult{ .status = UTTE_PARSE_STATUS_EXPECTED_TERMINATION };
}

UTTE::ParseResult UTTE::Generator::parseFunction(UTTE::Generator& generator, size_t& i) noexcept
{
    const DepthGuard guard(generator);
    if (!guard)
        return ParseResult{ .status = UTTE_PARSE_STATUS_DEPTH_EXCEEDED };

    const auto& data = generator.data;
    std::vector<Variable> args;

    // The argument currently being cut is `carry` followed by data[tokenBegin, i). `carry` holds the part of the same
    // argument that came before a comment: a comment removes itself from the argument it sits in, so
    // "a{{ comment x }}b" is the single argument "ab", exactly as if the comment were not there
    size_t tokenBegin = utte_string::npos;
    utte_string carry;
    bool bCarry = false;

    const auto hasPending = [&]() -> bool
    {
        return bCarry || tokenBegin != utte_string::npos;
    };
    const auto takePending = [&](const size_t end) -> utte_string
    {
        utte_string token = std::move(carry);
        if (tokenBegin != utte_string::npos)
            token.append(data, tokenBegin, end - tokenBegin);
        carry = utte_string{};
        bCarry = false;
        tokenBegin = utte_string::npos;
        return token;
    };
    const auto flush = [&](const size_t end) -> void
    {
        if (hasPending())
            args.push_back({ .value = takePending(end), .type = UTTE_VARIABLE_TYPE_HINT_NORMAL });
    };

    while (i < data.size())
    {
        if (closesAt(data, i))
        {
            // Whatever is pending is the last argument: {{ f a}} works like {{ f a }}
            flush(i);
            i += 2;

            // An empty expression ({{ }}) renders as nothing
            if (args.empty())
                return ParseResult{};
            return invoke(generator, generator.findFunction(args[0].value), args);
        }

        if (opensAt(data, i))
        {
            // A special function's name glued to "{{" ({{ raw{{ x }} }}): there is no separator to consume, so the
            // body starts at the brace
            if (args.empty() && hasPending())
            {
                auto name = takePending(i);
                if (const Function* special = generator.findSpecialFunction(name))
                {
                    args.push_back({ .value = std::move(name), .type = UTTE_VARIABLE_TYPE_HINT_NORMAL });
                    return captureSpecialBody(generator, *special, args, i, i);
                }
                // Not special: put the name back so it is handled like any other pending text
                carry = std::move(name);
                bCarry = true;
            }

            const size_t expressionBegin = i;
            i += 2;
            auto res = parseFunction(generator, i);
            if (res.status != UTTE_PARSE_STATUS_SUCCESS)
                return res;

            if (res._internalBuffer._internalBoolComment)
            {
                // Keep the text before the comment pending, so text right after it continues the same argument
                if (tokenBegin != utte_string::npos)
                {
                    carry.append(data, tokenBegin, expressionBegin - tokenBegin);
                    bCarry = true;
                    tokenBegin = utte_string::npos;
                }
                continue;
            }

            // Text glued before a nested expression is an argument of its own, as is text glued after it:
            // {{ f a{{ x }}b }} has the arguments a, x and b
            flush(expressionBegin);
            args.push_back(std::move(res._internalBuffer));
            continue;
        }

        if (isSeparator(data[i]))
        {
            // Runs of separators collapse: only the first one after an argument ends it
            if (hasPending())
            {
                flush(i);
                // A special function's name: consume exactly this one separator, the body is everything after it
                if (args.size() == 1)
                    if (const Function* special = generator.findSpecialFunction(args[0].value))
                        return captureSpecialBody(generator, *special, args, i + 1, i);
            }
            ++i;
            continue;
        }

        if (tokenBegin == utte_string::npos)
            tokenBegin = i;
        ++i;
    }

    // A function frame only returns through its "}}". Running out of data means the expression was never closed
    return ParseResult{ .status = UTTE_PARSE_STATUS_EXPECTED_TERMINATION };
}

UTTE::Variable UTTE::Generator::makeArray(std::vector<utte_string>& arr) noexcept
{
    return { .value = encodePointer(reinterpret_cast<std::intptr_t>(&arr)), .type = UTTE_VARIABLE_TYPE_HINT_ARRAY };
}

UTTE::Variable UTTE::Generator::makeMap(utte_map<utte_string, utte_string>& map) noexcept
{
    return { .value = encodePointer(reinterpret_cast<std::intptr_t>(&map)), .type = UTTE_VARIABLE_TYPE_HINT_MAP };
}

bool UTTE::Variable::operator==(const UTTE::Variable &variable) const noexcept
{
    return (this->value == variable.value && this->type == variable.type );
}
