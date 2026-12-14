#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <poll.h>
#include <pty.h>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
struct Child {
    pid_t pid = -1;
    int terminal = -1;
    std::string capture;
    ~Child() { if (pid > 0) { kill(pid, SIGKILL); waitpid(pid, nullptr, 0); } if (terminal >= 0) close(terminal); }
    void until(const std::string& needle) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (capture.find(needle) == std::string::npos && std::chrono::steady_clock::now() < deadline) {
            pollfd descriptor{terminal, POLLIN, 0};
            if (poll(&descriptor, 1, 100) <= 0) continue;
            char buffer[2048]; const auto count = read(terminal, buffer, sizeof(buffer));
            if (count <= 0) break;
            capture.append(buffer, static_cast<std::size_t>(count));
        }
        if (capture.find(needle) == std::string::npos) throw std::runtime_error("Missing PTY event " + needle + ": " + capture);
    }
    int finish() {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        int status = 0;
        while (std::chrono::steady_clock::now() < deadline) {
            if (waitpid(pid, &status, WNOHANG) == pid) { pid = -1; return WIFEXITED(status) ? WEXITSTATUS(status) : -1; }
            usleep(10000);
        }
        throw std::runtime_error("Child did not settle after external SIGINT");
    }
};
void spawn(Child& child, const std::string& executable, const std::filesystem::path& media,
           const std::filesystem::path& profile, bool overwrite) {
    child.pid = forkpty(&child.terminal, nullptr, nullptr, nullptr);
    require(child.pid >= 0, "forkpty failed");
    if (child.pid == 0) {
        setenv("TRANSCRIBE_TEST_PREPARE_DELAY_MS", "350", 1);
        if (overwrite) execl(executable.c_str(), executable.c_str(), media.c_str(), "--yes", "--profile", "--profile-output", profile.c_str(), static_cast<char*>(nullptr));
        else execl(executable.c_str(), executable.c_str(), media.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
}
std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
} // namespace
int main(int argc, char** argv) {
    try {
        require(argc == 3, "Expected CLI and work directory");
        const std::filesystem::path root = argv[2];
        std::filesystem::remove_all(root); std::filesystem::create_directories(root);
        const auto media = root / "speech.wav", transcript = root / "speech.srt", profile = root / "profile.svg";
        { std::ofstream out(media); out << "slow"; }
        { std::ofstream out(transcript); out << "original"; }
        {
            Child child; spawn(child, argv[1], media, profile, false);
            child.until("Overwrite? (Y/n)"); kill(child.pid, SIGINT);
            require(child.finish() == 130, "Blocked overwrite prompt did not cancel with exit130");
            require(read_file(transcript) == "original", "Prompt interruption changed original");
        }
        {
            Child child; spawn(child, argv[1], media, profile, true);
            child.until("\rPreparing model (");
            child.until("\r1/1 speech.wav 3.00/65.00s");
            kill(child.pid, SIGINT);
            require(child.finish() == 130, "Active transcription did not cancel with exit130");
            require(read_file(transcript) == "original", "Active interruption changed original");
            require(read_file(profile).find("<svg") != std::string::npos, "Profile did not finalize on external interrupt");
        }
        for (const auto& file : std::filesystem::directory_iterator(root)) require(!file.path().filename().string().starts_with(".transcribe-"), "Incomplete output remains");
        std::cout << "PASS external SIGINT during prompt/transcription; TTY spinner/progress; atomic/profile cleanup\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << "FAIL POSIX CLI process: " << error.what() << '\n'; return 1; }
}
