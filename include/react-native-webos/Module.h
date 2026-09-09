/*
 * A base class for a native module, so that writing one is writing a class.
 *
 * WHAT THIS IS. It is a hand-written NativeFooCxxSpec. React Native's codegen emits, for
 * every TurboModule spec, a class that inherits TurboModule, overrides nothing, fills
 * methodMap_ in its constructor, and emits one static trampoline per method that casts the
 * TurboModule& back to the concrete type and lets react/bridging convert the arguments and
 * the result - codegen/FBReactNativeSpecJSI.h has a hundred of them, NativeDevMenuCxxSpec at
 * the top being the shortest. This is the same class with the constructor body written by the
 * author instead of generated:
 *
 *     class Clock : public rnwebos::Module<Clock> {
 *     public:
 *         explicit Clock(std::shared_ptr<CallInvoker> invoker) : Module("Clock", invoker) {
 *             method<&Clock::now>("now");
 *             method<&Clock::format>("format");
 *         }
 *         double now();
 *         std::string format(double at, std::string pattern);
 *     };
 *
 * A module out of tree has no spec to generate from: codegen reads a TypeScript spec out of
 * an app's own source tree and writes the header into that app's build, which is a build
 * system this platform does not own and an app author should not have to acquire in order to
 * open a socket. So the choice is a generated spec that cannot be generated, a raw
 * methodMap_ with a hand-written `static jsi::Value __foo(...)` per method, or this.
 *
 * WHY EACH PROPERTY IS THE WAY IT IS - none of these are style:
 *
 * IT OVERRIDES get() FOR NOTHING. TurboModule::get carries "DO NOT OVERRIDE - it will become
 * final in a future release", and it is where the result of a property lookup is CACHED on
 * the module's JavaScript representation. A module that overrides it to build a host function
 * per lookup builds a fresh one on every call from JavaScript and opts out of the caching
 * silently. Filling methodMap_ inherits both the caching and whatever get() becomes next.
 *
 * IT IS CRTP RATHER THAN VIRTUAL. The trampoline has to name the concrete type at compile
 * time in any case - that is what turns a TurboModule& back into the class that has the
 * method - so a virtual would buy nothing and would put an entry in a vtable that crosses a
 * .so boundary. See include/react-native-webos/ModuleAbi.h for why anything crossing that
 * boundary is scrutinised.
 *
 * IT IS HEADER-ONLY, and that is a hard constraint rather than a preference. Everything here
 * is a template or inline, so it compiles into the module and needs nothing from the
 * executable that TurboModule's own constructor does not already need. Out-of-line code here
 * would have to be added to cmake/module-exports.map, which is the list that keeps 1.5 MB of
 * string table out of every app on every television - see that file for the measurement.
 *
 * IT INCLUDES NO FOLLY. react/bridging/Bridging.h is an umbrella that pulls in Dynamic.h,
 * which is the one bridging header that needs folly - and folly is not in an app's
 * node_modules. The individual headers below are folly-free and resolve against four
 * directories of React Native's own tree, which cmake/NativeModule.cmake adds for you. A
 * module that genuinely wants folly::dynamic can include Dynamic.h itself and find folly.
 *
 * THE ONE THING AN AUTHOR MUST KNOW. Everything a method takes and returns is converted by
 * react/bridging, so the types it knows are the types a method may use: bool, the arithmetic
 * types, std::string, std::optional, std::vector and the other containers, std::function,
 * jsi::Value and the rest of jsi, and AsyncPromise for anything that answers later. A type it
 * does not know is a compile error at the method<>() line rather than a wrong value at
 * runtime, which is the entire reason the conversion is not hand-written.
 */
#pragma once

#include <ReactCommon/CallInvoker.h>
#include <ReactCommon/TurboModule.h>

// The folly-free half of react/bridging, listed one by one rather than through Bridging.h.
// Dynamic.h is the only member that needs folly and Bridging.h is merely the umbrella that
// includes it, so naming the members is the whole of what it takes to stay folly-free.
#include <react/bridging/AString.h>
#include <react/bridging/Array.h>
#include <react/bridging/Bool.h>
#include <react/bridging/Class.h>
#include <react/bridging/Error.h>
#include <react/bridging/Function.h>
#include <react/bridging/Number.h>
#include <react/bridging/Object.h>
#include <react/bridging/Promise.h>
#include <react/bridging/Value.h>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace rnwebos {

