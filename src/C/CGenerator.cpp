#include "CGenerator.h"
#include "../Generator.hpp"
#include <cstdlib>
#include <cstring>
#include <cstdint>

static UTTE::Generator* toGenerator(UTTE_CGenerator* generator) noexcept
{
    return reinterpret_cast<UTTE::Generator*>(generator);
}

static UTTE_CGenerator* toCGenerator(UTTE::Generator* generator) noexcept
{
    return reinterpret_cast<UTTE_CGenerator*>(generator);
}

static UTTE::Function* toFunction(UTTE_CFunctionHandle* handle) noexcept
{
    return reinterpret_cast<UTTE::Function*>(handle);
}

static UTTE_CFunctionHandle* toHandle(const UTTE::Function* function) noexcept
{
    return reinterpret_cast<UTTE_CFunctionHandle*>(const_cast<UTTE::Function*>(function));
}

// Since the geniuses who standardise C think it's a good idea to add this in 2023
static char* UTTE_strdup(const char* str, const size_t len) noexcept
{
    const auto buffer = static_cast<char*>(malloc(len + 1));
    if (buffer)
    {
        memcpy(buffer, str, len);
        buffer[len] = '\0';
    }
    return buffer;
}

static char* UTTE_strdup(const utte_string& str) noexcept
{
    return UTTE_strdup(str.data(), str.size());
}

static bool isHandleType(const UTTE_VariableTypeHint type) noexcept
{
    return type == UTTE_VARIABLE_TYPE_HINT_ARRAY || type == UTTE_VARIABLE_TYPE_HINT_MAP;
}

// Array/map handles cross the C boundary as fixed-width hexadecimal text instead of the raw pointer bytes the C++ side
// uses, so every C-side value is an ordinary NUL-terminated string: strlen/strdup are safe on all of them, and a
// malformed handle is detectable instead of being read past its end
static constexpr size_t hexHandleLength = sizeof(std::intptr_t) * 2;

static utte_string toHex(const std::intptr_t value) noexcept
{
    auto bits = static_cast<std::uintptr_t>(value);
    utte_string out(hexHandleLength, '0');
    for (size_t i = hexHandleLength; i-- > 0; bits >>= 4)
        out[i] = "0123456789abcdef"[bits & 0xF];
    return out;
}

static std::intptr_t fromHex(const char* str) noexcept
{
    if (str == nullptr)
        return 0;

    std::uintptr_t bits = 0;
    // Stops at the first non-digit, which includes the terminator, so a short string is never read past its end
    for (size_t i = 0; i < hexHandleLength; i++)
    {
        const char c = str[i];
        std::uintptr_t digit;
        if (c >= '0' && c <= '9')
            digit = static_cast<std::uintptr_t>(c - '0');
        else if (c >= 'a' && c <= 'f')
            digit = static_cast<std::uintptr_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            digit = static_cast<std::uintptr_t>(c - 'A' + 10);
        else
            return 0;
        bits = (bits << 4) | digit;
    }
    return str[hexHandleLength] == '\0' ? static_cast<std::intptr_t>(bits) : 0;
}

// Reconstructs a C++ Variable from a UTTE_CVariable crossing the C boundary, turning a hexadecimal array/map handle
// back into the C++ encoding
static UTTE::Variable UTTE_toVariable(const UTTE_CVariable& var) noexcept
{
    UTTE::Variable out;
    out.type = var.type;
    out.status = var.status;
    if (isHandleType(var.type))
        out.value = UTTE::Generator::encodePointer(fromHex(var.value));
    else if (var.value != nullptr)
        out.value.assign(var.value);
    return out;
}

// The C form of a C++ value's text: handles become hexadecimal
static utte_string UTTE_toCText(const UTTE::Variable& var) noexcept
{
    return isHandleType(var.type) ? toHex(UTTE::Generator::decodePointer(var.value)) : var.value;
}

// A C++ value as a heap-allocated UTTE_CVariable owned by the caller
static UTTE_CVariable UTTE_toHeapCVariable(const UTTE::Variable& var) noexcept
{
    return { .value = UTTE_strdup(UTTE_toCText(var)), .type = var.type, .bDeallocate = true, .status = var.status };
}

