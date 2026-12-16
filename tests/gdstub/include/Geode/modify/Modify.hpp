// Stand-in for geode/loader/include/Geode/modify/Modify.hpp (v6.0.0).
//
// What is real: Traits.hpp (Resolve / Unique / ReturnType - the code that decides whether a `$modify` method
// overrides a game function), and the GEODE_APPLY_MODIFY_FOR_FUNCTION* macros, which are copied from the real
// header with the one change that no hook is created.
// What is simplified: the machinery that registers the hooks at load time (there is no game here).
//
// The generated per-class headers (build/gdstub/gen/Geode/modify/<Class>.hpp) specialise ModifyDerive for each
// class from the Broma, exactly like the real generated headers do, so the checks that fail in a real build -
// "hooking an inline function", "TodoReturn" - fail here too. The wrappers the generator writes instantiate
// ModifyDerive for every `$modify` class of the glue (what Geode's Modify constructor does at load time).
#pragma once
#include <Geode/Enums.hpp>          // real (via the overlay directory): TodoReturn
#include <Geode/modify/Traits.hpp>  // real (via the overlay directory): Resolve, Unique, ReturnType
#include <type_traits>

#define GEODE_CONCAT_IMPL_(x, y) x##y
#define GEODE_CONCAT(x, y) GEODE_CONCAT_IMPL_(x, y)
#define GEODE_EXPAND(x) x
#define GEODE_INVOKE(macro, ...) GEODE_EXPAND(macro(__VA_ARGS__))
#define GEODE_NUMBER_OF_ARGS_SELECT_(_1, _2, N, ...) N
#define GEODE_NUMBER_OF_ARGS(...) GEODE_EXPAND(GEODE_NUMBER_OF_ARGS_SELECT_(__VA_ARGS__, 2, 1, 0))

namespace geode::modifier {

template <class Derived, class Base>
class ModifyDerive {
public:
	ModifyDerive() {
		static_assert(
			alwaysFalse<Derived>,
			"Modified class not recognized, please include <Geode/modify/ClassName.hpp> to be able to use it."
		);
	}
};

} // namespace geode::modifier

namespace geode {

// The real Modify<Derived, Base> derives from Base and adds a `m_fields` member (and asserts that the modify class
// itself has no data members); here it only has to be a class derived from Base.
template <class Derived, class Base>
class Modify : public Base {
public:
	using Self = Derived;
};

} // namespace geode

// ---- copied from Modify.hpp (v6.0.0) lines 15-93, minus the hook creation ---------------------------------------
#define GEODE_APPLY_MODIFY_FOR_FUNCTION(AddressInline_, Convention_, ClassName_, FunctionName_, ...)          \
    do {                                                                                                      \
        static auto constexpr different = Unique::different<                                                  \
            Resolve<__VA_ARGS__>::func(&Base::FunctionName_),                                                 \
            Resolve<__VA_ARGS__>::func(&Derived::FunctionName_)                                               \
        >();                                                                                                  \
        using BaseFuncType = decltype(Resolve<__VA_ARGS__>::func(&Base::FunctionName_));                      \
        using DerivedFuncType = decltype(Resolve<__VA_ARGS__>::func(&Derived::FunctionName_));                \
        (void)sizeof(DerivedFuncType);                                                                        \
        if constexpr (different) {                                                                            \
            static_assert(                                                                                    \
                !different || !std::is_same_v<typename ReturnType<BaseFuncType>::type, TodoReturn>,           \
                "Function" #ClassName_ "::" #FunctionName_ " has a TodoReturn type, "                         \
                "please fix it by editing the bindings."                                                      \
            );                                                                                                \
        }                                                                                                     \
    } while (0);

#define GEODE_APPLY_MODIFY_FOR_FUNCTION_ERROR_DEFINED(ClassName_, FunctionName_, ...)                         \
    do {                                                                                                      \
        static auto constexpr different = Unique::different<                                                  \
            Resolve<__VA_ARGS__>::func(&Base::FunctionName_),                                                 \
            Resolve<__VA_ARGS__>::func(&Derived::FunctionName_)                                               \
        >();                                                                                                  \
        static_assert(!different,                                                                             \
            "Function " #ClassName_ "::" #FunctionName_ " does not have an available address in the"          \
            " bindings, please add it to the bindings to hook it."                                            \
        );                                                                                                    \
    } while (0);

#define GEODE_APPLY_MODIFY_FOR_FUNCTION_ERROR_INLINE(ClassName_, FunctionName_, ...)                          \
    do {                                                                                                      \
        static auto constexpr different = Unique::different<                                                  \
            Resolve<__VA_ARGS__>::func(&Base::FunctionName_),                                                 \
            Resolve<__VA_ARGS__>::func(&Derived::FunctionName_)                                               \
        >();                                                                                                  \
        static_assert(!different,                                                                             \
            "Function " #ClassName_ "::" #FunctionName_ " cannot be hooked due to an inline definition"       \
            " existing for the function."                                                                     \
        );                                                                                                    \
    } while (0);

#define GEODE_APPLY_MODIFY_FOR_FUNCTION_ERROR_UNHOOKABLE(ClassName_, FunctionName_, ...)                      \
    do {                                                                                                      \
        static auto constexpr different = Unique::different<                                                  \
            Resolve<__VA_ARGS__>::func(&Base::FunctionName_),                                                 \
            Resolve<__VA_ARGS__>::func(&Derived::FunctionName_)                                               \
        >();                                                                                                  \
        static_assert(!different,                                                                             \
            "Function " #ClassName_ "::" #FunctionName_ " has been declared unhookable on this platform"      \
        );                                                                                                    \
    } while (0);

// ---- `$modify` (Modify.hpp lines 664-710) -------------------------------------------------------------------------
#define GEODE_MODIFY_DECLARE(base, derived) \
    derived##Dummy;                         \
    struct GEODE_HIDDEN derived : geode::Modify<derived, base>

#define GEODE_MODIFY_DECLARE_ANONYMOUS(base, derived) \
    derived##Dummy;                                   \
    template <class>                                  \
    struct derived {};                                \
    namespace {                                       \
        struct derived##Parent {};                    \
    }                                                 \
    template <>                                       \
    struct GEODE_HIDDEN derived<derived##Parent> : geode::Modify<derived<derived##Parent>, base>

#define GEODE_MODIFY_REDIRECT4(base, derived) GEODE_MODIFY_DECLARE(base, derived)
#define GEODE_MODIFY_REDIRECT3(base, derived) GEODE_MODIFY_DECLARE_ANONYMOUS(base, derived)
#define GEODE_MODIFY_REDIRECT2(base) GEODE_MODIFY_REDIRECT3(base, GEODE_CONCAT(hook, __LINE__))
#define GEODE_MODIFY_REDIRECT1(base) GEODE_MODIFY_REDIRECT2(base)
#define GEODE_CRTP1(base) GEODE_MODIFY_REDIRECT1(base)
#define GEODE_CRTP2(derived, base) GEODE_MODIFY_REDIRECT4(base, derived)
#define $modify(...) \
    GEODE_INVOKE(GEODE_CONCAT(GEODE_CRTP, GEODE_NUMBER_OF_ARGS(__VA_ARGS__)), __VA_ARGS__)