// The names a module author would otherwise have to know the location of. Most of them are
// ALSO members of Module below, so a class deriving from it writes CallInvoker, Runtime,
// Value, Error and Promise unqualified the way a generated spec does; they are repeated here
// for code outside the class. jsi is the one that can only be here - a namespace alias cannot
// be a class member - so a file that wants to spell `jsi::Value` writes the usual
// `namespace jsi = facebook::jsi;` of its own, or the inherited `Value`.
namespace jsi = facebook::jsi;
using facebook::react::CallInvoker;
using facebook::react::Error;
using facebook::react::TurboModule;

// React Native's promise, resolvable from any thread. See Module::method below for the
// threading contract, which is the part of it that is easy to get wrong.
template <typename... T>
using Promise = facebook::react::AsyncPromise<T...>;

namespace detail {

namespace bridging = facebook::react::bridging;

// Whether a method's first parameter is the runtime. Codegen always passes it and always
// declares it; a hand-written method usually does not need it, and asking an author to write
// a parameter they never name is the sort of ceremony this header exists to remove. So both
// shapes are accepted and this is what tells them apart.
template <typename... A>
struct FirstIsRuntime : std::false_type {};
template <typename A0, typename... Rest>
struct FirstIsRuntime<A0, Rest...> : std::is_same<A0, jsi::Runtime &> {};

// A member function pointer, taken apart. `const` and `noexcept` members are the same
// signature for this purpose - neither changes how the method is called or converted.
template <typename F>
struct Signature;

template <typename C, typename R, typename... A>
struct Signature<R (C::*)(A...)> {
    using Class = C;
    using Return = R;
    using Parameters = std::tuple<A...>;

    static constexpr bool takesRuntime = FirstIsRuntime<A...>::value;
    static constexpr std::size_t parameterCount = sizeof...(A);
    // What JavaScript passes, which is every parameter except the runtime. This is the number
    // that reaches MethodMetadata::argCount, and therefore the `length` of the function
    // JavaScript sees.
    static constexpr std::size_t jsArgCount = parameterCount - (takesRuntime ? 1u : 0u);

    // The C++ type the Ith JavaScript argument is converted to.
    template <std::size_t I>
    using Argument = std::tuple_element_t<I + (takesRuntime ? 1u : 0u), Parameters>;

