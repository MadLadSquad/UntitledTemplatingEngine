#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifdef MLS_EXPORT_LIBRARY
    #ifdef _WIN32
        #ifdef MLS_LIB_COMPILE
            #define MLS_PUBLIC_API __declspec(dllexport)
        #else
            #define MLS_PUBLIC_API __declspec(dllimport)
        #endif
    #else
        #define MLS_PUBLIC_API
    #endif
#else
    #define MLS_PUBLIC_API
#endif

#ifdef __cplusplus
extern "C"
{
#endif
    /**
    * @brief A variable type hint is an enum, whose members can be used as a hint to what the given value might be
    * Keep in mind that there is only 1 type of value, a string. Anything else is encoded into a string.
    * For example, a function like `foreach` might take 3 arguments, one for the name of the iterator variable,
    * one for the array to iterate and one for a function that will represent the body. In this case the arguments will
    * be with the following hints: Normal, Array, Function.
    * @enum UTTE_VARIABLE_TYPE_HINT_NORMAL - A normal string
    * @enum UTTE_VARIABLE_TYPE_HINT_ARRAY - A string, encoded as an array. You can easily encode your string array
    * using the static `Generator::makeArray` function.
    * @enum UTTE_VARIABLE_TYPE_HINT_MAP - A string, encoded as a map. You can easily encode your string array using the
    * static `Generator::makeMap` function
    * @enum UTTE_VARIABLE_TYPE_HINT_FUNCTION - A string encoded as a function. Use the `func` function in a template to
    * generate such a string. `CoreFuncs::evaluateBranch` renders such a body and returns its value
    */
    typedef enum UTTE_VariableTypeHint
    {
        UTTE_VARIABLE_TYPE_HINT_NORMAL = 0,
        UTTE_VARIABLE_TYPE_HINT_ARRAY = 1,
        UTTE_VARIABLE_TYPE_HINT_MAP = 2,
        UTTE_VARIABLE_TYPE_HINT_FUNCTION = 3,
    } UTTE_VariableTypeHint;

    // Result after initialising the parser with a string or file. Initialisation does not validate or transform the
    // input in any way: whatever bytes are handed in (or successfully read from the file) become the generator's
    // template verbatim. A failed initialisation leaves the generator with an empty template, never the previous one
    typedef enum UTTE_InitialisationResult
    {
        UTTE_INITIALISATION_RESULT_SUCCESS = 0,
        UTTE_INITIALISATION_RESULT_INVALID_FILE = 1,
        // C API only: a NULL string or file location was passed
        UTTE_INITIALISATION_RESULT_INVALID_ARGUMENT = 2,
    } UTTE_InitialisationResult;

    /**
    * @brief The status of a parse, or of a single function call inside one
    * @enum UTTE_PARSE_STATUS_SUCCESS - We parsed the file without any errors
    * @enum UTTE_PARSE_STATUS_OUT_OF_BOUNDS - Something was out of range: a function was called with the wrong number
    * of arguments, or an array, map or string was accessed with an index/key it does not contain
    * @enum UTTE_PARSE_STATUS_EXPECTED_TERMINATION - An expression was opened with "{{" but the end of the input was
    * reached before its closing "}}"
    * @enum UTTE_PARSE_STATUS_INVALID_VALUE - An argument has the right type but an unusable value, e.g. a non-numeric
    * array index or an array/map handle that decodes to a null pointer
    * @enum UTTE_PARSE_STATUS_INVALID_TYPE - An argument has the wrong type hint, e.g. a for-loop body that is not a
    * {{ func ... }} or a for-loop over something that is not an array/map
    * @enum UTTE_PARSE_STATUS_UNKNOWN_FUNCTION - An expression named a function or variable that is not registered in
    * any scope (or that is registered with an empty callback). Only reported while the generator is strict (the
    * default), see Generator::setStrict
    * @enum UTTE_PARSE_STATUS_DEPTH_EXCEEDED - Expressions and branch/loop bodies were nested deeper than the
    * generator's maximum depth, see Generator::setMaxDepth. Parsing is recursive, so this limit is what stops a deeply
    * nested template from overflowing the stack
    */
    typedef enum UTTE_ParseResultStatus
    {
        UTTE_PARSE_STATUS_SUCCESS = 0,
        UTTE_PARSE_STATUS_OUT_OF_BOUNDS = 1,
        UTTE_PARSE_STATUS_EXPECTED_TERMINATION = 2,
        UTTE_PARSE_STATUS_INVALID_VALUE = 3,
        UTTE_PARSE_STATUS_INVALID_TYPE = 4,
        UTTE_PARSE_STATUS_UNKNOWN_FUNCTION = 5,
        UTTE_PARSE_STATUS_DEPTH_EXCEEDED = 6,
    } UTTE_ParseResultStatus;
#ifdef __cplusplus
}
#endif
