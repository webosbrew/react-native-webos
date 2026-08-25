// A crash catcher for the Hermes-on-armv7 investigation: create a runtime with a signal
// handler installed, so the fault comes back as a backtrace rather than as a kernel line
// saying "prefetch abort at 0x79532072".
#include <hermes/hermes.h>
#include <jsi/jsi.h>

#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <execinfo.h>
#include <cstring>
#include <unistd.h>

using namespace facebook;

#include <ucontext.h>

// The kernel prints the *target* of the bad jump ("prefetch abort at 0x79532072"); what
// is needed is where it jumped *from*. This prints the program counter and link register
// out of the signal context, and the library mappings, so pc - base can be handed to
// addr2line back on the build machine.
extern "C" void onCrashDetailed(int signal, siginfo_t *info, void *context) {
    auto *uc = static_cast<ucontext_t *>(context);
    fprintf(stderr, "\nsignal %d at fault address %p\n", signal, info->si_addr);
    fprintf(stderr, "  pc = 0x%08lx\n", (unsigned long)uc->uc_mcontext.arm_pc);
    fprintf(stderr, "  lr = 0x%08lx\n", (unsigned long)uc->uc_mcontext.arm_lr);
    fprintf(stderr, "  sp = 0x%08lx\n", (unsigned long)uc->uc_mcontext.arm_sp);

    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps != nullptr) {
        char line[512];
        while (fgets(line, sizeof(line), maps) != nullptr) {
            if (strstr(line, "hermes") != nullptr || strstr(line, "/p7") != nullptr) {
                fputs(line, stderr);
            }
        }
        fclose(maps);
    }
    _exit(128 + signal);
}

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
    struct sigaction action{};
    action.sa_sigaction = onCrashDetailed;
    action.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &action, nullptr);
    sigaction(SIGBUS, &action, nullptr);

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
