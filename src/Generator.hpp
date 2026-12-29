#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>
#include <deque>
#include <array>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <functional>
#include "Common.h"
#include "CoreFuncs.hpp"

namespace UTTE
{
    typedef UTTE_VariableTypeHint VariableTypeHint;
    typedef UTTE_InitialisationResult InitialisationResult;
    typedef UTTE_ParseResultStatus ParseResultStatus;

    struct MLS_PUBLIC_API Variable
    {
        bool operator==(const Variable& variable) const noexcept;

        utte_string value{};
        VariableTypeHint type = UTTE_VARIABLE_TYPE_HINT_NORMAL;
        ParseResultStatus status = UTTE_PARSE_STATUS_SUCCESS;

        bool _internalBoolComment = false;
    };

    struct MLS_PUBLIC_API ParseResult
    {
        ParseResultStatus status = UTTE_PARSE_STATUS_SUCCESS;
        // The rendered document. On failure this holds only the output rendered before the failing expression; treat
        // it as garbage unless status is UTTE_PARSE_STATUS_SUCCESS. Invalidated by the next parse of the same
        // generator or by moving it. The loaded template itself is never modified, so parse() can be called again.
        const utte_string* result = nullptr;

        // Internal. For a single function call this is the value it returned. For a top-level Generator::parse it is
        // only filled when the whole document is exactly one expression, padded by nothing but whitespace, whose
        // value is not a plain string (an array, map or function). That lets a branch or loop body pass such a typed
        // value through intact: its rendered text would carry the padding and lose the type hint
        Variable _internalBuffer{};
    };

    using Func = Variable(std::vector<Variable>&, UTTE::Generator*);

    struct MLS_PUBLIC_API Function
    {
        // The name the function was registered under. Informational once pushed: the registry is keyed separately, so
        // assigning to it does not rename the function. Use Generator::renameFunction for that
        utte_string name;
        std::function<Func> function = [](std::vector<Variable>&, UTTE::Generator*) -> Variable{ return {}; };

        // The generator whose registry this function was pushed into (stamped by pushFunction and kept up to date
        // when a generator is moved). Internal: it exists so the C API's UTTE_CGenerator_modify can rename a function
        // through a bare handle (see Generator::renameFunction). May be stale for functions copied wholesale between
        // registries (e.g. assigning one getFunctionsRegistry() to another); renameFunction rejects such entries.
        Generator* _internalOwner = nullptr;
    };

    // Hashes registry keys through std::hash<std::string_view>, so any char-based custom utte_string works without
    // its own std::hash specialisation
    struct MLS_PUBLIC_API FunctionHash
    {
        size_t operator()(const utte_string& name) const noexcept
        {
            return std::hash<std::string_view>{}(std::string_view{ name.data(), name.size() });
        }
    };

    // The functions registry, keyed by name. std::unordered_map is deliberately node-based: references/pointers to
    // the mapped Functions (C API function handles, a for-loop's iterator variables) stay valid across later
    // insertions, which a flat hash container would invalidate on growth. Keeping the key apart from the Function
    // means a handle can never corrupt the hash table by writing to Function::name.
    using FunctionRegistry = std::unordered_map<utte_string, Function, FunctionHash>;

    class MLS_PUBLIC_API Generator
    {
    public:
        // The default for setMaxDepth. Every nested expression and every branch/loop body rendered costs a level
        static constexpr size_t defaultMaxDepth = 256;

        // Constructs a root generator: installs the standard library into the functions registry.
        Generator() noexcept;

        // Constructs a child scope of `parentGenerator`. A child owns no standard library of its own: every name it
        // does not define itself resolves through the parent chain, and collections it allocates (list, dict,
        // requestArrayWithGC, ...) live in the root generator, so they outlive the child. Variables and functions
        // pushed into the child are local to it.
        //
        // This is what the control-flow functions use to render branch and loop bodies, and what a custom function
        // should use to render a nested template with the caller's complete environment, including loop iterators.
        // The parent must outlive the child; keep the child on the stack. A null parent constructs a root generator.
        explicit Generator(Generator* parentGenerator) noexcept;

        // A copy would duplicate the collection pools while every encoded array/map handle still points into the
        // original's, so copying is not supported.
        Generator(const Generator&) = delete;
        Generator& operator=(const Generator&) = delete;

        // Moving keeps registered functions (their addresses and C API handles stay valid) and collections (encoded
        // handles stay valid). The moved-from generator is left empty, without a standard library. Never move a
        // generator while it is parsing or while a child scope of it exists.
        Generator(Generator&& other) noexcept;
        Generator& operator=(Generator&& other) noexcept;

        ~Generator() noexcept = default;

        // Both replace the template. On failure the template is left empty, so a later parse() can never render the
        // previously loaded one by accident
        InitialisationResult loadFromFile(const utte_string& location) noexcept;
        InitialisationResult loadFromString(const utte_string& str) noexcept;

