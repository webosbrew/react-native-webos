// A crash catcher for the Hermes-on-armv7 investigation: create a runtime with a signal
// handler installed, so the fault comes back as a backtrace rather than as a kernel line
// saying "prefetch abort at 0x79532072".
#include <hermes/hermes.h>
#include <jsi/jsi.h>

#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <execinfo.h>
#include <unistd.h>

using namespace facebook;

extern "C" void onCrash(int signal) {
    const char *name = signal == SIGSEGV ? "\nSIGSEGV\n" : "\nSIGBUS\n";
    ssize_t ignored = write(STDERR_FILENO, name, strlen(name));
    (void)ignored;
    void *frames[32];
    int count = backtrace(frames, 32);
    backtrace_symbols_fd(frames, count, STDERR_FILENO);
    _exit(128 + signal);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    signal(SIGSEGV, onCrash);
    signal(SIGBUS, onCrash);

    printf("[p7] creating runtime\n");
    auto runtime = facebook::hermes::makeHermesRuntime();
    printf("[p7] runtime created\n");

    printf("[p7] evaluating\n");
    runtime->evaluateJavaScript(
            std::make_unique<jsi::StringBuffer>("var x = 1 + 1;"), "p7.js");
    printf("[p7] evaluated\n");

    auto value = runtime->global().getProperty(*runtime, "x");
    printf("[p7] x = %g\n", value.asNumber());
    printf("P7 OK\n");
    return 0;
}