// Adapts a C callback to the C++ calling convention. Shared by pushFunction, setFunction and modify. A NULL callback
// becomes an empty std::function, which the parser treats as an unregistered name
static std::function<UTTE::Func> UTTE_wrapCallback(const UTTE_CFunctionCallback callback) noexcept
{
    if (callback == nullptr)
        return {};

    return [callback](std::vector<UTTE::Variable>& args, UTTE::Generator* gen) -> UTTE::Variable
    {
        std::vector<UTTE_CVariable> cvars;
        cvars.reserve(args.size());

        // Storage for the hexadecimal text of handle arguments. Reserved up front so it never reallocates: the C
        // values point into these strings
        std::vector<utte_string> handles;
        handles.reserve(args.size());

        for (auto& a : args)
        {
            const char* value = a.value.c_str();
            if (isHandleType(a.type))
                value = handles.emplace_back(UTTE_toCText(a)).c_str();
            cvars.push_back({ .value = value, .type = a.type, .bDeallocate = false, .status = a.status });
        }
        const auto result = callback(cvars.data(), cvars.size(), toCGenerator(gen));

        UTTE::Variable ret = UTTE_toVariable(result);

        // Since non-string-literals will need heap allocation to be added to UTTE_CVariable safely, we can deallocate
        // them here if the user informs us using this boolean
        UTTE_CGenerator_tryFreeCVariable(&result);
        return ret;
    };
}

UTTE_CGenerator* UTTE_CGenerator_allocate(void)
{
    return toCGenerator(new UTTE::Generator);
}

UTTE_CGenerator* UTTE_CGenerator_allocateChild(UTTE_CGenerator* parent)
{
    return toCGenerator(new UTTE::Generator(toGenerator(parent)));
}

UTTE_InitialisationResult UTTE_CGenerator_loadFromFile(UTTE_CGenerator* generator, const char* location)
{
    if (location == nullptr)
    {
        toGenerator(generator)->loadFromString({});
        return UTTE_INITIALISATION_RESULT_INVALID_ARGUMENT;
    }
    return toGenerator(generator)->loadFromFile(location);
}

UTTE_InitialisationResult UTTE_CGenerator_loadFromString(UTTE_CGenerator* generator, const char* str)
{
    if (str == nullptr)
    {
        toGenerator(generator)->loadFromString({});
        return UTTE_INITIALISATION_RESULT_INVALID_ARGUMENT;
    }
    return toGenerator(generator)->loadFromString(str);
}

UTTE_CParseResult UTTE_CGenerator_parse(UTTE_CGenerator* generator)
{
    const auto tmp = toGenerator(generator)->parse();

    // tmp.result points at the generator's own output buffer, which outlives this call
    return { .status = tmp.status, .result = tmp.result->c_str(), .length = tmp.result->size() };
}

void UTTE_CGenerator_setStrict(UTTE_CGenerator* generator, const bool bStrict)
{
    toGenerator(generator)->setStrict(bStrict);
}

bool UTTE_CGenerator_isStrict(UTTE_CGenerator* generator)
{
    return toGenerator(generator)->isStrict();
}

void UTTE_CGenerator_setMaxDepth(UTTE_CGenerator* generator, const size_t depth)
{
    toGenerator(generator)->setMaxDepth(depth);
}

size_t UTTE_CGenerator_getMaxDepth(UTTE_CGenerator* generator)
{
    return toGenerator(generator)->getMaxDepth();
}

UTTE_CFunctionHandle* UTTE_CGenerator_pushVariable(UTTE_CGenerator* generator, const UTTE_CVariable var, const char* name)
{
    // A NULL name cannot become a registry key. Still honour bDeallocate so the mistake doesn't also leak the value
    if (name == nullptr)
    {
        UTTE_CGenerator_tryFreeCVariable(&var);
        return nullptr;
    }

    auto& func = toGenerator(generator)->pushVariable(UTTE_toVariable(var), name);
    UTTE_CGenerator_tryFreeCVariable(&var);
    return toHandle(&func);
}

