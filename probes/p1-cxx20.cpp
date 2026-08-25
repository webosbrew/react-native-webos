// P1: does a C++20 binary built with the NDK's GCC 14 run on a TV whose own libstdc++ is
// four releases older, if we ship ours alongside it?
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

struct Base { virtual ~Base() = default; virtual const char *who() const { return "Base"; } };
struct Derived : Base { const char *who() const override { return "Derived"; } };

int main() {
    FILE *out = fopen("/tmp/p1.log", "w");
    auto say = [&](const std::string &line) { fprintf(out, "%s\n", line.c_str()); fflush(out); };

    say("C++ standard: " + std::to_string(__cplusplus));
    say("libstdc++ date: " + std::to_string(__GLIBCXX__));

    // threads + atomics + mutex: pthread and the C++ memory model
    std::atomic<int> counter{0};
    std::mutex mutex;
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&] {
            for (int j = 0; j < 1000; ++j) counter.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(mutex);
        });
    }
    for (auto &thread : threads) thread.join();
    say("threads: 4 x 1000 -> " + std::to_string(counter.load()));

    // exceptions and RTTI across a shared-library boundary is the classic ABI tripwire
    try {
        throw std::runtime_error("thrown and caught");
    } catch (const std::exception &error) {
        say(std::string("exception: ") + error.what());
    }
    std::unique_ptr<Base> object = std::make_unique<Derived>();
    say(std::string("rtti: ") + (dynamic_cast<Derived *>(object.get()) ? "dynamic_cast ok " : "FAILED ")
        + object->who());

    // C++17/20 library pieces RN and folly lean on
    std::filesystem::space_info space = std::filesystem::space("/tmp");
    say("filesystem: /tmp has " + std::to_string(space.available >> 20) + " MB available");

    char buffer[32];
    auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), 1234.5);
    say("charconv: " + std::string(buffer, end));

    std::vector<int> numbers{1, 2, 3, 4};
    std::span<int> view{numbers};
    say("span: size " + std::to_string(view.size()) + " back " + std::to_string(view.back()));

    std::string_view text{"string_view"};
    say(std::string("string_view: ") + std::string(text));

    const auto start = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const auto elapsed = std::chrono::steady_clock::now() - start;
    say("chrono: slept "
        + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count())
        + " ms");

    say("P1 OK");
    fclose(out);
    return 0;
}