        // Renders the loaded template into a separate output buffer; the template itself is not modified, so calling
        // parse() again renders it again (picking up any variables changed in between). Stops at the first failing
        // expression; see ParseResult::result for the state of the output in that case.
        ParseResult parse() noexcept;

        // Registers a variable/function in this scope. If this scope already has an entry with the same name, its
        // value/callback is replaced in place — the entry keeps its address, so existing handles stay valid and now
        // see the new value. Pushing a standard library name (e.g. "if") therefore overrides it. A function pushed
        // with an empty callback is treated by the parser as if it were not registered.
        Function& pushVariable(Variable var, const utte_string& name) noexcept;
        Function& pushFunction(const Function& f) noexcept;
        Function& pushFunction(Function&& f) noexcept;

        // Replaces the value/callback of an existing variable/function, looking it up in the nearest scope that
        // defines it (this one, then each parent). Returns false if no scope defines the name; setFunction also
        // returns false, and changes nothing, for an empty callback.
        bool setVariable(const utte_string& name, Variable variable) noexcept;
        bool setFunction(const utte_string& name, std::function<Func> event) noexcept;

        // Renames a registered function while keeping its registry entry consistent: the entry is extracted, re-keyed
        // and re-inserted, which preserves the Function's address so existing references and C API handles stay
        // valid. `f` must be an element of THIS generator's own registry. Returns false if it is not, if the new name
        // is already taken, or if either name is a body-preserving special function (func, raw, comment): the parser
        // recognises those by name, so renaming one would silently change how template text is parsed.
        bool renameFunction(Function& f, const utte_string& newName) noexcept;

        // Resolves a function/variable by name, searching this generator's own registry first and then walking up the
        // parent chain. Returns nullptr if no match exists anywhere in the chain.
        [[nodiscard]] const Function* findFunction(const utte_string& name) const noexcept;

        // Strict generators (the default) fail a parse with UTTE_PARSE_STATUS_UNKNOWN_FUNCTION when an expression
        // names something that is not registered. Non-strict generators render such an expression as an empty string.
        // This is a document-wide setting: it is stored on the root generator, so calling either on a child scope
        // reads/writes the root's value.
        void setStrict(bool bStrict) noexcept;
        [[nodiscard]] bool isStrict() const noexcept;

        // The deepest nesting of expressions and branch/loop bodies a parse accepts before failing with
        // UTTE_PARSE_STATUS_DEPTH_EXCEEDED. Parsing is recursive, so this bounds stack use; lower it for threads with
        // small stacks. Document-wide, stored on the root generator like setStrict.
        void setMaxDepth(size_t depth) noexcept;
        [[nodiscard]] size_t getMaxDepth() const noexcept;

        // Encode a collection as an ARRAY/MAP-typed variable. The variable holds the collection's address, so the
        // collection must outlive every use of the variable: allocate it with requestArrayWithGC/requestMapWithGC (or
        // otherwise keep it alive yourself). Temporaries are rejected at compile time for that reason.
        static Variable makeArray(std::vector<utte_string>& arr) noexcept;
        static Variable makeMap(utte_map<utte_string, utte_string>& map) noexcept;
        static Variable makeArray(std::vector<utte_string>&& arr) = delete;
        static Variable makeMap(utte_map<utte_string, utte_string>&& map) = delete;

        // Encodes a pointer-sized integer into a string used purely as a byte buffer (a raw memcpy of the value's
        // bytes). The parameter is a std::intptr_t rather than a void* so the same routine round-trips either a real
        // pointer (reinterpret_cast it in) or a plain integer, letting callers interpret the payload as whichever they
        // need.
        static utte_string encodePointer(std::intptr_t value) noexcept;

        // Decodes a value written by encodePointer. Returns 0 when the payload is not exactly pointer-sized, which also
        // covers legacy/malformed values so callers still get a safe zero (reinterpret_cast<T*>(0) == nullptr) instead
        // of garbage. The result is a std::intptr_t so it can be used as an integer or reinterpret_cast back to a
        // pointer.
        static std::intptr_t decodePointer(const utte_string& value) noexcept;

        // Returns a reference to an array that will be garbage-collected when the root generator is destroyed. Called
        // on a child scope, the array is still allocated in the root. Use this for collections the host keeps across
        // parses (e.g. global variables). Collections built by a template's {{ list }} / {{ dict }} are different:
        // they only live until the root generator's next top-level parse() starts, so a reused generator does not
        // accumulate them.
        std::vector<utte_string>& requestArrayWithGC() noexcept;
        // Same as requestArrayWithGC, for maps
        utte_map<utte_string, utte_string>& requestMapWithGC() noexcept;

