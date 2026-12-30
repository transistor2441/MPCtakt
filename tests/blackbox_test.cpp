// The black box (0.53.3): a crash in a child process and a stuck "audio" call are written down with their stacks.
//   g++ -std=c++17 -O1 -g -rdynamic -pthread -I src tests/blackbox_test.cpp -o bb_test -ldl && ./bb_test
#include "../src/tk_blackbox.h"
#include <cstdio>
#include <string>
#include <sys/wait.h>
static int fails = 0;
#define CHECK(c, m) do { std::printf("%s  %s\n", (c) ? "PASS" : "FAIL", m); if (!(c)) ++fails; } while (0)
static std::string slurp(const char* p) { std::string t; if (FILE* f = std::fopen(p, "rb")) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) t.append(b, n); std::fclose(f); } return t; }
__attribute__((noinline)) void crashHere(volatile int* p) { *p = 42; }
__attribute__((noinline)) void stuckHere() { tk::bb::Scope s(tk::bb::thAudio); tk::bb::phase(tk::bb::thAudio, "render", 3); std::this_thread::sleep_for(std::chrono::milliseconds(2200)); }
int main()
{
    std::remove("/tmp/bb.txt"); std::remove("/tmp/bb-alive.txt");
    const pid_t pid = fork();
    if (pid == 0)
    {
        tk::bb::install("/tmp/bb.txt", "/tmp/bb-alive.txt", "test");
        tk::bb::event(tk::bb::thWorker, "load kit (bank*1000+prog)", 3);
        tk::bb::phase(tk::bb::thWorker, "kits");
        crashHere(nullptr);
        _exit(0);
    }
    int st = 0; waitpid(pid, &st, 0);
    const std::string c = slurp("/tmp/bb.txt");
    CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV, "the crash goes on to the previous handler (the process ends by SIGSEGV)");
    CHECK(c.find("CRASH") != std::string::npos && c.find("SIGSEGV") != std::string::npos, "the crash is written");
    CHECK(c.find("crashHere") != std::string::npos, "with the function where it happened");
    CHECK(c.find("load kit (bank*1000+prog) 3") != std::string::npos && c.find("worker: inside") == std::string::npos && c.find("last: kits") != std::string::npos, "with the last events and what each thread did");
    std::remove("/tmp/bb.txt");
    tk::bb::install("/tmp/bb.txt", "/tmp/bb-alive.txt", "test");
    stuckHere();
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    const std::string s = slurp("/tmp/bb.txt");
    CHECK(s.find("STUCK") != std::string::npos && s.find("the audio thread has been inside") != std::string::npos, "a stuck audio call is written");
    CHECK(s.find("stack of the stuck thread") != std::string::npos && s.find("stuckHere") != std::string::npos, "with the stuck thread's own stack");
    std::this_thread::sleep_for(std::chrono::milliseconds(5200));
    CHECK(slurp("/tmp/bb-alive.txt").find("alive") != std::string::npos, "the alive file");
    tk::bb::uninstall();
    struct sigaction cur; sigaction(SIGSEGV, nullptr, &cur);
    CHECK(cur.sa_handler == SIG_DFL, "uninstall gives the handler back");
    std::printf("%s\n", fails ? "FAILED" : "ALL PASSED");
    std::printf("---- crash report ----\n%s---- stuck report ----\n%s", c.c_str(), s.c_str());
    return fails;
}