    // Whether JavaScript may leave the Ith argument out altogether. See argument() below.
    template <std::size_t I>
    static constexpr bool optional = bridging::is_optional_v<bridging::remove_cvref_t<Argument<I>>>;
};

template <typename C, typename R, typename... A>
struct Signature<R (C::*)(A...) const> : Signature<R (C::*)(A...)> {};
template <typename C, typename R, typename... A>
struct Signature<R (C::*)(A...) noexcept> : Signature<R (C::*)(A...)> {};
template <typename C, typename R, typename... A>
struct Signature<R (C::*)(A...) const noexcept> : Signature<R (C::*)(A...)> {};

// Whether React Native's own parameter counter agrees with the reading of the signature
// above. The generated specs assert this for every method they emit, and it is worth
// inheriting: it is what would fail on the day the two disagree about what a signature means.
//
// It is a SFINAE'd variable rather than a plain static_assert because bridging's overload set
// counts a plain member function and a free function and nothing else - a `const` method does
// not match either, since a pointer-to-const-member is a different type and codegen never
// emits one. Where it cannot be applied there is nothing to disagree with, so it holds.
template <auto Method, typename = void>
inline constexpr bool parameterCountAgrees = true;
template <auto Method>
inline constexpr bool
        parameterCountAgrees<Method, std::void_t<decltype(bridging::getParameterCount(Method))>> =
                bridging::getParameterCount(Method) ==
                Signature<decltype(Method)>::parameterCount;

// The argument at `index`, or the same error codegen raises. JavaScript may call a function
// with fewer arguments than it declares and the generated specs check every one, because the
// alternative is reading past the end of the array the runtime handed us.
//
// A std::optional parameter is the one that may be MISSING rather than merely null, and that
// is a deliberate difference from codegen. A generated spec is called through a generated
// JavaScript spec that always passes every declared parameter, so codegen never sees a short
// call and throws on one; a hand-written module has no such layer in front of it, and
// JavaScript calling it with fewer arguments is ordinary. std::optional is then the only way
// to SAY that a parameter may be left out, so it is taken to mean it.
//
// Returned BY VALUE, which costs nothing and is not a style choice. Convert.h converts an
// lvalue by cloning it into a Value it then moves from, and returns that clone with a
// std::move that defeats elision - so taking a `const jsi::Value &` here would put a
// -Wpessimizing-move from a header the author cannot edit into the build of every module
// that takes an argument. Cloning it here is the same single copy down the other branch.
inline jsi::Value argument(jsi::Runtime &runtime, const jsi::Value *args, std::size_t count,
                           std::size_t index, bool optional) {
    if (index >= count) {
        if (optional) {
            return jsi::Value::undefined();
        }
        throw jsi::JSError(runtime,
                           "Expected argument in position " + std::to_string(index) +
                                   " to be passed");
    }
    return {runtime, args[index]};
}

// The call itself, with the JavaScript arguments converted in place. Written once and used by
// both return paths below, so that the runtime-taking and runtime-free shapes cannot drift.
template <auto Method, typename Self, std::size_t... I>
decltype(auto) apply(std::index_sequence<I...> /*unused*/, jsi::Runtime &runtime, Self &self,
                     const std::shared_ptr<CallInvoker> &jsInvoker, const jsi::Value *args,
                     std::size_t count) {
    using S = Signature<decltype(Method)>;
    if constexpr (S::takesRuntime) {
        return (self.*Method)(
                runtime,
                bridging::fromJs<typename S::template Argument<I>>(
                        runtime,
                        argument(runtime, args, count, I, S::template optional<I>),
                        jsInvoker)...);
    } else {
        return (self.*Method)(bridging::fromJs<typename S::template Argument<I>>(
                runtime, argument(runtime, args, count, I, S::template optional<I>),
                jsInvoker)...);
    }
}

// One method, called from JavaScript. This is bridging::callFromJs with one difference, and
// the difference is why it is written out: callFromJs takes a member pointer whose first
// parameter IS jsi::Runtime& and there is no way to hand it one that is not, so a method
// declared without the runtime could not be dispatched through it at all. Everything else -
// fromJs per argument, toJs on the result - is react/bridging's, unchanged.
template <auto Method, typename Self>
jsi::Value call(jsi::Runtime &runtime, Self &self,
                const std::shared_ptr<CallInvoker> &jsInvoker, const jsi::Value *args,
                std::size_t count) {
    using S = Signature<decltype(Method)>;
    using Sequence = std::make_index_sequence<S::jsArgCount>;

    if constexpr (std::is_void_v<typename S::Return>) {
        apply<Method>(Sequence{}, runtime, self, jsInvoker, args, count);
        return jsi::Value::undefined();
    } else if constexpr (bridging::is_jsi_v<typename S::Return>) {
        // A method that built its own jsi value hands it straight back. Deliberately NOT
        // through bridging::toJs: that wraps a jsi value in a Converter whose conversion to
        // jsi::Value is a deleted overload - upstream's guard against silently upcasting a
        // jsi::String to a Value - and the wrapping buys nothing when the value is already
        // the thing being returned.
        return jsi::Value(apply<Method>(Sequence{}, runtime, self, jsInvoker, args, count));
    } else {
        return bridging::toJs(runtime,
                              apply<Method>(Sequence{}, runtime, self, jsInvoker, args, count),
                              jsInvoker);
    }
}

}  // namespace detail

/**
 * The base class. T is the class deriving from it - the CRTP parameter - and it is what the
 * trampoline casts back to.
 */
template <typename T>
class Module : public facebook::react::TurboModule {
public:
    // Inherited so that a derived class writes them unqualified, which is the whole of what
    // "one include" means in practice: an author should not have to learn that CallInvoker.h
    // is under callinvoker/ while TurboModule.h is under react/nativemodule/core/.
    using CallInvoker = facebook::react::CallInvoker;
    using Runtime = facebook::jsi::Runtime;
    using Value = facebook::jsi::Value;
    using Error = facebook::react::Error;
    template <typename... A>
    using Promise = facebook::react::AsyncPromise<A...>;

protected:
    Module(std::string name, std::shared_ptr<CallInvoker> jsInvoker)
        : facebook::react::TurboModule(std::move(name), std::move(jsInvoker)) {}