UTTE_CFunctionHandle* UTTE_CGenerator_pushFunction(UTTE_CGenerator* generator, const UTTE_CFunction f)
{
    // A NULL name cannot become a registry key, and a NULL callback could never be called
    if (f.name == nullptr || f.function == nullptr)
    {
        if (f.bDeallocate)
            free(const_cast<char*>(f.name));
        return nullptr;
    }

    auto& func = toGenerator(generator)->pushFunction({ .name = f.name, .function = UTTE_wrapCallback(f.function), ._internalOwner = nullptr });

    if (f.bDeallocate)
        free(const_cast<char*>(f.name));
    return toHandle(&func);
}

bool UTTE_CGenerator_setVariable(UTTE_CGenerator* generator, const char* name, const UTTE_CVariable* variable)
{
    if (variable == nullptr)
        return false;

    // A NULL name can never match a registry entry. Still honour bDeallocate so the mistake doesn't also leak the value
    if (name == nullptr)
    {
        UTTE_CGenerator_tryFreeCVariable(variable);
        return false;
    }

    const auto result = toGenerator(generator)->setVariable(name, UTTE_toVariable(*variable));
    UTTE_CGenerator_tryFreeCVariable(variable);
    return result;
}

bool UTTE_CGenerator_setFunction(UTTE_CGenerator* generator, const char* name, UTTE_CFunctionCallback event)
{
    if (name == nullptr || event == nullptr)
        return false;

    return toGenerator(generator)->setFunction(name, UTTE_wrapCallback(event));
}

UTTE_CFunctionHandle* UTTE_CGenerator_findFunction(UTTE_CGenerator* generator, const char* name)
{
    if (name == nullptr)
        return nullptr;
    return toHandle(toGenerator(generator)->findFunction(name));
}

UTTE_CVariable UTTE_CGenerator_makeArray(UTTE_CGenerator* generator, char** arr, const size_t size)
{
    if (arr == nullptr && size > 0)
        return { .value = nullptr, .type = UTTE_VARIABLE_TYPE_HINT_ARRAY, .bDeallocate = false, .status = UTTE_PARSE_STATUS_INVALID_VALUE };

    auto& vector = toGenerator(generator)->requestArrayWithGC();
    vector.reserve(size);

    for (size_t i = 0; i < size; i++)
        vector.emplace_back(arr[i] != nullptr ? arr[i] : "");

    return UTTE_toHeapCVariable(UTTE::Generator::makeArray(vector));
}

UTTE_CVariable UTTE_CGenerator_makeMap(UTTE_CGenerator* generator, UTTE_CPair* map, const size_t size)
{
    if (map == nullptr && size > 0)
        return { .value = nullptr, .type = UTTE_VARIABLE_TYPE_HINT_MAP, .bDeallocate = false, .status = UTTE_PARSE_STATUS_INVALID_VALUE };

    auto& dict = toGenerator(generator)->requestMapWithGC();

    for (size_t i = 0; i < size; i++)
        dict.insert({ map[i].key != nullptr ? map[i].key : "", map[i].val != nullptr ? map[i].val : "" });

    return UTTE_toHeapCVariable(UTTE::Generator::makeMap(dict));
}

char* UTTE_CGenerator_encodePointer(const intptr_t value)
{
    // Same ownership convention as makeArray/makeMap (free() it, or hand it to a UTTE_CVariable with bDeallocate=true)
    return UTTE_strdup(toHex(value));
}

void UTTE_CGenerator_free(UTTE_CGenerator* generator)
{
    delete toGenerator(generator);
}

void UTTE_CGenerator_tryFreeCVariable(const UTTE_CVariable* var)
{
    if (var != nullptr && var->bDeallocate)
        free(const_cast<char*>(var->value));
}

bool UTTE_CGenerator_modify(UTTE_CFunctionHandle* handle, const UTTE_CFunction function)
{
    auto* f = toFunction(handle);

    // Rename first, so a failed rename leaves the function untouched. A rename must go through the owning generator's
    // registry, because the name is the registry's key. renameFunction re-keys the entry without moving it, so this
    // handle stays valid afterwards. A function that was never pushed through a generator (no owner) cannot be renamed
    bool bSuccess = f != nullptr;
    if (bSuccess && function.name != nullptr && function.name[0] != '\0')
        bSuccess = f->_internalOwner != nullptr && f->_internalOwner->renameFunction(*f, function.name);

    if (bSuccess && function.function != nullptr)
        f->function = UTTE_wrapCallback(function.function);

    // Deallocate the name if needed
    if (function.bDeallocate)
        free(const_cast<char*>(function.name));
    return bSuccess;
}

