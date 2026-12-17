// Pure logic: a non-owning reference to a callable (a small stand-in for std::function_ref, C++26).
// It never allocates. The referenced callable must outlive every call through the reference, so
// use it for callback PARAMETERS (forEachObject(fn)), never for stored callbacks.
#pragma once
#include <memory>
#include <type_traits>
#include <utility>

namespace ltl {

template <class Sig> class FunctionRef;

template <class R, class... Args>
class FunctionRef<R(Args...)> {
public:
	FunctionRef() = default;

	template <class F>
		requires(!std::is_same_v<std::remove_cvref_t<F>, FunctionRef> && std::is_invocable_r_v<R, F&, Args...>)
	FunctionRef(F&& f) noexcept  // NOLINT(google-explicit-constructor): implicit on purpose, like std::function_ref
		: obj_(const_cast<void*>(static_cast<const void*>(std::addressof(f)))),
		  call_([](void* o, Args... a) -> R {
			  return static_cast<R>((*static_cast<std::remove_reference_t<F>*>(o))(std::forward<Args>(a)...));
		  }) {}

	R operator()(Args... args) const { return call_(obj_, std::forward<Args>(args)...); }
	explicit operator bool() const { return call_ != nullptr; }

private:
	void* obj_ = nullptr;
	R (*call_)(void*, Args...) = nullptr;
};

} // namespace ltl
