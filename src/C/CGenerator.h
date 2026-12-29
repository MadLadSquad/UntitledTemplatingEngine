#pragma once
#include "../Common.h"

#ifdef __cplusplus
extern "C"
{
#endif
    // Opaque handles. Distinct incomplete types, so passing a function handle where a generator is expected (or the
    // other way around) is a compile error
    typedef struct UTTE_CGenerator UTTE_CGenerator;
    typedef struct UTTE_CFunctionHandle UTTE_CFunctionHandle;

    /**
     * @brief A value crossing the C boundary. `value` is always a NUL-terminated C string.
     *
     * For ARRAY and MAP variables `value` is the collection's address as fixed-width hexadecimal text
     * (2 * sizeof(intptr_t) digits), as produced by UTTE_CGenerator_makeArray, UTTE_CGenerator_makeMap and
     * UTTE_CGenerator_encodePointer. Any other text in an ARRAY/MAP variable decodes to a NULL collection, which the
     * standard library reports as UTTE_PARSE_STATUS_INVALID_VALUE.
     */
    typedef struct MLS_PUBLIC_API UTTE_CVariable
    {
        const char* value;
        UTTE_VariableTypeHint type;
        bool bDeallocate;
        UTTE_ParseResultStatus status;
    } UTTE_CVariable;

    typedef UTTE_CVariable(*UTTE_CFunctionCallback)(UTTE_CVariable*, size_t, UTTE_CGenerator*);

    typedef struct MLS_PUBLIC_API UTTE_CParseResult
    {
        UTTE_ParseResultStatus status;
        // NUL-terminated, but the rendered text may itself contain NUL bytes: `length` is its full size
        const char* result;
        size_t length;
    } UTTE_CParseResult;

    typedef struct MLS_PUBLIC_API UTTE_CFunction
    {
        const char* name;
        UTTE_CFunctionCallback function;
        bool bDeallocate;
    } UTTE_CFunction;

    typedef struct MLS_PUBLIC_API UTTE_CPair
    {
        char* key;
        char* val;
    } UTTE_CPair;

    // Free with UTTE_CGenerator_free
    MLS_PUBLIC_API UTTE_CGenerator* UTTE_CGenerator_allocate(void);

    // Allocates a child scope of `parent` (see UTTE::Generator's child constructor): names it does not define resolve
    // through the parent chain, so rendering a template with it from inside a callback sees the caller's complete
    // environment, including loop iterators. `parent` must outlive it. A NULL parent allocates a root generator. Free
    // with UTTE_CGenerator_free
    MLS_PUBLIC_API UTTE_CGenerator* UTTE_CGenerator_allocateChild(UTTE_CGenerator* parent);

    // A NULL location/string is rejected with UTTE_INITIALISATION_RESULT_INVALID_ARGUMENT. Any failure leaves the
    // generator with an empty template
    MLS_PUBLIC_API UTTE_InitialisationResult UTTE_CGenerator_loadFromFile(UTTE_CGenerator* generator, const char* location);
    MLS_PUBLIC_API UTTE_InitialisationResult UTTE_CGenerator_loadFromString(UTTE_CGenerator* generator, const char* str);

    // Renders the loaded template; the template is not modified, so this can be called again. On failure, result only
    // holds the output rendered before the failing expression. See UTTE::ParseResult::result
    MLS_PUBLIC_API UTTE_CParseResult UTTE_CGenerator_parse(UTTE_CGenerator* generator);

    // Strict generators (the default) fail a parse with UTTE_PARSE_STATUS_UNKNOWN_FUNCTION when an expression names
    // something that is not registered; non-strict ones render it as an empty string. Document-wide: called with a
    // child scope handed to a callback, these read/write the root generator's setting.
    MLS_PUBLIC_API void UTTE_CGenerator_setStrict(UTTE_CGenerator* generator, bool bStrict);
    MLS_PUBLIC_API bool UTTE_CGenerator_isStrict(UTTE_CGenerator* generator);

    // The deepest nesting a parse accepts before failing with UTTE_PARSE_STATUS_DEPTH_EXCEEDED. Document-wide, like
    // the strict setting
    MLS_PUBLIC_API void UTTE_CGenerator_setMaxDepth(UTTE_CGenerator* generator, size_t depth);
    MLS_PUBLIC_API size_t UTTE_CGenerator_getMaxDepth(UTTE_CGenerator* generator);

    // If var->bDeallocate is set to true it will automatically deallocate the value after use
    // A NULL name is rejected: returns NULL without registering anything (the value is still freed if bDeallocate is set)
    MLS_PUBLIC_API UTTE_CFunctionHandle* UTTE_CGenerator_pushVariable(UTTE_CGenerator* generator, UTTE_CVariable var, const char* name);
    // If f->bDeallocate is set to true it will automatically deallocate the value after use
    // A NULL name or a NULL callback is rejected: returns NULL without registering anything
    // Pushing a name this generator already has replaces that entry's callback/value; the returned handle is the
    // existing entry, and every earlier handle to it stays valid. The same applies to UTTE_CGenerator_pushVariable
    MLS_PUBLIC_API UTTE_CFunctionHandle* UTTE_CGenerator_pushFunction(UTTE_CGenerator* generator, UTTE_CFunction f);

    // If var->bDeallocate is set to true it will automatically deallocate the value after use
    // A NULL name or variable is rejected: returns false (the value is still freed if bDeallocate is set)
    MLS_PUBLIC_API bool UTTE_CGenerator_setVariable(UTTE_CGenerator* generator, const char* name, const UTTE_CVariable* variable);
    // A NULL name or callback is rejected: returns false
    MLS_PUBLIC_API bool UTTE_CGenerator_setFunction(UTTE_CGenerator* generator, const char* name, UTTE_CFunctionCallback event);

    // Resolves a function/variable by name through `generator` and then its parent chain. Returns NULL if no scope
    // defines it. The handle belongs to whichever scope defines the name
    MLS_PUBLIC_API UTTE_CFunctionHandle* UTTE_CGenerator_findFunction(UTTE_CGenerator* generator, const char* name);

    // Data inside the return value is heap-allocated. Either call "UTTE_CGenerator_pushVariable" or deallocate it
    // yourself by calling "UTTE_CGenerator_tryFreeCVariable". NULL elements are stored as empty strings. A NULL `arr`
    // with a non-zero size returns a NULL value with status UTTE_PARSE_STATUS_INVALID_VALUE
    MLS_PUBLIC_API UTTE_CVariable UTTE_CGenerator_makeArray(UTTE_CGenerator* generator, char** arr, size_t size);

    // Same as UTTE_CGenerator_makeArray, for maps. NULL keys/values are stored as empty strings
    MLS_PUBLIC_API UTTE_CVariable UTTE_CGenerator_makeMap(UTTE_CGenerator* generator, UTTE_CPair* map, size_t size);

    // Encodes a pointer-sized integer as fixed-width hexadecimal text in a heap buffer (free it, or hand it to a
    // UTTE_CVariable with bDeallocate=true). Takes an intptr_t so you can encode either a plain integer or a pointer
    // cast to intptr_t.
    MLS_PUBLIC_API char* UTTE_CGenerator_encodePointer(intptr_t value);

    // Decodes a value written by UTTE_CGenerator_encodePointer back into an intptr_t. Returns 0 for NULL or for any
    // string that is not exactly 2 * sizeof(intptr_t) hexadecimal digits. Cast the result to (void*) if what you
    // encoded was a pointer.
    MLS_PUBLIC_API intptr_t UTTE_CoreFuncs_decodePointer(const char* value);

    MLS_PUBLIC_API void UTTE_CGenerator_free(UTTE_CGenerator* generator);

    // Named "tryFreeCVariable" because it will not free the value if "UTTE_CVariable::bDeallocate" is not set to true.
    // NULL is a no-op
    MLS_PUBLIC_API void UTTE_CGenerator_tryFreeCVariable(const UTTE_CVariable* var);

    // Modifies a function from a handle
    // If function->bDeallocate is set to true it will automatically deallocate the name after use
    //
    // If you don't want to change the name of the function set function.name to an empty string or NULL. If you don't
    // want to change the callback set function.function to NULL.
    //
    // Returns false, and leaves the function completely unchanged, if the handle is NULL or a rename was requested but
    // could not be done: the new name is taken, either name is a special function (func, raw, comment), or the handle
    // was never pushed into a generator.
    MLS_PUBLIC_API bool UTTE_CGenerator_modify(UTTE_CFunctionHandle* handle, UTTE_CFunction function);

    // Returns the name of a function from a function handle, or NULL for a NULL handle
    MLS_PUBLIC_API const char* UTTE_CGenerator_getName(UTTE_CFunctionHandle* handle);

    // Returns a bool given a boolean value as a string: false for NULL, "", "0" and any letter case of "false"
    MLS_PUBLIC_API bool UTTE_CoreFuncs_getBooleanV(const char* str);

    // Evaluates a branch selected by a custom control-flow function, exactly like if/switch/cond do (see
    // UTTE::CoreFuncs::evaluateBranch): a FUNCTION body is rendered in a child scope of `generator`, any other value is
    // returned as-is. The returned value is heap-allocated with bDeallocate=true; check its status. A NULL branch
    // returns status UTTE_PARSE_STATUS_INVALID_VALUE
    MLS_PUBLIC_API UTTE_CVariable UTTE_CoreFuncs_evaluateBranch(UTTE_CGenerator* generator, const UTTE_CVariable* branch);

    // Should be explicitly freed using "UTTE_CoreFuncs_freeArray". Returns NULL (and sets *size to 0) when the
    // variable is not a valid array; NULL arguments return NULL
    MLS_PUBLIC_API char** UTTE_CoreFuncs_getArray(const UTTE_CVariable* variable, size_t* size);

    // Should be explicitly freed using "UTTE_CoreFuncs_freeMap". Same failure behaviour as UTTE_CoreFuncs_getArray
    MLS_PUBLIC_API UTTE_CPair* UTTE_CoreFuncs_getMap(const UTTE_CVariable* variable, size_t* size);

    // NULL is a no-op
    MLS_PUBLIC_API void UTTE_CoreFuncs_freeArray(char** array, size_t size);
    MLS_PUBLIC_API void UTTE_CoreFuncs_freeMap(UTTE_CPair* map, size_t size);

#ifdef __cplusplus
}
#endif