const char* UTTE_CGenerator_getName(UTTE_CFunctionHandle* handle)
{
    return handle != nullptr ? toFunction(handle)->name.c_str() : nullptr;
}

bool UTTE_CoreFuncs_getBooleanV(const char* str)
{
    return str != nullptr && UTTE::CoreFuncs::getBooleanV(str);
}

intptr_t UTTE_CoreFuncs_decodePointer(const char* value)
{
    return fromHex(value);
}

UTTE_CVariable UTTE_CoreFuncs_evaluateBranch(UTTE_CGenerator* generator, const UTTE_CVariable* branch)
{
    if (branch == nullptr)
        return { .value = nullptr, .type = UTTE_VARIABLE_TYPE_HINT_NORMAL, .bDeallocate = false, .status = UTTE_PARSE_STATUS_INVALID_VALUE };
    return UTTE_toHeapCVariable(UTTE::CoreFuncs::evaluateBranch(toGenerator(generator), UTTE_toVariable(*branch)));
}

char** UTTE_CoreFuncs_getArray(const UTTE_CVariable* variable, size_t* size)
{
    if (size == nullptr)
        return nullptr;
    *size = 0;
    if (variable == nullptr)
        return nullptr;

    const auto* arr = UTTE::CoreFuncs::getArray(UTTE_toVariable(*variable));
    if (arr == nullptr)
        return nullptr;

    // + 1 so an empty array still yields a non-NULL buffer — malloc(0) may legally return NULL, which callers could
    // not tell apart from the error return
    const auto result = static_cast<char**>(malloc((arr->size() + 1) * sizeof(char*)));
    if (result == nullptr)
        return nullptr;

    for (size_t i = 0; i < arr->size(); i++)
    {
        result[i] = UTTE_strdup((*arr)[i]);
        if (result[i] == nullptr)
        {
            // Roll back the elements duplicated so far so an allocation failure doesn't leak
            UTTE_CoreFuncs_freeArray(result, i);
            return nullptr;
        }
    }
    *size = arr->size();
    return result;
}

UTTE_CPair* UTTE_CoreFuncs_getMap(const UTTE_CVariable* variable, size_t* size)
{
    if (size == nullptr)
        return nullptr;
    *size = 0;
    if (variable == nullptr)
        return nullptr;

    auto* map = UTTE::CoreFuncs::getMap(UTTE_toVariable(*variable));
    if (map == nullptr)
        return nullptr;

    // + 1 so an empty map still yields a non-NULL buffer — malloc(0) may legally return NULL, which callers could
    // not tell apart from the error return
    const auto result = static_cast<UTTE_CPair*>(malloc((map->size() + 1) * sizeof(UTTE_CPair)));
    if (result == nullptr)
        return nullptr;

    size_t i = 0;
    for (auto& a : *map)
    {
        result[i].key = UTTE_strdup(a.first);
        result[i].val = UTTE_strdup(a.second);
        if (result[i].key == nullptr || result[i].val == nullptr)
        {
            // Free the partially-filled pair (free(NULL) is a no-op), then roll back the fully duplicated ones so an
            // allocation failure doesn't leak
            free(result[i].key);
            free(result[i].val);
            UTTE_CoreFuncs_freeMap(result, i);
            return nullptr;
        }
        ++i;
    }
    *size = map->size();
    return result;
}

void UTTE_CoreFuncs_freeArray(char** array, const size_t size)
{
    if (array == nullptr)
        return;
    for (size_t i = 0; i < size; i++)
        free(array[i]);
    free(array);
}

void UTTE_CoreFuncs_freeMap(UTTE_CPair* map, const size_t size)
{
    if (map == nullptr)
        return;
    for (size_t i = 0; i < size; i++)
    {
        free(map[i].val);
        free(map[i].key);
    }
    free(map);
}