    /**
     * A method JavaScript can call, as `method<&Foo::bar>("bar")`.
     *
     * The method may take jsi::Runtime& as its first parameter or leave it out; everything
     * after it is converted from the JavaScript arguments, and the return value is converted
     * back. `void` returns undefined.
     *
     * ANYTHING THAT ANSWERS LATER RETURNS Promise<T>, and the threading contract is React
     * Native's rather than this port's: AsyncPromise resolves through the CallInvoker, which
     * holds a WEAK reference to the scheduler, so a result produced after the runtime has
     * gone is dropped instead of resolving into a dead JavaScript world. Construct it on the
     * calling thread - it needs the runtime, and it is the runtime's thread that is running
     * here - then copy it into whatever produces the answer; the copy shares one state, so
     * resolve() from a worker thread is the supported use rather than a workaround. What is
     * NOT safe is touching jsi from that thread, which is why the answer must be a plain C++
     * value that bridging converts on the way back.
     *
     * A module that owns a thread must stop it while the runtime is still valid, through
     * RNRegistrar::onRuntimeTeardown - see include/react-native-webos/ModuleAbi.h.
     */
    template <auto Method>
    void method(std::string_view name) {
        using S = detail::Signature<decltype(Method)>;
        static_assert(std::is_base_of_v<typename S::Class, T>,
                      "method<&Foo::bar>() must name a method of the class that is registering "
                      "it - the trampoline casts the TurboModule& back to that class");
        // The same check the generated specs make, against React Native's own counter rather
        // than against this header's reading of the signature. See parameterCountAgrees.
        static_assert(detail::parameterCountAgrees<Method>,
                      "the number of parameters this method takes is not the number the "
                      "trampoline will pass it");
        methodMap_[std::string(name)] =
                MethodMetadata{S::jsArgCount, &Module::template trampoline<Method>};
    }

    /**
     * A property that is a VALUE rather than a function, as `constant<&Foo::ready>("ready")`.
     *
     * For the case a method cannot serve: JavaScript reading `module.ready` gets whatever the
     * method returns, not a function to call. platform/NetInfo.cpp's `subscribed` is the
     * worked example - the JavaScript side tests it directly, and a function would be truthy
     * whatever it was going to return.
     *
     * READ ONCE, which is what the name says. TurboModule::get caches a non-undefined lookup
     * on the module's JavaScript representation, so this is evaluated the first time
     * JavaScript reads the property and not again. That is right for something settled by the
     * time the module is constructed, and wrong for anything that changes - a value that
     * changes is an event, or a method.
     *
     * Not called `property`, and the reason is worth knowing: a module may inherit something
     * else as well, and QObject already has a member of that name. Unqualified lookup in the
     * derived class then finds Qt's, which is not a template, and the call does not even
     * parse. platform/NetInfo.cpp is exactly that case.
     */
    template <auto Method>
    void constant(std::string_view name) {
        using S = detail::Signature<decltype(Method)>;
        static_assert(std::is_base_of_v<typename S::Class, T>,
                      "constant<&Foo::bar>() must name a method of the class registering it");
        static_assert(S::jsArgCount == 0,
                      "a constant takes no arguments - JavaScript reads it rather than "
                      "calling it");
        propertyMap_[std::string(name)] = &Module::template trampoline<Method>;
    }

    /**
     * Where a value property is answered from.
     *
     * `create` rather than `get`: get() is documented DO NOT OVERRIDE and is what caches the
     * answer, create() is the hook it is documented to defer to. Overriding it adds no vtable
     * entry - TurboModule already declares it virtual - and everything this does not claim
     * goes to TurboModule's own implementation, which is what serves methodMap_.
     */
    facebook::jsi::Value create(facebook::jsi::Runtime &runtime,
                                const facebook::jsi::PropNameID &propName) override {
        if (!propertyMap_.empty()) {
            const auto found = propertyMap_.find(propName.utf8(runtime));
            if (found != propertyMap_.end()) {
                return found->second(runtime, *this, nullptr, 0);
            }
        }
        return facebook::react::TurboModule::create(runtime, propName);
    }

private:
    // One per registered method, and the only thing methodMap_ stores. Static, so it is an
    // ordinary function pointer: MethodMetadata holds one of those and not a std::function,
    // which is what keeps a method call free of an allocation and a virtual dispatch.
    template <auto Method>
    static facebook::jsi::Value trampoline(facebook::jsi::Runtime &runtime,
                                           facebook::react::TurboModule &module,
                                           const facebook::jsi::Value *args,
                                           std::size_t count) {
        // Two casts and not one, because a module may inherit something else as well -
        // platform/NetInfo.cpp is a QObject too - and TurboModule is then at a non-zero
        // offset in the object. static_cast is what applies that offset; the generated specs
        // do exactly the same thing for the same reason.
        auto &self = static_cast<Module &>(module);
        return detail::call<Method>(runtime, static_cast<T &>(self), self.jsInvoker_, args,
                                    count);
    }

    // Empty in a module that registers no constants, which is most of them, and checked for
    // empty before it is searched so that those pay nothing per lookup.
    std::unordered_map<std::string,
                       facebook::jsi::Value (*)(facebook::jsi::Runtime &,
                                                facebook::react::TurboModule &,
                                                const facebook::jsi::Value *, std::size_t)>
            propertyMap_;
};

}  // namespace rnwebos