        // Returns the root generator's registry: the standard library plus every variable/function pushed into the
        // root. Called on a child scope, this still returns the root's registry, so a custom function running inside a
        // branch or loop body sees the same globals as one running at the top level. A child's own overlay (e.g. a
        // for-loop's iterator) is not part of it: use findFunction to resolve a name through every scope, or construct
        // a child generator to render with the complete environment.
        FunctionRegistry& getFunctionsRegistry() noexcept;
    private:
        friend class CoreFuncs;

        struct CollectionPools
        {
            // Deques (not vectors) of the arrays/maps that will be deallocated on the destruction of the root
            // generator. A deque is required because we hand out the *address* of an element (encoded into a
            // Variable) and keep using it later: a std::vector would reallocate on growth and dangle every
            // previously-encoded pointer, whereas a std::deque never relocates its existing elements.
            std::deque<std::vector<utte_string>> arrays;
            std::deque<utte_map<utte_string, utte_string>> maps;

            // Collections built by templates ({{ list }} / {{ dict }}). Cleared when the root starts a new top-level
            // parse, see requestArrayWithGC
            std::deque<std::vector<utte_string>> temporaryArrays;
            std::deque<utte_map<utte_string, utte_string>> temporaryMaps;
        };

        // Counts one level of nesting on the root generator for as long as it lives; converts to false when that
        // level is past the maximum depth
        class DepthGuard
        {
        public:
            explicit DepthGuard(Generator& generator) noexcept;
            ~DepthGuard() noexcept;
            DepthGuard(const DepthGuard&) = delete;
            DepthGuard& operator=(const DepthGuard&) = delete;

            explicit operator bool() const noexcept { return bWithinLimit; }
        private:
            size_t& depth;
            bool bWithinLimit;
        };

        // Parses the expression whose text starts at data[i] (just past its opening "{{"). On success `i` is left
        // one past the expression's closing "}}"
        static ParseResult parseFunction(Generator& generator, size_t& i) noexcept;
        // Runs a parsed expression's function. A missing or empty function is an unknown name
        static ParseResult invoke(Generator& generator, const Function* f, std::vector<Variable>& args) noexcept;
        // Captures a body-preserving special function's body, which starts at data[bodyStart], and runs the function
        static ParseResult captureSpecialBody(Generator& generator, const Function& special, std::vector<Variable>& args, size_t bodyStart, size_t& i) noexcept;

        // Resolves a body-preserving special function (func/raw/comment) by name through the scope chain, so an
        // override pushed into any scope is honoured. Returns nullptr for any other name.
        [[nodiscard]] const Function* findSpecialFunction(const utte_string& name) const noexcept;
        [[nodiscard]] static bool isSpecialFunctionName(const utte_string& name) noexcept;

        [[nodiscard]] Generator& root() noexcept;
        [[nodiscard]] const Generator& root() const noexcept;

        CollectionPools& rootPools() noexcept;
        // Used by {{ list }} / {{ dict }}, see CollectionPools::temporaryArrays
        std::vector<utte_string>& requestTemporaryArray() noexcept;
        utte_map<utte_string, utte_string>& requestTemporaryMap() noexcept;

        void installStandardLibrary() noexcept;
        // Re-stamps _internalOwner on every function that still names `previous` as its owner (after a move)
        void adoptFunctions(const Generator* previous) noexcept;

        // The loaded template. Never modified by parsing
        utte_string data;
        // The output of the last parse
        utte_string output;

        // The parent generator in a scope chain, or nullptr for a root generator. Used by findFunction to resolve
        // names that this generator's own registry does not contain, and to reach the root's pools and settings.
        Generator* parent = nullptr;

        // For a root generator this holds the standard library plus any user-pushed variables/functions. For a child
        // generator it holds only the overlay (e.g. a for-loop's iterator variables); everything else resolves through
        // the parent chain.
        FunctionRegistry functions;

        // Only meaningful on a root generator, see setStrict / setMaxDepth
        bool bStrict = true;
        size_t maxDepth = defaultMaxDepth;
        // Only meaningful on a root generator: the current nesting level of the parse in progress
        size_t depth = 0;

        // Only ever allocated on a root generator, and only on the first collection request. Keeping this behind a
        // pointer means constructing a child scope — which happens for every if/switch/cond call and every for loop —
        // performs no allocation for pools it will never use.
        std::unique_ptr<CollectionPools> pools;

        // Names of the body-preserving special functions: func, raw and comment. The common thing about them is that
        // they preserve function expressions and don't execute them. For example a call like this:
        // {{ raw A b c {{ my-func }}
        // new line btw
        // }}
        // will not execute the {{ my-func }} call and will instead return a variable, whose content will be
        // "A b c {{ my-func }}
        // new line btw
        // "
        //
        // A new body-preserving function must have its name listed here. How their bodies are captured is described
        // in Generator::captureSpecialBody
        static constexpr std::array<const char*, 3> specialFunctionNames{ "func", "raw", "comment" };
    };
}
